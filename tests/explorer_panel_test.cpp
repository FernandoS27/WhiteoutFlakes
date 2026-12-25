// ============================================================================
// The Storage Explorer's panel, as far as it needs no window: the texts a host
// without catalogs draws are English's, and the tree view's rows are the folders
// that are open, whatever list comes next.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "explorer_outline.h"
#include "explorer_text.h"
#include "io/smart/smart_view.h"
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
                      const StorageList* before = nullptr) {
    StorageListBuilder builder;
    for (const auto& [path, key] : files)
        builder.Add(path, path, BrowseTypeOfFile(path), true, key);
    StorageInfo info;
    info.product = ProductId::Sc2;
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
