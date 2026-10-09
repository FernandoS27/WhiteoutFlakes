// The 11 UI catalogs (resources/lang/*.ini) against AGENTS.md's i18n rules,
// which were rules and nothing more until this ran:
//
//  * every catalog has English's key set, each key once;
//  * UTF-8, no BOM;
//  * per key, the printf conversions a translation carries are English's, in
//    English's order — a value is filled by snprintf, so a dropped `%d` reads a
//    stray argument and an added one reads past the end;
//  * an ImGui "##id" suffix is kept verbatim, or the widget changes identity
//    with the language.
//
// Parsed exactly as `Localizer::loadInto` reads a catalog: CR stripped, a line
// that is empty or starts with '#', ';' or '[' skipped, the key everything
// before the first '='.

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef WDX_LANG_DIR
#error "WDX_LANG_DIR must name resources/lang"
#endif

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

    std::istringstream lines(catalog.bytes);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        std::string key = line.substr(0, eq);
        if (!catalog.values.emplace(key, line.substr(eq + 1)).second)
            catalog.duplicates.push_back(std::move(key));
    }
    return catalog;
}

/// Whether @p bytes is well-formed UTF-8: no stray continuation byte, no
/// truncated sequence, no overlong form, nothing past U+10FFFF, no surrogate.
bool ValidUtf8(std::string_view bytes) {
    std::size_t i = 0;
    while (i < bytes.size()) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        std::size_t length = 0;
        unsigned int code = 0;
        if (lead < 0x80) {
            ++i;
            continue;
        } else if ((lead & 0xE0) == 0xC0) {
            length = 2;
            code = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            code = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            code = lead & 0x07;
        } else {
            return false;
        }
        if (i + length > bytes.size())
            return false;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(bytes[i + k]);
            if ((next & 0xC0) != 0x80)
                return false;
            code = (code << 6) | (next & 0x3F);
        }
        constexpr unsigned int kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
        if (code < kMinimum[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += length;
    }
    return true;
}

/// Every printf conversion in @p value, in order, as written ("%s", "%.2f",
/// "%zu", "%%"). A '%' that starts no conversion is kept as "%?", so a stray
/// percent sign in one language and not another still shows up as a mismatch.
std::vector<std::string> Conversions(std::string_view value) {
    constexpr std::string_view kFlags = "-+ #0";
    constexpr std::string_view kLengths = "hlLzjt";
    constexpr std::string_view kKinds = "diouxXeEfFgGaAcspn%";
    std::vector<std::string> out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%')
            continue;
        std::size_t at = i + 1;
        while (at < value.size() && kFlags.find(value[at]) != std::string_view::npos)
            ++at;
        while (at < value.size() && (value[at] == '*' || (value[at] >= '0' && value[at] <= '9')))
            ++at;
        if (at < value.size() && value[at] == '.') {
            ++at;
            while (at < value.size() &&
                   (value[at] == '*' || (value[at] >= '0' && value[at] <= '9')))
                ++at;
        }
        while (at < value.size() && kLengths.find(value[at]) != std::string_view::npos)
            ++at;
        if (at < value.size() && kKinds.find(value[at]) != std::string_view::npos) {
            out.emplace_back(value.substr(i, at - i + 1));
            i = at;
        } else {
            out.emplace_back("%?");
        }
    }
    return out;
}

std::string Joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts)
        out += (out.empty() ? "" : " ") + part;
    return out;
}

/// The "##id" tail of @p value, or empty.
std::string_view ImGuiId(std::string_view value) {
    const auto at = value.find("##");
    return at == std::string_view::npos ? std::string_view{} : value.substr(at);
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

// `{mod.cmd}` and `{mod.alt}` are the two tokens Localizer::loadInto replaces
// with the platform's key names. Any other spelling would reach the screen as
// written, and a translation that names the key outright where English has the
// token would say Ctrl on a Mac.
TEST_CASE("a modifier token is one the loader replaces, wherever English has one", "[i18n]") {
    const Catalog english = Load("en");
    for (const char* code : kCodes) {
        const Catalog catalog = Load(code);
        for (const auto& [key, value] : catalog.values) {
            INFO(code << ": " << key);
            for (auto at = value.find("{mod."); at != std::string::npos; at = value.find("{mod.", at + 1)) {
                const std::string token = value.substr(at, 9);
                CHECK((token == "{mod.cmd}" || token == "{mod.alt}"));
            }
            const auto source = english.values.find(key);
            if (source == english.values.end())
                continue;
            for (const char* token : {"{mod.cmd}", "{mod.alt}"})
                CHECK((value.find(token) != std::string::npos) ==
                      (source->second.find(token) != std::string::npos));
        }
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
