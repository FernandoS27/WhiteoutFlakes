// ============================================================================
// Thai, Devanagari, Arabic and Hebrew shaped into private code points
// (tools/editor/text_shaping.h, LANGUAGE_PACKS_DESIGN.md D13-D21,
// LANGUAGE_PACKS_PLAN.md P5, P6): the pre-baked set holds every glyph the
// sample packs shape; a right-to-left value is drawn in the order it is read,
// and i18n::Format puts each argument where it is drawn; a value comes back
// from Unshape as written; two builds assign alike; and the atlas, with every
// shaped glyph baked into it, still fits 8192 x 8192 at 300 %.
// ============================================================================

#include "catalog_rules.h"
#include "imgui_theme.h"
#include "localization.h"
#include "text_shaping.h"

#include <catch2/catch_test_macros.hpp>

#include <SheenBidi/SheenBidi.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace whiteout::flakes;
using shaping::Script;
using shaping::Shaper;
namespace fs = std::filesystem;

namespace {

std::string ReadText(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

std::string U8(const char8_t* s) {
    return reinterpret_cast<const char*>(s);
}

void Append(std::string& out, char32_t c) {
    char buf[5] = {};
    ImTextCharToUtf8(buf, static_cast<unsigned>(c));
    out += buf;
}

std::u32string Decode(std::string_view text) {
    std::u32string out;
    for (const char* p = text.data(); p < text.data() + text.size();) {
        unsigned c = 0;
        p += ImTextCharFromUtf8(&c, p, text.data() + text.size());
        out.push_back(c);
    }
    return out;
}

const std::vector<const char*> kSamples = {"hi", "th", "ar", "he"};

/// The sample packs written in the shaped scripts.
std::vector<std::string> Samples() {
    std::vector<std::string> out;
    for (const char* code : kSamples)
        out.push_back(ReadText(fs::path(WDX_TEST_LANG_DIR) / (std::string(code) + ".ini")));
    return out;
}

/// Whether the catalog @p text is written right to left, as the Localizer reads it.
bool CatalogRtl(std::string_view text) {
    std::string_view direction;
    std::string_view name;
    for (const i18n::CatalogLine& line : i18n::ParseCatalog(text)) {
        if (line.key == "language.direction")
            direction = line.value;
        else if (line.key == "language.name")
            name = line.value;
    }
    return direction == "rtl" || (direction != "ltr" && shaping::FirstStrongRtl(name));
}

/// Every value of the sample packs and the shipped catalogs, with its catalog's direction.
std::vector<std::pair<std::string, bool>> Values() {
    std::vector<std::pair<std::string, bool>> out;
    std::vector<fs::path> files;
    for (const char* code : kSamples)
        files.push_back(fs::path(WDX_TEST_LANG_DIR) / (std::string(code) + ".ini"));
    for (const auto& entry : fs::directory_iterator(WDX_LANG_DIR))
        if (entry.path().extension() == ".ini")
            files.push_back(entry.path());
    for (const fs::path& file : files) {
        const std::string text = ReadText(file);
        const bool rtl = CatalogRtl(text);
        for (const i18n::CatalogLine& line : i18n::ParseCatalog(text))
            out.emplace_back(line.value, rtl);
    }
    return out;
}

void Loaded(Shaper& shaper) {
    REQUIRE(shaper.Load(WDX_FONTS_DIR));
    shaper.Prebake();
}

/// Whether @p text holds a letter of the shaped scripts.
bool HasShapedScript(std::string_view text) {
    for (const char32_t c : Decode(text))
        if ((c >= 0x0E00 && c <= 0x0E7F) || (c >= 0x0900 && c <= 0x097F) ||
            (c >= 0x0600 && c <= 0x06FF) || (c >= 0x0590 && c <= 0x05FF))
            return true;
    return false;
}

const char* Name(Script s) {
    constexpr const char* kNames[] = {"Thai", "Devanagari", "Arabic", "Hebrew"};
    return kNames[static_cast<std::size_t>(s)];
}

constexpr Script kScripts[] = {Script::Thai, Script::Devanagari, Script::Arabic, Script::Hebrew};

} // namespace

TEST_CASE("The pre-baked set holds every glyph the sample packs shape") {
    Shaper shaper;
    REQUIRE(shaper.Load(WDX_FONTS_DIR));
    const auto start = std::chrono::steady_clock::now();
    shaper.Prebake();
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
    std::size_t sum = 0;
    for (const Script s : kScripts) {
        CHECK(shaper.Prebaked(s) > 0);
        sum += shaper.Prebaked(s);
    }
    std::printf("pre-baked: %zu Thai, %zu Devanagari, %zu Arabic and %zu Hebrew glyphs of %zu, in "
                "%.1f ms\n",
                shaper.Prebaked(Script::Thai), shaper.Prebaked(Script::Devanagari),
                shaper.Prebaked(Script::Arabic), shaper.Prebaked(Script::Hebrew),
                shaping::kCapacity, took.count());
    CHECK(shaper.size() == sum);
    // The rest of the table is for what packs add.
    CHECK(shaper.size() <= shaping::kCapacity * 2 / 3);

    // A sample may still add a mark placed over a letter it was not baked
    // over: never a letter.
    const std::size_t before = shaper.size();
    for (const std::string& text : Samples())
        shaper.AddCatalog(text);
    std::string added;
    std::size_t letters = 0;
    for (std::size_t i = before; i < shaper.size(); ++i) {
        const shaping::Glyph* g = shaper.Find(shaping::kFirstCode + static_cast<char32_t>(i));
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s glyph %u at (%d, %d) advance %d\n", Name(g->script),
                      g->id, g->dx, g->dy, g->advance);
        added += buf;
        letters += g->advance != 0 || (g->script != Script::Arabic && g->script != Script::Hebrew);
    }
    std::printf("the sample packs added %zu glyphs\n", shaper.size() - before);
    INFO(added);
    CHECK(letters == 0);
}

