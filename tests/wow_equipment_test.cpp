// ============================================================================
// What a worn item does to a World of Warcraft character.
//
// character_equipment.h is a transcription of 12.1's own dressing code, so
// each rule has a row here: hand-made displays, and the submeshes, pastes and
// models they have to give. No install and no device.
//
// The last cases read the real tables when an install is there, for what rows
// made by hand cannot show: that the columns are the right ones.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/file_content_provider.h"
#include "io/wow/character_equipment.h"
#include "io/wow/item_catalogue.h"

#include <whiteout/models/m2/structures.h>

#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace whiteout::flakes::io::wow;
namespace io = whiteout::flakes::io;
using whiteout::f32;
using whiteout::u16;
using whiteout::u32;
using whiteout::flakes::usize;

namespace {

constexpr u32 kHuman = 1, kTauren = 6, kKulTiran = 32;

struct Look {
    std::array<whiteout::i16, 6> geoset{};
    u32 flags = 0;
    std::vector<whiteout::u8> sections{};
};

/// A wardrobe of one display per slot, with the numbers a case gives.
class Closet {
public:
    CharacterOutfit outfit;

    ItemDisplay& Wear(WornSlot slot, Look look) {
        ItemDisplay& d = Add(static_cast<u32>(slot) + 100);
        d.geoset = look.geoset;
        d.flags = look.flags;
        for (const auto section : look.sections)
            rows.sections.push_back({d.id, 9000u + section, section});
        outfit.Wear(slot, d.id);
        return d;
    }
    ItemDisplay& Add(u32 id) {
        rows.displays.reserve(64); // the references handed out stay good
        ItemDisplay& d = rows.displays.emplace_back();
        d.id = id;
        return d;
    }
    ResolvedEquipment Dress(u32 race = kHuman, u32 sex = 0, u32 cls = 1) {
        for (u32 section = 0; section < 9; ++section)
            rows.textures.push_back({9000 + section, 500 + section});
        EquipmentTables tables;
        tables.Adopt(rows);
        DressedBody body;
        body.raceId = race;
        body.sex = sex;
        body.classId = cls;
        body.modelFlags = modelFlags;
        body.upright = upright;
        body.declared = declared;
        chosenAt_.clear();
        for (const ChoiceElement& e : chosen)
            chosenAt_.push_back(&e);
        body.chosen = chosenAt_;
        body.layers = layers;
        return ResolveEquipment(tables, body, outfit);
    }

    EquipmentRows rows;
    std::vector<ChoiceElement> chosen;
    std::vector<CompositeLayer> layers;
    std::vector<u16> declared = {0,    101,  401,  402,  403,  501,  502,  801,  802,  803,
                                 901,  902,  903,  1001, 1002, 1101, 1102, 1103, 1104, 1105,
                                 1201, 1202, 1203, 1301, 1302, 1303, 1401, 1501, 1502, 1801,
                                 1802, 2001, 2002, 2003, 2201, 2202, 2301};
    u32 modelFlags = kChrModelUnderwear;
    bool upright = false;

private:
    std::vector<const ChoiceElement*> chosenAt_;
};

/// What group @p g shows where nothing speaks for it.
constexpr whiteout::i16 Bare(usize g) {
    return kGeosetRest[g].plain;
}

const CompositePaste* PasteOn(const ResolvedEquipment& r, u32 section, u32 file) {
    for (const CompositePaste& p : r.pastes)
        if (p.sectionMask == (whiteout::i64{1} << section) && p.textureFileId == file)
            return &p;
    return nullptr;
}

} // namespace

TEST_CASE("nothing worn changes nothing", "[wow][equipment]") {
    Closet c;
    const auto r = c.Dress();
    for (usize g = 0; g < r.group.size(); ++g) {
        INFO(g);
        CHECK(r.group[g] == (g == 14 ? 1 : Bare(g))); // 14 is the loincloth
    }
    CHECK(r.group[32] == 2); // the head
    CHECK(r.pastes.empty());
    CHECK(r.coveredTargets.empty());
    CHECK(r.models.empty());

    ChoiceElement hair, horns;
    hair.geoset = 3;
    horns.skinnedModelFileId = 6000;
    horns.skinnedGeoset = 2403;
    c.chosen = {hair, horns};
    const auto chosen = c.Dress();
    CHECK(chosen.group[0] == 3);
    REQUIRE(chosen.skinned.size() == 1);
    CHECK(chosen.skinned[0].geoset == 2403);
}

