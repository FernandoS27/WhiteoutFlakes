// ============================================================================
// The World of Warcraft wardrobe's catalogue and its outfit words
// (tools/editor/features/wow_wardrobe_catalog.h, wow_outfit.h). What the hands
// may hold together, and what a set takes along, over tables made by hand; the
// lists, the words and the game's own outfit text over the install, where one
// is (WOW_WARDROBE_MODE_DESIGN.md §4).
// ============================================================================

#include "features/wow_outfit.h"
#include "features/wow_rows.h"
#include "features/wow_wardrobe_catalog.h"
#include "io/file_content_provider.h"
#include "io/storage/install_builds.h"
#include "io/wow/character_appearance.h"
#include "io/wow/chr_customization_table.h"
#include "localization.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace whiteout::flakes;
using whiteout::u32;
using whiteout::u8;
using whiteout::i32;
namespace wow = io::wow;
using Catalog = WowWardrobeCatalog;

namespace {

constexpr u32 kWarrior = 1, kDruid = 11;
constexpr i32 kShoulders = 1, kShirt = 2, kChest = 3, kTabard = 10;

/// An item a number, its look and its wearer the same.
std::shared_ptr<const Catalog> ByHand() {
    wow::ItemCatalogue items;
    const auto add = [&](u32 id, const char* name, u8 kind, u8 subclass, u8 inventory, u8 type) {
        wow::CatalogueItem item;
        item.id = id;
        item.name = items.Pool(name);
        item.kind = kind;
        item.subclass = subclass;
        item.inventoryType = inventory;
        item.quality = 3;
        item.expansion = 0;
        item.named = true;
        items.items.push_back(item);
        items.wearers.push_back({.id = id, .appearance = id, .item = static_cast<u32>(items.items.size() - 1)});
        items.looks.push_back({.id = id, .display = id, .icon = id, .type = type});
    };
    add(1, "Sword", wow::kItemWeapon, 7, 13, 11);
    add(2, "Great Axe", wow::kItemWeapon, 1, 17, 11);
    add(3, "Staff", wow::kItemWeapon, 10, 17, 11);
    add(4, "Bow", wow::kItemWeapon, 2, 15, 12);
    add(5, "Shield", wow::kItemArmour, wow::kShieldSubclass, 14, 13);
    add(10, "Shoulders", wow::kItemArmour, 4, 3, 1);
    add(11, "Chest", wow::kItemArmour, 4, 5, 3);
    add(12, "Tabard", wow::kItemArmour, 0, 19, 10);
    add(13, "Shirt, Plain", wow::kItemArmour, 0, 4, 2);
    wow::ItemSet set;
    set.id = 7;
    set.name = "A Set";
    set.pieces = {10, 11, 1};
    items.sets.push_back(set);
    items.Index();
    return Catalog::Make(std::move(items), std::make_shared<wow::EquipmentTables>(), {});
}

struct Install {
    std::shared_ptr<const Catalog> catalog;
    wow::ChrCustomizationTable bodies;
};

Install* Open() {
    static const std::unique_ptr<Install> install = [] {
        io::FileContentProvider provider;
        const std::string root = provider.GamePath(ProductId::Wow);
        if (root.empty())
            return std::unique_ptr<Install>();
        provider.SetGame(ProductId::Wow);
        provider.SetInstallPath(root);
        auto in = std::make_unique<Install>();
        in->catalog = Catalog::Read(provider, nullptr);
        in->bodies.Load(provider);
        return in;
    }();
    if (!install || !install->catalog)
        WARN("no World of Warcraft install: MADE NO CLAIMS");
    return install && install->catalog ? install.get() : nullptr;
}

/// Something worn in every place, from any class's things.
WowWorn AnyOutfit(const Catalog& catalog, std::mt19937& random) {
    WowWorn worn;
    worn.classId = 1 + random() % 13;
    for (i32 place = 0; place < static_cast<i32>(kWowPlaces); ++place) {
        const auto shapes = catalog.Shapes({.place = place, .classId = worn.classId, .everyClass = true});
        if (shapes.empty() || random() % 5 == 0)
            continue;
        const auto& versions = shapes[random() % shapes.size()].versions;
        WowPutOn(catalog, worn, place, versions[random() % versions.size()]);
    }
    for (u32& enchant : worn.enchants)
        if (const auto& all = catalog.Enchants(); !all.empty() && random() % 2 == 0)
            enchant = catalog.All().enchants[all[random() % all.size()]].enchantment;
    return worn;
}

} // namespace

