#include "io/wow/character_equipment.h"

#include "io/progress.h"
#include "io/wow/client_table.h"
#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/m2/structures.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace whiteout::flakes::io::wow {

namespace db = ::whiteout::database;

namespace {

// ---- Tables ------------------------------------------------------------------

constexpr ClientTableRef kDisplayTable{"dbfilesclient/itemdisplayinfo.db2", 1266429, 15};
constexpr u32 kDiOverride = 0, kDiVisual = 1, kDiParticle = 2, kDiSheathe = 5, kDiFlags = 9,
              kDiModels = 10, kDiMaterials = 11, kDiTypes = 12, kDiGeosets = 13, kDiPieces = 14,
              kDiHelmet = 15;
constexpr ClientTableRef kSectionTable{"dbfilesclient/itemdisplayinfomaterialres.db2", 1280614, 1};
constexpr ClientTableRef kModelMatTable{"dbfilesclient/itemdisplayinfomodelmatres.db2", 4050937,
                                        2};
constexpr ClientTableRef kModelFileTable{"dbfilesclient/modelfiledata.db2", 1337833, 4};
constexpr u32 kMfResources = 4;
constexpr ClientTableRef kTextureFileTable{"dbfilesclient/texturefiledata.db2", 982459, 2};
constexpr u32 kTfUsage = 1, kTfResources = 2;
constexpr ClientTableRef kComponentModelTable{"dbfilesclient/componentmodelfiledata.db2", 1349053,
                                              3};
constexpr ClientTableRef kComponentTextureTable{"dbfilesclient/componenttexturefiledata.db2",
                                                1278239, 2};
constexpr ClientTableRef kHelmetTable{"dbfilesclient/helmetgeosetdata.db2", 2821752, 3};
constexpr ClientTableRef kRaceTable{"dbfilesclient/chrraces.db2", 1305311, 48};
constexpr u32 kRaAlliance = 36, kRaModels = 41, kRaTextures = 45;
constexpr ClientTableRef kGlowTable{"dbfilesclient/itemvisualsxeffect.db2", 3043873, 4};
constexpr ClientTableRef kPoseTable{"dbfilesclient/transformmatrix.db2", 1338702, 4};

template <class Fn>
void EachRow(const db::Table& table, const Fn& fn) {
    for (usize i = 0; i < table.rowCount(); ++i)
        if (const db::Row row = table.row(i); !row.isEncrypted())
            fn(row);
}

u32 U(const db::Row& row, u32 field, u32 index = 0) {
    return static_cast<u32>(row.getUInt(field, index));
}
i32 I(const db::Row& row, u32 field, u32 index = 0) {
    return static_cast<i32>(row.getInt(field, index));
}

template <class Row, class Key>
std::span<const Row> RunOf(const std::vector<Row>& rows, u32 key, const Key& keyOf) {
    const auto first = std::lower_bound(rows.begin(), rows.end(), key,
                                        [&](const Row& r, u32 k) { return keyOf(r) < k; });
    auto last = first;
    while (last != rows.end() && keyOf(*last) == key)
        ++last;
    return {first, last};
}

/// `sub_1402E5520` and `sub_1402E50C0`: the file whose class, then race, then
/// body, then place suits best; a later row beats an equal earlier one.
const ComponentFile* BestFile(std::span<const ComponentFile> files, u32 raceId, u32 body,
                              u32 classId, i32 position) {
    const ComponentFile* best = nullptr;
    int bestRank = -1;
    for (const ComponentFile& f : files) {
        const bool bodyFits = f.body == body || f.body >= 2;
        const bool placeFits = position < 0 || f.position < 0 || f.position == position;
        if (!bodyFits || !placeFits || (f.classId != 0 && f.classId != classId) ||
            (f.raceId != 0 && f.raceId != raceId))
            continue;
        const int rank = (f.classId != 0 ? 8 : 0) + (f.raceId != 0 ? 4 : 0) +
                         (f.body >= 2 ? 2 : 0) + (f.position == position ? 1 : 0);
        if (rank >= bestRank) {
            bestRank = rank;
            best = &f;
        }
    }
    return best;
}

} // namespace

// ============================================================================
// EquipmentTables
// ============================================================================

void EquipmentTables::Clear() {
    loaded_ = false;
    loadFailed_ = false;
    rows_ = {};
    displayAt_.clear();
}

void EquipmentTables::Adopt(EquipmentRows rows) {
    Clear();
    rows_ = std::move(rows);
    const auto byDisplay = [](const auto& a, const auto& b) { return a.display < b.display; };
    const auto byResources = [](const auto& a, const auto& b) { return a.resources < b.resources; };
    std::stable_sort(rows_.sections.begin(), rows_.sections.end(), byDisplay);
    std::stable_sort(rows_.modelMaterials.begin(), rows_.modelMaterials.end(), byDisplay);
    std::stable_sort(rows_.models.begin(), rows_.models.end(), byResources);
    std::stable_sort(rows_.textures.begin(), rows_.textures.end(), byResources);
    std::stable_sort(rows_.helmets.begin(), rows_.helmets.end(),
                     [](const HelmetRule& a, const HelmetRule& b) { return a.vis < b.vis; });
    std::stable_sort(rows_.glows.begin(), rows_.glows.end(),
                     [](const WeaponGlow& a, const WeaponGlow& b) { return a.visual < b.visual; });
    displayAt_.reserve(rows_.displays.size());
    for (usize i = 0; i < rows_.displays.size(); ++i)
        displayAt_.emplace(rows_.displays[i].id, static_cast<u32>(i));
    loaded_ = true;
}

const ItemDisplay* EquipmentTables::Display(u32 id) const {
    const auto it = displayAt_.find(id);
    return it == displayAt_.end() ? nullptr : &rows_.displays[it->second];
}

std::span<const SectionMaterial> EquipmentTables::Sections(u32 display) const {
    return RunOf(rows_.sections, display, [](const SectionMaterial& r) { return r.display; });
}

std::span<const ModelMaterial> EquipmentTables::Materials(u32 display) const {
    return RunOf(rows_.modelMaterials, display, [](const ModelMaterial& r) { return r.display; });
}

std::span<const HelmetRule> EquipmentTables::Helmet(u32 vis) const {
    return RunOf(rows_.helmets, vis, [](const HelmetRule& r) { return r.vis; });
}

