// ============================================================================
// The Diablo III wardrobe's catalogue and its outfit words
// (tools/editor/features/d3_wardrobe_catalog.h, d3_outfit.h) over the install:
// what D3_WARDROBE_MODE_DESIGN.md §4 measured. The rules hold on any build: no
// look twice, every icon a frame that decodes, every set worn whole. Without
// an install it skips.
// ============================================================================

#include "features/d3_icons.h"
#include "features/d3_outfit.h"
#include "features/d3_wardrobe_catalog.h"
#include "io/d3/d3_cosmetics.h"
#include "io/d3/d3_effect_resolver.h"
#include "io/d3/d3_plain_looks.h"
#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_weapon_class.h"
#include "io/file_content_provider.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <map>
#include <set>

using namespace whiteout::flakes;
namespace d3n = io::d3n;
using Catalog = D3WardrobeCatalog;

namespace {

struct Install {
    io::FileContentProvider reader;
    Catalog::ReadFn read;
    std::shared_ptr<const Catalog> catalog;
};

Install* Open() {
    static std::unique_ptr<Install> install = [] {
        io::FileContentProvider probe;
        const std::string root = probe.GamePath(ProductId::D3);
        if (root.empty())
            return std::unique_ptr<Install>();
        auto in = std::make_unique<Install>();
        in->reader.SetGame(ProductId::D3);
        in->reader.SetInstallPath(root);
        io::D3ItemRegistry registry;
        if (!registry.EnsureBuilt(&in->reader))
            return std::unique_ptr<Install>();
        in->read = in->reader.ViewStorage(ProductId::D3).read;
        in->catalog = Catalog::Make(registry, in->reader.ListFiles("Base/Textures", false), in->read);
        return in;
    }();
    if (!install || !install->catalog)
        WARN("no Diablo III install: MADE NO CLAIMS");
    return install && install->catalog ? install.get() : nullptr;
}

constexpr const char* kSlotNames[] = {"helm", "chest", "boots", "gloves", "main", "off", "shoulders", "legs"};

} // namespace

TEST_CASE("D3 catalogue: what each class and slot offers", "[d3][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    usize plain = 0, product = 0, art = 0;
    for (const Catalog::Item& item : catalog.Items()) {
        plain += item.plain;
        product += item.product;
        art += item.slotMask != 0;
    }
    std::printf("[d3-catalogue] %zu items: %zu plain, %zu of the legendary table, %zu that show\n",
                catalog.Items().size(), plain, product, art);
    std::set<std::string> odd;
    for (usize s = 0; s < 8; ++s) {
        std::printf("[d3-catalogue] %-9s", kSlotNames[s]);
        for (usize c = 0; c < d3n::kPlayerClassCount; ++c) {
            const auto cls = static_cast<d3n::PlayerClass>(c);
            const std::vector<Catalog::Look> looks = catalog.Looks(cls, static_cast<i32>(s));
            std::set<i32> actors;
            usize own = 0, plainOnes = 0, bare = 0, unnamed = 0;
            for (const Catalog::Look& look : looks) {
                const Catalog::Item& item = catalog.Items()[look.item];
                CHECK(actors.insert(item.snoActor).second);
                if (look.kind == Catalog::Kind::OtherClass)
                    continue;
                ++own;
                plainOnes += item.plain;
                bare += catalog.IconOf(item, cls, true) == 0;
                unnamed += catalog.NameOf(item).empty();
                if (catalog.IconOf(item, cls, true) == 0 || catalog.NameOf(item).empty())
                    odd.insert(item.name + " (" + catalog.NameOf(item) + ")");
            }
            std::printf(" %3zu(%zu plain, %zu bare, %zu unnamed)", own, plainOnes, bare, unnamed);
            CHECK(own > 0);
            CHECK(unnamed == 0);
        }
        std::printf("\n");
    }
    for (const std::string& name : odd)
        std::printf("[d3-catalogue] no icon or no name: %s\n", name.c_str());
}

