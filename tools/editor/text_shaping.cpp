// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "text_shaping.h"

#include "catalog_rules.h"
#include "localization.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <SheenBidi/SheenBidi.h>
#include <hb.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <unordered_map>
#include <utility>

// Our own copy of stb_truetype, as Dear ImGui compiles its own: the atlas
// rasterises a shaped glyph by its index, which ImGui's loader cannot. Its
// stand-in for stb_rect_pack is renamed, since imgui_internal.h declares the
// real one's node.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define stbrp_node wdx_stbtt_stbrp_node
#include "imstb_truetype.h"
#undef stbrp_node
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace whiteout::flakes::shaping {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kScripts = static_cast<std::size_t>(Script::Count);

struct ScriptFont {
    const char* file;
    char32_t first;
    char32_t last;
    hb_script_t script;
    const char* language;
};
// The fonts imgui_theme merges over these blocks, at the same em as SC. The
// language pins the shaping, which would otherwise follow the machine's locale.
constexpr std::array<ScriptFont, kScripts> kFonts = {{
    {"NotoSansThai-Medium.ttf", 0x0E00, 0x0E7F, HB_SCRIPT_THAI, "th"},
    {"NotoSansDevanagari-Medium.ttf", 0x0900, 0x097F, HB_SCRIPT_DEVANAGARI, "hi"},
    {"NotoSansArabicUI-Medium.ttf", 0x0600, 0x06FF, HB_SCRIPT_ARABIC, "ar"},
    {"NotoSansHebrew-Medium.ttf", 0x0590, 0x05FF, HB_SCRIPT_HEBREW, "he"},
}};

/// The script whose font shapes @p c, or -1.
int ScriptOf(char32_t c) {
    for (std::size_t i = 0; i < kScripts; ++i)
        if (c >= kFonts[i].first && c <= kFonts[i].last)
            return static_cast<int>(i);
    return -1;
}

/// ZWNJ and ZWJ: they steer the shaping of the letters around them.
bool Joiner(char32_t c) {
    return c == 0x200C || c == 0x200D;
}

bool RightToLeft(char32_t c) {
    const SBBidiType type = SBCodepointGetBidiType(c);
    return type == SBBidiTypeR || type == SBBidiTypeAL;
}

/// The code point at @p at and its length; a malformed byte reads alone.
std::pair<char32_t, std::size_t> Decode(std::string_view s, std::size_t at) {
    const auto byte = [&s](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned char lead = byte(at);
    if (lead < 0x80)
        return {lead, 1};
    const std::size_t n = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
    if (n == 0 || at + n > s.size())
        return {0xFFFD, 1};
    char32_t c = lead & (0x7Fu >> n);
    for (std::size_t i = 1; i < n; ++i) {
        if ((byte(at + i) & 0xC0) != 0x80)
            return {0xFFFD, 1};
        c = c << 6 | (byte(at + i) & 0x3F);
    }
    return {c, n};
}

/// Whether @p text holds a right-to-left letter. Those live in U+0590-08FF,
/// U+FB1D-FEFF and past U+10800: only code points led by those bytes are
/// looked up, so Thai or Cyrillic text costs a byte compare.
bool HasRightToLeft(std::string_view text) {
    for (std::size_t at = 0; at < text.size(); ++at) {
        const auto b = static_cast<unsigned char>(text[at]);
        const auto next = at + 1 < text.size() ? static_cast<unsigned char>(text[at + 1]) : 0;
        const bool maybe = (b >= 0xD6 && b <= 0xDF) ||
                           (b == 0xE0 && next >= 0xA0 && next <= 0xA3) ||
                           (b == 0xEF && next >= 0xAC && next <= 0xBB) || b == 0xF0;
        if (maybe && RightToLeft(Decode(text, at).first))
            return true;
    }
    return false;
}

void Append(std::string& out, char32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | c >> 6));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | c >> 12));
        out.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | c >> 18));
        out.push_back(static_cast<char>(0x80 | (c >> 12 & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c >> 6 & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

/// Whether @p text may hold a letter of a shaped script: Thai and Devanagari
/// are led by 0xE0 in UTF-8, Hebrew and Arabic by 0xD6 to 0xDB.
bool MayShape(std::string_view text) {
    for (const char ch : text) {
        const auto b = static_cast<unsigned char>(ch);
        if (b == 0xE0 || (b >= 0xD6 && b <= 0xDB))
            return true;
    }
    return false;
}

/// The length of the `{token}` at @p at, which code replaces after tr() (a
/// hotkey's name, a step number), or 0.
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

std::string ReadText(const fs::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return {};
    std::string text(static_cast<std::size_t>(std::max<std::streamoff>(f.tellg(), 0)), '\0');
    f.seekg(0);
    f.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(f.gcount()));
    return text;
}

/// FNV-1a, 64-bit: what the pre-baked cache is keyed by.
struct Fnv {
    std::uint64_t h = 0xCBF29CE484222325ull;
    void Add(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
            h = (h ^ p[i]) * 0x100000001B3ull;
    }
    void Add(std::string_view s) {
        Add(s.data(), s.size());
        Add("", 1); // so "ab"+"c" and "a"+"bc" differ
    }
};

// The cache: the magic, the format, the key, the glyph count, then each
// script's pre-baked count, then a record per glyph. Little-endian, as written.
constexpr char kCacheMagic[8] = {'W', 'D', 'X', 'S', 'H', 'A', 'P', 'E'};
constexpr std::uint32_t kCacheFormat = 2;
constexpr std::size_t kCacheHeader = sizeof(kCacheMagic) + 4 + 8 + 4 + 4 * kScripts;
constexpr std::size_t kCacheRecord = 1 + 4 * 4;

template <typename T>
void Put(std::string& out, T v) {
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}
template <typename T>
T Take(const char*& p) {
    T v;
    std::memcpy(&v, p, sizeof(v));
    p += sizeof(v);
    return v;
}

struct GlyphHash {
    std::size_t operator()(const Glyph& g) const noexcept {
        std::uint64_t h = static_cast<std::uint64_t>(g.script) << 32 | g.id;
        for (const i32 v : {g.dx, g.dy, g.advance})
            h = (h ^ static_cast<std::uint32_t>(v)) * 0x9E3779B97F4A7C15ull;
        return static_cast<std::size_t>(h ^ h >> 29);
    }
};

struct TextHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};
template <typename V>
using TextMap = std::unordered_map<std::string, V, TextHash, std::equal_to<>>;

struct Font {
    std::vector<unsigned char> bytes;
    hb_face_t* face = nullptr;
    hb_font_t* font = nullptr;
    stbtt_fontinfo info{};
    bool ok = false;

    Font() = default;
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
    ~Font() {
        Reset();
    }
    void Reset() {
        hb_font_destroy(font);
        hb_face_destroy(face);
        font = nullptr;
        face = nullptr;
        bytes.clear();
        ok = false;
    }
    bool Has(char32_t c) const {
        hb_codepoint_t glyph = 0;
        return hb_font_get_nominal_glyph(font, c, &glyph) != 0;
    }
};

/// Pieces joined into one word of a pre-baked list.
std::string Word(std::initializer_list<std::u32string_view> pieces) {
    std::string w;
    for (const std::u32string_view piece : pieces)
        for (const char32_t c : piece)
            Append(w, c);
    return w;
}

std::u32string_view One(const char32_t& c) {
    return c ? std::u32string_view(&c, 1) : std::u32string_view();
}

// The pre-baked words of each script (D13.4), each list in a fixed order. The
// combinations measured for the design (§6) come first; then what a UI text
// needs beyond them: each letter alone, and the glyphs whose advance or form
// depends on a neighbour those leave out.
std::vector<std::string> ThaiWords(const Font& font) {
    std::vector<std::string> words;
    const auto range = [](char32_t a, char32_t b) {
        std::vector<char32_t> out;
        for (char32_t c = a; c <= b; ++c)
            out.push_back(c);
        return out;
    };
    const std::vector<char32_t> consonants = range(0x0E01, 0x0E2E);
    const char32_t above[] = {0, 0x0E31, 0x0E34, 0x0E35, 0x0E36, 0x0E37, 0x0E47};
    const char32_t below[] = {0, 0x0E38, 0x0E39, 0x0E3A};
    const char32_t tones[] = {0, 0x0E48, 0x0E49, 0x0E4A, 0x0E4B, 0x0E4C};
    for (const char32_t c : range(0x0E01, 0x0E5B))
        if (font.Has(c))
            words.push_back(Word({One(c)}));
    for (const char32_t& c : consonants)
        for (const char32_t& a : above)
            for (const char32_t& t : tones)
                words.push_back(Word({One(c), One(a), One(t)}));
    for (const char32_t& c : consonants)
        for (const char32_t& b : below)
            for (const char32_t& t : tones)
                words.push_back(Word({One(c), One(b), One(t)}));
    // Sara am under a tone mark; a leading vowel kerned to the consonant after it.
    const char32_t am = 0x0E33;
    for (const char32_t& c : consonants)
        for (const char32_t& t : tones)
            words.push_back(Word({One(c), One(t), One(am)}));
    for (const char32_t& lead : range(0x0E40, 0x0E44))
        for (const char32_t& c : consonants)
            words.push_back(Word({One(lead), One(c)}));
    return words;
}

std::vector<std::string> DevanagariWords(const Font& font) {
    std::vector<std::string> words;
    std::vector<char32_t> consonants;
    for (char32_t c = 0x0915; c <= 0x0939; ++c)
        consonants.push_back(c);
    std::vector<char32_t> matras = {0};
    for (char32_t c = 0x093E; c <= 0x094C; ++c)
        matras.push_back(c);
    const char32_t signs[] = {0, 0x0901, 0x0902, 0x0903};
    const char32_t virama = 0x094D;
    const char32_t nukta = 0x093C;
    // The consonants a nukta goes under in Hindi, Urdu loans and transliteration.
    const char32_t nuktaBases[] = {0x0915, 0x0916, 0x0917, 0x091C, 0x0921, 0x0922,
                                   0x092B, 0x092F, 0x0928, 0x0930, 0x0933};
    std::vector<char32_t> vowels;
    for (char32_t c = 0x0904; c <= 0x0914; ++c)
        vowels.push_back(c);
    vowels.insert(vowels.end(), {0x0960, 0x0961});
    for (char32_t c = 0x0972; c <= 0x0977; ++c)
        vowels.push_back(c);

    for (char32_t c = 0x0900; c <= 0x097F; ++c)
        if (font.Has(c))
            words.push_back(Word({One(c)}));
    for (const char32_t& c : consonants)
        for (const char32_t& m : matras)
            for (const char32_t& s : signs)
                words.push_back(Word({One(c), One(m), One(s)}));
    for (const char32_t& a : consonants)
        for (const char32_t& b : consonants)
            for (const char32_t& m : matras)
                words.push_back(Word({One(a), One(virama), One(b), One(m)}));
    for (const char32_t& n : nuktaBases)
        for (const char32_t& m : matras)
            for (const char32_t& s : signs)
                words.push_back(Word({One(n), One(nukta), One(m), One(s)}));
    // A virama at the end of a word, after a plain consonant or a nukta one.
    for (const char32_t& c : consonants)
        words.push_back(Word({One(c), One(virama)}));
    for (const char32_t& n : nuktaBases)
        words.push_back(Word({One(n), One(nukta), One(virama)}));
    for (const char32_t& v : vowels)
        if (font.Has(v))
            for (const char32_t& s : signs)
                words.push_back(Word({One(v), One(s)}));
    for (const char32_t& n : nuktaBases)
        for (const char32_t& b : consonants)
            for (const char32_t& m : matras)
                words.push_back(Word({One(n), One(nukta), One(virama), One(b), One(m)}));
    return words;
}

std::vector<std::string> ArabicWords(const Font& font) {
    std::vector<std::string> words;
    for (char32_t c = 0x0600; c <= 0x06FF; ++c)
        if (font.Has(c))
            words.push_back(Word({One(c)}));
    // The letters Arabic, Persian and Urdu write: the Arabic block's up to yeh
    // (tatweel is no letter), then the others' own.
    std::vector<char32_t> letters;
    for (char32_t c = 0x0620; c <= 0x064A; ++c)
        if (c != 0x0640 && font.Has(c))
            letters.push_back(c);
    for (const char32_t c : {0x0679, 0x067E, 0x0686, 0x0688, 0x0691, 0x0698, 0x06A9, 0x06AF, 0x06BA,
                             0x06BE, 0x06C0, 0x06C1, 0x06C2, 0x06C3, 0x06CC, 0x06D2, 0x06D3})
        if (font.Has(c))
            letters.push_back(c);
    // Each piece in its four joining forms: a ZWJ stands for the letter it
    // would join.
    const char32_t zwj = 0x200D;
    const auto forms = [&](std::u32string_view s) {
        words.push_back(Word({s}));
        words.push_back(Word({One(zwj), s}));
        words.push_back(Word({s, One(zwj)}));
        words.push_back(Word({One(zwj), s, One(zwj)}));
    };
    for (const char32_t& c : letters)
        forms(One(c));
    // Every pair: contextual forms, lam-alef, kerning.
    for (const char32_t a : letters)
        for (const char32_t b : letters) {
            const char32_t pair[] = {a, b};
            forms(std::u32string_view(pair, 2));
        }
    // The marks ordinary text carries: tanwin fatha, shadda, hamza above,
    // superscript alef, shadda with fatha or with tanwin fatha. Escaped, as
    // the viewer is not built with /utf-8.
    const std::u32string_view marks[] = {U"\u064B", U"\u0651",       U"\u0654",
                                         U"\u0670", U"\u064E\u0651", U"\u064B\u0651"};
    for (const char32_t c : letters)
        for (const std::u32string_view m : marks) {
            std::u32string piece(1, c);
            piece += m;
            forms(piece);
        }
    return words;
}

std::vector<std::string> HebrewWords(const Font& font) {
    std::vector<std::string> words;
    for (char32_t c = 0x0590; c <= 0x05FF; ++c)
        if (font.Has(c))
            words.push_back(Word({One(c)}));
    // Every pair of letters, for kerning.
    for (char32_t a = 0x05D0; a <= 0x05EA; ++a)
        for (char32_t b = 0x05D0; b <= 0x05EA; ++b)
            if (font.Has(a) && font.Has(b))
                words.push_back(Word({One(a), One(b)}));
    return words;
}

std::vector<std::string> PrebakedWords(Script script, const Font& font) {
    switch (script) {
    case Script::Thai:
        return ThaiWords(font);
    case Script::Devanagari:
        return DevanagariWords(font);
    case Script::Arabic:
        return ArabicWords(font);
    case Script::Hebrew:
        return HebrewWords(font);
    case Script::Count:
        break;
    }
    return {};
}

/// The direction a catalog file is written in (D17): its `language.direction`,
/// else the first strong letter of its `language.name`.
bool CatalogRtl(const std::vector<i18n::CatalogLine>& lines) {
    std::string_view direction;
    std::string_view name;
    for (const i18n::CatalogLine& line : lines) {
        if (line.key == "language.direction")
            direction = line.value;
        else if (line.key == "language.name")
            name = line.value;
    }
    return direction == "rtl" || (direction != "ltr" && FirstStrongRtl(name));
}

/// A conversion, `%%`, a stray '%' or a `{token}` of a line: one character
/// in the analysis, its text put back in its place (D18).
struct Slot {
    std::string_view text;
    int arg = -1; ///< The argument it takes, or -1.
};

/// One piece of drawn text, as Unshape reads it back.
struct Item {
    enum class Kind : u8 { Rtl, Ltr, Neutral };
    Kind kind;
    std::string text;       ///< As written.
    std::string_view drawn; ///< As drawn, in the line it was read from.
};

/// A value cut at the slots i18n::Format fills: the text between them as it
/// prints it, each "%%" and stray '%' one '%'; and each slot, a conversion
/// that takes an argument or a `{token}`, as written.
struct Split {
    std::vector<std::string> pieces = {{}};
    std::vector<std::string_view> slots;
};

Split SplitSlots(std::string_view text) {
    Split s;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t n = 0;
        if (text[at] == '%') {
            n = i18n::ConversionLength(text, at);
            if (n == 0 || text[at + n - 1] == '%') {
                s.pieces.back() += '%';
                at += std::max<std::size_t>(n, 1);
                continue;
            }
        } else if (text[at] == '{') {
            n = TokenLength(text, at);
        }
        if (n > 0) {
            s.slots.push_back(text.substr(at, n));
            s.pieces.emplace_back();
            at += n;
            continue;
        }
        s.pieces.back() += text[at++];
    }
    return s;
}