TEST_CASE("what the two hands hold together", "[wow][wardrobe]") {
    const auto catalog = ByHand();
    REQUIRE(catalog);
    WowWorn worn;
    worn.classId = kDruid;
    WowPutOn(*catalog, worn, kWowMainHand, 1);
    WowPutOn(*catalog, worn, kWowOffHand, 5);
    CHECK(worn.items[kWowMainHand] == 1);
    CHECK(worn.items[kWowOffHand] == 5);
    WowPutOn(*catalog, worn, kWowMainHand, 3);
    CHECK(worn.items[kWowOffHand] == 0);
    WowPutOn(*catalog, worn, kWowOffHand, 5);
    CHECK(worn.items[kWowMainHand] == 0);

    // A warrior holds a two-handed axe in one, though not a staff.
    worn = {};
    worn.classId = kWarrior;
    WowPutOn(*catalog, worn, kWowMainHand, 2);
    WowPutOn(*catalog, worn, kWowOffHand, 2);
    CHECK(worn.items[kWowMainHand] == 2);
    CHECK(worn.items[kWowOffHand] == 2);
    WowPutOn(*catalog, worn, kWowMainHand, 3);
    CHECK(worn.items[kWowOffHand] == 0);
}

TEST_CASE("a bow is the main hand's and held in the left", "[wow][wardrobe]") {
    const auto catalog = ByHand();
    WowWorn worn;
    worn.classId = 3;
    WowPutOn(*catalog, worn, kWowMainHand, 4);
    CHECK(WowHeldAt(*catalog, worn, kWowMainHand) == 1);
    const wow::CharacterOutfit bow = WowOutfitOf(*catalog, worn);
    CHECK(bow.held[0].display == 0);
    CHECK(bow.held[1].display == 4);
    CHECK(bow.held[1].grip == 2);

    WowPutOn(*catalog, worn, kWowMainHand, 1);
    WowPutOn(*catalog, worn, kWowOffHand, 5);
    const wow::CharacterOutfit shield = WowOutfitOf(*catalog, worn);
    CHECK(shield.held[0].grip == 1);
    CHECK(shield.held[1].grip == 0);
}

TEST_CASE("a set leaves the weapons, the shirt and the tabard, or takes them", "[wow][wardrobe]") {
    const auto catalog = ByHand();
    WowWorn before;
    before.classId = kWarrior;
    WowPutOn(*catalog, before, kWowMainHand, 2);
    WowPutOn(*catalog, before, kTabard, 12);
    WowPutOn(*catalog, before, kShirt, 13);
    before.items[kWowLeftShoulder] = 10;

    WowWorn kept = before;
    WowPutOn(*catalog, kept, catalog->All().sets.front(), /*leaveOthers=*/true);
    CHECK(kept.items[kShoulders] == 10);
    CHECK(kept.items[kChest] == 11);
    CHECK(kept.items[kWowLeftShoulder] == 0);
    CHECK(kept.items[kWowMainHand] == 2);
    CHECK(kept.items[kTabard] == 12);
    CHECK(kept.items[kShirt] == 13);

    WowWorn whole = before;
    WowPutOn(*catalog, whole, catalog->All().sets.front(), /*leaveOthers=*/false);
    CHECK(whole.items[kWowMainHand] == 1);
    CHECK(whole.items[kTabard] == 0);
    CHECK(whole.items[kShirt] == 0);
}