const RaceFallback* EquipmentTables::Race(u32 raceId) const {
    for (const RaceFallback& r : rows_.races)
        if (r.raceId == raceId)
            return &r;
    return nullptr;
}

const SheathPose* EquipmentTables::Pose(u32 id) const {
    for (const SheathPose& p : rows_.sheathPoses)
        if (p.id == id)
            return &p;
    return nullptr;
}

std::vector<WeaponGlow> EquipmentTables::Glows(u32 visual, i8 subclass) const {
    const auto rows = RunOf(rows_.glows, visual, [](const WeaponGlow& g) { return g.visual; });
    // `sub_1402EE120`: a weapon with no rows of its own takes the first of its
    // kind's (short, long, thrown), and one with none the rows for any.
    static constexpr std::array<u32, 3> kKinds = {
        1u << 0 | 1u << 4 | 1u << 7 | 1u << 8 | 1u << 13 | 1u << 15 | 1u << 16 | 1u << 19,
        1u << 1 | 1u << 3 | 1u << 5 | 1u << 6 | 1u << 10 | 1u << 18 | 1u << 20,
        1u << 2 | 1u << 9,
    };
    const auto bit = [](i8 of) { return of >= 0 && of < 32 ? 1u << of : 0u; };
    i8 taken = -1;
    for (const WeaponGlow& g : rows) {
        if (g.subclass == subclass) {
            taken = subclass;
            break;
        }
        if (taken == -1 && std::any_of(kKinds.begin(), kKinds.end(), [&](u32 kind) {
                return (kind & bit(g.subclass)) != 0 && (kind & bit(subclass)) != 0;
            }))
            taken = g.subclass;
    }
    std::vector<WeaponGlow> out;
    for (const WeaponGlow& g : rows)
        if (g.subclass == taken && g.fileId != 0 && g.place >= 1 && g.place <= 8)
            out.push_back(g);
    return out;
}

u32 EquipmentTables::ModelFile(u32 resources, u32 raceId, u32 body, u32 classId,
                               i32 position) const {
    if (resources == 0)
        return 0;
    const auto files =
        RunOf(rows_.models, resources, [](const ComponentFile& f) { return f.resources; });
    // The chain of borrowed races ends at 0; the bound is for a table that
    // names a circle.
    for (int step = 0; step < 8 && !files.empty(); ++step) {
        if (const ComponentFile* f = BestFile(files, raceId, body, classId, position))
            return f->file;
        const RaceFallback* race = Race(raceId);
        if (!race || body > 1 || race->models[body].raceId == 0)
            break;
        const RaceFallback::Body next = race->models[body];
        raceId = next.raceId;
        body = next.body;
    }
    return 0;
}

u32 EquipmentTables::TextureFile(u32 resources, u32 raceId, u32 body, u32 classId) const {
    if (resources == 0)
        return 0;
    const auto files =
        RunOf(rows_.textures, resources, [](const ComponentFile& f) { return f.resources; });
    for (int step = 0; step < 8 && !files.empty(); ++step) {
        if (const ComponentFile* f = BestFile(files, raceId, body, classId, -1))
            return f->file;
        const RaceFallback* race = Race(raceId);
        if (!race || body > 1 || race->textures[body].raceId == 0)
            break;
        const RaceFallback::Body next = race->textures[body];
        raceId = next.raceId;
        body = next.body;
    }
    return 0;
}

