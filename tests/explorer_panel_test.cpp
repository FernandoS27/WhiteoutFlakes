// ============================================================================
// The Storage Explorer's panel, as far as it needs no window: the texts a host
// without catalogs draws are English's, and the tree view's rows are the folders
// that are open, whatever list comes next.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "explorer_cards.h"
#include "explorer_outline.h"
#include "explorer_text.h"
#include "io/smart/smart_view.h"
#include "io/smart/smart_view_builder.h"
#include "io/smart/smart_words.h"
#include "io/storage_browser.h"

#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
using namespace whiteout::flakes::tools;

namespace {

StorageListPtr ListOf(const std::vector<std::pair<std::string, u64>>& files, const char* build = "1.0",
                      const StorageList* before = nullptr, ProductId product = ProductId::Sc2) {
    StorageListBuilder builder;
    for (const auto& [path, key] : files)
        builder.Add(path, path, BrowseTypeOfFile(path), true, key);
    StorageInfo info;
    info.product = product;
    info.kind = StorageKind::Casc;
    info.root = "C:/made/up";
    info.build = build;
    return builder.Finish(std::move(info), before);
}

std::vector<std::string> RowsOf(const ExplorerOutline& outline, const StorageBrowser& browser) {
    std::vector<std::string> out;
    for (const OutlineRow& row : outline.Rows()) {
        const std::string path = row.kind == OutlineRow::Kind::Folder
                                     ? browser.View().PathOf(row.id) + (row.open ? " -" : " +")
                                 : row.kind == OutlineRow::Kind::Heading
                                     ? "= " + std::string(browser.View().Heading(row.id))
                                     : browser.List()->PathOf(browser.View().FileOf(row.item));
        out.push_back(std::string(row.depth, ' ') + path);
    }
    return out;
}

} // namespace

TEST_CASE("The panel's own English is the catalog's", "[explorer]") {
    std::ifstream in(std::string(WDX_LANG_DIR) + "/en.ini", std::ios::binary);
    REQUIRE(in.is_open());
    std::map<std::string, std::string> catalog;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (const auto cut = line.find('='); cut != std::string::npos)
            catalog.emplace(line.substr(0, cut), line.substr(cut + 1));
    }
    for (const ExplorerTextRow& row : ExplorerTextRows()) {
        INFO(row.key);
        CHECK(catalog[row.key] == row.english);
    }
    for (const SmartWordRow& row : SmartWordRows()) {
        INFO(row.key);
        CHECK(catalog[row.key] == row.english);
    }
    for (const SmartNameRow& row : SmartNameRows()) {
        INFO(row.key);
        CHECK(catalog[row.key] == row.english);
    }
}

TEST_CASE("The outline keeps folders open from one list to the next", "[explorer]") {
    StorageBrowser browser;
    const StorageListPtr one = ListOf({{"a\\x\\1.m3", 1}, {"a\\y\\2.m3", 2}, {"b\\3.m3", 3}});
    browser.Show(one, nullptr);
    ExplorerOutline outline;
    CHECK(outline.Update(browser));
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"a +", "b +"});
    CHECK_FALSE(outline.Update(browser));

    outline.Toggle(browser, outline.Rows()[0]);
    CHECK(outline.Update(browser));
    outline.Toggle(browser, outline.Rows()[2]);
    CHECK(outline.Update(browser));
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"a -", " a\\x +", " a\\y -", "  a\\y\\2.m3", "b +"});
    CHECK(outline.ParentOf(3) == 2);
    CHECK(outline.ParentOf(2) == 0);
    CHECK(outline.ParentOf(0) == 0);

    // Another list of the storage: other ids, the same folders open.
    const StorageListPtr two = ListOf({{"0\\0.m3", 1}, {"a\\y\\2.m3", 2}, {"a\\y\\4.m3", 2}, {"b\\3.m3", 3}});
    browser.Show(two, nullptr);
    CHECK(outline.Update(browser));
    CHECK(RowsOf(outline, browser) ==
          std::vector<std::string>{"0 +", "a -", " a\\y -", "  a\\y\\2.m3", "  a\\y\\4.m3", "b +"});

    // A filter opens what it leaves, and gives the user's folders back after.
    browser.SetFilter("b/3");
    CHECK(outline.Update(browser));
    CHECK(outline.OpenedByFilter());
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"b -", " b\\3.m3"});
    browser.SetFilter({});
    CHECK(outline.Update(browser));
    CHECK(outline.Rows().size() == 6);

    outline.Clear();
    CHECK(outline.Update(browser));
    CHECK(outline.Rows().size() == 3);
    outline.OpenTo(browser, browser.View().FindFolder("a\\y"));
    CHECK(outline.Update(browser));
    CHECK(outline.Find(OutlineRow::Kind::Folder, browser.View().FindFolder("a\\y")) == 2);
}