/// The last code point of @p s, or 0.
char32_t LastCodePoint(std::string_view s) {
    std::size_t at = s.size();
    while (at > 0 && (static_cast<unsigned char>(s[at - 1]) & 0xC0) == 0x80)
        --at;
    return at > 0 ? Decode(s, at - 1).first : 0;
}

} // namespace

/// What one shaped run was written as.
struct Written {
    std::string text;
    bool rtl = false; ///< Shaped right to left: its glyphs are in drawn order.
};

struct Shaper::Impl {
    std::array<Font, kScripts> fonts;
    bool loaded = false;
    hb_buffer_t* buffer = hb_buffer_create();
    std::vector<Glyph> glyphs; ///< By code point, from kFirstCode.
    std::unordered_map<Glyph, char32_t, GlyphHash> codes;
    std::array<std::size_t, kScripts> prebaked{};
    /// A shaped run, as UTF-8, and the run as written: the first one shaped
    /// that way, when two are.
    TextMap<Written> written;
    /// A run as written, after a byte for its direction, and what it was
    /// shaped into: a word a catalog repeats, and every run the Localizer
    /// shapes after the atlas did, is a lookup.
    TextMap<std::string> shapedRuns;
    /// A value put in drawn order (D18), after a byte for its direction, and
    /// what it became; then the way back.
    struct Ordered {
        std::string text;
        std::vector<u8> order;
    };
    TextMap<Ordered> ordered;
    TextMap<std::string> values;
    /// A drawn value with slots, for text formatted with it: the text between
    /// its slots, drawn and written, and the drawn slot of each written one.
    struct Template {
        std::vector<std::string> drawn;
        std::vector<std::string> written;
        std::vector<u16> from;
        std::size_t literal = 0; ///< The drawn text's length: the longest match wins.
    };
    std::vector<Template> templates;
    /// By the first code point of the drawn text, or else of its end; loose
    /// when it starts and ends with a slot.
    std::unordered_map<char32_t, std::vector<u32>> templatesByFirst;
    std::unordered_map<char32_t, std::vector<u32>> templatesByLast;
    std::vector<u32> looseTemplates;
    std::size_t longest = 0; ///< The longest shaped run, in code points.
    bool fullSaid = false;
    std::vector<Glyph> scratch;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() {
        hb_buffer_destroy(buffer);
    }