TEST_CASE("A shaped value comes back as written") {
    Shaper shaper;
    Loaded(shaper);
    int shapedValues = 0;
    for (const auto& [value, rtl] : Values()) {
        const std::string shaped = shaper.Shape(value, rtl);
        INFO(value);
        CHECK(shaper.Unshape(shaped, rtl) == value);
        // Every letter of the scripts is shaped: none is left to ImGui.
        CHECK_FALSE(HasShapedScript(shaped));
        shapedValues += shaped != value;
    }
    CHECK(shapedValues > 0);

    // Two runs touching, the user's own text around them, and a private code
    // point no run was shaped into (U+F8FF), which stays as it is.
    const std::string thai = U8(u8"ภาษาไทย");
    const std::string hindi = U8(u8"हिन्दी");
    const std::string mark = U8(u8"");
    const std::string drawn = "a " + shaper.Shape(thai) + shaper.Shape(hindi) + " " + mark + " b";
    CHECK(shaper.Unshape(drawn) == "a " + thai + hindi + " " + mark + " b");
    CHECK(shaper.Unshape("plain") == "plain");
}

TEST_CASE("A whole pack is shaped for the atlas, then by the Localizer, in time") {
    // Every key of English, each value six words of a sample pack in a fixed
    // order: a pack the size of a whole translation.
    const std::string en = ReadText(fs::path(WDX_LANG_DIR) / "en.ini");
    for (const char* code : kSamples) {
        const std::string sample =
            ReadText(fs::path(WDX_TEST_LANG_DIR) / (std::string(code) + ".ini"));
        const bool rtl = CatalogRtl(sample);
        std::vector<std::string> words;
        for (const i18n::CatalogLine& line : i18n::ParseCatalog(sample)) {
            std::string_view v = line.value;
            while (!v.empty()) {
                const std::size_t space = v.find(' ');
                const std::string_view word = v.substr(0, space);
                if (HasShapedScript(word))
                    words.emplace_back(word);
                v = space == std::string_view::npos ? std::string_view() : v.substr(space + 1);
            }
        }
        REQUIRE(words.size() > 20);
        std::string pack = rtl ? "language.direction=rtl\n" : "";
        std::vector<std::string> values;
        std::size_t i = 0;
        for (const i18n::CatalogLine& line : i18n::ParseCatalog(en)) {
            std::string value;
            for (std::size_t j = 0; j < 6; ++j)
                value += (j ? " " : "") + words[(i * 7 + j * 13) % words.size()];
            pack += std::string(line.key) + "=" + value + "\n";
            values.push_back(std::move(value));
            ++i;
        }

        // The sample first, as the atlas reads it: a mark it adds is no
        // glyph of the pack's.
        Shaper shaper;
        Loaded(shaper);
        shaper.AddCatalog(sample);
        const std::size_t before = shaper.size();
        using Ms = std::chrono::duration<double, std::milli>;
        auto start = std::chrono::steady_clock::now();
        shaper.AddCatalog(pack);
        const Ms atlas = std::chrono::steady_clock::now() - start;
        start = std::chrono::steady_clock::now();
        std::size_t bytes = 0;
        for (const std::string& value : values)
            bytes += shaper.Shape(value, rtl).size();
        const Ms localizer = std::chrono::steady_clock::now() - start;
        std::printf("a whole %s pack, %zu values: the atlas pass %.1f ms, the Localizer's %.1f ms, "
                    "%zu glyphs added\n",
                    code, values.size(), atlas.count(), localizer.count(), shaper.size() - before);
        CHECK(bytes > 0);
        CHECK(shaper.size() == before);
    }
}

