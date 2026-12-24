// ============================================================================
// No value with two or more arguments is read through tr() (LANGUAGE_PACKS_
// DESIGN.md D19, LANGUAGE_PACKS_PLAN.md P6): a right-to-left catalog draws its
// arguments in another order, which only i18n::Format follows. Keys are string
// literals, so a scan of tools/ finds every such call, in every language.
//
// And the viewer wraps text only through ui/text_layout (D20, P7): ImGui
// breaks a line from the left, which is the end of a right-to-left sentence.
// ============================================================================

#include "catalog_rules.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

using namespace whiteout::flakes;
namespace fs = std::filesystem;

namespace {

std::string ReadText(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool Identifier(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// The top-level arguments of the call whose '(' is at @p open, as written.
std::vector<std::string_view> Arguments(std::string_view s, std::size_t open) {
    std::vector<std::string_view> out;
    int depth = 0;
    std::size_t start = open + 1;
    for (std::size_t i = open; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"' || c == '\'') {
            std::size_t j = i + 1;
            while (j < s.size() && s[j] != c)
                j += s[j] == '\\' ? 2 : 1;
            i = j;
        } else if (c == '(' || c == '[' || c == '{') {
            ++depth;
        } else if ((c == ')' || c == ']' || c == '}') && --depth == 0) {
            out.push_back(s.substr(start, i - start));
            break;
        } else if (c == ',' && depth == 1) {
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    for (std::string_view& a : out) {
        while (!a.empty() && std::isspace(static_cast<unsigned char>(a.front())))
            a.remove_prefix(1);
        while (!a.empty() && std::isspace(static_cast<unsigned char>(a.back())))
            a.remove_suffix(1);
    }
    return out;
}

/// The string literals between the '(' at @p open and its ')': each key a
/// ternary may pass.
std::vector<std::string_view> Literals(std::string_view s, std::size_t open) {
    std::vector<std::string_view> out;
    int depth = 0;
    for (std::size_t i = open; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"' || c == '\'') {
            std::size_t j = i + 1;
            while (j < s.size() && s[j] != c)
                j += s[j] == '\\' ? 2 : 1;
            if (c == '"')
                out.push_back(s.substr(i + 1, j - i - 1));
            i = j;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')' && --depth == 0) {
            break;
        }
    }
    return out;
}

} // namespace

TEST_CASE("No key with two or more arguments is read through tr()") {
    // The keys whose English value takes two or more arguments.
    const std::string en = ReadText(fs::path(WDX_LANG_DIR) / "en.ini");
    std::unordered_set<std::string> multi;
    for (const i18n::CatalogLine& line : i18n::ParseCatalog(en))
        if (i18n::ArgumentCount(line.value) >= 2)
            multi.emplace(line.key);
    REQUIRE(multi.size() > 200);

    // tr( and T( as calls: i18n::tr, a local T, a pointer named tr.
    std::size_t files = 0;
    std::string found;
    std::size_t count = 0;
    for (const auto& entry : fs::recursive_directory_iterator(WDX_TOOLS_DIR)) {
        const std::string ext = entry.path().extension().string();
        if (!entry.is_regular_file() ||
            (ext != ".cpp" && ext != ".h" && ext != ".mm" && ext != ".inl"))
            continue;
        ++files;
        const std::string text = ReadText(entry.path());
        for (const std::string_view name : {std::string_view("tr("), std::string_view("T(")}) {
            for (std::size_t at = text.find(name); at != std::string::npos;
                 at = text.find(name, at + 1)) {
                if (at > 0 && Identifier(text[at - 1]))
                    continue;
                for (const std::string_view key : Literals(text, at + name.size() - 1)) {
                    if (!multi.contains(std::string(key)))
                        continue;
                    const auto line =
                        1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at),
                                       '\n');
                    found += fs::relative(entry.path(), WDX_TOOLS_DIR).generic_string() + ":" +
                             std::to_string(line) + ": " + std::string(key) + "\n";
                    ++count;
                }
            }
        }
    }
    REQUIRE(files > 100);
    INFO(count << " calls; use i18n::Format or i18n::Formatted:\n" << found);
    CHECK(count == 0);
}

TEST_CASE("The viewer wraps text only through ui/text_layout") {
    // ImGui's wrapping, and a draw list's, by name; a measure with a wrap
    // width, which must match how the helper breaks the text it measures.
    const fs::path editor = fs::path(WDX_TOOLS_DIR) / "editor";
    std::size_t files = 0;
    std::string found;
    for (const auto& entry : fs::recursive_directory_iterator(editor)) {
        const std::string ext = entry.path().extension().string();
        if (!entry.is_regular_file() ||
            (ext != ".cpp" && ext != ".h" && ext != ".mm" && ext != ".inl"))
            continue;
        const std::string where = fs::relative(entry.path(), editor).generic_string();
        if (where == "ui/text_layout.cpp")
            continue;
        ++files;
        const std::string text = ReadText(entry.path());
        const auto say = [&](std::size_t at, std::string_view what) {
            const auto line =
                1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n');
            found += where + ":" + std::to_string(line) + ": " + std::string(what) + "\n";
        };
        for (const std::string_view name :
             {std::string_view("TextWrapped("), std::string_view("PushTextWrapPos(")})
            for (std::size_t at = text.find(name); at != std::string::npos;
                 at = text.find(name, at + 1))
                if (at == 0 || !Identifier(text[at - 1]))
                    say(at, name);
        for (std::size_t at = text.find("CalcTextSize("); at != std::string::npos;
             at = text.find("CalcTextSize(", at + 1)) {
            const std::vector<std::string_view> a = Arguments(text, at + 12);
            if (a.size() >= 4 && a[3] != "0" && a[3] != "0.0f" && a[3] != "-1.0f")
                say(at, "CalcTextSize with a wrap width");
        }
        for (std::size_t at = text.find("AddText("); at != std::string::npos;
             at = text.find("AddText(", at + 1)) {
            const std::vector<std::string_view> a = Arguments(text, at + 7);
            if (a.size() >= 7 && a[6] != "0" && a[6] != "0.0f")
                say(at, "AddText with a wrap width");
        }
    }
    REQUIRE(files > 100);
    INFO("use ui::WrappedText, ui::MeasureWrapped or ui::AddWrappedText (ui/text_layout.h):\n"
         << found);
    CHECK(found.empty());
}

TEST_CASE("Every modal of the viewer has a title and stays on the display") {
    // Through ui::BeginModal, which asks for the title. The wizard sizes and
    // places itself by its own rules.
    const fs::path editor = fs::path(WDX_TOOLS_DIR) / "editor";
    std::string found;
    for (const auto& entry : fs::recursive_directory_iterator(editor)) {
        const std::string ext = entry.path().extension().string();
        const std::string where = fs::relative(entry.path(), editor).generic_string();
        if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".h") || where == "ui/widgets.cpp" ||
            where == "ui/welcome_window.cpp")
            continue;
        if (ReadText(entry.path()).find("ImGui::BeginPopupModal(") != std::string::npos)
            found += where + "\n";
    }
    INFO("use ui::BeginModal (ui/widgets.h):\n" << found);
    CHECK(found.empty());
}