    /// HarfBuzz's glyphs for one run of @p script, into `scratch`, in drawn
    /// order: right to left for @p rtl.
    void ShapeRun(std::size_t script, std::string_view run, bool rtl) {
        const ScriptFont& def = kFonts[script];
        hb_buffer_clear_contents(buffer);
        hb_buffer_add_utf8(buffer, run.data(), static_cast<int>(run.size()), 0,
                           static_cast<int>(run.size()));
        hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_set_script(buffer, def.script);
        hb_buffer_set_language(buffer, hb_language_from_string(def.language, -1));
        hb_shape(fonts[script].font, buffer, nullptr, 0);
        unsigned count = 0;
        const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buffer, &count);
        const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buffer, &count);
        scratch.clear();
        for (unsigned i = 0; i < count; ++i)
            scratch.push_back({static_cast<Script>(script), info[i].codepoint, pos[i].x_offset,
                               pos[i].y_offset, pos[i].x_advance});
    }

    /// The code point of @p g, assigned now if it is new; 0 when the table is full.
    char32_t Assign(const Glyph& g) {
        if (const auto it = codes.find(g); it != codes.end())
            return it->second;
        if (glyphs.size() >= kCapacity)
            return 0;
        const char32_t code = kFirstCode + static_cast<char32_t>(glyphs.size());
        glyphs.push_back(g);
        codes.emplace(g, code);
        return code;
    }

    /// Whether @p script's letters are written right to left.
    static bool RtlScript(std::size_t script) {
        return static_cast<Script>(script) == Script::Arabic ||
               static_cast<Script>(script) == Script::Hebrew;
    }

    /// The pre-baked table from @p file, when it was written under @p key.
    bool ReadCache(const fs::path& file, std::uint64_t key) {
        const std::string data = ReadText(file);
        if (data.size() < kCacheHeader ||
            std::memcmp(data.data(), kCacheMagic, sizeof(kCacheMagic)) != 0)
            return false;
        const char* p = data.data() + sizeof(kCacheMagic);
        if (Take<std::uint32_t>(p) != kCacheFormat || Take<std::uint64_t>(p) != key)
            return false;
        const std::uint32_t count = Take<std::uint32_t>(p);
        std::array<std::size_t, kScripts> counts{};
        std::size_t sum = 0;
        for (std::size_t& n : counts)
            sum += n = Take<std::uint32_t>(p);
        if (count > kCapacity || sum != count || data.size() != kCacheHeader + count * kCacheRecord)
            return false;
        for (std::uint32_t i = 0; i < count; ++i) {
            Glyph g;
            const auto script = Take<std::uint8_t>(p);
            g.id = Take<std::uint32_t>(p);
            g.dx = Take<std::int32_t>(p);
            g.dy = Take<std::int32_t>(p);
            g.advance = Take<std::int32_t>(p);
            if (script >= kScripts || !fonts[script].ok ||
                g.id >= hb_face_get_glyph_count(fonts[script].face))
                break;
            g.script = static_cast<Script>(script);
            if (!codes.emplace(g, kFirstCode + static_cast<char32_t>(glyphs.size())).second)
                break;
            glyphs.push_back(g);
        }
        if (glyphs.size() != count) {
            glyphs.clear();
            codes.clear();
            return false;
        }
        prebaked = counts;
        return true;
    }

    /// The pre-baked table into @p file, through a file beside it: a reader
    /// never sees half of it. A folder it cannot write leaves no cache.
    void WriteCache(const fs::path& file, std::uint64_t key) const {
        std::string data(kCacheMagic, sizeof(kCacheMagic));
        Put(data, kCacheFormat);
        Put(data, key);
        Put(data, static_cast<std::uint32_t>(glyphs.size()));
        for (const std::size_t n : prebaked)
            Put(data, static_cast<std::uint32_t>(n));
        for (const Glyph& g : glyphs) {
            Put(data, static_cast<std::uint8_t>(g.script));
            Put(data, g.id);
            Put(data, g.dx);
            Put(data, g.dy);
            Put(data, g.advance);
        }
        fs::path temp = file;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out.write(data.data(), static_cast<std::streamsize>(data.size())))
                return;
        }
        std::error_code ec;
        fs::rename(temp, file, ec);
        if (ec)
            fs::remove(temp, ec);
    }

    /// @p run of @p script as code points in drawn order, or as written when
    /// they do not fit.
    std::string ShapedRun(std::size_t script, std::string_view run, bool rtl) {
        std::string key(1, rtl ? 'r' : 'l');
        key += run;
        if (const auto it = shapedRuns.find(key); it != shapedRuns.end())
            return it->second;
        ShapeRun(script, run, rtl);
        std::string shaped;
        for (const Glyph& g : scratch) {
            const char32_t code = Assign(g);
            if (code == 0) {
                if (!fullSaid)
                    std::fprintf(stderr,
                                 "[fonts] the %zu shaped glyphs are all taken: text past them "
                                 "shows unshaped\n",
                                 kCapacity);
                fullSaid = true;
                return std::string(run);
            }
            Append(shaped, code);
        }
        if (shaped.empty())
            return std::string(run);
        if (written.try_emplace(shaped, Written{std::string(run), rtl}).second)
            longest = std::max(longest, scratch.size());
        shapedRuns.emplace(std::move(key), shaped);
        return shaped;
    }

    /// @p value with each run shaped in its script's own direction, in place:
    /// a left-to-right value with no right-to-left letter.
    std::string ShapeInPlace(std::string_view value) {
        std::string out;
        out.reserve(value.size());
        std::size_t at = 0;
        while (at < value.size()) {
            const auto [c, n] = Decode(value, at);
            const int script = ScriptOf(c);
            if (script < 0 || !fonts[static_cast<std::size_t>(script)].ok) {
                out.append(value.substr(at, n));
                at += n;
                continue;
            }
            // The run: this script's letters, and the joiners among them.
            std::size_t end = at + n;
            while (end < value.size()) {
                const auto [d, k] = Decode(value, end);
                if (ScriptOf(d) != script && !Joiner(d))
                    break;
                end += k;
            }
            // Arabic's digits alone read left to right.
            const auto s = static_cast<std::size_t>(script);
            const std::string_view run = value.substr(at, end - at);
            out += ShapedRun(s, run, RtlScript(s) && HasRightToLeft(run));
            at = end;
        }
        return out;
    }

    /// One line of a value in drawn order (D18): @p line's conversions and
    /// tokens stand as one character while SheenBidi resolves the levels at the base
    /// direction @p rtl; then each level run is written left to right, its
    /// pieces reversed when it is right to left, each script run shaped in the
    /// run's direction, each mirrored character mirrored. Conversion slots
    /// are written with @p conversions in order, and their arguments go to
    /// @p order.
    void OrderLine(std::string_view line, bool rtl, int& args,
                   const std::vector<std::string_view>& conversions, std::string& out,
                   std::vector<u8>& order) {
        std::u32string text;
        std::vector<int> slotOf;
        std::vector<Slot> slots;
        for (std::size_t at = 0; at < line.size();) {
            std::size_t n = 0;
            int arg = -1;
            // A number reads as a digit, so "%d%%" keeps its sign beside it as
            // the bidi algorithm keeps "50%"; text and tokens read as neutrals.
            char32_t stands = 0xFFFC;
            if (line[at] == '%') {
                n = i18n::ConversionLength(line, at);
                const char kind = n > 0 ? line[at + n - 1] : '%';
                if (kind != '%')
                    arg = args++;
                if (kind == '%')
                    stands = U'%';
                else if (std::string_view("diuofFgG").find(kind) != std::string_view::npos)
                    stands = U'0';
                n = std::max<std::size_t>(n, 1);
            } else if (line[at] == '{') {
                n = TokenLength(line, at);
            }
            if (n > 0) {
                slotOf.push_back(static_cast<int>(slots.size()));
                slots.push_back({line.substr(at, n), arg});
                text.push_back(stands);
                at += n;
                continue;
            }
            const auto [c, k] = Decode(line, at);
            text.push_back(c);
            slotOf.push_back(-1);
            at += k;
        }
        if (text.empty())
            return;

        const SBCodepointSequence sequence{SBStringEncodingUTF32, text.data(), text.size()};
        SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
        SBParagraphRef paragraph =
            SBAlgorithmCreateParagraph(algorithm, 0, text.size(), rtl ? 1 : 0);
        SBLineRef bidi = SBParagraphCreateLine(paragraph, 0, SBParagraphGetLength(paragraph));
        std::vector<char32_t> mirrored(text.size(), 0);
        SBMirrorLocatorRef mirror = SBMirrorLocatorCreate();
        SBMirrorLocatorLoadLine(mirror, bidi, text.data());
        while (SBMirrorLocatorMoveNext(mirror)) {
            const SBMirrorAgent* agent = SBMirrorLocatorGetAgent(mirror);
            mirrored[agent->index] = agent->mirror;
        }
        SBMirrorLocatorRelease(mirror);

        struct Unit {
            std::size_t begin, end;
            int script;
        };
        std::vector<Unit> units;
        const SBRun* runs = SBLineGetRunsPtr(bidi);
        for (SBUInteger r = 0, count = SBLineGetRunCount(bidi); r < count; ++r) {
            const std::size_t begin = runs[r].offset;
            const std::size_t end = begin + runs[r].length;
            const bool odd = (runs[r].level & 1) != 0;
            units.clear();
            for (std::size_t i = begin; i < end;) {
                const int script = slotOf[i] < 0 ? ScriptOf(text[i]) : -1;
                if (script < 0 || !fonts[static_cast<std::size_t>(script)].ok) {
                    units.push_back({i, i + 1, -1});
                    ++i;
                    continue;
                }
                std::size_t j = i + 1;
                while (j < end && slotOf[j] < 0 && (ScriptOf(text[j]) == script || Joiner(text[j])))
                    ++j;
                units.push_back({i, j, script});
                i = j;
            }
            if (odd)
                std::reverse(units.begin(), units.end());
            for (const Unit& u : units) {
                if (u.script >= 0) {
                    std::string run;
                    for (std::size_t i = u.begin; i < u.end; ++i)
                        Append(run, text[i]);
                    out += ShapedRun(static_cast<std::size_t>(u.script), run, odd);
                } else if (slotOf[u.begin] >= 0) {
                    const Slot& slot = slots[static_cast<std::size_t>(slotOf[u.begin])];
                    if (slot.arg < 0) {
                        out += slot.text;
                    } else {
                        out += conversions[order.size()];
                        order.push_back(static_cast<u8>(slot.arg));
                    }
                } else {
                    Append(out, odd && mirrored[u.begin] ? mirrored[u.begin] : text[u.begin]);
                }
            }
        }
        SBLineRelease(bidi);
        SBParagraphRelease(paragraph);
        SBAlgorithmRelease(algorithm);
    }

    /// @p value in drawn order, at the base direction @p rtl (D18).
    Ordered Order(std::string_view value, bool rtl) {
        // The ##id is cut first and put back untouched.
        const std::size_t hash = value.find("##");
        const std::string_view body = value.substr(0, hash);
        std::vector<std::string_view> conversions;
        for (std::size_t at = body.find('%'); at != std::string_view::npos;
             at = body.find('%', at + 1)) {
            const std::size_t n = i18n::ConversionLength(body, at);
            if (n > 0 && body[at + n - 1] != '%')
                conversions.push_back(body.substr(at, n));
            if (n > 0)
                at += n - 1;
        }
        Ordered result;
        int args = 0;
        for (std::size_t start = 0;;) {
            const std::size_t eol = body.find('\n', start);
            OrderLine(body.substr(start, eol == std::string_view::npos ? std::string_view::npos
                                                                       : eol - start),
                      rtl, args, conversions, result.text, result.order);
            if (eol == std::string_view::npos)
                break;
            result.text.push_back('\n');
            start = eol + 1;
        }
        // A stray '%' moved beside other text could start a conversion
        // snprintf would read: such a value keeps its written order.
        if (!conversions.empty() || body.find('%') != std::string_view::npos) {
            std::vector<std::string_view> drawn;
            for (std::size_t at = result.text.find('%'); at != std::string::npos;
                 at = result.text.find('%', at + 1)) {
                const std::size_t n = i18n::ConversionLength(result.text, at);
                if (n > 0 && result.text[at + n - 1] != '%')
                    drawn.push_back(std::string_view(result.text).substr(at, n));
                if (n > 0)
                    at += n - 1;
            }
            if (drawn != conversions)
                return {ShapeInPlace(value), {}};
        }
        if (hash != std::string_view::npos)
            result.text += value.substr(hash);
        bool inOrder = true;
        for (std::size_t i = 0; i < result.order.size(); ++i)
            inOrder = inOrder && result.order[i] == i;
        if (inOrder)
            result.order.clear();
        return result;
    }

    /// The pieces of one drawn line: each shaped run, matched longest first
    /// (two can touch), and each other character.
    std::vector<Item> Items(std::string_view line) const {
        std::vector<Item> items;
        const auto assigned = [this](char32_t c) {
            return c >= kFirstCode && c - kFirstCode < glyphs.size();
        };
        std::vector<std::size_t> marks;
        for (std::size_t at = 0; at < line.size();) {
            marks.clear();
            std::size_t end = at;
            while (end < line.size()) {
                const auto [c, n] = Decode(line, end);
                if (!assigned(c))
                    break;
                marks.push_back(end);
                end += n;
            }
            if (marks.empty()) {
                // A letter or a number not shaped is the user's own text, a
                // file name say, drawn in the order it is stored in: kept so.
                const auto [c, n] = Decode(line, at);
                const SBBidiType type = SBCodepointGetBidiType(c);
                const bool kept = type == SBBidiTypeL || type == SBBidiTypeR ||
                                  type == SBBidiTypeAL || type == SBBidiTypeEN ||
                                  type == SBBidiTypeAN;
                items.push_back({kept ? Item::Kind::Ltr : Item::Kind::Neutral,
                                 std::string(line.substr(at, n)), line.substr(at, n)});
                at += n;
                continue;
            }
            marks.push_back(end);
            const std::size_t count = marks.size() - 1;
            for (std::size_t i = 0; i < count;) {
                std::size_t length = std::min(longest, count - i);
                for (; length > 0; --length) {
                    const std::string_view run =
                        line.substr(marks[i], marks[i + length] - marks[i]);
                    const auto it = written.find(run);
                    if (it != written.end()) {
                        items.push_back({it->second.rtl ? Item::Kind::Rtl : Item::Kind::Ltr,
                                         it->second.text, run});
                        break;
                    }
                }
                if (length == 0) {
                    assert(!"a shaped glyph no run was shaped into");
                    const std::string_view glyph = line.substr(marks[i], marks[i + 1] - marks[i]);
                    items.push_back({Item::Kind::Ltr, std::string(glyph), glyph});
                    length = 1;
                }
                i += length;
            }
            at = end;
        }
        // A sign beside a number, the '%' of "50%", is kept with it.
        const auto number = [&](std::size_t i) {
            return items[i].kind == Item::Kind::Ltr && Number(items[i].text);
        };
        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].kind == Item::Kind::Neutral &&
                SBCodepointGetBidiType(Decode(items[i].text, 0).first) == SBBidiTypeET &&
                ((i > 0 && number(i - 1)) || (i + 1 < items.size() && number(i + 1))))
                items[i].kind = Item::Kind::Ltr;
        return items;
    }

    /// Whether @p text starts with a digit, or a sign kept with one.
    static bool Number(std::string_view text) {
        const SBBidiType t = SBCodepointGetBidiType(Decode(text, 0).first);
        return t == SBBidiTypeEN || t == SBBidiTypeAN || t == SBBidiTypeET;
    }

    /// [begin, end) of @p items as the units D20's rule reads from the right
    /// at a right-to-left base: each right-to-left piece and neutral alone,
    /// and each stretch from one left-to-right word or number to the last one
    /// before a right-to-left letter whole, in its own order.
    static std::vector<std::pair<std::size_t, std::size_t>> Units(const std::vector<Item>& items,
                                                                  std::size_t begin,
                                                                  std::size_t end) {
        std::vector<std::pair<std::size_t, std::size_t>> units;
        for (std::size_t i = begin; i < end;) {
            if (items[i].kind != Item::Kind::Ltr) {
                units.push_back({i, i + 1});
                ++i;
                continue;
            }
            // Digits alone end at a neutral, but for one separator between
            // two digits ("3.0"), as the algorithm keeps them.
            std::size_t last = i;
            bool letter = !Number(items[i].text);
            for (std::size_t j = i + 1; j < end && items[j].kind != Item::Kind::Rtl; ++j) {
                if (items[j].kind == Item::Kind::Ltr) {
                    if (!letter && j != last + 1)
                        break;
                    last = j;
                    letter = letter || !Number(items[j].text);
                } else if (!letter) {
                    const SBBidiType t = SBCodepointGetBidiType(Decode(items[j].text, 0).first);
                    if ((t != SBBidiTypeCS && t != SBBidiTypeES) || j != last + 1 || j + 1 >= end ||
                        items[j + 1].kind != Item::Kind::Ltr || !Number(items[j + 1].text))
                        break;
                    last = ++j;
                }
            }
            units.push_back({i, last + 1});
            i = last + 1;
        }
        return units;
    }

    /// A drawn line back in logical order by D20's rule: at a right-to-left
    /// base, the Units are read from the right; a neutral read from the
    /// right takes its mirror back. At a left-to-right base, only the
    /// stretches of right-to-left pieces are read from the right.
    static std::string Logical(std::vector<Item> items, bool rtl) {
        const auto unmirror = [](Item& item) {
            const auto [c, n] = Decode(item.text, 0);
            if (n == item.text.size())
                if (const SBCodepoint m = SBCodepointGetMirror(c)) {
                    item.text.clear();
                    Append(item.text, m);
                }
        };
        const auto readRtl = [&](std::size_t begin, std::size_t end, std::string& out) {
            const auto units = Units(items, begin, end);
            for (auto u = units.rbegin(); u != units.rend(); ++u) {
                if (u->second - u->first == 1 && items[u->first].kind == Item::Kind::Neutral)
                    unmirror(items[u->first]);
                for (std::size_t i = u->first; i < u->second; ++i)
                    out += items[i].text;
            }
        };
        std::string out;
        if (rtl) {
            readRtl(0, items.size(), out);
            return out;
        }
        // A number between two right-to-left pieces is read with them.
        for (std::size_t i = 0; i < items.size();) {
            if (items[i].kind != Item::Kind::Rtl) {
                out += items[i++].text;
                continue;
            }
            std::size_t last = i;
            for (std::size_t j = i + 1; j < items.size(); ++j) {
                if (items[j].kind == Item::Kind::Rtl)
                    last = j;
                else if (items[j].kind == Item::Kind::Ltr && !Number(items[j].text))
                    break;
            }
            readRtl(i, last + 1, out);
            i = last + 1;
        }
        return out;
    }

    /// @p text, with no value or template to read it back by, line by line
    /// by D20's rule; its ##id kept at the end.
    std::string Lines(std::string_view text, bool rtl) const {
        const std::size_t hash = text.find("##");
        const std::string_view body = text.substr(0, hash);
        std::string out;
        out.reserve(text.size());
        for (std::size_t start = 0;;) {
            const std::size_t eol = body.find('\n', start);
            std::vector<Item> items = Items(body.substr(
                start, eol == std::string_view::npos ? std::string_view::npos : eol - start));
            if (std::any_of(items.begin(), items.end(),
                            [](const Item& i) { return i.kind == Item::Kind::Rtl; })) {
                out += Logical(std::move(items), rtl);
            } else {
                for (const Item& item : items)
                    out += item.text;
            }
            if (eol == std::string_view::npos)
                break;
            out.push_back('\n');
            start = eol + 1;
        }
        if (hash != std::string_view::npos)
            out += text.substr(hash);
        return out;
    }

    /// One argument or token's text, as found in a formatted value.
    std::string Argument(std::string_view text, bool rtl) const {
        if (const auto it = values.find(text); it != values.end())
            return it->second;
        if (text.find_first_of("\xEE\xEF") == std::string_view::npos)
            return std::string(text);
        return Lines(text, rtl);
    }

    /// Keep @p value, drawn as @p text with its arguments to @p order, for
    /// text formatted with it. One with no shaped glyph between its slots,
    /// "%s: %s", is not kept: it would match the user's own text.
    void AddTemplate(std::string_view value, std::string_view text, const std::vector<u8>& order) {
        Split written = SplitSlots(value);
        if (written.slots.empty())
            return;
        Split drawn = SplitSlots(text);
        if (drawn.slots.size() != written.slots.size() ||
            std::none_of(drawn.pieces.begin(), drawn.pieces.end(), [](const std::string& p) {
                return p.find_first_of("\xEE\xEF") != std::string::npos;
            }))
            return;
        // Each drawn conversion's argument; a token is found by its text.
        std::vector<int> args(drawn.slots.size(), -1);
        for (std::size_t j = 0, n = 0; j < drawn.slots.size(); ++j)
            if (drawn.slots[j][0] == '%') {
                args[j] = n < order.size() ? order[n] : static_cast<int>(n);
                ++n;
            }
        Template t;
        std::vector<bool> taken(drawn.slots.size(), false);
        int arg = 0;
        for (const std::string_view slot : written.slots) {
            std::size_t j = 0;
            while (j < drawn.slots.size() &&
                   (taken[j] || (slot[0] == '%' ? args[j] != arg : drawn.slots[j] != slot)))
                ++j;
            if (j == drawn.slots.size())
                return;
            taken[j] = true;
            t.from.push_back(static_cast<u16>(j));
            arg += slot[0] == '%';
        }
        for (const std::string& piece : drawn.pieces)
            t.literal += piece.size();
        const auto index = static_cast<u32>(templates.size());
        if (!drawn.pieces.front().empty())
            templatesByFirst[Decode(drawn.pieces.front(), 0).first].push_back(index);
        else if (!drawn.pieces.back().empty())
            templatesByLast[LastCodePoint(drawn.pieces.back())].push_back(index);
        else
            looseTemplates.push_back(index);
        t.drawn = std::move(drawn.pieces);
        t.written = std::move(written.pieces);
        templates.push_back(std::move(t));
    }

    /// Whether @p text is @p t's drawn text with its slots filled, each
    /// slot's text into @p found.
    static bool Match(const Template& t, std::string_view text,
                      std::vector<std::string_view>& found) {
        const std::vector<std::string>& p = t.drawn;
        if (text.size() < p.front().size() + p.back().size() || !text.starts_with(p.front()) ||
            !text.ends_with(p.back()))
            return false;
        found.clear();
        std::size_t at = p.front().size();
        const std::size_t end = text.size() - p.back().size();
        for (std::size_t i = 1; i + 1 < p.size(); ++i) {
            const std::size_t next = text.find(p[i], at);
            if (next == std::string_view::npos || next + p[i].size() > end)
                return false;
            found.push_back(text.substr(at, next - at));
            at = next + p[i].size();
        }
        found.push_back(text.substr(at, end - at));
        return true;
    }

    /// @p text as written, when it is a kept value formatted: the value with
    /// each slot's text in its written place.
    std::optional<std::string> FromTemplate(std::string_view text, bool rtl) const {
        if (templates.empty() || text.empty())
            return std::nullopt;
        const Template* best = nullptr;
        std::vector<std::string_view> found;
        std::vector<std::string_view> bestFound;
        const auto among = [&](const std::vector<u32>& list) {
            for (const u32 i : list) {
                const Template& t = templates[i];
                if ((!best || t.literal > best->literal) && Match(t, text, found)) {
                    best = &t;
                    bestFound = found;
                }
            }
        };
        if (const auto it = templatesByFirst.find(Decode(text, 0).first);
            it != templatesByFirst.end())
            among(it->second);
        if (const auto it = templatesByLast.find(LastCodePoint(text)); it != templatesByLast.end())
            among(it->second);
        among(looseTemplates);
        if (!best)
            return std::nullopt;
        std::string out = best->written.front();
        for (std::size_t k = 0; k < best->from.size(); ++k) {
            out += Argument(bestFound[best->from[k]], rtl);
            out += best->written[k + 1];
        }
        return out;
    }
};