TEST_CASE("Two builds assign alike") {
    Shaper one;
    Shaper two;
    Loaded(one);
    Loaded(two);
    for (const std::string& text : Samples()) {
        one.AddCatalog(text);
        two.AddCatalog(text);
    }
    REQUIRE(one.size() == two.size());
    std::size_t differ = 0;
    for (std::size_t i = 0; i < one.size(); ++i) {
        const char32_t code = shaping::kFirstCode + static_cast<char32_t>(i);
        differ += !(*one.Find(code) == *two.Find(code));
    }
    CHECK(differ == 0);
    CHECK(one.Find(shaping::kFirstCode + static_cast<char32_t>(one.size())) == nullptr);
}

TEST_CASE("A right-to-left value is drawn in the order it is read") {
    Shaper shaper;
    Loaded(shaper);
    // A word drawn right to left, alone.
    const auto S = [&](const char8_t* word) { return shaper.Shape(U8(word), true); };
    // D20's way back, for text no value was drawn as: a value with its
    // arguments in. Checked before the value is shaped, which would keep it.
    const auto readBack = [&](const std::string& shown, const char8_t* written, bool rtl = true) {
        INFO(U8(written));
        CHECK(shaper.Unshape(shown, rtl) == U8(written));
    };
    // @p value at the base @p rtl draws as @p expected, its arguments going
    // to @p order, and comes back as written.
    const auto drawn = [&](const char8_t* value, const std::string& expected, bool rtl = true,
                           std::vector<u8> order = {}) {
        INFO(U8(value));
        std::vector<u8> got = {9};
        CHECK(shaper.Shape(U8(value), rtl, &got) == expected);
        CHECK(got == order);
        CHECK(shaper.Unshape(expected, rtl) == U8(value));
    };

    // The first word on the right.
    readBack(S(u8"باسم") + " " + S(u8"حفظ"), u8"حفظ باسم");
    drawn(u8"حفظ باسم", S(u8"باسم") + " " + S(u8"حفظ"));
    // A name in Latin letters keeps its order; the ellipsis ends the line, at
    // its left.
    readBack("...MDX " + S(u8"إلى") + " " + S(u8"تصدير"), u8"تصدير إلى MDX...");
    drawn(u8"تصدير إلى MDX...", "...MDX " + S(u8"إلى") + " " + S(u8"تصدير"));
    // Numbers read left to right.
    readBack("30 " + S(u8"من") + " 12 " + S(u8"الخطوة"), u8"الخطوة 12 من 30");
    drawn(u8"الخطوة 12 من 30", "30 " + S(u8"من") + " 12 " + S(u8"الخطوة"));
    // Brackets turn to face the text they hold.
    readBack("(MDX) " + S(u8"مجلد"), u8"مجلد (MDX)");
    drawn(u8"مجلد (MDX)", "(MDX) " + S(u8"مجلد"));
    // A number's conversion and its sign read as "50%".
    readBack(S(u8"مكتمل") + " 50%", u8"50% مكتمل");
    drawn(u8"%d%% مكتمل", S(u8"مكتمل") + " %d%%");
    // Two arguments change places; each slot keeps the conversion snprintf
    // reads from its own argument.
    drawn(u8"%s: %d", "%s :%d", true, {1, 0});
    readBack("b.mdx " + S(u8"إلى") + " a.mdx " + S(u8"نسخ"), u8"نسخ a.mdx إلى b.mdx");
    drawn(u8"نسخ %s إلى %s", "%s " + S(u8"إلى") + " %s " + S(u8"نسخ"), true, {1, 0});
    // The ##id stays at the end, as written.
    drawn(u8"حفظ باسم##save_as", S(u8"باسم") + " " + S(u8"حفظ") + "##save_as");
    // A token is one piece; the arrow between turns.
    drawn(u8"{help} > {welcome}", "{welcome} < {help}");
    // Hebrew, and a hyphen before a Latin name.
    readBack("WEM-" + S(u8"ל"), u8"ל-WEM");
    drawn(u8"ל-WEM", "WEM-" + S(u8"ל"));
    // Each line on its own.
    readBack(S(u8"أول") + " " + S(u8"سطر") + "\nMDX", u8"سطر أول\nMDX");
    drawn(u8"سطر أول\nMDX", S(u8"أول") + " " + S(u8"سطر") + "\nMDX");
    // A left-to-right value with an Arabic phrase: only the phrase turns.
    readBack("Open " + S(u8"جديد") + " " + S(u8"ملف") + " now", u8"Open ملف جديد now", false);
    drawn(u8"Open ملف جديد now", "Open " + S(u8"جديد") + " " + S(u8"ملف") + " now", false);
    // Arabic-Indic digits are Arabic glyphs, shaped left to right.
    const std::string digits = shaper.Shape(U8(u8"١٢"));
    CHECK(shaper.Unshape(digits) == U8(u8"١٢"));
    readBack(digits + " " + S(u8"صفحة"), u8"صفحة ١٢");
    drawn(u8"صفحة ١٢", digits + " " + S(u8"صفحة"));
}

