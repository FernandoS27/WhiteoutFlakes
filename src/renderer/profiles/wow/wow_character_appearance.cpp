#include "io/progress.h"
#include "renderer/profiles/wow/wow_character_appearance.h"

#include "io/m2/m2_model_adapter.h"
#include "io/wow/character_geosets.h"
#include "io/wow/creature_skin_table.h"
#include "renderer/model/model_source_utils.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>

namespace whiteout::flakes::renderer::profiles::wow {

namespace wowio = ::whiteout::flakes::io::wow;

CollectionsBinding BindCollectionsPiece(const ::whiteout::m2::Model& character,
                                        const ::whiteout::m2::Model& piece) {
    CollectionsBinding out;
    out.skeletonBound =
        hasFlag(piece.globalFlags.value, ::whiteout::m2::GlobalFlag::ParentSkeletonBound);
    if (!out.skeletonBound)
        return out;

    // First wins, as the client's linear search does.
    std::unordered_map<u32, u32> characterByCrc;
    characterByCrc.reserve(character.bones.size());
    for (usize j = 0; j < character.bones.size(); ++j)
        characterByCrc.try_emplace(character.bones[j].boneNameCRC, static_cast<u32>(j));

    // The client maps the first min(n, 2048) bones through a u8, so a character
    // bone past 255 would alias; no shipped skeleton has one.
    const usize mapped = std::min<usize>(piece.bones.size(), 2048);
    out.parentBone.assign(piece.bones.size(), 0);
    for (usize i = 0; i < mapped; ++i) {
        const auto it = characterByCrc.find(piece.bones[i].boneNameCRC);
        out.parentBone[i] = it != characterByCrc.end() ? static_cast<i32>(static_cast<u8>(it->second))
                                                       : 0;
    }
    return out;
}

void WowCharacterAppearance::SetContentProvider(io::IContentProvider* provider) {
    // Each tab opened from a storage has a provider of its own: the tables are
    // the install's, and what a character has on is the tab's.
    const io::InstallRef from(provider);
    if (!from.Same(install_)) {
        // Sheets are read again in no time and are the bulk of it.
        of_.sheets.clear();
        if (!of_.Empty())
            others_.Put(install_, std::move(of_));
        of_ = others_.Take(from);
    }
    if (provider_ != provider)
        byModel_.clear();
    install_ = from;
    provider_ = provider;
}

u32 WowCharacterAppearance::ModelFileId(const ContentRef& ref) const {
    if (!provider_)
        return ref.IsFileId() ? ref.fileId : 0;
    std::string path = ref.IsFileId() ? provider_->PathForFileId(ref.fileId) : ref.path;
    constexpr std::string_view kCopy = "_sdr.m2";
    if (path.ends_with(kCopy)) {
        path.replace(path.size() - kCopy.size(), kCopy.size(), ".m2");
        if (const u32 file = provider_->FileIdForPath(path); file != 0)
            return file;
    }
    return ref.IsFileId() ? ref.fileId : ref.path.empty() ? 0 : provider_->FileIdForPath(ref.path);
}

void WowCharacterAppearance::SetDress(const ContentRef& modelRef, CharacterDress dress) {
    byModel_[modelRef.Describe()] = std::move(dress);
}

CharacterDress WowCharacterAppearance::Dress(const ContentRef& modelRef) const {
    const auto it = byModel_.find(modelRef.Describe());
    return it != byModel_.end() ? it->second : CharacterDress{};
}

const wowio::ChrModelInfo* WowCharacterAppearance::BodyOf(const ContentRef& modelRef) const {
    return of_.tables.Loaded() ? of_.tables.ModelForFile(ModelFileId(modelRef)) : nullptr;
}

bool WowCharacterAppearance::Prewarm(io::ProgressMonitor* progress) {
    return provider_ && of_.tables.Load(*provider_, progress);
}

bool WowCharacterAppearance::Read(Prepared& prepared, io::ProgressMonitor* progress) {
    return prepared.from.provider && prepared.tables.Load(*prepared.from.provider, progress);
}

void WowCharacterAppearance::Adopt(Prepared&& prepared) {
    if (!prepared.tables.Loaded())
        return;
    if (install_.Same(prepared.from)) {
        if (!of_.tables.Loaded())
            of_.tables = std::move(prepared.tables);
        return;
    }
    // Read for a build shown beside the current one.
    Install other = others_.Take(prepared.from);
    if (!other.tables.Loaded())
        other.tables = std::move(prepared.tables);
    others_.Put(prepared.from, std::move(other));
}

void WowCharacterAppearance::AdoptEquipment(const io::IContentProvider* from,
                                            std::shared_ptr<const wowio::EquipmentTables> tables) {
    if (provider_ == from && !of_.equipment && tables && tables->Loaded())
        of_.equipment = std::move(tables);
}

bool WowCharacterAppearance::ReadEquipment() {
    if (!of_.equipment && !of_.equipmentFailed) {
        auto tables = std::make_shared<wowio::EquipmentTables>();
        of_.equipmentFailed = !tables->Load(*provider_);
        if (!of_.equipmentFailed)
            of_.equipment = std::move(tables);
    }
    return of_.equipment != nullptr;
}

namespace {

// The body sheet's own base is 8 MB and an armour piece 1 to 2, so this is the
// sheets of a few outfits.
constexpr usize kSheetBytes = 128u << 20;

/// Grouped by file: the twenty horn styles are twenty geosets of one
/// collections `.m2`, and the horn jewelry is another geoset of the same one.
/// One model, spawned once, showing the parts its choices asked for.
void AddBodyModels(std::span<const wowio::SkinnedModelRef> refs, std::vector<wowio::WornModel>& out) {
    for (const wowio::SkinnedModelRef& ref : refs) {
        auto it = std::find_if(out.begin(), out.end(), [&](const wowio::WornModel& m) {
            return m.ofBody && m.fileId == ref.fileId;
        });
        if (it == out.end()) {
            it = out.emplace(out.end());
            it->fileId = ref.fileId;
            it->ofBody = true;
        }
        it->geosets.push_back(static_cast<u16>(ref.geoset));
    }
}

} // namespace

const WowCharacterAppearance::Sheet& WowCharacterAppearance::SheetOf(u32 fileId) {
    const auto [it, fresh] = of_.sheets.try_emplace(fileId);
    Sheet& sheet = it->second;
    sheet.used = ++sheetClock_;
    if (!fresh)
        return sheet;
    // By fileDataID, which is the only identity these rows carry. Synchronous,
    // on the load thread, next to the `.m2` parse that already blocks on IO.
    const auto bytes = provider_->ReadFile(ContentRef::FromFileId(fileId));
    if (!bytes || bytes->empty())
        return sheet;
    i32 w = 0, h = 0;
    const std::string ext = model::SniffTextureExtension(*bytes);
    if (!ext.empty() && model::DecodeToRGBA8(*bytes, ext, sheet.rgba, w, h)) {
        sheet.width = static_cast<u32>(w);
        sheet.height = static_cast<u32>(h);
        // A BLP2's own word for it, which the decoded pixels have lost.
        constexpr usize kAlphaBits = 9;
        sheet.oneBitAlpha = ext == ".blp" && bytes->size() > kAlphaBits && (*bytes)[3] == '2' &&
                            (*bytes)[kAlphaBits] == 1;
    } else {
        sheet.rgba.clear();
    }
    return sheet;
}

void WowCharacterAppearance::TrimSheets() {
    usize held = 0;
    for (const auto& [id, sheet] : of_.sheets)
        held += sheet.rgba.size();
    while (held > kSheetBytes) {
        const auto oldest = std::min_element(of_.sheets.begin(), of_.sheets.end(), [](const auto& a, const auto& b) {
            return a.second.used < b.second.used;
        });
        held -= oldest->second.rgba.size();
        of_.sheets.erase(oldest);
    }
}

std::optional<CharacterLook> WowCharacterAppearance::ResolveCreature(const io::M2ModelAdapter& adapter,
                                                                     const ContentRef& modelRef, u32 display) {
    const wowio::CreatureLook* creature =
        provider_ && of_.tables.Load(*provider_) ? of_.tables.Creature(display) : nullptr;
    // A display of another model says nothing of this one.
    if (!creature || creature->modelFileId != ModelFileId(modelRef))
        return std::nullopt;
    CharacterLook look;
    look.modificators = adapter.BlendModificators();
    look.geosets = wowio::DeclaredGeosets(adapter.SourceModel(), adapter.ProfileIndex());
    if (creature->picksGeosets)
        look.geosets = wowio::CreatureGeosets(look.geosets, creature->geosets);
    look.skin.resize(wowio::kMaxReplaceableType + 1);
    for (usize i = 0; i < creature->textures.size(); ++i)
        if (creature->textures[i] != 0)
            look.skin[wowio::kMonsterSkinTypes[i]] = ContentRef::FromFileId(creature->textures[i]).Describe();
    if (M2ParticleColorOverride colours; creature->particleColor != 0 && of_.particleColors.Load(*provider_) &&
                                         of_.particleColors.Resolve(creature->particleColor, colours))
        look.colours = colours;
    return look;
}

std::optional<CharacterLook> WowCharacterAppearance::Resolve(const io::M2ModelAdapter& adapter,
                                                             const ContentRef& modelRef,
                                                             const CharacterDress& dress) {
    if (dress.creature != 0)
        return ResolveCreature(adapter, modelRef, dress.creature);
    const auto& model = adapter.SourceModel();
    // The first look of a druid's animal is dressed like a character, on a
    // model that asks for a creature's textures: only choices say which it is.
    if (!wowio::IsCharacterModel(model) && dress.choices.empty())
        return std::nullopt;

    CharacterLook look;
    look.modificators = adapter.BlendModificators();
    const std::vector<u16> declared = wowio::DeclaredGeosets(model, adapter.ProfileIndex());

    // A character model with no databases in reach still gets its geosets cut
    // down to one a group. That is the difference between a bald human and
    // twenty-six overlapping hairstyles, and it needs nothing but the model.
    const wowio::ChrModelInfo* info = nullptr;
    const u32 file = ModelFileId(modelRef);
    if (provider_ && of_.tables.Load(*provider_)) {
        info = of_.tables.ModelForFile(file);
        const wowio::ChrModelInfo* asked = of_.tables.Model(dress.body);
        if (info && asked && of_.tables.ModelForFile(asked->modelFileId) == info)
            info = asked;
    }
    if (!info) {
        if (!wowio::IsCharacterModel(model))
            return std::nullopt;
        look.geosets = wowio::VisibleGeosets(wowio::BareGeosets(), declared);
        return look;
    }

    static const wowio::EquipmentTables kNoTables;
    static const wowio::CharacterOutfit kNothing;
    const bool dressed = !dress.outfit.Empty() && ReadEquipment();
    const wowio::CharacterOutfit& outfit = dressed ? dress.outfit : kNothing;

    const std::vector<u32> shown = wowio::WornChoices(
        *info,
        wowio::ShownChoices(*info, wowio::ChoicesOnFile(of_.tables, *info, dress.choices, file), dress.classId,
                            dress.raceBit),
        outfit.Slots());
    const std::vector<const wowio::ChoiceElement*> chosen = wowio::ChosenElements(of_.tables, shown);
    wowio::DressedBody body;
    body.raceId = info->raceId;
    body.sex = info->sex;
    body.classId = dress.classId;
    body.modelFlags = info->flags;
    body.upright = wowio::IsUpright(shown);
    body.declared = declared;
    body.chosen = chosen;
    body.layers = info->layers;
    wowio::ResolvedEquipment worn = ResolveEquipment(dressed ? *of_.equipment : kNoTables, body, outfit);

    look.geosets = wowio::VisibleGeosets(worn.group, declared);
    std::vector<wowio::CompositePaste> pastes = PastesOf(of_.tables, *info, chosen);
    std::erase_if(pastes, [&](const wowio::CompositePaste& p) {
        return std::find(worn.coveredTargets.begin(), worn.coveredTargets.end(), p.target) !=
               worn.coveredTargets.end();
    });
    // Each over all of the body's, so after them in their texture's order.
    pastes.insert(pastes.end(), worn.pastes.begin(), worn.pastes.end());
    SortPastes(pastes);
    if (worn.capeTexture != 0)
        look.cape = ContentRef::FromFileId(worn.capeTexture).Describe();
    look.models = std::move(worn.models);
    look.missing = std::move(worn.missing);
    look.closedHands = worn.closedHands;
    AddBodyModels(worn.skinned, look.models);

    // 12.1's `ApplyCharacterCustomizationToModel` calls helmet scaling with the
    // first dword of its geoset state, which only ever holds 0: no row carries
    // that relation, so nothing is scaled, exactly as in the game.
    if (hasFlag(model.globalFlags.value, ::whiteout::m2::GlobalFlag::HelmetAnimScaling) &&
        of_.helmet.Load(*provider_))
        wowio::ApplyHelmetAnimScaling(of_.helmet, info->raceId, /*key=*/0, model, look.modificators);

    const auto fetch = [&](u32 fileId) -> std::optional<wowio::SourceImage> {
        const Sheet& sheet = SheetOf(fileId);
        if (sheet.rgba.empty())
            return std::nullopt;
        return wowio::SourceImage{sheet.rgba, sheet.width, sheet.height, sheet.oneBitAlpha};
    };
    std::vector<wowio::ComposedTexture> sheets = ComposeCharacter(*info, pastes, fetch);
    TrimSheets();
    look.composed.reserve(sheets.size());
    for (wowio::ComposedTexture& sheet : sheets) {
        // Moved rather than copied: the body sheet alone is 2048x1024 RGBA.
        io::M2ComposedTexture c;
        c.textureType = sheet.textureType;
        c.width = sheet.width;
        c.height = sheet.height;
        c.rgba = std::move(sheet.rgba);
        look.composed.push_back(std::move(c));
    }
    if (look.composed.empty())
        std::fprintf(stderr, "[wow] character %s: no composite resolved (ChrModel %u, layout %u)\n",
                     modelRef.Describe().c_str(), info->id, info->layoutId);
    return look;
}

void WowCharacterAppearance::Put(io::M2ModelAdapter& adapter, CharacterLook& look) {
    adapter.SetVisibleGeosets(std::move(look.geosets));
    adapter.SetBlendModificators(std::move(look.modificators));
    adapter.SetClosedHands(look.closedHands);
    adapter.SetComposedTextures(std::move(look.composed));
    if (!look.skin.empty()) {
        adapter.SetReplaceableTextures(std::move(look.skin));
        if (look.colours)
            adapter.SetParticleColorOverride(*look.colours);
        else
            adapter.ClearParticleColorOverride();
        return;
    }
    // The one slot of the character's own that holds a file: a cape is a
    // geoset of the body with a picture of the item's.
    constexpr usize kCape = static_cast<usize>(wowio::M2TextureType::ObjectSkin);
    const auto held = adapter.ReplaceableTextures();
    std::vector<std::string> byType(held.begin(), held.end());
    if (byType.size() <= kCape)
        byType.resize(kCape + 1);
    byType[kCape] = std::move(look.cape);
    adapter.SetReplaceableTextures(std::move(byType));
}

std::vector<wowio::WornModel> WowCharacterAppearance::Apply(io::M2ModelAdapter& adapter,
                                                            const ContentRef& modelRef) {
    auto look = Resolve(adapter, modelRef, Dress(modelRef));
    if (!look)
        return {};
    Put(adapter, *look);
    return std::move(look->models);
}

} // namespace whiteout::flakes::renderer::profiles::wow