TEST_CASE("sleeves and gloves settle who has the arm", "[wow][equipment]") {
    SECTION("the cuffs of gloves go over a sleeve") {
        Closet c;
        c.Wear(WornSlot::Chest, {{1}});
        c.Wear(WornSlot::Hands, {{1}});
        const auto r = c.Dress();
        CHECK(r.group[4] == 2);
        CHECK(r.group[8] == Bare(8)); // off is the bare sleeve, 801
    }
    SECTION("a chest's own sleeves put plain gloves under them") {
        Closet c;
        c.Wear(WornSlot::Chest, {{2}});
        c.Wear(WornSlot::Hands, {{0}, 0, {1, 2}});
        const auto r = c.Dress();
        CHECK(r.group[8] == 3);
        CHECK(r.group[4] == Bare(4));
    }
    SECTION("a shirt's sleeves show only when nothing else has the arm") {
        Closet c;
        c.Wear(WornSlot::Shirt, {{1}});
        CHECK(c.Dress().group[8] == 2);
        Closet covered;
        covered.Wear(WornSlot::Shirt, {{1}});
        covered.Wear(WornSlot::Chest, {{0}, 0, {1}});
        CHECK(covered.Dress().group[8] == Bare(8));
    }
}

TEST_CASE("a robe takes the boots, the knees and the trouser legs", "[wow][equipment]") {
    Closet c;
    c.Wear(WornSlot::Legs, {{2, 1}});
    c.Wear(WornSlot::Feet, {{1}});
    auto r = c.Dress();
    CHECK(r.group[11] == 3);
    CHECK(r.group[5] == 2);
    CHECK(r.group[9] == Bare(9)); // the boots go over the knees

    c = {};
    c.Wear(WornSlot::Legs, {{2, 1}});
    c.Wear(WornSlot::Feet, {{1}});
    c.Wear(WornSlot::Chest, {{0, 0, 1}});
    r = c.Dress();
    CHECK(r.group[13] == 2);
    // Off is 0 for these groups, where bare is 1: nothing of them draws.
    CHECK(r.group[5] == 0);
    CHECK(r.group[9] == 0);
    CHECK(r.group[11] == 0);
    for (const u16 id : VisibleGeosets(r.group, c.declared)) {
        INFO(id);
        CHECK((GeosetGroupOf(id) != 5 && GeosetGroupOf(id) != 9 && GeosetGroupOf(id) != 11));
        CHECK((GeosetGroupOf(id) != 13 || id == 1302));
    }
}

TEST_CASE("boots shape the foot", "[wow][equipment]") {
    SECTION("a texture on the foot is enough to shoe it") {
        Closet c;
        c.Wear(WornSlot::Feet, {{0}, 0, {6, 7}});
        CHECK(c.Dress().group[20] == 2);
    }
    SECTION("their own number is one further on from 2") {
        Closet c;
        c.Wear(WornSlot::Feet, {{0, 2}});
        CHECK(c.Dress().group[20] == 3);
    }
    SECTION("a shape the body has no submesh for changes nothing") {
        Closet c;
        c.Wear(WornSlot::Feet, {{0, 7}});
        CHECK(c.Dress().group[20] == Bare(20));
    }
}

TEST_CASE("a tabard gives way to what is worn with it", "[wow][equipment]") {
    Closet c;
    c.Wear(WornSlot::Tabard, {{1}, 0, {3, 4}});
    auto r = c.Dress();
    CHECK(r.group[12] == 2);
    CHECK(r.group[22] == 2);

    c = {};
    c.Wear(WornSlot::Tabard, {{1}});
    c.Wear(WornSlot::Waist, {{0}, kDisplayTabardUnder});
    CHECK(c.Dress().group[12] == 3);
    c = {};
    c.Wear(WornSlot::Tabard, {{1}});
    c.Wear(WornSlot::Waist, {{0}, kDisplayTabardShort});
    CHECK(c.Dress().group[12] == 4);
    c = {};
    c.Wear(WornSlot::Tabard, {{1}});
    c.Wear(WornSlot::Chest, {{0, 0, 1}}); // over a robe it is only paint
    CHECK(c.Dress().group[12] == Bare(12));
}

TEST_CASE("trousers cover the loincloth", "[wow][equipment]") {
    Closet c;
    c.Wear(WornSlot::Legs, {{0}, 0, {5, 6}});
    auto r = c.Dress();
    CHECK(r.group[14] == 0);
    // And the picture of the briefs, but for the legs they are seen under.
    CHECK(r.coveredTargets == std::vector<u32>{kTargetBriefs});
    c = {};
    c.Wear(WornSlot::Legs, {{0}, kDisplayOverUnderwear, {5, 6}});
    c.Wear(WornSlot::Shirt, {{0}, 0, {3, 4}});
    r = c.Dress();
    CHECK(r.coveredTargets == std::vector<u32>{kTargetTop});
}