Shaper::Shaper() : impl_(std::make_unique<Impl>()) {}
Shaper::~Shaper() = default;

bool Shaper::Load(const fs::path& fontsDir) {
    Impl& m = *impl_;
    m.glyphs.clear();
    m.codes.clear();
    m.written.clear();
    m.shapedRuns.clear();
    m.ordered.clear();
    m.values.clear();
    m.templates.clear();
    m.templatesByFirst.clear();
    m.templatesByLast.clear();
    m.looseTemplates.clear();
    m.prebaked = {};
    m.longest = 0;
    m.loaded = false;
    for (std::size_t i = 0; i < kScripts; ++i) {
        Font& font = m.fonts[i];
        font.Reset();
        const std::string file = ReadText(fontsDir / kFonts[i].file);
        font.bytes.assign(file.begin(), file.end());
        const int offset =
            font.bytes.size() < 12 ? -1 : stbtt_GetFontOffsetForIndex(font.bytes.data(), 0);
        if (offset < 0 || !stbtt_InitFont(&font.info, font.bytes.data(), offset)) {
            font.Reset();
            continue;
        }
        hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(font.bytes.data()),
                                         static_cast<unsigned>(font.bytes.size()),
                                         HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        font.face = hb_face_create(blob, 0);
        hb_blob_destroy(blob);
        font.font = hb_font_create(font.face);
        // Positions in font units, as the atlas scales them.
        const int upem = static_cast<int>(hb_face_get_upem(font.face));
        hb_font_set_scale(font.font, upem, upem);
        font.ok = hb_face_get_glyph_count(font.face) > 0;
        m.loaded |= font.ok;
    }
    return m.loaded;
}