namespace {

/// The length of the `{token}` at @p at, as the shaper reads one, or 0.
std::size_t TokenLength(std::string_view s, std::size_t at) {
    std::size_t end = at + 1;
    while (end < s.size() && end - at <= 32) {
        const char c = s[end];
        if (c == '}')
            return end > at + 1 ? end - at + 1 : 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '.' || c == ':'))
            return 0;
        ++end;
    }
    return 0;
}

/// @p value, as a catalog writes it, with each ASCII letter made a letter of
/// another script, from @p lower and @p upper on: its escapes, conversions,
/// tokens and ##id kept. A right-to-left catalog of every key.
std::string Pseudo(std::string_view value, char32_t lower, char32_t upper) {
    std::string out;
    for (std::size_t at = 0; at < value.size();) {
        const char c = value[at];
        std::size_t keep = 0;
        if (c == '\\' && at + 1 < value.size())
            keep = 2;
        else if (c == '%')
            keep = std::max<std::size_t>(i18n::ConversionLength(value, at), 1);
        else if (c == '{')
            keep = TokenLength(value, at);
        else if (value.substr(at).starts_with("##"))
            keep = value.size() - at;
        if (keep > 0) {
            out.append(value.substr(at, keep));
            at += keep;
            continue;
        }
        if (c >= 'a' && c <= 'z')
            Append(out, lower + static_cast<char32_t>(c - 'a'));
        else if (c >= 'A' && c <= 'Z')
            Append(out, upper + static_cast<char32_t>(c - 'A'));
        else
            out.push_back(c);
        ++at;
    }
    return out;
}

/// @p value's escapes undone, as the Localizer does.
std::string Unescape(std::string_view value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size() &&
            std::string_view("nt\\").find(value[i + 1]) != std::string_view::npos) {
            out += value[i + 1] == 'n' ? '\n' : value[i + 1] == 't' ? '\t' : '\\';
            ++i;
            continue;
        }
        out += value[i];
    }
    return out;
}