bool EquipmentTables::Load(IContentProvider& provider, ProgressMonitor* progress) {
    if (loaded_)
        return true;
    if (loadFailed_)
        return false;
    ProgressMonitor inert;
    ProgressMonitor& m = progress ? *progress : inert;
    m.Begin("Item tables", 11);

    const auto read = [&](const ClientTableRef& ref) -> std::optional<db::Table> {
        if (m.Cancelled())
            return std::nullopt;
        m.Note(ref.path);
        auto table = ReadClientTable(provider, ref);
        m.Worked();
        return table;
    };

    EquipmentRows rows;
    const auto displays = read(kDisplayTable);
    if (!displays) {
        loadFailed_ = !m.Cancelled();
        return false;
    }
    // A build that moved the paired arrays would read back as nonsense.
    const auto& f = displays->fields();
    if (f[kDiModels].arrayCount != 2 || f[kDiTypes].arrayCount != 2 ||
        f[kDiGeosets].arrayCount != 6 || f[kDiPieces].arrayCount != 6 ||
        f[kDiHelmet].arrayCount != 2) {
        std::fprintf(stderr, "[wow] ItemDisplayInfo has another layout, so nothing can be worn\n");
        loadFailed_ = true;
        return false;
    }
    std::unordered_set<u32> itemModels, itemTextures;
    rows.displays.reserve(displays->rowCount());
    EachRow(*displays, [&](const db::Row& row) {
        ItemDisplay d;
        d.id = row.id();
        d.geosetOverride = static_cast<i16>(I(row, kDiOverride));
        d.itemVisual = U(row, kDiVisual);
        d.particleColor = U(row, kDiParticle);
        d.sheatheTransform = U(row, kDiSheathe);
        d.flags = U(row, kDiFlags);
        for (u32 i = 0; i < 2; ++i) {
            d.modelResources[i] = U(row, kDiModels, i);
            d.modelMaterials[i] = U(row, kDiMaterials, i);
            d.modelType[i] = static_cast<i8>(I(row, kDiTypes, i));
            d.helmetVis[i] = U(row, kDiHelmet, i);
            if (d.modelResources[i] != 0)
                itemModels.insert(d.modelResources[i]);
            if (d.modelMaterials[i] != 0)
                itemTextures.insert(d.modelMaterials[i]);
        }
        for (u32 i = 0; i < 6; ++i) {
            d.geoset[i] = static_cast<i16>(I(row, kDiGeosets, i));
            d.pieceGeoset[i] = static_cast<i16>(I(row, kDiPieces, i));
        }
        rows.displays.push_back(d);
    });

    if (const auto table = read(kSectionTable)) {
        rows.sections.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            if (const auto display = row.relationId()) {
                rows.sections.push_back({*display, U(row, 1), static_cast<u8>(U(row, 0))});
                itemTextures.insert(U(row, 1));
            }
        });
    }
    if (const auto table = read(kModelMatTable)) {
        rows.modelMaterials.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            if (const auto display = row.relationId()) {
                rows.modelMaterials.push_back({*display, U(row, 0), static_cast<u8>(U(row, 1)),
                                               static_cast<u8>(U(row, 2))});
                itemTextures.insert(U(row, 0));
            }
        });
    }

    // Which body, race and class each file is for, before the files.
    std::unordered_map<u32, ComponentFile> modelFor, textureFor;
    if (const auto table = read(kComponentModelTable)) {
        modelFor.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            ComponentFile c;
            c.body = static_cast<u8>(U(row, 0));
            c.classId = static_cast<u8>(U(row, 1));
            c.raceId = static_cast<u16>(U(row, 2));
            c.position = static_cast<i8>(I(row, 3));
            modelFor.emplace(row.id(), c);
        });
    }
    if (const auto table = read(kComponentTextureTable)) {
        textureFor.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            ComponentFile c;
            c.body = static_cast<u8>(U(row, 0));
            c.classId = static_cast<u8>(U(row, 1));
            c.raceId = static_cast<u16>(U(row, 2));
            textureFor.emplace(row.id(), c);
        });
    }
    // Only what an item names: both tables cover every file of the game.
    if (const auto table = read(kModelFileTable))
        EachRow(*table, [&](const db::Row& row) {
            const u32 resources = U(row, kMfResources);
            if (!itemModels.contains(resources))
                return;
            const auto known = modelFor.find(row.id());
            ComponentFile c = known == modelFor.end() ? ComponentFile{} : known->second;
            c.resources = resources;
            c.file = row.id();
            rows.models.push_back(c);
        });
    if (const auto table = read(kTextureFileTable))
        EachRow(*table, [&](const db::Row& row) {
            const u32 resources = U(row, kTfResources);
            if (U(row, kTfUsage) != 0 || !itemTextures.contains(resources))
                return;
            const auto known = textureFor.find(row.id());
            ComponentFile c = known == textureFor.end() ? ComponentFile{} : known->second;
            c.resources = resources;
            c.file = row.id();
            rows.textures.push_back(c);
        });
    if (const auto table = read(kHelmetTable)) {
        rows.helmets.reserve(table->rowCount());
        EachRow(*table, [&](const db::Row& row) {
            if (const auto vis = row.relationId())
                rows.helmets.push_back({*vis, static_cast<i16>(I(row, 0)),
                                        static_cast<i8>(I(row, 1)), static_cast<i8>(I(row, 2)),
                                        static_cast<i8>(I(row, 3))});
        });
    }
    if (const auto table = read(kRaceTable))
        EachRow(*table, [&](const db::Row& row) {
            RaceFallback r;
            r.raceId = row.id();
            r.alliance = static_cast<u8>(U(row, kRaAlliance));
            for (u32 body = 0; body < 2; ++body) {
                r.models[body] = {static_cast<u16>(U(row, kRaModels + body * 2)),
                                  static_cast<u8>(U(row, kRaModels + body * 2 + 1))};
                r.textures[body] = {static_cast<u16>(U(row, kRaTextures + body * 2)),
                                    static_cast<u8>(U(row, kRaTextures + body * 2 + 1))};
            }
            rows.races.push_back(r);
        });
    if (const auto table = read(kGlowTable))
        EachRow(*table, [&](const db::Row& row) {
            if (const auto visual = row.relationId())
                rows.glows.push_back({*visual, static_cast<i8>(I(row, 1)), static_cast<u8>(U(row, 0)),
                                      U(row, 3), row.getFloat(4)});
        });
    if (const auto table = read(kPoseTable))
        EachRow(*table, [&](const db::Row& row) {
            SheathPose p;
            p.id = row.id();
            for (u32 i = 0; i < 3; ++i)
                p.position[i] = row.getFloat(0, i);
            p.yaw = row.getFloat(1);
            p.pitch = row.getFloat(2);
            p.roll = row.getFloat(3);
            p.scale = row.getFloat(4);
            rows.sheathPoses.push_back(p);
        });
    if (m.Cancelled())
        return false;
    if (rows.sections.empty() || rows.models.empty() || rows.textures.empty()) {
        loadFailed_ = true;
        return false;
    }
    Adopt(std::move(rows));
    std::printf("[wow] item tables: %zu displays, %zu models, %zu textures\n",
                rows_.displays.size(), rows_.models.size(), rows_.textures.size());
    return true;
}

// ============================================================================
// Dressing
// ============================================================================

bool CharacterOutfit::Empty() const {
    return leftShoulder == 0 && held[0].display == 0 && held[1].display == 0 &&
           std::all_of(display.begin(), display.end(), [](u32 id) { return id == 0; });
}

bool IsUpright(std::span<const u32> choices) {
    // Tested by choice id in the client too: Orc 439, Mag'har Orc 3427,
    // Undead 29741.
    return std::any_of(choices.begin(), choices.end(),
                       [](u32 c) { return c == 439 || c == 3427 || c == 29741; });
}