TEST_CASE("words name an item by number, by item or by name", "[wow][wardrobe]") {
    const auto catalog = ByHand();
    std::vector<std::string> issues;
    const WowWorn worn =
        WowParseWords(*catalog, "chest:i11, mainhand:great axe,shirt:Shirt Plain, tabard:12,sheathed,sheathe:side", {},
                      &issues, {});
    CHECK(issues.empty());
    CHECK(worn.items[kChest] == 11);
    CHECK(worn.items[kWowMainHand] == 2);
    CHECK(worn.items[kShirt] == 13);
    CHECK(worn.items[kTabard] == 12);
    CHECK(worn.sheathed);
    CHECK(worn.sheathe == 2);

    WowParseWords(*catalog, "chest:12,head:nothing such,gloves:1", {}, &issues, {});
    CHECK(issues.size() == 3);
    CHECK(WowParseWords(*catalog, "bare", {}, nullptr, worn).items == WowWorn{}.items);
}

TEST_CASE("the game's own outfit text", "[wow][wardrobe]") {
    const auto catalog = ByHand();
    WowWorn worn;
    worn.classId = kWarrior;
    WowPutOn(*catalog, worn, kShoulders, 10);
    WowPutOn(*catalog, worn, kChest, 11);
    WowPutOn(*catalog, worn, kWowMainHand, 1);
    CHECK(WowGameText(*catalog, worn) == "/customset v1 0,10,0,0,11,0,0,0,0,0,0,0,1,-1,0,0,0");

    WowWorn read;
    read.classId = kWarrior;
    std::vector<std::string> issues;
    CHECK(WowReadGameText(*catalog, "look: /customset v1 0,10,0,0,11,0,0,0,0,0,0,0,1,-1,0,5,0 there", read, &issues));
    CHECK(issues.empty());
    CHECK(read.items[kChest] == 11);
    CHECK(read.items[kWowOffHand] == 5);
    CHECK_FALSE(WowReadGameText(*catalog, "/customset v1 1,2,3", read, nullptr));
    CHECK_FALSE(WowReadGameText(*catalog, "hello", read, nullptr));
}

TEST_CASE("the install's lists hold what they should", "[wow][wardrobe][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    for (i32 place = 0; place < static_cast<i32>(kWowPlaces); ++place) {
        const auto shapes = catalog.Shapes({.place = place, .classId = kWarrior, .everyClass = true});
        usize looks = 0, astray = 0;
        std::set<u32> seen;
        for (const Catalog::Shape& shape : shapes)
            for (const u32 version : shape.versions) {
                const Catalog::Wearer* w = catalog.All().Wearer(version);
                REQUIRE(w);
                ++looks;
                astray += !catalog.GoesOn(*w, place, kWarrior) && !IsWowHand(place);
                CHECK(seen.insert(w->appearance).second);
            }
        std::printf("[wow-wardrobe] %-10s %5zu cells, %5zu looks\n", std::string(kWowGlyphs[static_cast<usize>(place)]).c_str(),
                    shapes.size(), looks);
        CHECK(looks > 90);
        CHECK(astray == 0);
    }
    CHECK(catalog.Sets(0, -1, true, "").size() > 1000);
    CHECK(catalog.Enchants().size() >= 50);
    // An icon is a picture's file, not the number of another field.
    const auto noFile = [](const auto& row) { return row.icon != 0 && row.icon < 100000; };
    CHECK(std::none_of(catalog.All().looks.begin(), catalog.All().looks.end(), noFile));
    CHECK(std::none_of(catalog.All().enchants.begin(), catalog.All().enchants.end(), noFile));
    CHECK(catalog.Roster().classes.size() == 13);
    usize empty = 0;
    for (const wow::ItemSet& set : catalog.All().sets) {
        const auto pieces = catalog.Pieces(set);
        empty += !set.pieces.empty() && std::all_of(pieces.begin(), pieces.end(), [](u32 p) { return p == 0; });
    }
    CHECK(empty * 50 < catalog.All().sets.size());
}