/// One argument for each conversion of a value, and what each prints.
struct Markers {
    std::vector<std::string> strings;
    std::vector<i18n::FormatArg> args;
    std::vector<std::string> texts;
    std::vector<bool> numbers; ///< Printed as a number reads: digits alone.
    bool signed_ = false;      ///< A '+' or ' ' flag prints a sign.
};

Markers MarkersFor(std::string_view english) {
    Markers m;
    std::vector<std::string> specs;
    for (const std::string& c : i18n::Conversions(english))
        if (c != "%%" && c != "%?")
            specs.push_back(c);
    m.strings.reserve(specs.size());
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const std::string& spec = specs[i];
        const char kind = spec.back();
        std::string head = spec.substr(0, spec.size() - 1);
        while (!head.empty() &&
               std::string_view("hlLzjt").find(head.back()) != std::string_view::npos)
            head.pop_back();
        m.signed_ = m.signed_ || head.find_first_of("+ ") != std::string::npos;
        char buf[64] = {};
        bool number = true;
        switch (kind) {
        case 'd':
        case 'i': {
            const long long v = 31000 + static_cast<long long>(i);
            m.args.emplace_back(v);
            std::snprintf(buf, sizeof buf, (head + "ll" + kind).c_str(), v);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            const unsigned long long v = 41000 + i;
            m.args.emplace_back(v);
            std::snprintf(buf, sizeof buf, (head + "ll" + kind).c_str(), v);
            number = kind == 'u' || kind == 'o';
            break;
        }
        case 's':
            m.strings.push_back("s" + std::to_string(i));
            m.args.emplace_back(m.strings.back());
            std::snprintf(buf, sizeof buf, (head + kind).c_str(), m.strings.back().c_str());
            number = false;
            break;
        default: {
            const double v = 6.5 + static_cast<double>(i);
            m.args.emplace_back(v);
            std::snprintf(buf, sizeof buf, (head + kind).c_str(), v);
            number = std::string_view("fFgG").find(kind) != std::string_view::npos;
            break;
        }
        }
        m.texts.emplace_back(buf);
        m.numbers.push_back(number);
    }
    return m;
}

/// First strong isolate, and the mark that ends it.
constexpr char32_t kFsi = 0x2068;
constexpr char32_t kPdi = 0x2069;

/// One line as the Unicode Bidirectional Algorithm draws it at a
/// right-to-left base: each level run from the left, a right-to-left one
/// reversed and its mirrored characters mirrored; isolate marks dropped.
std::u32string Visual(const std::u32string& logical) {
    if (logical.empty())
        return {};
    const SBCodepointSequence sequence{SBStringEncodingUTF32, logical.data(), logical.size()};
    SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
    SBParagraphRef paragraph = SBAlgorithmCreateParagraph(algorithm, 0, logical.size(), 1);
    SBLineRef line = SBParagraphCreateLine(paragraph, 0, SBParagraphGetLength(paragraph));
    std::u32string out;
    const SBRun* runs = SBLineGetRunsPtr(line);
    for (SBUInteger r = 0; r < SBLineGetRunCount(line); ++r) {
        const bool odd = (runs[r].level & 1) != 0;
        for (SBUInteger k = 0; k < runs[r].length; ++k) {
            char32_t c =
                logical[odd ? runs[r].offset + runs[r].length - 1 - k : runs[r].offset + k];
            if (c == kFsi || c == kPdi)
                continue;
            if (const SBCodepoint mirror = odd ? SBCodepointGetMirror(c) : 0)
                c = mirror;
            out.push_back(c);
        }
    }
    SBLineRelease(line);
    SBParagraphRelease(paragraph);
    SBAlgorithmRelease(algorithm);
    return out;
}