namespace {

constexpr int kHead = 0, kShoulders = 1, kShirt = 2, kChest = 3, kWaist = 4, kLegs = 5, kFeet = 6,
              kWrist = 7, kHands = 8, kBack = 9, kTabard = 10;

/// The geoset groups an item of each slot speaks for, in the order of its
/// GeosetGroup numbers.
constexpr std::array<std::array<i8, 5>, kBodySlots> kSlotGroups = {{
    {27, 21, -1, -1, -1},
    {26, -1, -1, -1, -1},
    {8, 10, -1, -1, -1},
    {8, 10, 13, 22, 28},
    {18, -1, -1, -1, -1},
    {11, 9, 13, -1, -1},
    {5, 20, -1, -1, -1},
    {23, -1, -1, -1, -1},
    {4, 23, -1, -1, -1},
    {15, -1, -1, -1, -1},
    {12, -1, -1, -1, -1},
}};

/// What a group shows when it is turned off, and when nobody speaks for it.
struct GroupRest {
    i8 off, plain;
};
constexpr usize kClientGroups = 54;
constexpr std::array<GroupRest, kClientGroups> kGroupRest = {{
    {1, 1}, {1, 1}, {1, 1}, {0, 1}, {1, 1}, {0, 1}, {1, 1}, {1, 2}, {1, 1}, {0, 1}, {1, 1},
    {0, 1}, {1, 1}, {0, 1}, {0, 0}, {1, 1}, {0, 0}, {0, 0}, {1, 1}, {1, 1}, {0, 1}, {1, 1},
    {1, 1}, {1, 1}, {0, 0}, {0, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 0}, {0, 0}, {0, 0}, {1, 2},
    {0, 1}, {0, 1}, {0, 0}, {0, 0}, {0, 0}, {0, 1}, {0, 0}, {0, 1}, {0, 1}, {0, 1}, {0, 1},
    {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1},
}};

/// Where each slot's texture goes over the others', by body section; -1 is a
/// section the slot never fills. The table at 0x1438D0840.
constexpr std::array<std::array<i8, 9>, kBodySlots> kPasteLayer = {{
    {-1, -1, -1, -1, -1, -1, -1, -1, -1},
    {-1, -1, -1, -1, -1, -1, -1, -1, -1},
    {2, 2, -1, 2, 2, -1, -1, -1, -1},
    {3, 3, -1, 3, 3, 1, 1, -1, -1},
    {-1, -1, -1, -1, 7, 5, -1, -1, -1},
    {-1, -1, -1, -1, -1, 0, 0, -1, 0},
    {-1, -1, -1, -1, -1, -1, 2, 0, -1},
    {-1, 4, -1, -1, -1, -1, -1, -1, -1},
    {4, 5, 0, -1, -1, -1, -1, -1, -1},
    {-1, -1, -1, -1, -1, -1, -1, -1, -1},
    {-1, -1, -1, 6, 6, 4, -1, -1, -1},
}};
/// Above every layer ChrModelTextureLayer gives a body.
constexpr u32 kFirstItemLayer = 1000;

constexpr int kOff = -1, kPlain = -2, kNothing = -3;
constexpr int kNobody = -1;

/// The client's geoset state while it dresses: per group a value, what "off"
/// means for it, and which slot spoke last. Only the last speaker's piece
/// draws, which is how a robe takes the trousers' knee pads with it.
class DressGroups {
public:
    DressGroups(const EquipmentTables& tables, const DressedBody& body,
                const CharacterOutfit& outfit)
        : tables_(tables), body_(body) {
        for (usize s = 0; s < kBodySlots; ++s)
            worn_[s] = outfit.display[s] ? tables.Display(outfit.display[s]) : nullptr;
        Customise();
        if (body_.Plain()) {
            TabardAlone();
            ModifiedByChoices();
            return;
        }
        Helm();
        for (usize s = 0; s < kBodySlots; ++s)
            if (worn_[s])
                for (const i8 g : kSlotGroups[s])
                    if (g >= 0)
                        Set(g, kPlain, static_cast<int>(s));
        Arms();
        Trunk();
        Legs();
        Rest();
        ModifiedByChoices();
    }

    /// The value that draws in @p g, or @ref kGroupHidden.
    i16 Drawn(usize g) const {
        const State& s = groups_[g];
        if (s.value == kNothing)
            return kGroupHidden;
        if (s.value == kOff)
            return s.off >= 0 ? s.off : kGroupRest[g].off;
        return static_cast<i16>(s.value == kPlain ? kGroupRest[g].plain : s.value);
    }
    int Speaker(usize g) const {
        return groups_[g].speaker;
    }
    int Value(usize g) const {
        return groups_[g].value;
    }
    void Hide(usize g) {
        groups_[g].value = kNothing;
    }
    const ItemDisplay* Worn(int slot) const {
        return worn_[static_cast<usize>(slot)];
    }
    int Geoset(int slot, usize k) const {
        const ItemDisplay* d = Worn(slot);
        return d ? d->geoset[k] : 0;
    }
    bool Flag(int slot, u32 flag) const {
        const ItemDisplay* d = Worn(slot);
        return d && (d->flags & flag) != 0;
    }

private:
    struct State {
        i16 value = kPlain;
        i8 off = -1;
        i8 speaker = kNobody;
    };

    void Set(int g, int value, int speaker) {
        groups_[static_cast<usize>(g)].value = static_cast<i16>(value);
        groups_[static_cast<usize>(g)].speaker = static_cast<i8>(speaker);
    }
    void Off(int g) {
        Set(g, kOff, kNobody);
    }
    bool IsOff(int g) const {
        const int v = groups_[static_cast<usize>(g)].value;
        return v == kOff || v == kNothing;
    }
    bool HasSection(int slot, u32 section) const {
        const ItemDisplay* d = Worn(slot);
        if (!d)
            return false;
        const auto rows = tables_.Sections(d->id);
        return std::any_of(rows.begin(), rows.end(),
                           [&](const SectionMaterial& r) { return r.section == section; });
    }
    bool HasPiece(int slot) const {
        const ItemDisplay* d = Worn(slot);
        return d && ((d->modelResources[0] && d->modelType[0] == 1) ||
                     (d->modelResources[1] && d->modelType[1] == 1));
    }
    bool Declares(int id) const {
        return std::binary_search(body_.declared.begin(), body_.declared.end(),
                                  static_cast<u16>(id));
    }

    void Customise() {
        const auto take = [&](i32 geoset, i8 whenOff) {
            const usize g = static_cast<usize>(geoset / 100);
            if (geoset < 0 || g >= kClientGroups)
                return;
            groups_[g].value = static_cast<i16>(geoset % 100);
            if (whenOff >= 0)
                groups_[g].off = whenOff;
        };
        for (const ChoiceElement* e : body_.chosen) {
            take(e->geoset, e->geosetWhenOff);
            if (e->skinnedModelFileId != 0)
                take(e->skinnedGeoset, e->skinnedWhenOff);
        }
    }

    // `sub_1402E7040` on a plain body: a tabard's cloth is all that is left.
    void TabardAlone() {
        const bool under = std::any_of(worn_.begin(), worn_.end(), [](const ItemDisplay* d) {
            return d && (d->flags & kDisplayTabardUnder) != 0;
        });
        if (Geoset(kTabard, 0)) {
            Off(14);
            Off(6);
            Set(12, under ? 1 : 2, kTabard);
        } else if (under) {
            Off(14);
        } else {
            Set(12, 0, kTabard);
        }
    }

