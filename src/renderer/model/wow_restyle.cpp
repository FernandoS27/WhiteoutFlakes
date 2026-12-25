// A World of Warcraft character changed in place. Which submeshes draw is frame
// state and the body's sheets are textures of its own, so those change on the
// actor it is. What it wears beside them are models: a new one is read first
// and hung once its textures are there, and one that stays is left alone.

#include "renderer/model/wow_restyle.h"

#include "io/m2/m2_model_adapter.h"
#include "io/wow/character_geosets.h"
#include "renderer/assets/asset_manager.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/profiles/wow/wow_replaceable_textures.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/content_provider.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>

namespace whiteout::flakes::renderer::model {

namespace {

namespace wowio = io::wow;

/// The character's sheets a model of its own can bind: all but the cape's slot,
/// which on an item is the item's own picture.
bool TakesSheet(const io::M2ModelAdapter& piece, const io::M2ComposedTexture& sheet) {
    const auto& textures = piece.SourceModel().textures;
    return std::any_of(textures.begin(), textures.end(),
                       [&](const auto& t) { return t.type != 0 && t.type == sheet.textureType; });
}

void ShareSheets(const std::vector<io::M2ComposedTexture>& sheets, io::M2ModelAdapter& piece) {
    std::vector<io::M2ComposedTexture> taken;
    for (const io::M2ComposedTexture& sheet : sheets)
        if (TakesSheet(piece, sheet))
            taken.push_back(sheet);
    piece.SetComposedTextures(std::move(taken));
}

/// The submeshes of @p piece that draw. On the skeleton the ones named and no
/// others; elsewhere the one named stands for its group, and the rest stays.
std::vector<u16> ShownOf(const wowio::WornModel& worn, const io::M2ModelAdapter& piece) {
    if (worn.attachment == wowio::kOnSkeleton)
        return worn.geosets;
    std::vector<u16> shown = wowio::DeclaredGeosets(piece.SourceModel(), piece.ProfileIndex());
    std::erase_if(shown, [&](u16 id) {
        return id != worn.geosets.front() &&
               wowio::GeosetGroupOf(id) == wowio::GeosetGroupOf(worn.geosets.front());
    });
    return shown;
}

/// What an export calls it.
std::string NameOf(const wowio::WornModel& worn) {
    static constexpr const char* kSlots[] = {"head",  "shoulder", "shirt", "chest", "waist",  "legs",      "feet",
                                             "wrist", "hands",    "back",  "tabard", "main_hand", "off_hand"};
    static_assert(std::size(kSlots) == static_cast<usize>(wowio::WornSlot::OffHand) + 1);
    if (worn.ofBody)
        return "body";
    std::string name = kSlots[static_cast<usize>(worn.slot)];
    if (worn.slot == wowio::WornSlot::Shoulders)
        name += worn.index == 0 ? "_left" : "_right";
    return name;
}

} // namespace

WowWornRead ModelLoader::ReadWowWorn(const wowio::WornModel& worn,
                                     const std::vector<io::M2ComposedTexture>& sheets) {
    const auto open = [&](u32 fileId) -> std::shared_ptr<io::M2ModelAdapter> {
        auto* provider = rs_.Scene().ActiveContentProvider();
        const ContentRef ref = ContentRef::FromFileId(fileId);
        const auto bytes = provider ? provider->ReadFile(ref) : std::nullopt;
        auto model = bytes && !bytes->empty()
                         ? io::M2ModelAdapter::Load(
                               ref, std::span<const ::whiteout::u8>(bytes->data(), bytes->size()), provider,
                               rs_.Settings().M2LazyAnimations())
                         : nullptr;
        if (!model)
            std::fprintf(stderr, "[wow] worn model %u not readable\n", fileId);
        return model;
    };
    WowWornRead out;
    const auto piece = open(worn.fileId);
    if (!piece)
        return out;
    out.model = piece;
    for (const wowio::WeaponGlow& glow : worn.glows)
        out.glows.push_back(open(glow.fileId));
    // An item's model draws whole unless something says otherwise. One of the
    // body's carries every horn, frill and band the race offers in one file.
    if (worn.attachment == wowio::kOnSkeleton || !worn.geosets.empty())
        piece->SetVisibleGeosets(ShownOf(worn, *piece));

    std::vector<std::string> byType;
    for (const auto& [type, file] : worn.textures) {
        if (byType.size() <= type)
            byType.resize(type + 1);
        byType[type] = ContentRef::FromFileId(file).Describe();
    }
    piece->SetReplaceableTextures(std::move(byType));
    // Its other blank slots are the character's sheets: type 1 is the body, 9
    // the horn colour, 20 the jewelry.
    ShareSheets(sheets, *piece);

    M2ParticleColorOverride colours;
    if (worn.particleColor != 0 && WowReplaceables().ParticleColourOf(worn.particleColor, colours))
        piece->SetParticleColorOverride(colours);
    return out;
}

std::unique_ptr<WowRestyle> ModelLoader::PrepareWowRestyle(u32 handle, const ContentRef& ref,
                                                           const profiles::wow::CharacterDress& dress) {
    Actor* actor = rs_.Scene().Actors().Find(handle);
    const auto m2 = actor ? std::dynamic_pointer_cast<io::M2ModelAdapter>(actor->animation.Source()) : nullptr;
    if (!m2)
        return nullptr;
    auto& characters = WowCharacters();
    characters.SetContentProvider(rs_.Scene().ActiveContentProvider());
    auto look = characters.Resolve(*m2, ref, dress);
    if (!look)
        return nullptr;

    auto next = std::make_unique<WowRestyle>();
    next->look = std::move(*look);
    std::vector<ContentRef> refs;
    if (!next->look.cape.empty())
        refs.push_back(ContentRef::FromDescribed(next->look.cape));
    for (const std::string& key : next->look.skin)
        if (!key.empty())
            refs.push_back(ContentRef::FromDescribed(key));
    const std::vector<WowWornModel> has = WowWornModels(handle);
    for (const wowio::WornModel& worn : next->look.models) {
        const bool on =
            std::any_of(has.begin(), has.end(), [&](const WowWornModel& w) { return w.model == worn; });
        WowWornRead piece = on ? WowWornRead{} : ReadWowWorn(worn, next->look.composed);
        const auto bind = [&](const std::shared_ptr<io::M2ModelAdapter>& model) {
            if (model)
                for (const TextureData& tex : model->GetTextures())
                    if (!tex.sharedKey.empty())
                        refs.push_back(ContentRef::FromDescribed(tex.sharedKey));
        };
        bind(piece.model);
        std::for_each(piece.glows.begin(), piece.glows.end(), bind);
        next->read.push_back(std::move(piece));
    }
    next->textures = std::make_shared<const assets::AssetPreload>(
        rs_.Assets().Preload(assets::AssetKind::Texture, assets::kSoleSubKind, refs));
    return next;
}

bool ModelLoader::WowRestyleReady(const WowRestyle& next) const {
    return PreloadLanded(*next.textures);
}

bool ModelLoader::ApplyWowRestyle(u32 handle, WowRestyle& next) {
    Actor* actor = rs_.Scene().Actors().Find(handle);
    const auto m2 = actor ? std::dynamic_pointer_cast<io::M2ModelAdapter>(actor->animation.Source()) : nullptr;
    if (!m2)
        return false;
    profiles::wow::WowCharacterAppearance::Put(*m2, next.look);
    StageTextures(*actor, m2->GetTextures());
    actor->render.stagedDirty = true;
    RestyleWowParticleColors(handle, *m2);
    WearWowModels(handle, *m2, next.look.models, &next.read);
    return true;
}

std::vector<WowWornModel> ModelLoader::WowWornModels(u32 handle) const {
    const auto it = wowWorn_.find(handle);
    return it != wowWorn_.end() ? it->second : std::vector<WowWornModel>{};
}

void ModelLoader::WearWowModels(u32 handle, io::M2ModelAdapter& character,
                                const std::vector<wowio::WornModel>& wanted,
                                const std::vector<WowWornRead>* read) {
    std::vector<WowWornModel> had = std::move(wowWorn_[handle]);
    std::vector<WowWornModel> has;
    // What goes, goes first: the next one may hang in its place.
    for (WowWornModel& worn : had) {
        const bool stays = std::find(wanted.begin(), wanted.end(), worn.model) != wanted.end() &&
                           rs_.Scene().Actors().Find(worn.actor);
        if (stays)
            has.push_back(std::move(worn));
        else
            DestroyActor(worn.actor);
    }
    for (usize i = 0; i < wanted.size(); ++i) {
        const wowio::WornModel& want = wanted[i];
        const auto on =
            std::find_if(has.begin(), has.end(), [&](const WowWornModel& w) { return w.model == want; });
        if (on != has.end()) {
            // The model stays; the body's sheets it binds may be others now.
            Actor* piece = rs_.Scene().Actors().Find(on->actor);
            const auto source = std::dynamic_pointer_cast<io::M2ModelAdapter>(piece->animation.Source());
            if (source && std::any_of(character.ComposedTextures().begin(), character.ComposedTextures().end(),
                                      [&](const auto& sheet) { return TakesSheet(*source, sheet); })) {
                ShareSheets(character.ComposedTextures(), *source);
                StageTextures(*piece, source->GetTextures());
                piece->render.stagedDirty = true;
            }
            continue;
        }
        const WowWornRead ready = read && i < read->size() && (*read)[i].model
                                      ? (*read)[i]
                                      : ReadWowWorn(want, character.ComposedTextures());
        const auto& piece = ready.model;
        Actor* wearer = rs_.Scene().Actors().Find(handle);
        if (!piece || !wearer)
            continue;
        Actor* child = nullptr;
        if (want.attachment == wowio::kOnSkeleton) {
            // A skeleton-bound piece is posed bone for bone from the character
            // and plays nothing of its own; any other rides the character's
            // origin on its own default sequence (12.1's attachment -2).
            auto binding = profiles::wow::BindCollectionsPiece(character.SourceModel(), piece->SourceModel());
            child = SpawnChildFromSource(*wearer, ActorRole::Skinned, piece);
            if (child) {
                child->skinnedParentBone = std::move(binding.parentBone);
                child->restPose = binding.skeletonBound;
            }
        } else {
            child = AttachChild(*wearer, want.attachment, piece, wowio::PoseMatrix(want.pose),
                                want.pose.mirrored);
        }
        if (!child)
            continue;
        const u32 hung = child->handle;
        FinishNativeActor(*child, piece);
        has.push_back({want, hung});
        std::vector<io::M2ModelAdapter::Worn> glows;
        for (usize g = 0; g < want.glows.size() && g < ready.glows.size(); ++g) {
            const auto place = wowio::PlaceGlow(piece->SourceModel(), want, want.glows[g]);
            Actor* weapon = rs_.Scene().Actors().Find(hung);
            if (!ready.glows[g] || !place || !weapon)
                continue;
            const f32 scale = want.glows[g].scale;
            const Vector3f at{place->position[0], place->position[1], place->position[2]};
            const Matrix44f pose = Matrix44f::scaling({scale, scale, scale}) * Matrix44f::translation(at);
            Actor* glow = AttachChild(*weapon, place->attachment, ready.glows[g], pose);
            if (!glow)
                continue;
            FinishNativeActor(*glow, ready.glows[g]);
            io::M2ModelAdapter::Worn& hangs = glows.emplace_back();
            hangs.model = ready.glows[g];
            hangs.name = "glow_" + std::to_string(g + 1);
            hangs.attachment = place->attachment;
            hangs.pose = pose;
        }
        piece->SetWornModels(std::move(glows));
    }
    std::vector<io::M2ModelAdapter::Worn> worn;
    for (const WowWornModel& w : has) {
        const Actor* piece = rs_.Scene().Actors().Find(w.actor);
        io::M2ModelAdapter::Worn out;
        out.model = piece ? std::dynamic_pointer_cast<io::M2ModelAdapter>(piece->animation.Source()) : nullptr;
        if (!out.model)
            continue;
        out.name = NameOf(w.model);
        out.onSkeleton = piece->role == ActorRole::Skinned && piece->restPose;
        out.parentBone = piece->skinnedParentBone;
        if (w.model.attachment != wowio::kOnSkeleton) {
            out.attachment = w.model.attachment;
            out.pose = wowio::PoseMatrix(w.model.pose);
            out.mirrored = w.model.pose.mirrored;
        }
        worn.push_back(std::move(out));
    }
    character.SetWornModels(std::move(worn));
    if (has.empty())
        wowWorn_.erase(handle);
    else
        wowWorn_[handle] = std::move(has);
}

} // namespace whiteout::flakes::renderer::model