/// What @p value, as written, draws with @p m's arguments in, by the
/// algorithm run over the text itself, each argument but a number and each
/// `{token}` isolated (FSI ... PDI); and the text as read.
std::pair<std::string, std::string> Oracle(std::string_view value, const Markers& m) {
    const std::size_t hash = value.find("##");
    const std::string_view body = value.substr(0, hash);
    std::string drawn;
    std::string read;
    std::size_t arg = 0;
    for (std::size_t start = 0;;) {
        const std::size_t eol = body.find('\n', start);
        const std::string_view line = body.substr(
            start, eol == std::string_view::npos ? std::string_view::npos : eol - start);
        std::u32string logical;
        for (std::size_t at = 0; at < line.size();) {
            std::size_t n = 0;
            if (line[at] == '%') {
                n = i18n::ConversionLength(line, at);
                if (n == 0 || line[at + n - 1] == '%') {
                    logical += U'%';
                    read += '%';
                    at += std::max<std::size_t>(n, 1);
                    continue;
                }
                const std::string& text = m.texts[arg];
                const bool number = m.numbers[arg];
                ++arg;
                if (!number)
                    logical.push_back(kFsi);
                logical += Decode(text);
                if (!number)
                    logical.push_back(kPdi);
                read += text;
                at += n;
                continue;
            }
            if (line[at] == '{' && (n = TokenLength(line, at)) > 0) {
                logical.push_back(kFsi);
                logical += Decode(line.substr(at, n));
                logical.push_back(kPdi);
                read += line.substr(at, n);
                at += n;
                continue;
            }
            unsigned c = 0;
            n = static_cast<std::size_t>(
                ImTextCharFromUtf8(&c, line.data() + at, line.data() + line.size()));
            logical.push_back(c);
            read += line.substr(at, n);
            at += n;
        }
        for (const char32_t c : Visual(logical))
            Append(drawn, c);
        if (eol == std::string_view::npos)
            break;
        drawn += '\n';
        read += '\n';
        start = eol + 1;
    }
    if (hash != std::string_view::npos) {
        drawn += value.substr(hash);
        read += value.substr(hash);
    }
    return {drawn, read};
}

} // namespace

TEST_CASE("Every value of a right-to-left catalog of every key comes back as written") {
    Shaper shaper;
    Loaded(shaper);
    const std::string en = ReadText(fs::path(WDX_LANG_DIR) / "en.ini");
    std::vector<std::string> values;
    for (const i18n::CatalogLine& line : i18n::ParseCatalog(en))
        values.push_back(Unescape(Pseudo(line.value, 0x05D0, 0x05D0)));
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::string> shaped;
    for (const std::string& value : values)
        shaped.push_back(shaper.Shape(value, true));
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
    std::printf("a pseudo-Hebrew catalog, %zu values, shaped and put in drawn order in %.1f ms\n",
                values.size(), took.count());
    std::vector<std::string> plain;
    for (std::size_t i = 0; i < values.size(); ++i) {
        INFO(values[i]);
        CHECK(shaper.Unshape(shaped[i], true) == values[i]);
        CHECK_FALSE(HasShapedScript(shaped[i]));
        if (values[i].find_first_of("%{") == std::string::npos && HasShapedScript(values[i]))
            plain.push_back(values[i]);
    }

    // D20's rule alone, which reads back text code joins: the values with no
    // slot, on a shaper that has no template, a line break keeping each
    // from being found as a value. Its limit: digits and Latin words beside
    // each other read in one order, "12 abc" and "abc 12" drawn alike.
    Shaper rule;
    Loaded(rule);
    std::size_t read = 0;
    std::string misses;
    for (const std::string& value : plain) {
        if (rule.Unshape(rule.Shape(value, true) + "\n", true) == value + "\n")
            ++read;
        else if (misses.size() < 4000)
            misses += value + "\n";
    }
    std::printf(
        "a pseudo-Hebrew catalog: %zu of %zu values with no slot read back by D20's rule alone\n",
        read, plain.size());
    INFO(misses);
    CHECK(read == plain.size());
}

namespace {

bool SameTable(const Shaper& a, const Shaper& b) {
    if (a.size() != b.size())
        return false;
    for (const Script s : kScripts)
        if (a.Prebaked(s) != b.Prebaked(s))
            return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char32_t code = shaping::kFirstCode + static_cast<char32_t>(i);
        if (!(*a.Find(code) == *b.Find(code)))
            return false;
    }
    return true;
}

double PrebakeMs(Shaper& shaper, const fs::path& cache, bool& cached) {
    REQUIRE(shaper.Load(WDX_FONTS_DIR));
    const auto start = std::chrono::steady_clock::now();
    cached = shaper.Prebake(cache);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
        .count();
}

} // namespace