    // `sub_1402E65C0`: only a helm with a model hides anything, by race.
    void Helm() {
        const ItemDisplay* d = Worn(kHead);
        if (!d || body_.sex > 1)
            return;
        const auto model = [&](usize i) {
            return tables_.ModelFile(d->modelResources[i], body_.raceId, body_.sex, body_.classId,
                                     -1) != 0;
        };
        if (!model(0) && !(d->modelType[1] == 1 && model(1)))
            return;
        const RaceFallback* race = tables_.Race(body_.raceId);
        const auto applies = [&](const HelmetRule& r) {
            if (r.raceId != 0)
                return static_cast<u32>(r.raceId) == body_.raceId;
            return r.races == 3 || (race && r.races == race->alliance + 1);
        };
        const auto rules = tables_.Helmet(d->helmetVis[body_.sex]);
        for (const HelmetRule& r : rules)
            if (applies(r) && r.group >= 0 && static_cast<usize>(r.group) < kClientGroups)
                Off(r.group);
        for (const HelmetRule& r : rules) {
            if (!applies(r) || r.needs < 0 || static_cast<usize>(r.needs) >= kClientGroups ||
                r.group < 0 || static_cast<usize>(r.group) >= kClientGroups)
                continue;
            if (Drawn(static_cast<usize>(r.needs)) == kGroupRest[static_cast<usize>(r.needs)].off)
                Hide(static_cast<usize>(r.group));
        }
    }

    // `sub_1402E6910`.
    void Arms() {
        if (Geoset(kChest, 4))
            Set(28, Geoset(kChest, 4) + 1, kChest);

        if (Geoset(kHands, 0)) {
            Set(4, Geoset(kHands, 0) + 1, kHands);
            Off(8);
        } else if (Flag(kHands, kDisplayBareForearm)) {
            Off(8);
        } else if (Geoset(kChest, 0) || Flag(kChest, kDisplayFullSleeves)) {
            Off(4);
            Set(8, Geoset(kChest, 0) + 1, kChest);
        } else if (HasSection(kHands, 1)) {
            Set(4, kPlain, kHands);
            Off(8);
        } else if (HasSection(kChest, 1)) {
            Off(4);
            Set(8, kPlain, kChest);
        } else if (Geoset(kShirt, 0)) {
            Off(4);
            Set(8, Geoset(kShirt, 0) + 1, kShirt);
        }

        if (Geoset(kHands, 1))
            Set(23, Geoset(kHands, 1), kHands);
        if (HasPiece(kWrist) && !Geoset(kHands, 0) && !HasPiece(kHands)) {
            if (Geoset(kChest, 0) || Flag(kChest, kDisplayFullSleeves))
                Set(23, 1, kChest);
            else if (IsOff(8))
                Set(23, 1, kWrist);
        }
    }

    void Trunk() {
        const bool tabard = HasSection(kTabard, 3) && !Flag(kTabard, kDisplayNoShape);
        if (tabard)
            Set(22, 2, Worn(kChest) ? kChest : kNobody);
        else if (Geoset(kChest, 3))
            Set(22, Geoset(kChest, 3) + 1, kChest);
    }

    // `sub_1402E6BF0`, `sub_1402E6E60`: a skirt takes the boots, the knees and
    // the trouser legs; else the boots go over the knees.
    void Legs() {
        Set(13, kPlain, kNobody);
        chestSkirt_ = Geoset(kChest, 2) != 0;
        legSkirt_ = !chestSkirt_ && Geoset(kLegs, 2) != 0;
        if (Skirt()) {
            const int slot = chestSkirt_ ? kChest : kLegs;
            Set(13, Geoset(slot, 2) + 1, slot);
            for (const int g : {5, 9, 11, 30})
                Off(g);
        } else if (Geoset(kFeet, 0)) {
            Set(5, Geoset(kFeet, 0) + 1, kFeet);
        } else if (Geoset(kLegs, 1)) {
            Set(9, Geoset(kLegs, 1) + 1, kLegs);
        }

        if (const int v = Geoset(kFeet, 1)) {
            const int shape = v >= 2 ? v + 1 : Skirt() ? (Geoset(kFeet, 0) ? 2 : 1) : v;
            if (Declares(2000 + shape)) {
                Set(20, shape, kFeet);
                if (Skirt() && shape > 2)
                    Set(13, 3, Speaker(13) == kNobody ? kChest : Speaker(13));
            }
        } else if (HasSection(kFeet, 7) && !Flag(kFeet, kDisplayNoShape)) {
            Set(20, 2, kFeet);
        }
    }

    void Rest() {
        bool under = false, shortened = false;
        for (const ItemDisplay* d : worn_) {
            under = under || (d && (d->flags & kDisplayTabardUnder));
            shortened = shortened || (d && (d->flags & kDisplayTabardShort));
        }
        bool tabardShown = false;
        if (!chestSkirt_) {
            const int trousers = Geoset(kLegs, 0);
            if (!legSkirt_ && trousers && Declares(1101 + trousers)) {
                const int n = trousers + 1;
                if (n == 2)
                    under = shortened = true;
                if (n == 5 && Geoset(kFeet, 0) && Geoset(kFeet, 0) != 2)
                    Set(9, Geoset(kLegs, 1) + 1, kLegs);
                if (n == 4 || n == 5)
                    Off(13);
                Set(11, n, kLegs);
            }
            if (const int t = Geoset(kTabard, 0)) {
                tabardShown = !legSkirt_ && !(under && shortened);
                if (tabardShown)
                    Set(12, under ? 3 : shortened ? 4 : t + 1, kTabard);
            } else if (Geoset(kChest, 1)) {
                Set(10, Geoset(kChest, 1) + 1, kChest);
            } else if (Geoset(kShirt, 1)) {
                Set(10, Geoset(kShirt, 1) + 1, kShirt);
            }
        }
        if (Geoset(kBack, 0))
            Set(15, Geoset(kBack, 0) + 1, kBack);
        if (Geoset(kWaist, 0))
            Set(18, Geoset(kWaist, 0) + 1, kWaist);
        else if (HasSection(kTabard, 5))
            Set(18, 4, kWaist);

        const bool covered = (Worn(kLegs) && !Flag(kLegs, kDisplayNoShape)) || Skirt() ||
                             tabardShown || under;
        Set(14, !covered && (body_.modelFlags & kChrModelUnderwear) ? 1 : kOff, kNobody);

        if (body_.raceId == 37) { // Mechagnome: its limbs are metal
            for (const int g : {8, 9, 11, 28})
                Off(g);
            if (Value(18) == 2 || Value(18) == 3)
                groups_[18].value = 1;
        }
    }

