#include "io/progress.h"
#include "io/wow/chr_customization_table.h"
#include "io/wow/client_table.h"
#include "io/wow/creature_skin_table.h"
#include "io/wow/old_body.h"

#include "whiteout/flakes/content_provider.h"

#include <whiteout/database/table.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

// ---- Column positions -------------------------------------------------------
//
// Read by index, never through a bound Schema — see the header. Each table
// below carries a shape check next to it; a build that moves a column fails the
// check and the feature turns itself off rather than compositing garbage.
// Verified against the corpus dump of a 11.x install. Those read through a
// FieldsBesideId leave the row's id out of the count, as Classic has it among
// their fields.

// ChrRaceXChrModel
constexpr u32 kRxmRace = 0, kRxmModel = 1, kRxmSex = 2, kRxmSlots = 3;
// ChrModel
constexpr u32 kCmSex = 3, kCmDisplay = 4, kCmLayout = 5, kCmFlags = 6, kCmSkeleton = 7;
// CreatureDisplayInfo / CreatureModelData — the same two joins CreatureSkinTable
// makes, and for the same reason: ChrModel names a display, not a file.
constexpr u32 kCdiModel = 1, kCdiParticleColor = 9;
constexpr u32 kCmdGeoBox = 0, kCmdFile = 2;
// CharComponentTextureSections
constexpr u32 kSecLayout = 0, kSecType = 1, kSecX = 2, kSecY = 3, kSecW = 4, kSecH = 5, kSecParts = 6;
// ChrModelMaterial
constexpr u32 kMatLayout = 1, kMatTexType = 2, kMatW = 3, kMatH = 4;
// ChrModelTextureLayer — the layout is the *relationship* key, not a field.
constexpr u32 kLayTexType = 0, kLayLayer = 1, kLayBlend = 3, kLaySectionMask = 4,
              kLayItemSlots = 5, kLayTarget = 7;
// ChrCustomizationOption
constexpr u32 kOptName = 0, kOptModel = 4, kOptOrder = 5, kOptCategory = 6, kOptType = 7, kOptReq = 10;
// ChrCustomizationChoice
constexpr u32 kChoName = 0, kChoOption = 2, kChoReq = 3, kChoVisReq = 4, kChoOrder = 5,
              kChoUiOrder = 6, kChoSwatch = 10;
// ChrCustomizationElement
constexpr u32 kElemChoice = 0, kElemRelated = 1, kElemGeoset = 2, kElemSkinned = 3,
              kElemMaterial = 4, kElemCondModel = 6, kElemDisplay = 7, kElemGeoModify = 8;
// ChrCustomizationGeoset
constexpr u32 kGeoType = 0, kGeoId = 1, kGeoWhenOff = 2;
// ChrCustomizationSkinnedModel — same (type, id) spelling as the geoset table,
// but the geoset belongs to the file in the first column rather than to the
// character's own `.m2`.
constexpr u32 kSkmFile = 0, kSkmGeoType = 1, kSkmGeoId = 2, kSkmWhenOff = 3;
// ChrCustomizationMaterial
constexpr u32 kCmatTarget = 0, kCmatResources = 1;
// ChrCustomizationReq and the rest here are not needed to draw a character, so
// an install without them loses only what they say.
constexpr ClientTableRef kReqTable{"dbfilesclient/chrcustomizationreq.db2", 3450453, 8};
constexpr u32 kReqType = 1, kReqClasses = 2, kReqAchievement = 4, kReqQuest = 5,
              kReqAppearance = 7, kReqRaces = 8;
constexpr ClientTableRef kReqChoiceTable{"dbfilesclient/chrcustomizationreqchoice.db2", 3580359, 0};
constexpr ClientTableRef kVisReqTable{"dbfilesclient/chrcustomizationvisreq.db2", 4724136, 1};
constexpr u32 kVisSlots = 0, kVisFlags = 1;
constexpr ClientTableRef kModifyTable{"dbfilesclient/chrcustitemgeomodify.db2", 3952714, 2};
constexpr u32 kModGroup = 0, kModFrom = 1, kModTo = 2;
constexpr ClientTableRef kDisplayTable{"dbfilesclient/chrcustomizationdisplayinfo.db2", 3593032, 1};
constexpr u32 kDisForm = 0, kDisCreature = 1;
constexpr ClientTableRef kCondModelTable{"dbfilesclient/chrcustomizationcondmodel.db2", 3460182, 0};
// TextureFileData — the row id *is* the fileDataID.
constexpr u32 kTfdUsage = 1, kTfdResources = 2;

/// The client counts the tabard as 9 and the cloak as 10 in these masks, the
/// other way round than ItemAppearance.DisplayType and WornSlot do.
u32 WornSlotBits(u32 clientSlots) {
    return (clientSlots & ~0x600u) | (clientSlots & 0x200u) << 1 | (clientSlots & 0x400u) >> 1;
}