TEST_CASE("D3 catalogue: sets, dyes, classes", "[d3][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    for (usize c = 0; c < d3n::kPlayerClassCount; ++c) {
        const auto cls = static_cast<d3n::PlayerClass>(c);
        const std::vector<Catalog::Set> sets = catalog.Sets(cls);
        std::printf("[d3-catalogue] %s: %zu sets\n", catalog.ClassName(cls).c_str(), sets.size());
        CHECK(sets.size() > 5);
        CHECK(catalog.FrameOf(Catalog::Portrait(cls, false)));
        CHECK(catalog.FrameOf(Catalog::Portrait(cls, true)));
        for (const Catalog::Set& set : sets) {
            for (usize s = 0; s < set.items.size(); ++s) {
                if (set.items[s] == 0)
                    continue;
                const Catalog::Item* item = catalog.Find(set.items[s]);
                REQUIRE(item);
                CHECK(item->CanWear(cls));
                CHECK(item->CanGo(static_cast<d3n::EVisualSlot>(s)));
            }
            // By its name, as the panel's list has it, and there and back.
            std::vector<std::string> issues;
            const D3Worn worn = D3ParseWords(catalog, cls, "bare,set:" + set.name, &issues);
            INFO(set.name << ": " << (issues.empty() ? std::string() : issues.front()));
            CHECK(issues.empty());
            CHECK(D3ParseWords(catalog, cls, D3Words(catalog, worn), &issues) == worn);
            CHECK(issues.empty());
        }
    }
    CHECK(catalog.Dyes().size() == 22);
    for (const Catalog::Dye& dye : catalog.Dyes()) {
        INFO(dye.value);
        CHECK(dye.name.empty() == (dye.value == 22)); // the game has no name for it
        CHECK(catalog.FrameOf(dye.icon));
    }
}

TEST_CASE("D3 catalogue: wings and pennants on every body", "[d3][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    io::D3SnoCache cache(&in->reader);
    const auto wings = catalog.Looks(d3n::PlayerClass::Monk, io::kD3WingsSlot);
    const auto pennants = catalog.Looks(d3n::PlayerClass::Monk, io::kD3PennantSlot);
    CHECK(wings.size() == 50);
    CHECK(pennants.size() == 40);
    std::set<std::string> names;
    usize bare = 0;
    std::map<std::string, std::set<std::string>> places; // Hardpoints by body
    for (const auto* looks : {&wings, &pennants})
        for (const Catalog::Look& look : *looks) {
            const Catalog::Item& item = catalog.Items()[look.item];
            INFO(item.name);
            CHECK(look.also.empty());
            CHECK_FALSE(item.displayName.empty());
            CHECK(names.insert(item.displayName).second);
            bare += catalog.IconOf(item, d3n::PlayerClass::Monk, false) == 0;
            for (usize c = 0; c < d3n::kPlayerClassCount; ++c)
                for (const d3n::Gender gender : {d3n::Gender::Male, d3n::Gender::Female}) {
                    const auto cls = static_cast<d3n::PlayerClass>(c);
                    const auto model = io::ResolveD3Cosmetic(item.effectGroup, cls, gender, cache);
                    REQUIRE(model);
                    CHECK(cache.Actor(model->snoActor));
                    places[d3n::playerAppearanceStem(cls, gender)].insert(model->hardpoint);
                }
        }
    std::printf("[d3-catalogue] %zu wings, %zu pennants, %zu of them without an icon\n", wings.size(),
                pennants.size(), bare);

    CHECK(places.size() == 2 * d3n::kPlayerClassCount);
    for (const auto& [body, hardpoints] : places) {
        INFO(body);
        const auto app = cache.Appearance(static_cast<i32>(in->reader.FileIdForPath("Base/Appearance/" + body + ".app")));
        REQUIRE(app);
        for (const std::string& hardpoint : hardpoints)
            CHECK(io::d3::ResolveD3Attach(*app, hardpoint).bone >= 0);
    }

    // Beside an outfit, and of no colour.
    std::vector<std::string> issues;
    const std::string words = "wings:cos_wings_bat_02,pennant:hero_cos_pennant_03";
    const D3Worn worn = D3ParseWords(catalog, d3n::PlayerClass::Monk, words + ",dye:5", &issues);
    CHECK(issues.empty());
    CHECK(D3Words(catalog, worn) == words);
    CHECK(D3ParseWords(catalog, d3n::PlayerClass::Monk, "cos_wings_bat_02,hero_cos_pennant_03", &issues) == worn);
    CHECK(issues.empty());
}

TEST_CASE("D3 catalogue: every icon decodes", "[d3][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    std::map<i32, std::vector<u32>> byAtlas;
    std::set<u32> seen;
    for (const Catalog::Item& item : catalog.Items())
        for (usize c = 0; c < d3n::kPlayerClassCount; ++c)
            for (const bool female : {false, true})
                if (const u32 h = catalog.IconOf(item, static_cast<d3n::PlayerClass>(c), female); h && seen.insert(h).second)
                    byAtlas[catalog.FrameOf(h)->atlas].push_back(h);
    usize blank = 0;
    for (const auto& [atlas, handles] : byAtlas)
        for (const IconImage& icon : CutD3Icons(catalog, in->read, atlas, handles, 64))
            blank += icon.pixels.empty();
    std::printf("[d3-catalogue] %zu icons on %zu atlases, %zu blank\n", seen.size(), byAtlas.size(), blank);
    CHECK(seen.size() > 500);
    CHECK(blank == 0);
}

