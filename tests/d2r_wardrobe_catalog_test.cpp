// ============================================================================
// The Diablo II Resurrected wardrobe's catalogue and its outfits
// (tools/editor/features/d2r_wardrobe_catalog.h, d2r_outfit.h): the rules of
// the hands and the words over tables written here, and what
// D2R_WARDROBE_MODE_DESIGN.md §4 measured over the install, without which
// those cases skip.
// ============================================================================

#include "features/d2r_icon_colours.h"
#include "features/d2r_icons.h"
#include "features/d2r_outfit.h"
#include "features/d2r_wardrobe_catalog.h"
#include "io/d2r/d2r_paths.h"
#include "io/file_content_provider.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <map>
#include <set>

using namespace whiteout::flakes;
using Catalog = D2rWardrobeCatalog;

namespace {

enum : i32 { Amazon, Sorceress, Necromancer, Paladin, Barbarian, Druid, Assassin, Warlock };

// ---- Tables of a few rows ----

const std::map<std::string, std::string>& Files() {
    static const std::map<std::string, std::string> files = {
        {"data/global/excel/itemtypes.txt",
         "ItemType\tCode\tEquiv1\tEquiv2\tBodyLoc1\tClass\n"
         "Helm\thelm\t\t\thead\t\nArmor\ttors\t\t\ttors\t\nShield\tshld\t\t\trarm\t\n"
         "Grimoire\tgrim\tshld\t\t\twar\nMelee\tmele\t\t\t\t\nSword\tswor\tmele\t\trarm\t\n"
         "Javelin\tjave\t\t\trarm\t\nPolearm\tpole\tmele\t\trarm\t\nBow\tbow\t\t\trarm\t\n"
         "Claw\th2h\tmele\t\trarm\tass\nPotion\ttpot\t\t\trarm\t\nBelt\tbelt\t\t\tbelt\t\n"},
        {"data/global/excel/armor.txt",
         "name\tcode\tnamestr\tnormcode\tubercode\tultracode\ttype\tTransform\tInvTrans\tTorso\tLegs\trArm\tlArm\trSPad\tlSPad\r\n"
         "Cap\tcap\tcap\tcap\txap\tuap\thelm\t1\t1\t\t\t\t\t\t\r\n"
         "Quilted\tqui\tqui\tqui\txui\tuui\ttors\t2\t8\t0\t0\t0\t0\t0\t0\r\n"
         "Plate\tplt\tplt\tplt\txlt\tult\ttors\t2\t8\t2\t1\t2\t2\t1\t0\r\n"
         "Buckler\tbuc\tbuc\tbuc\txuc\tuuc\tshld\t2\t8\t\t\t\t\t\t\r\n"
         "Book\tgri\tgri\tgri\txri\turi\tgrim\t2\t8\t\t\t\t\t\t\r\n"
         "Sash\tlbl\tlbl\tlbl\tzlb\tulc\tbelt\t2\t8\t\t\t\t\t\t\r\n"},
        {"data/global/excel/weapons.txt",
         "name\ttype\tcode\tnamestr\tnormcode\tubercode\tultracode\twclass\t2handedwclass\t2handed\t1or2handed\tcomponent\tTransform\tInvTrans\n"
         "Short Sword\tswor\tssd\tssd\tssd\t9ss\t7ss\t1hs\t1hs\t\t\t5\t1\t1\n"
         "Two-Handed Sword\tswor\t2hs\t2hs\t2hs\t92h\t72h\t1hs\t2hs\t1\t1\t5\t1\t1\n"
         "Javelin\tjave\tjav\tjav\tjav\t9ja\t7ja\t1ht\t1ht\t\t\t5\t1\t1\n"
         "Bardiche\tpole\tbar\tbar\tbar\t9b7\t7o7\tstf\tstf\t1\t\t5\t1\t1\n"
         "Bow\tbow\tsbw\tsbw\tsbw\t8sb\t6sb\tbow\tbow\t1\t\t6\t1\t1\n"
         "Katar\th2h\tktr\tktr\tktr\t9ar\t7ar\tht1\tht1\t\t\t5\t1\t1\n"
         "Bomb\ttpot\topl\topl\topl\topl\topl\t1ht\t1ht\t\t\t5\t0\t0\n"
         "Elite Sword\tswor\t7ss\t7ss\tssd\t9ss\t7ss\t1hs\t1hs\t\t\t5\t1\t1\n"},
        {"data/global/excel/uniqueitems.txt",
         "index\tspawnable\tcode\tchrtransform\tinvtransform\n"
         "Rixot's Keen\t1\tssd\tlgld\tlgld\nTwin\t0\tssd\t\t\nTwin\t1\t7ss\tcred\tcred\nGold Belt\t1\tlbl\tlgld\tlgld\n"},
        {"data/global/excel/sets.txt", "index\tname\tUIClass\nFirst Set\tFirst Set\tbar\nExpansion\t\t\n"},
        {"data/global/excel/setitems.txt",
         "index\tset\tspawnable\titem\tchrtransform\tinvtransform\n"
         "First Helm\tFirst Set\t1\tcap\tlgld\tlgld\nFirst Blade\tFirst Set\t1\tssd\t\t\n"
         "Second Blade\tFirst Set\t1\tssd\tcred\tcred\nFirst Belt\tFirst Set\t1\tlbl\t\t\n"},
        {"data/hd/items/items.json",
         R"([{"cap":{"asset":"helmet/cap"}},{"qui":{"asset":"armor/quilted"}},{"plt":{"asset":"armor/plate"}},
             {"buc":{"asset":"shield/buckler"}},{"gri":{"asset":"grimoire/book"}},{"lbl":{"asset":"belt/sash"}},
             {"ssd":{"asset":"sword/short"}},{"2hs":{"asset":"sword/two"}},{"jav":{"asset":"javelin/javelin"}},
             {"bar":{"asset":"polearm/bardiche"}},{"sbw":{"asset":"bow/short"}},{"ktr":{"asset":"claw/katar"}},
             {"opl":{"asset":"misc/bomb"}},{"7ss":{"asset":"sword/short"}}])"},
        {"data/hd/items/uniques.json",
         R"([{"rixots_keen":{"normal":"sword/rixot","uber":"sword/rixot","ultra":"sword/rixot"}},
             {"twin":{"normal":"sword/wrong","uber":"sword/wrong","ultra":"sword/twin"}}])"},
        {"data/hd/items/sets.json", R"([{"first_helm":{"normal":"helmet/cap","uber":"helmet/cap","ultra":"helmet/cap"}}])"},
        {"data/local/lng/strings/item-names.json",
         R"([{"Key":"cap","enUS":"Cap","deDE":"[fs]Kappe"},{"Key":"Rixot's Keen","enUS":"Rixot's Keen","deDE":"[ms]Zorn[pl]Zorne"}])"},
        {"data/local/lng/strings/ui.json", R"([{"Key":"Barbarian","enUS":"Barbarian","deDE":"Barbar"}])"},
    };
    return files;
}