TEST_CASE("a helm hides what its race's row says", "[wow][equipment]") {
    Closet c;
    ItemDisplay& helm = c.Wear(WornSlot::Head, {});
    helm.modelResources[0] = 70;
    helm.modelType[0] = 0;
    helm.helmetVis = {11, 12};
    c.rows.models.push_back({70, 7000});
    c.rows.helmets = {{11, 1, 0}, {11, 6, 7}, {12, 1, 7}};
    ChoiceElement hair;
    hair.geoset = 5; // hair style 5 of group 0
    c.chosen.push_back(hair);
    c.declared.push_back(1);
    c.declared.push_back(5);
    std::sort(c.declared.begin(), c.declared.end());

    const auto human = c.Dress(kHuman);
    CHECK(human.group[0] == 1); // the bald cap
    CHECK(human.group[7] == Bare(7));
    REQUIRE(human.models.size() == 1);
    CHECK(human.models[0].attachment == 11);
    CHECK(human.models[0].fileId == 7000);

    // No file for the helm's model: it is not there, so it hides nothing.
    c.rows.models.clear();
    CHECK(c.Dress(kHuman).group[0] == 5);
}

TEST_CASE("item textures stack in the client's order", "[wow][equipment]") {
    Closet c;
    c.rows.textures.push_back({1, 11});
    c.rows.textures.push_back({2, 12});
    c.Wear(WornSlot::Shirt, {});
    c.Wear(WornSlot::Chest, {});
    c.Wear(WornSlot::Legs, {});
    c.Wear(WornSlot::Waist, {});
    const auto id = [](WornSlot s) { return static_cast<u32>(s) + 100; };
    c.rows.sections = {{id(WornSlot::Shirt), 1, 3},
                       {id(WornSlot::Chest), 2, 3},
                       {id(WornSlot::Legs), 1, 5},
                       {id(WornSlot::Waist), 2, 5}};
    const auto r = c.Dress();
    REQUIRE(r.pastes.size() == 4);
    CHECK(PasteOn(r, 3, 11)->layer < PasteOn(r, 3, 12)->layer);
    CHECK(PasteOn(r, 5, 11)->layer < PasteOn(r, 5, 12)->layer);

    SECTION("a hoof takes no boot") {
        Closet hoof;
        hoof.modelFlags = kChrModelBareFeet;
        hoof.Wear(WornSlot::Feet, {{0}, 0, {6, 7}});
        const auto t = hoof.Dress(kTauren);
        CHECK(PasteOn(t, 6, 506) != nullptr);
        CHECK(PasteOn(t, 7, 507) == nullptr);
    }
}

TEST_CASE("a file is chosen for the class, then the race, then the body", "[wow][equipment]") {
    EquipmentRows rows;
    const auto file = [](u32 id, u16 race, whiteout::u8 body, whiteout::u8 cls,
                         whiteout::i8 position = -1) {
        return ComponentFile{70, id, race, body, cls, position};
    };
    rows.models = {file(1, 0, 3, 0), file(2, 0, 0, 0), file(3, 1, 0, 0), file(4, 0, 0, 2),
                   file(5, 1, 1, 0)};
    RaceFallback kulTiran;
    kulTiran.raceId = kKulTiran;
    kulTiran.models[0] = {1, 0};
    kulTiran.models[1] = {1, 1};
    rows.races = {kulTiran};
    EquipmentTables t;
    t.Adopt(rows);
    CHECK(t.ModelFile(70, 1, 0, 2, -1) == 4);
    CHECK(t.ModelFile(70, 1, 0, 1, -1) == 3);
    CHECK(t.ModelFile(70, 1, 1, 1, -1) == 5);
    CHECK(t.ModelFile(70, 6, 0, 1, -1) == 1); // any body before this one, as the client
    CHECK(t.ModelFile(71, 1, 0, 1, -1) == 0);

    // A race without files of its own borrows, once nothing fits it.
    rows.models = {file(3, 1, 0, 0), file(5, 1, 1, 0)};
    t.Adopt(rows);
    CHECK(t.ModelFile(70, kKulTiran, 0, 1, -1) == 3);
    CHECK(t.ModelFile(70, kKulTiran, 1, 1, -1) == 5);
    CHECK(t.ModelFile(70, kTauren, 0, 1, -1) == 0);

    rows.models = {file(8, 1, 0, 0, 0), file(9, 1, 0, 0, 1)};
    t.Adopt(rows);
    CHECK(t.ModelFile(70, 1, 0, 1, 0) == 8);
    CHECK(t.ModelFile(70, 1, 0, 1, 1) == 9);
}