TEST_CASE("D3 outfit: what goes in which hand", "[d3][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    const auto firstOf = [&](std::string_view type, d3n::PlayerClass cls) {
        for (const Catalog::Item& item : catalog.Items())
            if (item.type == type && item.product && item.CanWear(cls) && item.slotMask != 0)
                return &item;
        FAIL("no " << type);
        return static_cast<const Catalog::Item*>(nullptr);
    };
    constexpr usize kRight = 4, kLeft = 5;
    const auto worn = [&](d3n::PlayerClass cls, std::initializer_list<std::string_view> types) {
        D3Worn d;
        for (const std::string_view type : types) {
            const Catalog::Item* item = firstOf(type, cls);
            const i32 slot = item->CanGo(d3n::EVisualSlot::RightHand) ? kRight : kLeft;
            D3PutOn(catalog, cls, d, slot, item->gbid);
        }
        return d;
    };
    using enum d3n::PlayerClass;
    // A two-hander takes both hands, whichever of the two comes last.
    D3Worn d = worn(Crusader, {"CrusaderShield", "Axe2H"});
    CHECK(d.slots[kRight].item != 0);
    CHECK(d.slots[kLeft].item != 0); // but for a Crusader's shield
    d = worn(Barbarian, {"Shield", "Axe2H"});
    CHECK(d.slots[kRight].item != 0);
    CHECK(d.slots[kLeft].item == 0);
    d = worn(Barbarian, {"Axe2H", "Shield"});
    CHECK(d.slots[kRight].item == 0);
    CHECK(d.slots[kLeft].item != 0);
    d = worn(DemonHunter, {"Bow", "Quiver"});
    CHECK(d.slots[kRight].item != 0);
    CHECK(d.slots[kLeft].item != 0);
    CHECK(D3StanceWord(D3StanceOf(catalog, DemonHunter, d)) == "bow");
    // Two one-handers, by the words alone: the right hand and then the left.
    const std::string axe = firstOf("Axe", Barbarian)->name;
    d = D3ParseWords(catalog, Barbarian, axe + "," + axe, nullptr);
    CHECK(d.slots[kRight].item == d.slots[kLeft].item);
    CHECK(D3StanceWord(D3StanceOf(catalog, Barbarian, d)) == "two_weapons");
    CHECK(D3StanceWord(D3StanceOf(catalog, Wizard, d)) == "one_hand");
    d.sheathed = true;
    CHECK(D3StanceOf(catalog, Barbarian, d) == -1);
    d.stance = 5; // one the user chose stays
    CHECK(D3StanceOf(catalog, Barbarian, d) == 5);
}

TEST_CASE("D3 stances: the client's rule", "[d3]") {
    using io::D3Held;
    using enum d3n::PlayerClass;
    const D3Held none, sword{true, 1, "Sword"}, dagger{true, 2, "Dagger"}, fist{true, 15, "FistWeapon"},
        wand{true, 8, "Wand"}, flail{true, 1, "Flail1H"}, greatFlail{true, 25, "Flail2H"}, orb{true, -1, "Orb"},
        shield{true, -1, "CrusaderShield"};
    const auto stance = [](d3n::PlayerClass cls, const D3Held& right, const D3Held& left) {
        return D3StanceWord(io::D3WeaponClassFor(cls, right, left));
    };
    CHECK(io::D3WeaponClassFor(Monk, none, none) == -1);
    CHECK(stance(Monk, fist, fist) == "two_fists");
    CHECK(stance(Monk, sword, fist) == "fist_and_weapon");
    CHECK(stance(Monk, sword, dagger) == "two_weapons");
    CHECK(stance(Wizard, wand, orb) == "wand_orb");
    CHECK(stance(Wizard, none, orb) == "unarmed_orb");
    CHECK(stance(Wizard, dagger, orb) == "one_hand_thrust_orb");
    CHECK(stance(Crusader, flail, shield) == "one_hand_shield");
    CHECK(stance(Crusader, greatFlail, shield) == "flail_shield");
    CHECK(stance(Crusader, none, shield) == "unarmed_shield");
    CHECK(stance(Barbarian, sword, shield) == "one_hand"); // only two classes have the shield's
}