std::shared_ptr<const Catalog> Small(std::string_view locale = "enUS") {
    return Catalog::Make(
        [](const std::string& path) -> std::optional<std::vector<u8>> {
            const auto it = Files().find(path);
            return it == Files().end() ? std::nullopt : std::optional(std::vector<u8>(it->second.begin(), it->second.end()));
        },
        locale);
}

D2rWorn Wear(const Catalog& c, i32 cls, std::string_view words, usize issues = 0) {
    std::vector<std::string> said;
    const D2rWorn worn = D2rParseWords(c, cls, words, &said);
    for (const std::string& s : said)
        INFO(s);
    CHECK(said.size() == issues);
    return worn;
}

// ---- The install ----

struct Install {
    io::FileContentProvider reader;
    Catalog::ReadFn read;
    std::shared_ptr<const Catalog> catalog;
};

Install* Open() {
    static std::unique_ptr<Install> install = [] {
        io::FileContentProvider probe;
        const std::string root = probe.GamePath(ProductId::D2r);
        if (root.empty())
            return std::unique_ptr<Install>();
        auto in = std::make_unique<Install>();
        in->reader.SetGame(ProductId::D2r);
        in->reader.SetInstallPath(root);
        in->read = [view = in->reader.ViewStorage(ProductId::D2r).read](const std::string& path) {
            return view(io::D2rCascPath(path));
        };
        in->catalog = Catalog::Make(in->read, "enUS");
        return in;
    }();
    if (!install)
        WARN("no Diablo II Resurrected install: MADE NO CLAIMS");
    return install.get();
}

} // namespace