    // ChrCustItemGeoModify: a Draenei's cape hangs beside the tail, say.
    void ModifiedByChoices() {
        for (const ChoiceElement* e : body_.chosen) {
            if (e->modifyGroup < 0 || static_cast<usize>(e->modifyGroup) >= kClientGroups)
                continue;
            const usize g = static_cast<usize>(e->modifyGroup);
            if (Speaker(g) != kNobody && !IsOff(e->modifyGroup) && Drawn(g) == e->modifyFrom)
                Set(e->modifyGroup, e->modifyTo, kNobody);
        }
    }

    bool Skirt() const {
        return chestSkirt_ || legSkirt_;
    }

    const EquipmentTables& tables_;
    const DressedBody& body_;
    std::array<const ItemDisplay*, kBodySlots> worn_{};
    std::array<State, kClientGroups> groups_{};
    bool chestSkirt_ = false;
    bool legSkirt_ = false;
};

class Dresser {
public:
    Dresser(const EquipmentTables& tables, const DressedBody& body, const CharacterOutfit& outfit)
        : tables_(tables), body_(body), outfit_(outfit), dressed_(tables, body, outfit) {}

    ResolvedEquipment Run() {
        for (usize s = 0; s < kBodySlots; ++s)
            if (outfit_.display[s] != 0 && !dressed_.Worn(static_cast<int>(s)))
                out_.missing.push_back(static_cast<WornSlot>(s));
        if (outfit_.Empty())
            return std::move(out_);
        SecondModels(); // before the groups, which it can empty
        Groups();
        Pastes();
        Cape();
        for (int s = 0; s < static_cast<int>(kBodySlots); ++s) {
            const ItemDisplay* d = dressed_.Worn(s);
            // Model 0 is the left shoulder, and the one that can be another's.
            const ItemDisplay* first =
                s == kShoulders && outfit_.leftShoulder ? tables_.Display(outfit_.leftShoulder) : d;
            if (first)
                Model(s, *first, 0);
            if (d)
                Model(s, *d, 1);
        }
        Held();
        return std::move(out_);
    }

private:
    // A Dracthyr's horns, a Haranir's vines: models the body's choices add,
    // which an item can hide or shorten like a submesh of the body.
    void SecondModels() {
        for (const ChoiceElement* e : body_.chosen) {
            if (e->skinnedModelFileId == 0 || e->skinnedGeoset < 0)
                continue;
            const usize g = static_cast<usize>(e->skinnedGeoset / 100);
            i32 geoset = e->skinnedGeoset;
            if (g < kClientGroups) {
                if (dressed_.Value(g) == kNothing)
                    continue;
                if (dressed_.Value(g) == kOff || dressed_.Speaker(g) != kNobody) {
                    if (e->skinnedWhenOff < 0)
                        continue;
                    geoset = static_cast<i32>(g) * 100 + e->skinnedWhenOff;
                }
            }
            out_.skinned.push_back({e->skinnedModelFileId, geoset});
        }
    }

    // Only the groups the outfit changes. For the others the body's own rule
    // stands, which knows submeshes the client's table has no word for.
    void Groups() {
        const CharacterOutfit nothing;
        const DressGroups bare(tables_, body_, nothing);
        for (usize g = 0; g < kClientGroups; ++g)
            if (dressed_.Drawn(g) != bare.Drawn(g))
                out_.group[g] = dressed_.Drawn(g);
        // The loincloth has no word of its own on most bodies, so "the same as
        // bare" would leave it under the trousers.
        if (dressed_.Worn(kLegs) || dressed_.Geoset(kChest, 2))
            out_.group[14] = dressed_.Drawn(14);
    }

    i32 PasteLayer(int slot, u32 section) const {
        i32 layer = section < 9 ? kPasteLayer[static_cast<usize>(slot)][section] : -1;
        const bool cuffs = slot == kHands && (dressed_.Geoset(kHands, 0) ||
                                              dressed_.Flag(kHands, kDisplayBareForearm));
        const bool sleeves = slot == kChest && dressed_.Geoset(kChest, 0);
        switch (section) {
        case 0:
            return cuffs ? 6 : sleeves ? 5 : layer;
        case 1:
            return cuffs ? 7 : sleeves ? 6 : layer;
        case 6:
            if (slot == kChest && dressed_.Geoset(kChest, 2))
                return 5;
            if (slot == kLegs && dressed_.Geoset(kLegs, 2))
                return 4;
            if (slot == kFeet && dressed_.Geoset(kFeet, 0))
                return 3;
            return layer;
        case 7:
            return (body_.modelFlags & kChrModelBareFeet) ? -1 : layer;
        case 8:
            return (body_.modelFlags & kChrModelAccessory) ? layer : -1;
        default:
            return layer;
        }
    }

    /// The sheet @p slot paints: the skin, or on a plain body the one that asks
    /// for it.
    std::optional<u32> SheetOf(int slot) const {
        if (!body_.Plain())
            return static_cast<u32>(M2TextureType::Skin);
        for (const CompositeLayer& l : body_.layers)
            if ((l.itemSlots >> slot & 1u) != 0)
                return l.textureType;
        return std::nullopt;
    }

    void Pastes() {
        for (int s = 0; s < static_cast<int>(kBodySlots); ++s) {
            const ItemDisplay* d = dressed_.Worn(s);
            const auto sheet = SheetOf(s);
            if (!d || !sheet)
                continue;
            for (const SectionMaterial& m : tables_.Sections(d->id)) {
                const i32 layer = PasteLayer(s, m.section);
                const u32 file =
                    layer < 0 ? 0
                              : tables_.TextureFile(m.resources, body_.raceId, body_.sex,
                                                    body_.classId);
                if (file == 0)
                    continue;
                CompositePaste p;
                p.textureType = *sheet;
                p.layer = kFirstItemLayer + static_cast<u32>(layer);
                p.sectionMask = i64{1} << m.section;
                p.textureFileId = file;
                out_.pastes.push_back(p);
            }
        }
        std::stable_sort(
            out_.pastes.begin(), out_.pastes.end(),
            [](const CompositePaste& a, const CompositePaste& b) { return a.layer < b.layer; });
    }