TEST_CASE("The pre-baked table is cached, and a cache that does not fit is shaped again") {
    const fs::path dir = fs::temp_directory_path() / "wdx_text_shaping_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path cache = dir / "shaped_glyphs.bin";
    Shaper shaped;
    bool cached = true;
    const double shapedMs = PrebakeMs(shaped, cache, cached);
    CHECK_FALSE(cached);
    REQUIRE(fs::exists(cache));
    CHECK_FALSE(fs::exists(dir / "shaped_glyphs.bin.tmp"));

    Shaper read;
    const double readMs = PrebakeMs(read, cache, cached);
    std::printf("pre-baked table: shaped in %.1f ms, read from the cache in %.1f ms\n", shapedMs,
                readMs);
    CHECK(cached);
    CHECK(SameTable(shaped, read));
    // Its pre-baked glyphs are as good as shaped ones: a value shaped after
    // comes back as written.
    const std::string hindi = U8(u8"क्षत्रिय विद्या");
    CHECK(read.Unshape(read.Shape(hindi)) == hindi);
    const std::string arabic = U8(u8"تصدير إلى MDX...");
    CHECK(read.Unshape(read.Shape(arabic, true), true) == arabic);

    const auto damaged = [&](auto&& damage) {
        std::string bytes = ReadText(cache);
        damage(bytes);
        std::ofstream(cache, std::ios::binary | std::ios::trunc) << bytes;
        Shaper again;
        bool fromCache = true;
        PrebakeMs(again, cache, fromCache);
        CHECK_FALSE(fromCache);
        CHECK(SameTable(shaped, again));
    };
    // Short; written under another key; a record past the font's glyphs.
    damaged([](std::string& b) { b.resize(b.size() - 3); });
    damaged([](std::string& b) { b[12] ^= 1; });
    damaged([](std::string& b) { b[b.size() - 13] = '\xFF'; });
    // Each shaped again wrote the cache afresh.
    Shaper last;
    PrebakeMs(last, cache, cached);
    CHECK(cached);
    fs::remove_all(dir);
}

TEST_CASE("Every shaped glyph is baked, and the atlas fits 8192 x 8192 up to 300 percent") {
    for (float scale : {1.0f, 2.0f, 3.0f}) {
        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        FontExtras extras;
        extras.catalogDirs = {WDX_LANG_DIR, WDX_TEST_LANG_DIR};
        extras.addSources = [dirs = extras.catalogDirs](float unitScale) {
            shaping::AddAtlasSource(WDX_FONTS_DIR, {}, dirs, unitScale);
        };
        ApplyImGuiDpiScale(scale, WDX_FONTS_DIR, extras);
        unsigned char* pixels = nullptr;
        int width = 0;
        int height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
        ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
        font->Flags |= ImFontFlags_NoLoadGlyphs;

        const Shaper& shaper = shaping::Viewer();
        std::printf("font atlas at %.0f%% with %zu shaped glyphs: %d x %d\n", scale * 100.0f,
                    shaper.size(), width, height);
        INFO("scale " << scale);
        CHECK(width <= 8192);
        CHECK(height <= 8192);
        bool merged = false;
        for (const ImFontConfig* src : font->Sources)
            merged |= std::string_view(src->Name) == "shaped text";
        CHECK(merged);
        std::size_t left = 0;
        int inked = 0;
        for (std::size_t i = 0; i < shaper.size(); ++i) {
            const auto code = static_cast<ImWchar>(shaping::kFirstCode + i);
            if (!baked->IsGlyphLoaded(code)) {
                ++left;
                continue;
            }
            inked += baked->FindGlyphNoFallback(code)->Visible;
        }
        CHECK(left == 0);
        CHECK(inked > 0);
        ImGui::DestroyContext(ctx);
    }
}