TEST_CASE("D2R catalogue: a small install's tables", "[d2r]") {
    const auto c = Small("deDE");
    REQUIRE(c->Items().size() == 5 + 7 + 2 + 3);
    CHECK_FALSE(c->Find("lbl"));  // nothing shows of a belt
    CHECK_FALSE(c->Find("opl"));  // nor is a bomb something to dress in
    CHECK(c->Find("cap")->name == "Kappe");
    CHECK(c->ClassName(Barbarian) == "Barbar");
    CHECK(c->ClassName(Druid) == "Druid"); // no text of its own
    const Catalog::Item* keen = c->Find("zorn");
    REQUIRE(keen);
    CHECK(keen->key == "Rixot's Keen");
    CHECK(keen->asset == "weapon/sword/rixot");
    CHECK(keen->colour == 15);
    CHECK(c->Items()[keen->plain].key == "ssd");
    // Of two rows of one name, the one that drops; of its models, its base's.
    CHECK(c->Find("Twin")->asset == "weapon/sword/twin");
    CHECK(c->Find("PLT")->weights == std::array<u8, 6>{2, 1, 2, 2, 1, 0});
    // The plain sword and its elite look alike, and the set's first blade too.
    const auto looks = c->Looks(Sorceress, D2rPlace::Right);
    const i32 sword = c->LookOf(looks, *c->Find("7ss"));
    REQUIRE(sword >= 0);
    CHECK(looks[static_cast<usize>(sword)].item == c->IndexOf(*c->Find("ssd")));
    CHECK(looks[static_cast<usize>(sword)].also.size() == 2);
    REQUIRE(c->Sets().size() == 1);
    CHECK(c->Sets()[0].items.size() == 3);
    CHECK(c->SetFor(c->Sets()[0], Barbarian));
    CHECK_FALSE(c->SetFor(c->Sets()[0], Amazon));
}