bool Wide(const db::Table& t, u32 minFields, const char* name) {
    if (t.fields().size() > minFields)
        return true;
    std::fprintf(stderr,
                 "[wow] %s has %zu fields, needs more than %u — character customisation "
                 "stays unresolved\n",
                 name, t.fields().size(), minFields);
    return false;
}

u64 RaceMaskOf(const db::Row& row, u32 field) {
    return row.getUInt(field, 0) & 0xFFFFFFFFu | (row.getUInt(field, 1) & 0xFFFFFFFFu) << 32;
}

/// ChrCustomizationReq by id, less its choices.
std::unordered_map<u32, ChoiceRequirement> ReadRequirements(IContentProvider& provider) {
    std::unordered_map<u32, ChoiceRequirement> out;
    const auto table = ReadClientTable(provider, kReqTable);
    if (!table) {
        return out;
    }
    const FieldsBesideId at(*table);
    const u32 races = at(kReqRaces);
    const bool hasRaces = races < table->fields().size() && table->fields()[races].arrayCount == 2;
    for (usize i = 0; i < table->rowCount(); ++i)
        if (const db::Row row = table->row(i); !row.isEncrypted()) {
            ChoiceRequirement& r = out[row.id()];
            r.forPlayers = (row.getUInt(at(kReqType)) & 1) != 0;
            for (const u32 by : {kReqAchievement, kReqQuest, kReqAppearance})
                r.earned = r.earned || row.getInt(at(by)) > 0;
            r.classMask = static_cast<i32>(row.getInt(at(kReqClasses)));
            r.raceMask = hasRaces ? RaceMaskOf(row, races) : 0;
        }
    return out;
}

/// What a choice's ChrCustomizationVisReq says of it.
struct SeenWith {
    u32 hiddenBy = 0;
    bool standsIn = false;
};
std::unordered_map<u32, SeenWith> ReadSeenWith(IContentProvider& provider) {
    std::unordered_map<u32, SeenWith> out;
    if (const auto table = ReadClientTable(provider, kVisReqTable))
        for (usize i = 0; i < table->rowCount(); ++i)
            if (const db::Row row = table->row(i); !row.isEncrypted())
                if (const i64 allowed = row.getInt(kVisSlots); allowed > 0)
                    out.emplace(row.id(), SeenWith{WornSlotBits(~static_cast<u32>(allowed) & 0x7FFu),
                                                   (row.getUInt(kVisFlags) & 1) != 0});
    return out;
}

} // namespace

bool ChoiceRequirement::Fits(std::span<const u32> shown) const {
    return std::all_of(needs.begin(), needs.end(), [&](const std::vector<u32>& any) {
        return std::find_first_of(any.begin(), any.end(), shown.begin(), shown.end()) != any.end();
    });
}

const TextureSection* ChrModelInfo::Section(u32 sectionType) const {
    for (const auto& s : sections)
        if (s.sectionType == sectionType)
            return &s;
    return nullptr;
}

const CompositeTarget* ChrModelInfo::Composite(u32 textureType) const {
    for (const auto& c : composites)
        if (c.textureType == textureType)
            return &c;
    return nullptr;
}

void ChrCustomizationTable::Clear() {
    loaded_ = false;
    loadFailed_ = false;
    models_.clear();
    modelByFile_.clear();
    modelByRace_.clear();
    modelByForm_.clear();
    creatures_.clear();
    elements_.clear();
    elements_.shrink_to_fit();
    elementsByChoice_.clear();
    textureByResources_.clear();
}

const ChrModelInfo* ChrCustomizationTable::ModelForFile(u32 modelFileId) const {
    const auto byFile = modelByFile_.find(modelFileId);
    if (byFile == modelByFile_.end())
        return nullptr;
    const auto it = models_.find(byFile->second);
    return it == models_.end() ? nullptr : &it->second;
}

const ChrModelInfo* ChrCustomizationTable::Model(u32 chrModelId) const {
    const auto it = models_.find(chrModelId);
    return it == models_.end() ? nullptr : &it->second;
}

const ChrModelInfo* ChrCustomizationTable::ModelForForm(u32 form) const {
    const auto it = modelByForm_.find(form);
    return it == modelByForm_.end() ? nullptr : Model(it->second);
}

const CreatureLook* ChrCustomizationTable::Creature(u32 displayId) const {
    const auto it = creatures_.find(displayId);
    return it == creatures_.end() ? nullptr : &it->second;
}

const ChrModelInfo* ChrCustomizationTable::ModelForRace(u32 raceId, u32 sex) const {
    const auto it = modelByRace_.find(raceId * 4 + sex);
    return it == modelByRace_.end() ? nullptr : Model(it->second);
}

std::span<const ChoiceElement> ChrCustomizationTable::Elements(u32 choiceId) const {
    const auto it = elementsByChoice_.find(choiceId);
    if (it == elementsByChoice_.end())
        return {};
    return std::span<const ChoiceElement>(elements_).subspan(it->second.begin, it->second.count);
}