TEST_CASE("i18n::Format puts each argument where a right-to-left value draws it") {
    shaping::Shaper& viewer = shaping::Viewer();
    if (!viewer.Loaded()) {
        REQUIRE(viewer.Load(WDX_FONTS_DIR));
        viewer.Prebake();
    }
    // Every key of English in two pseudo scripts: Thaana and N'Ko letters,
    // which are drawn unshaped, and Hebrew letters, which are shaped.
    const fs::path dir = fs::temp_directory_path() / "wdx_text_shaping_packs";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string en = ReadText(fs::path(WDX_LANG_DIR) / "en.ini");
    const std::vector<i18n::CatalogLine> lines = i18n::ParseCatalog(en);
    {
        std::string thaana = "language.direction=rtl\n";
        std::string hebrew = "language.direction=rtl\n";
        for (const i18n::CatalogLine& line : lines) {
            thaana += std::string(line.key) + "=" + Pseudo(line.value, 0x0780, 0x07CA) + "\n";
            hebrew += std::string(line.key) + "=" + Pseudo(line.value, 0x05D0, 0x05D0) + "\n";
        }
        std::ofstream(dir / "qaa.ini", std::ios::binary) << thaana;
        std::ofstream(dir / "qab.ini", std::ios::binary) << hebrew;
    }
    i18n::Localizer& localizer = i18n::Localizer::instance();
    localizer.setShaping({&shaping::ShapeValue, &shaping::UnshapeText, &shaping::FirstStrongRtl});
    localizer.load(WDX_LANG_DIR, dir.string(), "qaa");
    REQUIRE(localizer.current() == "qaa");
    REQUIRE(localizer.rtl());

    // Drawn as the algorithm draws the text itself, its arguments in.
    std::size_t checked = 0;
    std::size_t skipped = 0;
    std::size_t wrong = 0;
    std::size_t wrongRead = 0;
    std::string misses;
    for (const i18n::CatalogLine& line : lines) {
        const std::string key(line.key);
        if (key.starts_with("language."))
            continue;
        const Markers m = MarkersFor(localizer.english(key.c_str()));
        // A sign printed before a number stays with it in the drawn text,
        // where the algorithm would move it; a modifier token is the
        // keyboard's name, not the pack's.
        if (m.signed_ || line.value.find("{mod.") != std::string_view::npos) {
            ++skipped;
            continue;
        }
        ++checked;
        const auto [drawn, read] = Oracle(Unescape(Pseudo(line.value, 0x0780, 0x07CA)), m);
        const std::string got = localizer.format(key.c_str(), m.args, false);
        const std::string logical = localizer.format(key.c_str(), m.args, true);
        wrongRead += logical != read;
        if (got != drawn) {
            ++wrong;
            if (misses.size() < 4000)
                misses += key + "\n  drawn: " + got + "\n  wants: " + drawn + "\n";
        }
    }
    std::printf("a pseudo-Thaana catalog: %zu values formatted as the algorithm draws them, %zu "
                "not, %zu skipped\n",
                checked - wrong, wrong, skipped);
    INFO(misses);
    CHECK(checked > 3000);
    CHECK(wrong == 0);
    CHECK(wrongRead == 0);

    // Formatted, drawn, and read back by D20's rule: what leaves ImGui.
    localizer.setLanguage("qab");
    REQUIRE(localizer.rtl());
    // A value with no letter of its own, "%s: %d", reads back as drawn: its
    // text could be the user's.
    std::size_t withArgs = 0;
    std::size_t readBack = 0;
    std::size_t unlettered = 0;
    misses.clear();
    for (const i18n::CatalogLine& line : lines) {
        const std::string key(line.key);
        const Markers m = MarkersFor(localizer.english(key.c_str()));
        if (key.starts_with("language.") || m.args.empty())
            continue;
        const std::string shown = localizer.format(key.c_str(), m.args, false);
        if (shown.find_first_of("\xEE\xEF") == std::string::npos) {
            ++unlettered;
            continue;
        }
        ++withArgs;
        const std::string back = localizer.unshape(shown);
        const std::string want = localizer.format(key.c_str(), m.args, true);
        if (back == want)
            ++readBack;
        else if (misses.size() < 6000)
            misses += key + "\n  back: " + back + "\n  want: " + want + "\n";
    }
    std::printf("a pseudo-Hebrew catalog: %zu of %zu values with arguments read back as written, "
                "%zu with no letter\n",
                readBack, withArgs, unlettered);
    INFO(misses);
    CHECK(readBack == withArgs);

    localizer.setShaping({});
    localizer.load(WDX_LANG_DIR, {}, "en");
    fs::remove_all(dir);
}