TEST_CASE("D2R outfits: hands, stances and words", "[d2r]") {
    const auto c = Small();
    const auto stance = [&](i32 cls, std::string_view words) { return D2rStanceOf(*c, cls, Wear(*c, cls, words)); };
    const auto left = [&](i32 cls, std::string_view words) { return Wear(*c, cls, words).slots[3].item; };

    CHECK(stance(Paladin, "") == "hth");
    CHECK(stance(Paladin, "ssd,buc") == "1hs");
    CHECK(left(Paladin, "ssd,buc") == "buc");
    // What needs both hands puts the shield away, and the shield it.
    CHECK(left(Paladin, "buc,bar") == "");
    CHECK(stance(Paladin, "bar") == "stf");
    CHECK(Wear(*c, Paladin, "bar,buc").slots[2].item == "");
    CHECK(left(Paladin, "buc,2hs") == "");
    CHECK(stance(Paladin, "2hs") == "2hs");
    // A Barbarian swings the same sword in one hand when the other is taken.
    CHECK(stance(Barbarian, "2hs") == "2hs");
    CHECK(left(Barbarian, "buc,2hs") == "buc");
    CHECK(stance(Barbarian, "buc,2hs") == "1hs");
    CHECK(stance(Barbarian, "2hs,2hs") == "1ss");
    CHECK(stance(Barbarian, "righthand:ssd,lefthand:jav") == "1js");
    CHECK(stance(Barbarian, "righthand:jav,lefthand:jav") == "1jt");
    CHECK(stance(Barbarian, "righthand:jav,lefthand:ssd") == "1st");
    CHECK(left(Barbarian, "ssd,ssd,bar") == "");
    // Two claws, and nothing else beside one.
    CHECK(stance(Assassin, "ktr,ktr") == "ht2");
    CHECK(stance(Assassin, "ktr") == "ht1");
    CHECK(Wear(*c, Assassin, "ssd,lefthand:ktr").slots[2].item == "");
    Wear(*c, Paladin, "lefthand:ssd", 1);
    Wear(*c, Paladin, "ktr", 1);
    // A Warlock reads on beside a polearm, in the stance for both hands.
    CHECK(left(Warlock, "gri,bar") == "gri");
    CHECK(stance(Warlock, "gri,bar") == "stf");
    CHECK(left(Warlock, "buc,bar") == "");
    CHECK(left(Warlock, "gri,sbw") == "");

    // A set with two weapons, one for each hand of who holds two.
    const D2rWorn set = Wear(*c, Barbarian, "buc,set:First Set");
    CHECK(set.slots[0].item == "First Helm");
    CHECK(set.slots[2].item == "First Blade");
    CHECK(set.slots[3].item == "Second Blade");
    CHECK(Wear(*c, Paladin, "set:first set").slots[3].item == "");

    // What the character is told.
    const io::D2rOutfit bow = D2rOutfitOf(*c, Amazon, Wear(*c, Amazon, "sbw,plt,body_dye:cred"));
    CHECK(bow.items.at(6) == "data/hd/items/weapon/bow/short.json");
    CHECK_FALSE(bow.items.contains(5));
    CHECK(bow.parts.at("torso") == "hvy");
    CHECK(bow.parts.at("legs") == "med");
    CHECK(bow.parts.at("special2") == "lit");
    CHECK(bow.tints.at(1) == io::D2rTint{2, 9});
    CHECK(bow.weaponClass == "bow");
    const io::D2rOutfit gold = D2rOutfitOf(*c, Paladin, Wear(*c, Paladin, "Rixot's Keen,buc,travel,stance:hth"));
    CHECK(gold.tints.at(5) == io::D2rTint{1, 15});
    CHECK_FALSE(gold.tints.contains(7));
    CHECK(gold.items.at(7) == "data/hd/items/armor/shield/buckler.json");
    CHECK(gold.weaponClass == "hth");
    CHECK(gold.travels);

    // There and back.
    const D2rWorn all = Wear(*c, Barbarian, "cap,plt,Twin,buc,dye:lgld,righthand_dye:none,stance:1hs,travel");
    CHECK(all.slots[2].colour == 15);
    CHECK(D2rParseWords(*c, Barbarian, D2rWords(all)) == all);
    CHECK(D2rWords(all).starts_with("head:cap,head_dye:lgld,body:plt,"));
    Wear(*c, Barbarian, "nothing,dye:mauve,tail:cap,head:plt,set:none", 5);
}