u32 ChrCustomizationTable::TextureFileFor(u32 materialResourcesId) const {
    const auto it = textureByResources_.find(materialResourcesId);
    return it == textureByResources_.end() ? 0u : it->second;
}

bool ChrCustomizationTable::Load(IContentProvider& provider, ProgressMonitor* progress) {
    if (loaded_)
        return true;
    // One attempt per install, unlike CreatureSkinTable, which retries. Thirteen
    // tables and a third of a million rows is too much to re-read on every
    // spawn of every character model in a session whose install cannot serve
    // them. SetContentProvider clears this along with everything else, so
    // pointing at another install does try again.
    if (loadFailed_)
        return false;

    // One unit per table, and the join afterwards is one more: the reads
    // dominate (each is a CASC read plus a BLTE decode) but the join walks
    // a third of a million rows and is not free either.
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    m.Begin("Client databases", 15);

    std::optional<db::Table> raceXModel, chrModel, displays, modelData, materials, layers, sections,
        options, choices, elements, geosets, skinned, cmaterials, texFiles;
    {
        std::optional<db::Table>* const slots[] = {
            &raceXModel, &chrModel, &displays, &modelData, &materials, &layers,     &sections,
            &options,    &choices,  &elements, &geosets,   &skinned,   &cmaterials, &texFiles};
        static constexpr ClientTableRef kTables[] = {
            {"dbfilesclient/chrracexchrmodel.db2", 3490304},
            {"dbfilesclient/chrmodel.db2", 3384313},
            {"dbfilesclient/creaturedisplayinfo.db2", 1108759},
            {"dbfilesclient/creaturemodeldata.db2", 1365368},
            {"dbfilesclient/chrmodelmaterial.db2", 3566562},
            {"dbfilesclient/chrmodeltexturelayer.db2", 3548976},
            {"dbfilesclient/charcomponenttexturesections.db2", 1360263},
            {"dbfilesclient/chrcustomizationoption.db2", 3384247},
            {"dbfilesclient/chrcustomizationchoice.db2", 3450554},
            {"dbfilesclient/chrcustomizationelement.db2", 3512765},
            {"dbfilesclient/chrcustomizationgeoset.db2", 3456171},
            {"dbfilesclient/chrcustomizationskinnedmodel.db2", 3460183},
            {"dbfilesclient/chrcustomizationmaterial.db2", 3459652},
            {"dbfilesclient/texturefiledata.db2", 982459},
        };
        static_assert(std::size(slots) == std::size(kTables));
        for (usize i = 0; i < std::size(kTables); ++i) {
            if (m.Cancelled())
                return false; // NOT latched as failed - see loadFailed_
            m.Note(kTables[i].path);
            *slots[i] = ReadClientTable(provider, kTables[i]);
            m.Worked();
        }
    }
    if (!raceXModel || !chrModel || !displays || !modelData || !materials || !layers || !sections ||
        !options || !choices || !elements || !geosets || !skinned || !cmaterials || !texFiles) {
        loadFailed_ = true;
        return false;
    }

    // Shape checks. The two that are more than a field count are the ones a
    // reordering would otherwise pass silently: CreatureModelData opens with
    // the 6-float GeoBox, and ChrModelTextureLayer keys its layout through the
    // relationship map rather than a column, so a build that moved it to a
    // column would leave every layer unclaimed instead of misplaced.
    if (!Wide(*raceXModel, kRxmSex, "ChrRaceXChrModel") ||
        !Wide(*chrModel, kCmSkeleton, "ChrModel") ||
        !Wide(*displays, kCdiModel, "CreatureDisplayInfo") ||
        !Wide(*modelData, kCmdFile, "CreatureModelData") ||
        !Wide(*materials, kMatH, "ChrModelMaterial") ||
        !Wide(*layers, kLayTarget, "ChrModelTextureLayer") ||
        !Wide(*sections, kSecParts, "CharComponentTextureSections") ||
        !Wide(*options, kOptType, "ChrCustomizationOption") ||
        !Wide(*choices, kChoSwatch, "ChrCustomizationChoice") ||
        !Wide(*elements, kElemGeoModify, "ChrCustomizationElement") ||
        !Wide(*geosets, kGeoWhenOff, "ChrCustomizationGeoset") ||
        !Wide(*skinned, kSkmWhenOff, "ChrCustomizationSkinnedModel") ||
        !Wide(*cmaterials, kCmatResources, "ChrCustomizationMaterial") ||
        !Wide(*texFiles, kTfdResources, "TextureFileData")) {
        loadFailed_ = true;
        return false;
    }
    if (modelData->fields()[kCmdGeoBox].arrayCount != 6) {
        std::fprintf(stderr, "[wow] CreatureModelData does not open with the GeoBox — character "
                             "customisation stays unresolved\n");
        return false;
    }

    Clear();
    ProgressMonitor join = m.Split(1);
    join.Begin("Joining tables");

    // ---- Identity: which ChrModel each `.m2` is -----------------------------
    std::unordered_map<u32, u32> fileByModelRow; // CreatureModelData::ID → fileDataID
    fileByModelRow.reserve(modelData->rowCount());
    for (usize i = 0; i < modelData->rowCount(); ++i) {
        const db::Row row = modelData->row(i);
        if (row.isEncrypted())
            continue;
        if (const u32 file = static_cast<u32>(row.getUInt(kCmdFile)); file != 0)
            fileByModelRow.emplace(row.id(), file);
    }
    std::unordered_map<u32, u32> fileByDisplay;
    fileByDisplay.reserve(displays->rowCount());
    for (usize i = 0; i < displays->rowCount(); ++i) {
        const db::Row row = displays->row(i);
        if (row.isEncrypted())
            continue;
        const auto it = fileByModelRow.find(static_cast<u32>(row.getUInt(kCdiModel)));
        if (it != fileByModelRow.end())
            fileByDisplay.emplace(row.id(), it->second);
    }

    for (usize i = 0; i < chrModel->rowCount(); ++i) {
        const db::Row row = chrModel->row(i);
        if (row.isEncrypted())
            continue;
        ChrModelInfo info;
        info.id = row.id();
        info.sex = static_cast<u32>(row.getUInt(kCmSex));
        info.displayId = static_cast<u32>(row.getUInt(kCmDisplay));
        info.layoutId = static_cast<u32>(row.getUInt(kCmLayout));
        info.flags = static_cast<u32>(row.getUInt(kCmFlags));
        info.skeletonFileId = static_cast<u32>(row.getUInt(kCmSkeleton));
        if (const auto it = fileByDisplay.find(info.displayId); it != fileByDisplay.end())
            info.modelFileId = it->second;
        models_.emplace(info.id, std::move(info));
    }
    // Which race wears each model. Not needed to dress one — ChrModel carries
    // its own sex, and the options hang off the ChrModelID — but it is the only
    // place a host can learn that model 1 is "Human, male" rather than a bare
    // number, and a model shared by two races reports the first that claims it.
    for (usize i = 0; i < raceXModel->rowCount(); ++i) {
        const db::Row row = raceXModel->row(i);
        if (row.isEncrypted())
            continue;
        const auto it = models_.find(static_cast<u32>(row.getUInt(kRxmModel)));
        if (it != models_.end())
            modelByRace_.emplace(static_cast<u32>(row.getUInt(kRxmRace) * 4 + row.getUInt(kRxmSex)),
                                 it->first);
        if (it != models_.end() && it->second.raceId == 0) {
            it->second.raceId = static_cast<u32>(row.getUInt(kRxmRace));
            it->second.sex = static_cast<u32>(row.getUInt(kRxmSex));
            it->second.shownSlots = WornSlotBits(static_cast<u32>(row.getUInt(kRxmSlots)));
        }
    }
    // ---- Composites, layers and sections, per layout ------------------------
    std::unordered_map<u32, std::vector<CompositeTarget>> compositesByLayout;
    for (usize i = 0; i < materials->rowCount(); ++i) {
        const db::Row row = materials->row(i);
        if (row.isEncrypted())
            continue;
        CompositeTarget c;
        c.textureType = static_cast<u32>(row.getUInt(kMatTexType));
        c.width = static_cast<u32>(row.getUInt(kMatW));
        c.height = static_cast<u32>(row.getUInt(kMatH));
        if (c.width != 0 && c.height != 0)
            compositesByLayout[static_cast<u32>(row.getUInt(kMatLayout))].push_back(c);
    }
    std::unordered_map<u32, std::vector<CompositeLayer>> layersByLayout;
    const FieldsBesideId ofLayer(*layers);
    for (usize i = 0; i < layers->rowCount(); ++i) {
        const db::Row row = layers->row(i);
        if (row.isEncrypted())
            continue;
        const auto layout = row.relationId();
        if (!layout)
            continue;
        CompositeLayer l;
        l.textureType = static_cast<u32>(row.getUInt(ofLayer(kLayTexType)));
        l.layer = static_cast<u32>(row.getUInt(ofLayer(kLayLayer)));
        l.mode = static_cast<PasteMode>(row.getUInt(ofLayer(kLayBlend)));
        l.sectionMask = row.getInt(ofLayer(kLaySectionMask));
        l.target = static_cast<u32>(row.getUInt(ofLayer(kLayTarget), 0));
        if (const i64 slots = row.getInt(ofLayer(kLayItemSlots)); slots != -1)
            l.itemSlots = WornSlotBits(static_cast<u32>(slots));
        layersByLayout[*layout].push_back(l);
    }
    std::unordered_map<u32, std::vector<TextureSection>> sectionsByLayout;
    for (usize i = 0; i < sections->rowCount(); ++i) {
        const db::Row row = sections->row(i);
        if (row.isEncrypted())
            continue;
        TextureSection s;
        s.sectionType = static_cast<u32>(row.getUInt(kSecType));
        s.x = static_cast<u32>(row.getUInt(kSecX));
        s.y = static_cast<u32>(row.getUInt(kSecY));
        s.w = static_cast<u32>(row.getUInt(kSecW));
        s.h = static_cast<u32>(row.getUInt(kSecH));
        s.partsMask = static_cast<u32>(row.getUInt(kSecParts));
        sectionsByLayout[static_cast<u32>(row.getUInt(kSecLayout))].push_back(s);
    }

    const auto layOut = [&](ChrModelInfo& info) {
        if (const auto it = compositesByLayout.find(info.layoutId); it != compositesByLayout.end())
            info.composites = it->second;
        if (const auto it = sectionsByLayout.find(info.layoutId); it != sectionsByLayout.end())
            info.sections = it->second;
        if (const auto it = layersByLayout.find(info.layoutId); it != layersByLayout.end()) {
            info.layers = it->second;
            std::sort(info.layers.begin(), info.layers.end(),
                      [](const CompositeLayer& a, const CompositeLayer& b) {
                          if (a.textureType != b.textureType)
                              return a.textureType < b.textureType;
                          return a.layer < b.layer;
                      });
        }
    };
    for (auto& [id, info] : models_)
        layOut(info);

    // ---- Options and their choices ------------------------------------------
    const std::unordered_map<u32, ChoiceRequirement> requirements = ReadRequirements(provider);
    const auto requirementOf = [&](const db::Row& row, u32 field, u32& id) {
        id = static_cast<u32>(row.getUInt(field));
        const auto it = requirements.find(id);
        return it != requirements.end() ? it->second : ChoiceRequirement{};
    };
    std::unordered_map<u32, u32> requirementOfChoice, requirementOfOption; // Of those that have one.
    std::unordered_map<u32, std::pair<u32, usize>> optionOwner; // optionId → (model, index)
    for (usize i = 0; i < options->rowCount(); ++i) {
        const db::Row row = options->row(i);
        if (row.isEncrypted())
            continue;
        const auto model = models_.find(static_cast<u32>(row.getUInt(kOptModel)));
        if (model == models_.end())
            continue;
        CustomizationOption opt;
        opt.id = row.id();
        opt.orderIndex = static_cast<u32>(row.getUInt(kOptOrder));
        opt.categoryId = static_cast<u32>(row.getUInt(kOptCategory));
        opt.toggle = row.getUInt(kOptType) == 1;
        opt.name = std::string(row.getString(kOptName));
        u32 requirement = 0;
        if (options->fields().size() > kOptReq)
            opt.requirement = requirementOf(row, kOptReq, requirement);
        if (requirement != 0)
            requirementOfOption.emplace(opt.id, requirement);
        optionOwner.emplace(opt.id, std::pair{model->first, model->second.options.size()});
        model->second.options.push_back(std::move(opt));
    }
    const std::unordered_map<u32, SeenWith> seenWith = ReadSeenWith(provider);
    std::unordered_map<u32, u32> optionOfChoice;
    for (usize i = 0; i < choices->rowCount(); ++i) {
        const db::Row row = choices->row(i);
        if (row.isEncrypted())
            continue;
        const auto owner = optionOwner.find(static_cast<u32>(row.getUInt(kChoOption)));
        if (owner == optionOwner.end())
            continue;
        CustomizationChoice c;
        c.id = row.id();
        c.orderIndex = static_cast<u32>(row.getUInt(kChoOrder));
        c.uiOrder = static_cast<u32>(row.getUInt(kChoUiOrder));
        c.name = std::string(row.getString(kChoName));
        for (u32 half = 0; half < c.swatch.size(); ++half)
            c.swatch[half] = static_cast<u32>(row.getUInt(kChoSwatch, half));
        u32 requirement = 0;
        c.requirement = requirementOf(row, kChoReq, requirement);
        if (requirement != 0)
            requirementOfChoice.emplace(c.id, requirement);
        if (const auto it = seenWith.find(static_cast<u32>(row.getUInt(kChoVisReq))); it != seenWith.end()) {
            c.hiddenBy = it->second.hiddenBy;
            c.standsIn = it->second.standsIn;
        }
        optionOfChoice.emplace(c.id, owner->first);
        models_[owner->second.first].options[owner->second.second].choices.push_back(std::move(c));
    }
    for (auto& [id, info] : models_) {
        std::sort(info.options.begin(), info.options.end(),
                  [](const CustomizationOption& a, const CustomizationOption& b) {
                      return a.orderIndex < b.orderIndex;
                  });
        for (auto& opt : info.options)
            std::sort(opt.choices.begin(), opt.choices.end(),
                      [](const CustomizationChoice& a, const CustomizationChoice& b) {
                          return a.orderIndex < b.orderIndex;
                      });
    }

    // ---- Which choices go together ------------------------------------------
    std::unordered_map<u32, std::vector<u32>> needed; // requirement → choices
    if (const auto table = ReadClientTable(provider, kReqChoiceTable))
        for (usize i = 0; i < table->rowCount(); ++i)
            if (const db::Row row = table->row(i); !row.isEncrypted())
                if (const auto requirement = row.relationId())
                    needed[*requirement].push_back(static_cast<u32>(row.getUInt(0)));
    for (auto& [id, info] : models_) {
        // One of each option it names, and of this body's options alone: a row
        // serves several bodies.
        const auto needsOf = [&, model = id](const std::unordered_map<u32, u32>& by, u32 of) {
            std::vector<std::vector<u32>> out;
            const auto requirement = by.find(of);
            const auto listed = requirement != by.end() ? needed.find(requirement->second) : needed.end();
            if (listed == needed.end())
                return out;
            std::vector<u32> options;
            for (const u32 choice : listed->second) {
                const auto option = optionOfChoice.find(choice);
                if (option == optionOfChoice.end() || optionOwner.at(option->second).first != model)
                    continue;
                const auto at = std::find(options.begin(), options.end(), option->second);
                if (at == options.end()) {
                    options.push_back(option->second);
                    out.push_back({choice});
                } else {
                    out[static_cast<usize>(at - options.begin())].push_back(choice);
                }
            }
            return out;
        };
        for (CustomizationOption& option : info.options) {
            option.requirement.needs = needsOf(requirementOfOption, option.id);
            for (CustomizationChoice& choice : option.choices)
                choice.requirement.needs = needsOf(requirementOfChoice, choice.id);
        }
    }

    // ---- Elements, resolved through the geoset and material side tables -----
    struct GeosetRow {
        i32 geoset = -1;
        i8 whenOff = -1;
    };
    std::unordered_map<u32, GeosetRow> geosetByRow;
    geosetByRow.reserve(geosets->rowCount());
    for (usize i = 0; i < geosets->rowCount(); ++i) {
        const db::Row row = geosets->row(i);
        if (row.isEncrypted())
            continue;
        // `GeosetType * 100 + GeosetID` is the `skinSectionId` the model
        // declares — group 4 value 1 is geoset 401, exactly as GeosRenderPrep
        // spells it.
        geosetByRow.emplace(
            row.id(),
            GeosetRow{static_cast<i32>(row.getUInt(kGeoType) * 100 + row.getUInt(kGeoId)),
                      static_cast<i8>(row.getInt(kGeoWhenOff))});
    }
    struct SkinnedRow {
        u32 fileId = 0;
        i32 geoset = -1;
        i8 whenOff = -1;
    };
    std::unordered_map<u32, SkinnedRow> skinnedByRow;
    skinnedByRow.reserve(skinned->rowCount());
    for (usize i = 0; i < skinned->rowCount(); ++i) {
        const db::Row row = skinned->row(i);
        if (row.isEncrypted())
            continue;
        const u32 file = static_cast<u32>(row.getUInt(kSkmFile));
        if (file == 0)
            continue;
        skinnedByRow.emplace(
            row.id(), SkinnedRow{file,
                                 static_cast<i32>(row.getUInt(kSkmGeoType) * 100 +
                                                  row.getUInt(kSkmGeoId)),
                                 static_cast<i8>(row.getInt(kSkmWhenOff))});
    }
    struct ModifyRow {
        i8 group = -1;
        u8 from = 0;
        u8 to = 0;
    };
    std::unordered_map<u32, ModifyRow> modifyByRow;
    if (const auto table = ReadClientTable(provider, kModifyTable))
        for (usize i = 0; i < table->rowCount(); ++i)
            if (const db::Row row = table->row(i); !row.isEncrypted())
                modifyByRow.emplace(row.id(), ModifyRow{static_cast<i8>(row.getInt(kModGroup)),
                                                        static_cast<u8>(row.getUInt(kModFrom)),
                                                        static_cast<u8>(row.getUInt(kModTo))});

    std::unordered_map<u32, std::pair<u32, u32>> materialByRow; // → (target, resources)
    const FieldsBesideId ofMaterial(*cmaterials);
    materialByRow.reserve(cmaterials->rowCount());
    for (usize i = 0; i < cmaterials->rowCount(); ++i) {
        const db::Row row = cmaterials->row(i);
        if (row.isEncrypted())
            continue;
        materialByRow.emplace(row.id(),
                              std::pair{static_cast<u32>(row.getUInt(ofMaterial(kCmatTarget))),
                                        static_cast<u32>(row.getUInt(ofMaterial(kCmatResources)))});
    }

    struct DisplayRow {
        u32 form = 0;
        u32 creature = 0;
    };
    std::unordered_map<u32, DisplayRow> displayByRow;
    if (const auto table = ReadClientTable(provider, kDisplayTable)) {
        const FieldsBesideId at(*table);
        for (usize i = 0; i < table->rowCount(); ++i)
            // One of no form is a warlock's demon.
            if (const db::Row row = table->row(i);
                !row.isEncrypted() && row.getUInt(at(kDisForm)) != 0)
                displayByRow.emplace(row.id(),
                                     DisplayRow{static_cast<u32>(row.getUInt(at(kDisForm))),
                                                static_cast<u32>(row.getUInt(at(kDisCreature)))});
    }

    std::unordered_map<u32, u32> bodyByRow; // ChrCustomizationCondModel → the `.m2`
    if (const auto table = ReadClientTable(provider, kCondModelTable))
        for (usize i = 0; i < table->rowCount(); ++i)
            if (const db::Row row = table->row(i); !row.isEncrypted())
                if (const auto it = fileByModelRow.find(static_cast<u32>(row.getUInt(0)));
                    it != fileByModelRow.end())
                    bodyByRow.emplace(row.id(), it->second);

    std::vector<std::pair<u32, ChoiceElement>> pairs;
    pairs.reserve(elements->rowCount());
    const FieldsBesideId ofElement(*elements);
    for (usize i = 0; i < elements->rowCount(); ++i) {
        const db::Row row = elements->row(i);
        if (row.isEncrypted())
            continue;
        ChoiceElement e;
        e.relatedChoiceId = static_cast<u32>(row.getUInt(ofElement(kElemRelated)));
        if (const u32 g = static_cast<u32>(row.getUInt(ofElement(kElemGeoset))); g != 0) {
            if (const auto it = geosetByRow.find(g); it != geosetByRow.end()) {
                e.row = g;
                e.geoset = it->second.geoset;
                e.geosetWhenOff = it->second.whenOff;
            }
        }
        if (const u32 s = static_cast<u32>(row.getUInt(ofElement(kElemSkinned))); s != 0) {
            if (const auto it = skinnedByRow.find(s); it != skinnedByRow.end()) {
                e.row = s;
                e.skinnedModelFileId = it->second.fileId;
                e.skinnedGeoset = it->second.geoset;
                e.skinnedWhenOff = it->second.whenOff;
            }
        }
        if (const u32 g = static_cast<u32>(row.getUInt(ofElement(kElemGeoModify))); g != 0) {
            if (const auto it = modifyByRow.find(g); it != modifyByRow.end()) {
                e.modifyGroup = it->second.group;
                e.modifyFrom = it->second.from;
                e.modifyTo = it->second.to;
            }
        }
        if (const u32 m = static_cast<u32>(row.getUInt(ofElement(kElemMaterial))); m != 0) {
            if (const auto it = materialByRow.find(m); it != materialByRow.end()) {
                e.row = m;
                e.materialTarget = it->second.first;
                e.materialResourcesId = it->second.second;
            }
        }
        if (const auto it =
                displayByRow.find(static_cast<u32>(row.getUInt(ofElement(kElemDisplay))));
            it != displayByRow.end() && fileByDisplay.contains(it->second.creature)) {
            e.form = it->second.form;
            e.displayId = it->second.creature;
            creatures_[e.displayId].modelFileId = fileByDisplay[e.displayId];
        }
        if (const auto it =
                bodyByRow.find(static_cast<u32>(row.getUInt(ofElement(kElemCondModel))));
            it != bodyByRow.end())
            e.bodyFileId = it->second;
        // An element that resolved none of the six is one this renderer does
        // not act on — a bone set, a voice, an anim kit. Dropping it keeps the
        // runs below to the elements that matter.
        if (e.geoset >= 0 || e.materialResourcesId != 0 || e.skinnedModelFileId != 0 ||
            e.modifyGroup >= 0 || e.displayId != 0 || e.bodyFileId != 0)
            pairs.emplace_back(static_cast<u32>(row.getUInt(ofElement(kElemChoice))), e);
    }
    using ElementsByChoice = std::vector<std::pair<u32, ChoiceElement>>;
    const auto sortByChoice = [](ElementsByChoice& of) {
        std::stable_sort(of.begin(), of.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    };
    sortByChoice(pairs);
    for (const auto& [choice, e] : pairs) {
        if (e.displayId == 0)
            continue;
        if (const auto option = optionOfChoice.find(choice); option != optionOfChoice.end())
            modelByForm_.emplace(e.form, optionOwner.at(option->second).first);
        if (const auto option = optionOfChoice.find(e.relatedChoiceId); option != optionOfChoice.end()) {
            for (CustomizationOption& o : models_[optionOwner.at(option->second).first].options)
                o.settled = o.settled || o.id == option->second;
        }
    }
    ReadCreatures(provider, *displays, *modelData);

    // Two bodies may have one file, so in an order that always gives the same:
    // a race's before one no race has, the lower id first, and a body's own
    // file before what one of its choices swaps it for.
    std::vector<const ChrModelInfo*> bodies;
    for (const auto& [id, info] : models_)
        bodies.push_back(&info);
    std::sort(bodies.begin(), bodies.end(), [](const ChrModelInfo* a, const ChrModelInfo* b) {
        return std::pair(a->raceId == 0, a->id) < std::pair(b->raceId == 0, b->id);
    });
    for (const ChrModelInfo* body : bodies)
        if (body->modelFileId != 0)
            modelByFile_.emplace(body->modelFileId, body->id);
    std::vector<std::pair<u32, u32>> others; // (body, its other file)
    for (const auto& [choice, e] : pairs)
        if (const auto option = optionOfChoice.find(choice); e.bodyFileId != 0 && option != optionOfChoice.end())
            others.emplace_back(optionOwner.at(option->second).first, e.bodyFileId);
    std::sort(others.begin(), others.end());
    for (const auto& [body, file] : others)
        modelByFile_.emplace(file, body);

    const auto addElements = [this](const ElementsByChoice& of) {
        elements_.reserve(elements_.size() + of.size());
        for (usize i = 0; i < of.size();) {
            const u32 choice = of[i].first;
            const u32 begin = static_cast<u32>(elements_.size());
            u32 count = 0;
            for (; i < of.size() && of[i].first == choice; ++i, ++count)
                elements_.push_back(of[i].second);
            elementsByChoice_.emplace(choice, Range{begin, count});
        }
    };
    addElements(pairs);

    // ---- MaterialResources → the `.blp` ------------------------------------
    //
    // One resources id can name several files — a diffuse sheet and whatever
    // else that material carries. Usage 0 is the sheet a composite pastes, so
    // it is claimed first and a second pass fills in only the ids that had no
    // usage-0 row at all, rather than letting one displace the other by
    // table order.
    textureByResources_.reserve(texFiles->rowCount());
    for (usize i = 0; i < texFiles->rowCount(); ++i) {
        const db::Row row = texFiles->row(i);
        if (row.isEncrypted() || row.getUInt(kTfdUsage) != 0)
            continue;
        if (const u32 resources = static_cast<u32>(row.getUInt(kTfdResources)); resources != 0)
            textureByResources_.try_emplace(resources, row.id());
    }
    for (usize i = 0; i < texFiles->rowCount(); ++i) {
        const db::Row row = texFiles->row(i);
        if (row.isEncrypted())
            continue;
        if (const u32 resources = static_cast<u32>(row.getUInt(kTfdResources)); resources != 0)
            textureByResources_.try_emplace(resources, row.id());
    }

    for (OldBody& old :
         ReadOldBodies(provider, *this, [&](u32 file) { return texFiles->findById(file).has_value(); })) {
        layOut(old.info);
        sortByChoice(old.elements);
        addElements(old.elements);
        modelByFile_.emplace(old.info.modelFileId, old.info.id);
        models_.emplace(old.info.id, std::move(old.info));
    }

    loaded_ = true;
    std::printf("[wow] character tables: %zu models, %zu with a file, %zu choice elements\n",
                models_.size(), modelByFile_.size(), elements_.size());
    return true;
}

void ChrCustomizationTable::ReadCreatures(IContentProvider& provider, const db::Table& displays,
                                          const db::Table& models) {
    const usize textures = displays.fields().size() - 1;
    std::unordered_map<u32, std::vector<u32>> byModel; // CreatureModelData → displays
    for (usize i = 0; i < displays.rowCount(); ++i) {
        const db::Row row = displays.row(i);
        const auto it = row.isEncrypted() ? creatures_.end() : creatures_.find(row.id());
        if (it == creatures_.end())
            continue;
        CreatureLook& look = it->second;
        look.displayId = row.id();
        if (textures > kCdiParticleColor) {
            look.particleColor = static_cast<u32>(row.getUInt(kCdiParticleColor));
            for (u32 t = 0; t < std::min(displays.fields()[textures].arrayCount, kMonsterSkinSlots); ++t)
                look.textures[t] = static_cast<u32>(row.getUInt(static_cast<u32>(textures), t));
        }
        byModel[static_cast<u32>(row.getUInt(kCdiModel))].push_back(row.id());
    }
    const u32 geosets = ModelDataGeosetsField(models);
    for (usize i = 0; models.fields().size() > geosets && i < models.rowCount(); ++i) {
        const db::Row row = models.row(i);
        const auto it = row.isEncrypted() ? byModel.end() : byModel.find(row.id());
        if (it != byModel.end())
            for (const u32 display : it->second)
                creatures_[display].picksGeosets = row.getUInt(geosets) != 0;
    }
    if (!creatures_.empty() && !ReadDisplayGeosets(provider, [&](u32 display) {
            const auto it = creatures_.find(display);
            return it != creatures_.end() ? &it->second.geosets : nullptr;
        }))
        for (auto& [display, look] : creatures_)
            look.picksGeosets = false;
}

} // namespace whiteout::flakes::io::wow