bool Shaper::Loaded() const {
    return impl_->loaded;
}

bool Shaper::Prebake(const fs::path& cacheFile) {
    Impl& m = *impl_;
    if (!m.loaded || !m.glyphs.empty())
        return false;
    // The key: whatever the table is shaped from, and by.
    std::array<std::vector<std::string>, kScripts> words;
    Fnv key;
    key.Add(&kCacheFormat, sizeof(kCacheFormat));
    key.Add(HB_VERSION_STRING);
    for (std::size_t i = 0; i < kScripts; ++i) {
        const Font& font = m.fonts[i];
        if (!font.ok)
            continue;
        words[i] = PrebakedWords(static_cast<Script>(i), font);
        key.Add(&i, sizeof(i));
        key.Add(font.bytes.data(), font.bytes.size());
        for (const std::string& word : words[i])
            key.Add(word);
    }
    if (!cacheFile.empty() && m.ReadCache(cacheFile, key.h))
        return true;
    for (std::size_t i = 0; i < kScripts; ++i) {
        const std::size_t before = m.glyphs.size();
        for (const std::string& word : words[i]) {
            m.ShapeRun(i, word, Impl::RtlScript(i));
            for (const Glyph& g : m.scratch)
                m.Assign(g);
        }
        m.prebaked[i] = m.glyphs.size() - before;
    }
    if (!cacheFile.empty())
        m.WriteCache(cacheFile, key.h);
    return false;
}