TEST_CASE("pieces on the skeleton follow the last word on their group", "[wow][equipment]") {
    const auto withPiece = [](Closet& c) {
        ItemDisplay& legs = c.Wear(WornSlot::Legs, {{1}});
        legs.modelResources[0] = 80;
        legs.modelType[0] = 1;
        legs.pieceGeoset = {0, 2, -1, 0, 0, 0};
        c.rows.models.push_back({80, 8000});
    };
    Closet c;
    withPiece(c);
    auto r = c.Dress();
    REQUIRE(r.models.size() == 1);
    CHECK(r.models[0].attachment == kOnSkeleton);
    CHECK(r.models[0].geosets == std::vector<u16>{1101, 903});

    Closet robed;
    withPiece(robed);
    robed.Wear(WornSlot::Chest, {{0, 0, 1}});
    CHECK(robed.Dress().models.empty());
}

TEST_CASE("shoulders hang at two attachments and can differ", "[wow][equipment]") {
    Closet c;
    ItemDisplay& pair = c.Wear(WornSlot::Shoulders, {});
    pair.modelResources = {90, 91};
    pair.modelType = {0, 0};
    ItemDisplay& other = c.Add(900);
    other.modelResources = {92, 93};
    other.modelType = {0, 0};
    c.rows.models = {{90, 1}, {91, 2}, {92, 3}, {93, 4}};
    const auto at = [](const ResolvedEquipment& r, whiteout::i32 attachment) {
        for (const WornModel& m : r.models)
            if (m.attachment == attachment)
                return m.fileId;
        return 0u;
    };
    auto r = c.Dress();
    CHECK(at(r, 6) == 1);
    CHECK(at(r, 5) == 2);
    c.outfit.leftShoulder = 900;
    r = c.Dress();
    CHECK(at(r, 6) == 3);
    CHECK(at(r, 5) == 2);
    c.upright = true;
    r = c.Dress();
    CHECK(at(r, 71) == 3);
    CHECK(at(r, 70) == 2);
}

TEST_CASE("a second model of the body gives way too", "[wow][equipment]") {
    Closet c;
    ItemDisplay& helm = c.Wear(WornSlot::Head, {});
    helm.modelResources[0] = 70;
    helm.modelType[0] = 0;
    helm.helmetVis = {11, 11};
    c.rows.models.push_back({70, 7000});
    c.rows.helmets = {{11, 1, 24}};
    ChoiceElement horns;
    horns.skinnedModelFileId = 6000;
    horns.skinnedGeoset = 2403;
    c.chosen.push_back(horns);
    CHECK(c.Dress().skinned.empty());
    c.chosen[0].skinnedWhenOff = 7;
    const auto r = c.Dress();
    REQUIRE(r.skinned.size() == 1);
    CHECK(r.skinned[0].geoset == 2407);
}

TEST_CASE("an enchant's look goes by the kind of weapon", "[wow][equipment]") {
    Closet c;
    const auto glow = [](whiteout::i8 subclass, whiteout::u8 place, u32 file) {
        return WeaponGlow{29, subclass, place, file, 1.0f};
    };
    c.rows.glows = {glow(-1, 1, 10), glow(-1, 6, 11), glow(0, 6, 12), glow(2, 2, 13), glow(4, 0, 14)};
    c.rows.models.push_back({700, 70});
    ItemDisplay& d = c.Add(900);
    d.modelResources[0] = 700;
    c.outfit.held[0] = {.display = 900, .grip = 1, .visual = 29};
    const auto files = [&](whiteout::i8 subclass) {
        c.outfit.held[0].subclass = subclass;
        const auto r = c.Dress();
        REQUIRE(r.models.size() == 1);
        std::vector<u32> out;
        for (const WeaponGlow& g : r.models[0].glows)
            out.push_back(g.fileId);
        return out;
    };
    CHECK(files(-1) == std::vector<u32>{10, 11});
    CHECK(files(0) == std::vector<u32>{12});
    CHECK(files(7) == std::vector<u32>{12});     // a sword has an axe's
    CHECK(files(2) == std::vector<u32>{13});
    CHECK(files(4).empty());                     // rows of its own, with no model
    CHECK(files(10) == std::vector<u32>{10, 11}); // a staff none, and none like it
    d.itemVisual = 30;                           // its own look, which has no rows
    CHECK(files(0).empty());

    whiteout::m2::Model sword;
    sword.attachments.emplace_back().id = 0;
    auto& end = sword.events.emplace_back();
    end.identifier = 0x54545324;
    end.position = {1.2f, 0.4f, 0.1f};
    WornModel held;
    held.subclass = 7;
    CHECK(PlaceGlow(sword, held, glow(-1, 1, 10))->attachment == 0);
    CHECK_FALSE(PlaceGlow(sword, held, glow(-1, 2, 10)));
    const auto blade = PlaceGlow(sword, held, glow(-1, 6, 11));
    CHECK_FALSE(blade->attachment);
    CHECK(blade->position == std::array<f32, 3>{1.2f, 0.0f, 0.0f});
    CHECK(PlaceGlow(sword, held, glow(-1, 7, 11))->position == std::array<f32, 3>{0.3f, 0.0f, 0.0f});
    held.subclass = 2;
    CHECK(PlaceGlow(sword, held, glow(-1, 6, 11))->position == std::array<f32, 3>{1.2f, 0.4f, 0.1f});
}