TEST_CASE("The outline has a line for each heading that has rows left", "[explorer]") {
    const StorageListPtr list = ListOf({{"1.m3", 1}, {"2.m3", 2}, {"3.m3", 3}});
    const SmartWords words;
    SmartViewBuilder builder(*list, words);
    const u32 folder = builder.Folder(0, "all");
    for (u32 file = 0; file < 3; ++file) {
        const u32 row = builder.Row(folder, {}, {}, file == 0 ? 0 : 1);
        builder.SetHeading(row, file == 0 ? "First" : "Second");
        builder.Put(row, file);
    }
    StorageBrowser browser;
    browser.Show(list, builder.Finish(false));
    browser.SetLook(StorageLook::Smart);
    ExplorerOutline outline;
    outline.OpenTo(browser, browser.View().FindFolder("all"));
    CHECK(outline.Update(browser));
    CHECK(RowsOf(outline, browser) ==
          std::vector<std::string>{"all -", " = First", " 1.m3", " = Second", " 2.m3", " 3.m3"});
    CHECK(outline.ParentOf(4) == 0);
    browser.SetFilter("3.m3");
    CHECK(outline.Update(browser));
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"all -", " = Second", " 3.m3"});
}

TEST_CASE("A row that is in two folders opens where it was opened", "[explorer]") {
    std::vector<std::pair<std::string, u64>> files;
    for (const char* path : {"units\\protoss\\adept\\adept.m3", "units\\protoss\\adept_golden\\adept_golden.m3",
                             "coop\\zeratul\\units\\adept_z\\adept_z.m3",
                             "coop\\zeratul\\units\\adept_z_death\\adept_z_death.m3",
                             "coop\\zeratul\\units\\blinker_z\\blinker_z.m3"})
        files.emplace_back(std::string("mods\\liberty.sc2mod\\base.sc2assets\\assets\\") + path, 1);
    const StorageListPtr list = ListOf(files);
    StorageBrowser browser;
    browser.Show(list, SmartViewByName(*list, SmartWords()));
    browser.SetLook(StorageLook::Smart);
    const u32 family = browser.View().FindFolder("units\\protoss\\adept");
    const u32 commander = browser.View().FindFolder("coop\\zeratul\\units");
    REQUIRE(family != kNoIndex);
    REQUIRE(commander != kNoIndex);
    const u32 file = browser.View().FileOf(browser.View().folders[commander].firstItem);
    CHECK(browser.ItemOfFile(file, family) != browser.ItemOfFile(file, commander));

    ExplorerOutline outline;
    outline.OpenTo(browser, family);
    outline.OpenTo(browser, commander);
    outline.Update(browser);
    for (const u32 folder : {family, commander}) {
        const std::size_t row = outline.Find(OutlineRow::Kind::Item, browser.ItemOfFile(file, folder));
        REQUIRE(row < outline.Rows().size());
        CHECK_FALSE(outline.Rows()[row].open);
        outline.Toggle(browser, outline.Rows()[row]);
        outline.Update(browser);
        CHECK(outline.Rows()[row].open);
        outline.Toggle(browser, outline.Rows()[row]);
        outline.Update(browser);
        CHECK_FALSE(outline.Rows()[row].open);
    }
}