void Shaper::AddCatalog(std::string_view fileText) {
    // A catalog with no letter of the shaped scripts needs no glyph.
    if (!impl_->loaded || !MayShape(fileText))
        return;
    const std::vector<i18n::CatalogLine> lines = i18n::ParseCatalog(fileText);
    const bool rtl = CatalogRtl(lines);
    for (const i18n::CatalogLine& line : lines)
        Shape(line.value, rtl);
}

std::string Shaper::Shape(std::string_view value, bool rtl, std::vector<u8>* order) {
    Impl& m = *impl_;
    if (order)
        order->clear();
    if (!m.loaded || (!rtl && !MayShape(value)))
        return std::string(value);
    if (!rtl && !HasRightToLeft(value))
        return m.ShapeInPlace(value);
    std::string key(1, rtl ? 'r' : 'l');
    key += value;
    auto it = m.ordered.find(key);
    if (it == m.ordered.end()) {
        Impl::Ordered result = m.Order(value, rtl);
        if (result.text != value)
            m.values.try_emplace(result.text, value);
        m.AddTemplate(value, result.text, result.order);
        it = m.ordered.emplace(std::move(key), std::move(result)).first;
    }
    if (order)
        *order = it->second.order;
    return it->second.text;
}

std::string Shaper::Unshape(std::string_view text, bool rtl) const {
    const Impl& m = *impl_;
    // The private code points are three bytes in UTF-8, led by 0xEE or 0xEF.
    // Text with none is the user's own, or was never shaped, unless it is a
    // right-to-left value reordered: it is reordered only around shaped
    // right-to-left glyphs, which only a catalog holds.
    const bool shaped = text.find_first_of("\xEE\xEF") != std::string_view::npos;
    if (rtl || shaped)
        if (const auto it = m.values.find(text); it != m.values.end())
            return it->second;
    if (m.written.empty() || !shaped)
        return std::string(text);
    // A value formatted: its slots' text put back where the value wrote them.
    if (std::optional<std::string> value = m.FromTemplate(text, rtl))
        return *std::move(value);
    return m.Lines(text, rtl);
}