// Its tables have the names and the numbers of today's and some other fields.
TEST_CASE("a Classic install's characters and items", "[wow][wardrobe][install]") {
    io::FileContentProvider provider;
    const std::string root = provider.GamePath(ProductId::Wow);
    const auto builds = root.empty() ? std::vector<io::InstallBuild>() : io::OpenableBuilds(root);
    const auto classic =
        std::find_if(builds.begin(), builds.end(), [](const io::InstallBuild& build) {
            return build.product.starts_with("wow_classic");
        });
    if (classic == builds.end()) {
        SKIP("no World of Warcraft Classic install");
    }
    provider.SetGame(ProductId::Wow);
    provider.SetInstallPath(root);
    provider.SetCascProductCode(classic->product);

    wow::ChrCustomizationTable bodies;
    REQUIRE(bodies.Load(provider));
    for (u32 race = 1; race <= 8; race++) {
        for (u32 sex = 0; sex < 2; sex++) {
            INFO("race " << race << ", body " << sex + 1);
            const wow::ChrModelInfo* body = bodies.ModelForRace(race, sex);
            REQUIRE(body);
            CHECK(body->options.size() >= 5);
            usize pictures = 0, missing = 0;
            for (const auto& option : body->options) {
                CHECK_FALSE(option.name.empty());
                CHECK(option.choices.size() > 1);
                REQUIRE(!option.choices.empty());
                for (const auto& element : bodies.Elements(option.choices.front().id)) {
                    if (const u32 file = bodies.TextureFileFor(element.materialResourcesId);
                        file != 0) {
                        pictures++;
                        missing += !provider.ReadFile(io::ContentRef::FromFileId(file));
                    }
                }
            }
            CHECK(pictures > 0);
            CHECK(missing == 0);
        }
    }

    const auto catalog = Catalog::Read(provider, nullptr);
    REQUIRE(catalog);
    const wow::CharacterRoster& roster = catalog->Roster();
    CHECK(roster.classes.size() >= 9);
    CHECK(roster.races.size() >= 8);
    for (const wow::RosterRace& race : roster.races) {
        if (race.id > 8) {
            continue;
        }
        INFO(race.name << ' ' << race.file);
        CHECK_FALSE(race.name.empty());
        CHECK(roster.Portrait(race.file, 0).file != 0);
    }
    for (i32 place = 0; place <= kWowOffHand; place++) {
        CHECK(catalog->GlyphOf(kWowGlyphs[static_cast<usize>(place)]) != 0);
    }
    for (const i32 place : {0, kShoulders, kChest}) {
        CHECK(catalog->Shapes({.place = place, .classId = kWarrior}).size() > 50);
    }
    CHECK(catalog->Sets(0, -1, true, "").size() > 100);
    const auto noFile = [](const auto& row) { return row.icon != 0 && row.icon < 100000; };
    CHECK(std::none_of(catalog->All().looks.begin(), catalog->All().looks.end(), noFile));
}

TEST_CASE("an outfit comes back from its words and from the game's text", "[wow][wardrobe][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& catalog = *in->catalog;
    std::mt19937 random(12);
    for (int turn = 0; turn < 60; ++turn) {
        WowWorn worn = AnyOutfit(catalog, random);
        const u32 race = 1 + random() % 11 == 9 ? 1 : 1 + random() % 8;
        const wow::ChrModelInfo* body = in->bodies.ModelForRace(race, turn % 2);
        REQUIRE(body);
        for (const auto& option : body->options)
            if (!option.choices.empty())
                WowChoose(worn, *body, option, option.choices[random() % option.choices.size()].id);
        const WowWho who{.race = race, .sex = static_cast<u32>(turn % 2)};
        const std::string words = WowWords(catalog, who, worn, {body});
        INFO(words);
        std::vector<std::string> issues;
        CHECK(WowWhoOf(catalog, words, &issues, {}) == who);
        const WowWorn back = WowParseWords(catalog, words, {body}, &issues, {});
        CHECK(issues.empty());
        CHECK(back == worn);

        WowWorn game;
        game.classId = worn.classId;
        CHECK(WowReadGameText(catalog, WowGameText(catalog, worn), game, &issues));
        CHECK(issues.empty());
        CHECK(game.items == worn.items);
        CHECK(game.enchants == worn.enchants);
    }
}