    void Cape() {
        const ItemDisplay* d = dressed_.Worn(kBack);
        if (!d)
            return;
        for (const ModelMaterial& m : tables_.Materials(d->id))
            if (m.modelIndex == 0 && out_.capeTexture == 0 &&
                m.textureType == static_cast<u8>(M2TextureType::ObjectSkin))
                out_.capeTexture = Texture(m.resources);
        if (out_.capeTexture == 0)
            out_.capeTexture = Texture(d->modelMaterials[0]);
    }

    u32 Texture(u32 resources) const {
        return tables_.TextureFile(resources, body_.raceId, body_.sex, body_.classId);
    }

    /// Where the client hangs a display's model, or nothing when it does not.
    std::optional<i32> Attachment(int slot, usize index, i8 type) const {
        switch (type) {
        case 1:
            return kOnSkeleton;
        case 2:
            return (body_.modelFlags & kChrModelNoBackPiece) ? std::nullopt : std::optional<i32>(26);
        case 3:
            return 53;
        case 4:
            return (body_.modelFlags & kChrModelNoBackPiece) ? std::nullopt : std::optional<i32>(57);
        case 0:
        case 5:
            break;
        default:
            return std::nullopt;
        }
        switch (slot) {
        case kHead:
            return index == 0 ? 11 : kOnSkeleton;
        case kShoulders:
            if (body_.upright)
                return index == 0 ? 71 : 70;
            return index == 0 ? 6 : 5;
        case kWaist:
            return index == 0 ? 53 : kOnSkeleton;
        case kTabard:
            return std::nullopt;
        default:
            return index == 0 ? std::optional<i32>(kOnSkeleton) : std::nullopt;
        }
    }

    /// The submeshes of a piece on the skeleton: one for each group its slot
    /// still has the last word on.
    std::vector<u16> PieceGeosets(int slot, const ItemDisplay& d) const {
        std::vector<u16> out;
        const auto& groups = kSlotGroups[static_cast<usize>(slot)];
        for (usize k = 0; k < groups.size(); ++k) {
            const i8 g = groups[k];
            if (g < 0 || d.pieceGeoset[k] < 0 || dressed_.Speaker(static_cast<usize>(g)) != slot)
                continue;
            out.push_back(static_cast<u16>(g * 100 + d.pieceGeoset[k] + 1));
        }
        return out;
    }

    void Model(int slot, const ItemDisplay& d, usize i) {
        if (d.modelResources[i] == 0)
            return;
        const auto at = Attachment(slot, i, d.modelType[i]);
        if (!at)
            return;
        WornModel m;
        m.attachment = *at;
        if (m.attachment == kOnSkeleton) {
            m.geosets = PieceGeosets(slot, d);
            if (m.geosets.empty())
                return;
        } else if (d.geosetOverride >= 0) {
            const int group = slot == kHead ? 27 : slot == kShoulders ? 26 : 18;
            m.geosets = {static_cast<u16>(group * 100 + 1 + d.geosetOverride)};
        }
        if (m.attachment != kOnSkeleton)
            m.glows = tables_.Glows(d.itemVisual, -1);
        Add(std::move(m), static_cast<WornSlot>(slot), d, i,
            slot == kShoulders ? static_cast<i32>(i) : -1);
    }

    /// `sub_1402F0A60` with `sub_1402F09D0` over it: what is worn may cover the
    /// side a weapon hangs on, and then it does not show.
    std::optional<i32> SheathedAt(u8 place, bool main) const {
        bool left = false, right = false;
        for (int s = 0; s < static_cast<int>(kBodySlots); ++s)
            if (const ItemDisplay* d = dressed_.Worn(s)) {
                left = left || (d->flags & kDisplayCoversLeft) != 0;
                right = right || (d->flags & kDisplayCoversRight) != 0;
            }
        const auto at = [](bool covered, i32 attachment) {
            return covered ? std::nullopt : std::optional<i32>(attachment);
        };
        switch (static_cast<Sheath>(place)) {
        case Sheath::Back:
            return at(main ? right : left, main ? 26 : 27);
        case Sheath::Staff:
            return at(main ? left : right, main ? 30 : 31);
        case Sheath::StaffRight:
            return at(main ? right : left, main ? 31 : 30);
        case Sheath::Hip:
            return main ? 32 : 33;
        case Sheath::Shield:
            return at(left, 28);
        case Sheath::Crossbow:
            return at(left, 54);
        default:
            return std::nullopt;
        }
    }

    /// `sub_1402EF290`.
    HeldPose PoseOf(const ItemDisplay& d, bool main, bool sheathed) const {
        HeldPose pose;
        pose.mirrored = (d.flags & (main ? kDisplayMirrorMain : kDisplayMirrorOff)) != 0;
        if (!sheathed)
            return pose;
        pose.mirrored ^= (d.flags & kDisplaySheathMirror) != 0;
        pose.turned = (d.flags & kDisplaySheathTurn) != 0;
        if (const SheathPose* p = tables_.Pose(d.sheatheTransform)) {
            pose.position = p->position;
            pose.yaw = p->yaw;
            pose.pitch = p->pitch;
            pose.roll = p->roll;
            pose.scale = p->scale;
        }
        return pose;
    }

    void Held() {
        for (usize hand = 0; hand < outfit_.held.size(); ++hand) {
            const HeldItem& h = outfit_.held[hand];
            if (h.display == 0)
                continue;
            const WornSlot slot = hand == 0 ? WornSlot::MainHand : WornSlot::OffHand;
            const ItemDisplay* d = tables_.Display(h.display);
            if (!d) {
                out_.missing.push_back(slot);
                continue;
            }
            const bool main = hand == 0;
            const auto at = h.sheathed    ? SheathedAt(h.sheath, main)
                            : h.grip >= 0 ? std::optional<i32>(h.grip)
                                          : std::nullopt;
            if (!at || (!h.sheathed && (d->flags & kDisplayNotInHand) != 0))
                continue;
            if (!h.sheathed && (d->flags & kDisplayOpenHand) == 0 && (h.grip == 1 || h.grip == 2))
                out_.closedHands[h.grip == 1 ? 0 : 1] = true;
            const usize model = d->modelResources[0] ? 0 : 1;
            WornModel m;
            m.attachment = *at;
            m.subclass = h.subclass;
            m.glows = tables_.Glows(d->itemVisual ? d->itemVisual : h.visual, h.subclass);
            m.pose = PoseOf(*d, main, h.sheathed);
            if (d->geosetOverride >= 0)
                m.geosets = {static_cast<u16>(5201 + d->geosetOverride)};
            Add(std::move(m), slot, *d, model, -1);
        }
    }