std::vector<Shaper::Piece> Shaper::Read(std::string_view line) const {
    std::vector<Item> items = impl_->Items(line);
    std::vector<Piece> out;
    out.reserve(items.size());
    if (std::none_of(items.begin(), items.end(),
                     [](const Item& i) { return i.kind == Item::Kind::Rtl; })) {
        for (const Item& item : items)
            out.push_back({item.drawn, 1});
        return out;
    }
    u32 stretch = 0;
    const auto units = Impl::Units(items, 0, items.size());
    for (auto u = units.rbegin(); u != units.rend(); ++u) {
        const bool kept = items[u->first].kind == Item::Kind::Ltr;
        stretch += kept ? 1 : 0;
        for (std::size_t i = u->first; i < u->second; ++i)
            out.push_back({items[i].drawn, kept ? stretch : 0});
    }
    return out;
}

bool Shaper::HasRtlGlyph(std::string_view text) const {
    for (std::size_t at = text.find_first_of("\xEE\xEF"); at != std::string_view::npos;
         at = text.find_first_of("\xEE\xEF", at + 1))
        if (const Glyph* g = Find(Decode(text, at).first))
            if (Impl::RtlScript(static_cast<std::size_t>(g->script)))
                return true;
    return false;
}

std::size_t Shaper::size() const {
    return impl_->glyphs.size();
}

std::size_t Shaper::Prebaked(Script script) const {
    return impl_->prebaked[static_cast<std::size_t>(script)];
}

const Glyph* Shaper::Find(char32_t code) const {
    const std::vector<Glyph>& glyphs = impl_->glyphs;
    return code >= kFirstCode && code - kFirstCode < glyphs.size() ? &glyphs[code - kFirstCode]
                                                                   : nullptr;
}