TEST_CASE("a druid's animals", "[wow][wardrobe][install]") {
    Install* in = Open();
    if (!in)
        return;
    i18n::Localizer::instance().load(WDX_LANG_DIR);
    const Catalog& catalog = *in->catalog;
    const wow::RosterRace* elf = catalog.Roster().Race(4);
    REQUIRE(elf);
    const wow::ChrModelInfo* body = in->bodies.ModelForRace(elf->id, 0);
    REQUIRE(body);
    CHECK(WowForms(catalog, in->bodies, *elf, 0, kWarrior).empty());
    const auto forms = WowForms(catalog, in->bodies, *elf, 0, kWowDruid);
    CHECK(forms.size() == 8);
    // Night Elf, Tauren, Troll, Worgen, Highmountain, Zandalari, Kul Tiran, Haranir.
    constexpr u32 kHaranir = 86;
    for (const u32 raceId : {4u, 6u, 8u, 22u, 28u, 31u, 32u, kHaranir}) {
        const wow::RosterRace* race = catalog.Roster().Race(raceId);
        REQUIRE(race);
        INFO(race->name);
        WowWorn worn;
        worn.classId = kWowDruid;
        for (const auto& row : WowForms(catalog, in->bodies, *race, 0, kWowDruid)) {
            const u32 form = WowFormOf(row.word);
            if (form == 0)
                continue;
            INFO(row.word);
            CHECK(!row.name.empty());
            const wow::ChrModelInfo* animal = in->bodies.ModelForForm(form);
            REQUIRE(animal);
            const auto options = WowFormOptions(catalog.Roster(), *animal, form, worn, race->bit);
            // One treant is all most of them have.
            CHECK((!options.empty() || row.word == "treant"));
            if (options.empty())
                continue;
            const auto& looks = options.front();
            CHECK(looks.now >= 0);
            std::set<std::string> names;
            std::set<u32> displays;
            usize own = 0;
            for (const auto& cell : looks.choices) {
                INFO(cell.name);
                CHECK(names.insert(cell.name).second);
                WowWorn as = worn;
                for (const auto& option : animal->options)
                    if (option.id == looks.id)
                        WowChoose(as, *animal, option, static_cast<u32>(cell.id), race->bit);
                const auto shown = wow::ShownChoices(*animal, as.choices, as.classId, race->bit);
                CHECK(std::find(shown.begin(), shown.end(), static_cast<u32>(cell.id)) != shown.end());
                const wow::CreatureLook* creature = wow::CreatureLookOf(in->bodies, shown);
                if (!creature) {
                    // Its own model, and the only look with something more to choose.
                    ++own;
                    CHECK(WowFormOptions(catalog.Roster(), *animal, form, as, race->bit).size() > 1);
                    continue;
                }
                CHECK(creature->modelFileId != 0);
                CHECK(displays.insert(creature->displayId).second);
            }
            // That model is a Haranir's, but for the moonkin.
            CHECK(own == (raceId == kHaranir || row.word == "moonkin" ? 1 : 0));
            std::printf("[wow-wardrobe] %-20s %-8s %2zu looks, first: %s\n", race->name.c_str(), row.word.c_str(),
                        looks.choices.size(), looks.choices[static_cast<usize>(std::max(looks.now, 0))].name.c_str());
        }
    }

    // By words, and a bear keeps its look while the druid wears something else.
    const WowBodies bodies{body, in->bodies.ModelForForm(WowFormOf("bear")), elf->bit};
    const WowWho who{.race = elf->id, .sex = 0, .form = "bear"};
    std::vector<std::string> issues;
    const std::string words = "race:nightelf,body:1,form:bear,class:druid,option901:10058";
    CHECK(WowWhoOf(catalog, words, &issues, {}) == who);
    const WowWorn bear = WowParseWords(catalog, words, bodies, &issues, {});
    CHECK(issues.empty());
    CHECK(WowWords(catalog, who, bear, bodies) == words);
    const wow::ChrModelInfo* troll = in->bodies.ModelForRace(8, 0);
    REQUIRE(troll);
    CHECK(WowCarriedOver(bear, *body, *troll, -1).choices == bear.choices);
}