TEST_CASE("D2R catalogue: what each class and place offers", "[d2r][install]") {
    Install* in = Open();
    if (!in)
        return;
    const Catalog& c = *in->catalog;
    std::map<Catalog::Kind, usize> kinds;
    std::set<std::string> assets, bodies;
    for (const Catalog::Item& item : c.Items()) {
        ++kinds[item.kind];
        CHECK_FALSE(item.name.empty());
        if (item.sort == Catalog::Sort::Armour)
            bodies.insert(std::string(item.weights.begin(), item.weights.end()));
        else
            assets.insert(item.asset);
    }
    std::printf("[d2r-catalogue] %zu items: %zu plain, %zu unique, %zu of sets\n", c.Items().size(),
                kinds[Catalog::Kind::Plain], kinds[Catalog::Kind::Unique], kinds[Catalog::Kind::Set]);
    CHECK(bodies.size() == 15);
    for (const std::string& asset : assets)
        if (!in->read("data/hd/items/" + asset + ".json"))
            FAIL_CHECK("no unit file: " + asset);
    for (usize cls = 0; cls < Catalog::kClasses; ++cls) {
        const auto n = [&](D2rPlace p) { return c.Looks(static_cast<i32>(cls), p).size(); };
        const usize head = n(D2rPlace::Head), body = n(D2rPlace::Body), right = n(D2rPlace::Right),
                    left = n(D2rPlace::Left);
        const usize sets = static_cast<usize>(std::count_if(c.Sets().begin(), c.Sets().end(), [&](const Catalog::Set& s) {
            return c.SetFor(s, static_cast<i32>(cls));
        }));
        std::printf("[d2r-catalogue] %-12s head %zu, body %zu, right %zu, left %zu, sets %zu\n",
                    c.ClassName(static_cast<i32>(cls)).c_str(), head, body, right, left, sets);
        CHECK(head >= 53);
        CHECK(body == 61);
        CHECK(right >= 280);
        CHECK(left >= 36);
        CHECK(sets >= 10);
    }
    CHECK(c.Sets().size() == 35);
    REQUIRE(c.Colours());

    // Icons: each decodes.
    const auto colours = D2rIconColours::Make(in->read);
    REQUIRE(colours);
    usize none = 0, coloured = 0;
    for (const Catalog::Item& item : c.Items()) {
        if (item.kind == Catalog::Kind::Plain && c.IndexOf(item) % 7 != 0)
            continue;
        const u32 handle = c.IconOf(item);
        const std::vector<IconImage> cut = CutD2rIcons(c, colours.get(), in->read, std::span(&handle, 1), 48);
        REQUIRE(cut.size() == 1);
        if (cut[0].width == 0)
            std::printf("[d2r-catalogue] no icon: %s (%s)\n", item.key.c_str(), item.asset.c_str()), ++none;
        coloured += item.iconColour >= 0;
    }
    CHECK(none == 0);
    CHECK(coloured > 100);

    // The settings as the file has them: a class's window, an icon's own, and
    // the one shift of a weapon that is not its colour's.
    CHECK(colours->WindowOf("no/icon", 5).saturation.reach == 0.175f);
    CHECK(colours->WindowOf("no/icon", 1).hue.reach == 0.0f);
    CHECK(colours->WindowOf("armor/armor/breast_plate", 8).value.middle == 0.425f);
    CHECK(colours->ShiftOf("weapon/bow/whichwild_string", 4).hsv[2] == 1.01f);
    CHECK(colours->ShiftOf("weapon/bow/short_bow", 4).hsv[2] == 0.6f);
}

TEST_CASE("d2r icon colours: what the interface's shader does", "[d2r]") {
    using Colours = D2rIconColours;
    const Colours::Window all{{0.0f, 0.501f}, {0.0f, 0.501f}, {0.0f, 0.501f}};
    const auto near = [](const std::array<f32, 3>& a, const std::array<f32, 3>& b) {
        for (usize i = 0; i < 3; ++i)
            CHECK(std::abs(a[i] - b[i]) < 1e-4f);
    };
    // No window reaches nothing; one goes round from 1 to 0.
    near(Colours::Coloured({0.8f, 0.4f, 0.2f}, {}, {{0.5f, 0, 0}, {}}), {0.8f, 0.4f, 0.2f});
    near(Colours::Coloured({0.8f, 0.4f, 0.5f}, {{0.0f, 0.1f}, all.saturation, all.value}, {{0, 0, -0.5f}, {}}),
         {0.4f, 0.2f, 0.25f});
    near(Colours::Coloured({0.2f, 0.4f, 0.8f}, {{0.0f, 0.1f}, all.saturation, all.value}, {{0, 0, -0.5f}, {}}),
         {0.2f, 0.4f, 0.8f});
    // A third of the way round, then half as grey.
    near(Colours::Coloured({0.8f, 0.4f, 0.4f}, all, {{1.0f / 3.0f, 0, 0}, {}}), {0.4f, 0.8f, 0.4f});
    near(Colours::Coloured({0.8f, 0.4f, 0.4f}, all, {{0, -0.5f, 0}, {}}), {0.8f, 0.6f, 0.6f});
    // All of a tint takes the other colours out; in light, not as stored.
    near(Colours::Coloured({0.8f, 0.8f, 0.8f}, all, {{}, {1.0f, 0.0f, 0.0f, 1.0f}}), {0.8f, 0.0f, 0.0f});
    CHECK(Colours::Coloured({1.0f, 1.0f, 1.0f}, all, {{}, {1.0f, 0.0f, 0.0f, 0.5f}})[1] > 0.7f);

    CHECK(StrictD2rJson("{ // no\n \"a//b\": [ 1, 2, ], /* , */ }") == "{  \"a//b\": [ 1, 2]}");
}