TEST_CASE("Only what an update brought", "[explorer]") {
    const StorageListPtr one = ListOf({{"a\\1.m3", 1}, {"a\\2.m3", 2}, {"b\\3.m3", 3}});
    const StorageListPtr two = ListOf({{"a\\1.m3", 1}, {"a\\2.m3", 9}, {"b\\3.m3", 3}, {"c\\4.m3", 4}}, "1.1", one.get());
    StorageBrowser browser;
    browser.Show(one, nullptr);
    CHECK_FALSE(browser.HasChanges());
    browser.Show(two, nullptr);
    CHECK(browser.HasChanges());
    browser.ShowChangedOnly(true);
    CHECK(browser.Narrowed());
    ExplorerOutline outline;
    outline.Update(browser);
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"a -", " a\\2.m3", "c -", " c\\4.m3"});
    // Together with the filter.
    browser.SetFilter("4");
    outline.Update(browser);
    CHECK(RowsOf(outline, browser) == std::vector<std::string>{"c -", " c\\4.m3"});
    browser.SetFilter({});
    browser.ShowChangedOnly(false);
    CHECK_FALSE(browser.Narrowed());
}

TEST_CASE("A card shows the version it was turned to", "[explorer]") {
    const std::string man = "units\\human\\footman\\footman.mdx", portrait = "units\\human\\footman\\footman_portrait.mdx";
    const StorageListPtr one = ListOf({{man, 1}, {portrait, 2}, {"_hd.w3mod\\" + man, 3}, {"_de.w3mod\\" + man, 4}},
                                      "1.0", nullptr, ProductId::Wc3);
    const StorageViewPtr view = SmartViewByName(*one, SmartWords());
    const auto itemOf = [](const StorageList& list, const StorageView& in, const std::string& path) {
        for (u32 item = 0; item < in.ItemCount(list); ++item)
            if (list.PathOf(in.FileOf(item)) == path)
                return item;
        return kNoIndex;
    };
    ExplorerCards cards;
    const u32 card = itemOf(*one, *view, man), other = itemOf(*one, *view, portrait);
    REQUIRE(card != kNoIndex);
    REQUIRE(other != kNoIndex);
    REQUIRE(view->VariantCount(card) == 3);
    REQUIRE(view->VariantCount(other) == 0);
    const auto shows = [&](const StorageList& list, const StorageView& in, const std::string& path) {
        return list.PathOf(cards.FileOf(in, itemOf(list, in, path)));
    };
    CHECK(shows(*one, *view, man) == man);
    cards.Turn(*view, card, 1);
    CHECK(shows(*one, *view, man) == "_hd.w3mod\\" + man);
    CHECK(shows(*one, *view, portrait) == portrait);
    cards.TurnTo(*view, card, one->Find("_de.w3mod\\" + man));
    CHECK(shows(*one, *view, man) == "_de.w3mod\\" + man);
    CHECK(cards.VariantOf(*view, card) == 2);
    cards.TurnTo(*view, card, one->Find(portrait)); // not one of its own
    CHECK(cards.VariantOf(*view, card) == 2);

    // The game was updated: other numbers, and one version fewer before it.
    const StorageListPtr two = ListOf({{"abilities\\a.mdx", 9}, {man, 1}, {portrait, 2}, {"_de.w3mod\\" + man, 4}}, "1.1",
                                      one.get(), ProductId::Wc3);
    const StorageViewPtr next = SmartViewByName(*two, SmartWords());
    cards.Renumber([&](u32 file) { return two->FindSame(*one, file); });
    CHECK(shows(*two, *next, man) == "_de.w3mod\\" + man);
    // Then that version is gone, and the card is as at first.
    const StorageListPtr three = ListOf({{man, 1}, {"_hd.w3mod\\" + man, 3}}, "1.2", two.get(), ProductId::Wc3);
    const StorageViewPtr last = SmartViewByName(*three, SmartWords());
    cards.Renumber([&](u32 file) { return three->FindSame(*two, file); });
    CHECK(shows(*three, *last, man) == man);
}

TEST_CASE("One file under two names is two versions of a card", "[explorer]") {
    StorageView view;
    view.itemFile = {7};
    view.variantStart = {0, 3};
    view.variants = {{7, 0}, {8, 0}, {8, 0}};
    ExplorerCards cards;
    cards.Turn(view, 0, 2);
    CHECK(cards.VariantOf(view, 0) == 2);
    CHECK(cards.FileOf(view, 0) == 8);
}