TEST_CASE("a plain body takes no picture on its skin", "[wow][equipment]") {
    Closet c;
    c.modelFlags = kChrModelPlain | kChrModelNoBackPiece;
    CompositeLayer cloth;
    cloth.textureType = 26;
    cloth.itemSlots = 1u << static_cast<u32>(WornSlot::Tabard);
    c.layers = {CompositeLayer{}, cloth};
    c.Wear(WornSlot::Waist, {{1}, 0, {4, 5}});
    c.Wear(WornSlot::Tabard, {{1}, 0, {3, 4, 5}});
    const auto r = c.Dress(52);
    CHECK(r.group[18] == Bare(18));
    CHECK(r.group[12] == 2);
    REQUIRE(r.pastes.size() == 3); // the tabard's, on the sheet that asks for them
    for (const CompositePaste& p : r.pastes)
        CHECK(p.textureType == 26);
}

TEST_CASE("a missing display is said, and the rest is worn", "[wow][equipment]") {
    Closet c;
    c.Wear(WornSlot::Legs, {{2}});
    c.outfit.Wear(WornSlot::Chest, 4242);
    const auto r = c.Dress();
    CHECK(r.missing == std::vector<WornSlot>{WornSlot::Chest});
    CHECK(r.group[11] == 3);
}

// ---- With an install ---------------------------------------------------------

namespace {
bool OpenWow(io::FileContentProvider& provider) {
    provider.SetGame(whiteout::flakes::ProductId::Wow);
    return !provider.GamePath(whiteout::flakes::ProductId::Wow).empty() && provider.HasCasc();
}
} // namespace

TEST_CASE("the install's item tables read as they should", "[wow][equipment][install]") {
    io::FileContentProvider provider;
    if (!OpenWow(provider)) {
        WARN("no World of Warcraft install — skipping");
        return;
    }
    EquipmentTables tables;
    REQUIRE(tables.Load(provider));
    ItemCatalogue items;
    REQUIRE(items.Load(provider));

    // The counts of WOW_WARDROBE_MODE_DESIGN.md §4.2, which grow with patches.
    std::array<usize, kWornSlots> looks{};
    usize noDisplay = 0;
    for (const ItemLook& l : items.looks) {
        ++looks[std::min<usize>(l.type, kBodySlots)];
        noDisplay += l.display != 0 && !tables.Display(l.display);
    }
    CHECK(looks[static_cast<usize>(WornSlot::Head)] >= 5416);
    CHECK(looks[static_cast<usize>(WornSlot::Chest)] >= 5324);
    CHECK(looks[static_cast<usize>(WornSlot::Tabard)] >= 328);
    CHECK(noDisplay * 100 < items.looks.size());
    CHECK(items.sets.size() >= 5141);
    CHECK(items.enchants.size() >= 93);

    // Text inside a record: whole names, and the numbers behind them.
    const auto named = [&](u32 id) {
        const auto it = std::find_if(items.items.begin(), items.items.end(),
                                     [&](const CatalogueItem& i) { return i.id == id; });
        REQUIRE(it != items.items.end());
        return *it;
    };
    const CatalogueItem gorehowl = named(28773);
    CHECK(gorehowl.quality == 4);
    CHECK(gorehowl.kind == kItemWeapon);
    CHECK(gorehowl.subclass == 1);
    CHECK(gorehowl.inventoryType == 17);
    CHECK_FALSE(items.Text(gorehowl.name).empty());
    CHECK_FALSE(items.encounters[gorehowl.encounter].name.empty());
    CHECK_FALSE(items.encounters[gorehowl.encounter].place.empty());
}
