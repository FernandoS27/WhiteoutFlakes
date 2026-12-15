// The 11 UI catalogs (resources/lang/*.ini) against AGENTS.md's i18n rules,
// which were rules and nothing more until this ran:
//
//  * every catalog has English's key set, each key once;
//  * UTF-8, no BOM;
//  * per key, the printf conversions a translation carries are English's, in
//    English's order — a value is filled by snprintf, so a dropped `%d` reads a
//    stray argument and an added one reads past the end;
//  * an ImGui "##id" suffix is kept verbatim, or the widget changes identity
//    with the language;
//  * every catalog names itself in `language.name`.
//
// The rules are catalog_rules.h's, the ones the Localizer drops a user's pack
// value by (LANGUAGE_PACKS_DESIGN.md D7), and the files are parsed as it
// parses them.

#include "catalog_rules.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef WDX_LANG_DIR
#error "WDX_LANG_DIR must name resources/lang"
#endif

namespace i18n = whiteout::flakes::i18n;
using i18n::Conversions;
using i18n::ImGuiId;
using i18n::ValidUtf8;

namespace {

constexpr std::array<const char*, 11> kCodes = {"en", "es", "de", "fr",      "it", "pt-br",
                                                "ru", "zh", "zh-hant", "ja", "ko"};

struct Catalog {
    std::string code;
    std::string bytes;
    std::map<std::string, std::string> values;
    std::vector<std::string> duplicates;
};

Catalog Load(const char* code) {
    Catalog catalog;
    catalog.code = code;
    std::ifstream in(std::string(WDX_LANG_DIR) + "/" + code + ".ini", std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream all;
    all << in.rdbuf();
    catalog.bytes = all.str();

    for (const i18n::CatalogLine& line : i18n::ParseCatalog(catalog.bytes)) {
        std::string key(line.key);
        if (!catalog.values.emplace(key, std::string(line.value)).second)
            catalog.duplicates.push_back(std::move(key));
    }
    return catalog;
}

std::string Joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts)
        out += (out.empty() ? "" : " ") + part;
    return out;
}

} // namespace

TEST_CASE("every catalog is UTF-8 with no BOM", "[i18n]") {
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        INFO(code);
        CHECK_FALSE(catalog.bytes.rfind("\xEF\xBB\xBF", 0) == 0);
        CHECK(ValidUtf8(catalog.bytes));
    }
}

TEST_CASE("every catalog has English's keys, each once", "[i18n]") {
    const Catalog english = Load("en");
    REQUIRE(english.values.size() > 100u);
    CHECK(english.duplicates.empty());
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        INFO(code);
        CHECK(Joined(catalog.duplicates).empty());
        std::vector<std::string> missing;
        std::vector<std::string> extra;
        for (const auto& [key, value] : english.values)
            if (!catalog.values.count(key))
                missing.push_back(key);
        for (const auto& [key, value] : catalog.values)
            if (!english.values.count(key))
                extra.push_back(key);
        CHECK(Joined(missing).empty());
        CHECK(Joined(extra).empty());
    }
}

TEST_CASE("a translation keeps English's printf conversions and ImGui ids", "[i18n]") {
    const Catalog english = Load("en");
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        for (const auto& [key, value] : catalog.values) {
            const auto source = english.values.find(key);
            if (source == english.values.end())
                continue; // the key-set case reports it
            INFO(code << ": " << key);
            CHECK(Joined(Conversions(value)) == Joined(Conversions(source->second)));
            CHECK(ImGuiId(value) == ImGuiId(source->second));
        }
    }
}

// `{mod.cmd}` and `{mod.alt}` are the two tokens the Localizer replaces
// with the platform's key names. Any other spelling would reach the screen as
// written, and a translation that names the key outright where English has the
// token would say Ctrl on a Mac.
TEST_CASE("a modifier token is one the loader replaces, wherever English has one", "[i18n]") {
    const Catalog english = Load("en");
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        for (const auto& [key, value] : catalog.values) {
            const auto source = english.values.find(key);
            INFO(code << ": " << key << " = " << value);
            CHECK(i18n::ModifierTokensMatch(source != english.values.end() ? source->second : value, value));
        }
    }
}

// What the Localizer applies to a pack, applied to what ships: no shipped value
// is ever the one left out.
TEST_CASE("every shipped value keeps the rules a pack's value is dropped by", "[i18n]") {
    const Catalog english = Load("en");
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        for (const auto& [key, value] : catalog.values) {
            const auto source = english.values.find(key);
            if (source == english.values.end())
                continue;
            INFO(code << ": " << key << " = " << value);
            CHECK(i18n::Validate(source->second, value) == i18n::Drop::None);
        }
    }
}

// The Language menu and the welcome wizard list each language by this, in its
// own script (D2); the Localizer reads it only as far as its line.
TEST_CASE("every catalog names itself, near its top", "[i18n]") {
    std::set<std::string> names;
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        INFO(code);
        const auto name = catalog.values.find("language.name");
        REQUIRE(name != catalog.values.end());
        CHECK_FALSE(name->second.empty());
        CHECK(names.insert(name->second).second);
        const auto line = catalog.bytes.find("\nlanguage.name=");
        CHECK(line < 4096);
    }
}

TEST_CASE("the conversion scanner reads what snprintf reads", "[i18n]") {
    CHECK(Joined(Conversions("%d of %s")) == "%d %s");
    CHECK(Joined(Conversions("%.2f ms, %zu tris, 100%%")) == "%.2f %zu %%");
    CHECK(Joined(Conversions("%-8s|%08.3f|%llu")) == "%-8s %08.3f %llu");
    // printf reads "% d" as a space-flagged integer: that one is a conversion.
    CHECK(Joined(Conversions("50% done")) == "% d");
    CHECK(Joined(Conversions("5%!")) == "%?");
    CHECK(Conversions("plain").empty());
    CHECK(ValidUtf8("caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC"));
    CHECK_FALSE(ValidUtf8("caf\xE9"));
    CHECK_FALSE(ValidUtf8("\xC0\xAF"));
}