TEST_CASE("an upright Orc is another model", "[wow][wardrobe][install]") {
    Install* in = Open();
    if (!in)
        return;
    const wow::ChrCustomizationTable& bodies = in->bodies;
    // An Orc and a Mag'har, who share both files.
    std::set<u32> files;
    for (const u32 raceId : {2u, 36u}) {
        INFO("race " << raceId);
        const wow::ChrModelInfo* body = bodies.ModelForRace(raceId, 0);
        REQUIRE(body);
        const auto posture = std::find_if(body->options.begin(), body->options.end(), [&](const auto& option) {
            return std::any_of(option.choices.begin(), option.choices.end(), [&](const auto& c) {
                return wow::BodyFileOf(bodies, *body, std::vector<u32>{c.id}) != body->modelFileId;
            });
        });
        REQUIRE(posture != body->options.end());
        REQUIRE(posture->choices.size() == 2);
        for (const auto& c : posture->choices) {
            const u32 file = wow::BodyFileOf(bodies, *body, std::vector<u32>{c.id});
            files.insert(file);
            REQUIRE(bodies.ModelForFile(file));
            CHECK(bodies.ModelForFile(file)->sex == 0);
            // Whatever was chosen, the model in the tab says how it stands.
            for (const auto& made : posture->choices) {
                const auto now = wow::ChoicesOnFile(bodies, *body, std::vector<u32>{made.id}, file);
                const auto shown = wow::ShownChoices(*body, now, kWarrior, -1);
                CHECK(std::find(shown.begin(), shown.end(), c.id) != shown.end());
                CHECK(wow::BodyFileOf(bodies, *body, shown) == file);
            }
        }
    }
    CHECK(files.size() == 2);
}

TEST_CASE("the panel offers what the game allows", "[wow][wardrobe][install]") {
    Install* in = Open();
    if (!in)
        return;
    const wow::CharacterRoster& roster = in->catalog->Roster();
    std::mt19937 random(5);
    usize options = 0;
    for (const wow::RosterRace& race : roster.races)
        for (const u32 sex : {0u, 1u}) {
            const wow::ChrModelInfo* body = race.playable ? in->bodies.ModelForRace(race.id, sex) : nullptr;
            if (!body)
                continue;
            for (const wow::CompositeLayer& layer : body->layers) {
                INFO(race.name << ' ' << sex << " layer " << layer.layer);
                // The lowest of the skin's is laid down whole, under all else.
                if (layer.textureType == 1 && layer.layer == 0)
                    CHECK(layer.mode == wow::PasteMode::Copy);
                CHECK(static_cast<int>(layer.mode) != 0);
            }
            for (const wow::RosterClass& cls : roster.classes) {
                INFO(race.name << ' ' << sex << ' ' << cls.name);
                WowWorn worn;
                worn.classId = cls.id;
                WowRollBody(worn, *body, race.bit, random);
                const auto shown = wow::ShownChoices(*body, worn.choices, worn.classId, race.bit);
                for (const u32 made : worn.choices)
                    CHECK(std::find(shown.begin(), shown.end(), made) != shown.end());
                for (const auto& row : WowBodyOptions(roster, *body, worn, race.bit)) {
                    INFO(row.name);
                    ++options;
                    REQUIRE(row.now >= 0);
                    CHECK(row.choices.size() > 1);
                    // Any of them can be picked, and shows.
                    WowWorn as = worn;
                    const i32 pick = row.choices[random() % row.choices.size()].id;
                    for (const auto& option : body->options)
                        if (option.id == row.id)
                            WowChoose(as, *body, option, static_cast<u32>(pick), race.bit);
                    const auto then = wow::ShownChoices(*body, as.choices, as.classId, race.bit);
                    CHECK(std::find(then.begin(), then.end(), static_cast<u32>(pick)) != then.end());
                }
            }
        }
    CHECK(options > 1000);

    // A death knight's eyes are of one colour, and nobody else's of that.
    const auto eyes = [&](u32 classId) {
        const wow::ChrModelInfo* human = in->bodies.ModelForRace(1, 0);
        WowWorn worn;
        worn.classId = classId;
        for (const auto& row : WowBodyOptions(roster, *human, worn, 0))
            if (row.id == 463)
                return row.choices.size();
        return usize{0};
    };
    CHECK(eyes(6) == 0);
    CHECK(eyes(1) > 10);
}