    void Add(WornModel m, WornSlot slot, const ItemDisplay& d, usize index, i32 position) {
        m.fileId = tables_.ModelFile(d.modelResources[index], body_.raceId, body_.sex,
                                     body_.classId, position);
        if (m.fileId == 0)
            return;
        m.slot = slot;
        m.index = static_cast<u8>(index);
        m.particleColor = d.particleColor;
        for (const ModelMaterial& mat : tables_.Materials(d.id))
            if (mat.modelIndex == index)
                if (const u32 file = Texture(mat.resources))
                    m.textures.emplace_back(mat.textureType, file);
        out_.models.push_back(std::move(m));
    }

    const EquipmentTables& tables_;
    const DressedBody& body_;
    const CharacterOutfit& outfit_;
    DressGroups dressed_;
    ResolvedEquipment out_;
};

} // namespace

u8 SheathPlace(u32 sheatheType, SheathChoice choice, u32 itemClass, u32 subclass) {
    // `byte_14456A220`: by the weapon's own type, the place on the back and at
    // the side; 0 is none, and then its own stands.
    static constexpr std::array<std::array<u8, 2>, 13> kPlaces{{
        {0, 0}, {1, 0}, {2, 0}, {1, 3}, {4, 0}, {5, 0}, {1, 0},
        {2, 0}, {1, 3}, {4, 0}, {5, 0}, {11, 0}, {11, 0},
    }};
    if (sheatheType >= kPlaces.size())
        return static_cast<u8>(sheatheType);
    const u8 own = static_cast<u8>(sheatheType);
    switch (choice) {
    case SheathChoice::Back:
        return kPlaces[own][0] ? kPlaces[own][0] : own;
    case SheathChoice::Side: {
        if (kPlaces[own][1])
            return kPlaces[own][1];
        // A one-handed axe, mace or sword goes to the hip whatever its row says.
        const bool oneHanded = itemClass == 2 && (subclass == 0 || subclass == 4 || subclass == 7);
        return oneHanded ? static_cast<u8>(Sheath::Hip) : own;
    }
    case SheathChoice::Hidden:
        return static_cast<u8>(Sheath::None);
    case SheathChoice::Default:
        break;
    }
    return own;
}

std::optional<GlowPlace> PlaceGlow(const ::whiteout::m2::Model& weapon, const WornModel& worn,
                                   const WeaponGlow& glow) {
    constexpr i32 kBase = 19; // the one id a model need not have
    const auto has = [&](i32 id) {
        return std::any_of(weapon.attachments.begin(), weapon.attachments.end(),
                           [&](const auto& a) { return static_cast<i32>(a.id) == id; });
    };
    GlowPlace at;
    if (glow.place != 6 && glow.place != 7) {
        at.attachment = glow.place - 1;
        return has(*at.attachment) ? std::optional(at) : std::nullopt;
    }
    if (has(kBase))
        at.attachment = kBase;
    // "$STT" and "$STB", where the weapon's trail starts and ends.
    const u32 end = glow.place == 6 ? 0x54545324u : 0x42545324u;
    const auto event = std::find_if(weapon.events.begin(), weapon.events.end(),
                                    [&](const auto& e) { return e.identifier == end; });
    if (event != weapon.events.end())
        at.position = {event->position.x, event->position.y, event->position.z};
    // `sub_1418C81A0`, but for a bow, a gun, a warglaive and a crossbow.
    if (worn.subclass != 2 && worn.subclass != 3 && worn.subclass != 9 && worn.subclass != 18) {
        if (at.position[0] <= 0.05f)
            at.position[0] = 0.3f;
        at.position[1] = 0.0f;
        if (std::abs(at.position[2]) > 0.05f)
            at.position[2] = 0.0f;
    }
    return at;
}

Matrix44f PoseMatrix(const HeldPose& pose) {
    constexpr f32 kRadians = 0.017453292f;
    const f32 cz = std::cos(pose.yaw * kRadians), sz = std::sin(pose.yaw * kRadians);
    const f32 cy = std::cos(pose.pitch * kRadians), sy = std::sin(pose.pitch * kRadians);
    const f32 cx = std::cos(pose.roll * kRadians), sx = std::sin(pose.roll * kRadians);
    // Rz(yaw) Ry(pitch) Rx(roll) on column vectors, stored by rows for ours.
    Matrix44f m = Matrix44f::identity();
    const f32 rows[3][3] = {
        {cz * cy, sz * cy, -sy},
        {cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx},
        {cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx},
    };
    const f32 axis[3] = {1.0f, pose.mirrored != pose.turned ? -1.0f : 1.0f,
                         pose.turned ? -1.0f : 1.0f};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k)
            m.data[r][k] = rows[r][k] * pose.scale * axis[r];
    for (int k = 0; k < 3; ++k)
        m.data[3][k] = pose.position[static_cast<usize>(k)];
    return m;
}

ResolvedEquipment ResolveEquipment(const EquipmentTables& tables, const DressedBody& body,
                                   const CharacterOutfit& outfit) {
    return Dresser(tables, body, outfit).Run();
}

std::vector<u16> DressGeosets(std::vector<u16> visible, const ResolvedEquipment& worn,
                              std::span<const u16> declared) {
    std::erase_if(visible, [&](u16 id) {
        const u16 g = GeosetGroupOf(id);
        return id != 0 && g < worn.group.size() && worn.group[g] != kGroupUntouched;
    });
    for (usize g = 0; g < worn.group.size(); ++g) {
        // Value 0 names nothing but in group 0, where it is the body itself.
        if (worn.group[g] <= 0)
            continue;
        const u16 id = static_cast<u16>(g * 100 + static_cast<usize>(worn.group[g]));
        if (std::binary_search(declared.begin(), declared.end(), id))
            visible.push_back(id);
    }
    std::sort(visible.begin(), visible.end());
    visible.erase(std::unique(visible.begin(), visible.end()), visible.end());
    return visible;
}

} // namespace whiteout::flakes::io::wow