/// The viewer's shaper as one source of the font atlas: an ImFontLoader that
/// draws each assigned code point as its glyph, at HarfBuzz's place.
struct AtlasSource {
    Shaper* shaper = nullptr;
    float unitScale = 0.0f;
    ImWchar ranges[3] = {};

    static AtlasSource& Get() {
        static AtlasSource source;
        return source;
    }

    static bool ContainsGlyph(ImFontAtlas*, ImFontConfig*, ImWchar code) {
        return Get().shaper && Get().shaper->Find(code);
    }

    // After ImGui's own stb_truetype loader (imgui_draw.cpp), by glyph index,
    // with the box moved by HarfBuzz's offset and the advance HarfBuzz gave.
    static bool LoadGlyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked, void*,
                          ImWchar code, ImFontGlyph* out, float* outAdvance) {
        const AtlasSource& self = Get();
        const Glyph* g = self.shaper ? self.shaper->Find(code) : nullptr;
        if (!g)
            return false;
        const Font& font = self.shaper->impl_->fonts[static_cast<std::size_t>(g->script)];
        if (!font.ok)
            return false;
        int overH = 1;
        int overV = 1;
        ImFontAtlasBuildGetOversampleFactors(src, baked, &overH, &overV);
        const float layout = self.unitScale * baked->Size;
        const float density = src->RasterizerDensity * baked->RasterizerDensity;
        const float rasterX = layout * density * static_cast<float>(overH);
        const float rasterY = layout * density * static_cast<float>(overV);
        const float advance = static_cast<float>(g->advance) * layout;
        if (outAdvance) {
            *outAdvance = advance;
            return true;
        }
        out->Codepoint = code;
        out->AdvanceX = advance;

        // The offset in raster pixels, y down: its whole pixels move the box,
        // its fraction goes to the rasteriser.
        const float offX = static_cast<float>(g->dx) * rasterX;
        const float offY = -static_cast<float>(g->dy) * rasterY;
        const float wholeX = std::floor(offX);
        const float wholeY = std::floor(offY);
        const float shiftX = offX - wholeX;
        const float shiftY = offY - wholeY;
        const int id = static_cast<int>(g->id);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetGlyphBitmapBoxSubpixel(&font.info, id, rasterX, rasterY, shiftX, shiftY, &x0, &y0,
                                        &x1, &y1);
        if (x0 == x1 || y0 == y1)
            return true; // No ink: a zero-width joiner, say.
        const int w = x1 - x0 + overH - 1;
        const int h = y1 - y0 + overV - 1;
        const ImFontAtlasRectId pack = ImFontAtlasPackAddRect(atlas, w, h);
        if (pack == ImFontAtlasRectId_Invalid)
            return false;
        ImTextureRect* r = ImFontAtlasPackGetRect(atlas, pack);
        ImVector<unsigned char>& pixels = atlas->Builder->TempBuffer;
        pixels.resize(w * h);
        std::memset(pixels.Data, 0, static_cast<std::size_t>(w * h));
        float subX = 0.0f;
        float subY = 0.0f;
        stbtt_MakeGlyphBitmapSubpixelPrefilter(&font.info, pixels.Data, w, h, w, rasterX, rasterY,
                                               shiftX, shiftY, overH, overV, &subX, &subY, id);
        const float recipH = 1.0f / (static_cast<float>(overH) * density);
        const float recipV = 1.0f / (static_cast<float>(overV) * density);
        out->X0 = (static_cast<float>(x0) + wholeX) * recipH + subX;
        out->Y0 = (static_cast<float>(y0) + wholeY) * recipV + subY + IM_ROUND(baked->Ascent);
        out->X1 = out->X0 + static_cast<float>(r->w) * recipH;
        out->Y1 = out->Y0 + static_cast<float>(r->h) * recipV;
        out->Visible = true;
        out->PackId = pack;
        ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out, r, pixels.Data,
                                           ImTextureFormat_Alpha8, w);
        return true;
    }

    static const ImFontLoader* Loader() {
        static const ImFontLoader loader = [] {
            ImFontLoader l;
            l.Name = "shaped text";
            l.FontSrcContainsGlyph = &ContainsGlyph;
            l.FontBakedLoadGlyph = &LoadGlyph;
            return l;
        }();
        return &loader;
    }
};

Shaper& Viewer() {
    static Shaper shaper;
    return shaper;
}

void AddAtlasSource(const fs::path& fontsDir, const fs::path& cacheFile,
                    const std::vector<std::string>& catalogDirs, float unitScale) {
    using Ms = std::chrono::duration<double, std::milli>;
    Shaper& shaper = Viewer();
    if (!shaper.Loaded()) {
        const auto start = std::chrono::steady_clock::now();
        if (!shaper.Load(fontsDir))
            return;
        const bool cached = shaper.Prebake(cacheFile);
        const Ms took = std::chrono::steady_clock::now() - start;
        std::fprintf(stderr, "[fonts] %zu shaped glyphs pre-baked in %.1f ms%s\n", shaper.size(),
                     took.count(), cached ? ", from the cache" : "");
    }
    const auto start = std::chrono::steady_clock::now();
    const std::size_t before = shaper.size();
    // Each folder's catalogs by name, so two builds assign alike.
    for (const std::string& dir : catalogDirs) {
        std::vector<fs::path> files;
        std::error_code ec;
        for (fs::directory_iterator it(io::FsPathFromUtf8(dir), ec);
             !ec && it != fs::directory_iterator{}; it.increment(ec))
            if (it->is_regular_file(ec) && it->path().extension() == ".ini")
                files.push_back(it->path());
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files)
            shaper.AddCatalog(ReadText(file));
    }
    const Ms took = std::chrono::steady_clock::now() - start;
    std::fprintf(stderr, "[fonts] the catalogs shaped in %.1f ms, %zu glyphs added\n", took.count(),
                 shaper.size() - before);
    if (shaper.size() == 0)
        return;
    AtlasSource& source = AtlasSource::Get();
    source.shaper = &shaper;
    source.unitScale = unitScale;
    source.ranges[0] = static_cast<ImWchar>(kFirstCode);
    source.ranges[1] = static_cast<ImWchar>(kFirstCode + shaper.size() - 1);
    source.ranges[2] = 0;
    ImFontConfig cfg;
    cfg.MergeMode = true;
    cfg.FontLoader = AtlasSource::Loader();
    cfg.FontDataOwnedByAtlas = false;
    cfg.GlyphRanges = source.ranges;
    cfg.RasterizerMultiply = 1.1f; // as the script fonts it draws from
    std::snprintf(cfg.Name, sizeof(cfg.Name), "%s", "shaped text");
    ImGui::GetIO().Fonts->AddFont(&cfg);
}

i18n::ShapedValue ShapeValue(std::string_view value, bool rtl) {
    i18n::ShapedValue shaped;
    shaped.text = Viewer().Shape(value, rtl, &shaped.order);
    return shaped;
}

std::string UnshapeText(std::string_view text, bool rtl) {
    return Viewer().Unshape(text, rtl);
}

bool FirstStrongRtl(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto [c, n] = Decode(text, at);
        const SBBidiType type = SBCodepointGetBidiType(c);
        if (type == SBBidiTypeL)
            return false;
        if (type == SBBidiTypeR || type == SBBidiTypeAL)
            return true;
        at += n;
    }
    return false;
}

} // namespace whiteout::flakes::shaping
