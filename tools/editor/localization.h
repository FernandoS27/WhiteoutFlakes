// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

/**
 * @file localization.h
 * @brief Lightweight UI string localization (i18n) for the viewer.
 *
 * User-facing strings are looked up by stable keys (e.g. "menu.file.open") via
 * tr(). Catalogs are plain UTF-8 INI files, one per language, named by the
 * language's code: the shipped ones in `lang/` next to the executable, and the
 * user's packs in a folder of their own (LANGUAGE_PACKS_DESIGN.md D1-D7). A pack
 * is layered over the shipped catalog of the same code, and over the catalog its
 * `language.base` names. English is always loaded as a fallback, so a missing
 * key resolves to the English text and, failing that, to the key itself (which
 * keeps untranslated strings visible and debuggable).
 *
 * Every value is checked against English's as it loads (catalog_rules.h): one
 * that breaks a rule is left out, and English shows in its place.
 *
 * A value names the modifier a mouse gesture reads as `{mod.cmd}` or
 * `{mod.alt}`, which loading replaces with the key's name on this platform:
 * the catalog's own Ctrl and Alt, or Cmd and Option on a Mac.
 *
 * Switching language only swaps the in-memory catalog. The glyphs live in the
 * bundled fonts, which are baked into the ImGui atlas up front from every
 * catalog found (the engine ImGui renderer uses the legacy single-atlas path),
 * so no restart is needed. A pack written since is the viewer's to notice: it
 * bakes the atlas again when shownText() has letters it left out.
 *
 * A right-to-left value is stored in the order it is drawn in, so a value with
 * two or more printf conversions can have its arguments' places swapped:
 * format it with i18n::Format, never snprintf over tr() (D19).
 */

#include "whiteout/flakes/types.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whiteout::flakes::i18n {

/// A language the viewer can show: a shipped catalog, a pack, or both.
struct LanguageEntry {
    std::string code;     ///< "de", "pt-br", "pl": the file's name, and the saved setting.
    std::string name;     ///< Its `language.name`, in its own script; the code when it names none.
    std::string shown;    ///< `name` as the menu draws it: shaped (Shaping), else the same.
    /// The pack's `language.direction` as written, "rtl" or "ltr"; else the
    /// direction follows the name's first strong letter (D17).
    std::string direction;
    bool rtl = false;     ///< Written right to left: the values are reordered to draw.
    bool shipped = false; ///< `lang/<code>.ini` is bundled.
    bool pack = false;    ///< The packs folder has `<code>.ini`, layered over the bundled one if any.
    std::string base;     ///< The pack's `language.base`, when that is another installed language.
    /// Share of English's keys the pack, or its bundled catalog, translates:
    /// a value under a template's `# untranslated` mark does not count.
    f32 complete = 1.0f;
    u32 dropped = 0;      ///< The pack's values left out by the rules.

    /// `complete` as the menu shows it: floored, so one key short never reads
    /// 100, and never 0 once anything is translated.
    int percent() const {
        const int floored = static_cast<int>(complete * 100.0f);
        return floored == 0 && complete > 0.0f ? 1 : floored;
    }
};

/// The catalog a system locale reads in (`de-DE`, `pt_PT.UTF-8`, `zh-Hant-TW`),
/// among @p installed, or @p fallback when none fits. An installed tag that
/// matches whole wins (a `pt-pt` pack); then Chinese is Traditional for Taiwan,
/// Hong Kong, Macau and any `Hant`, Simplified otherwise; then the tag is cut
/// back a part at a time (`hi-IN` finds `hi`); then every Portuguese is
/// Brazil's.
std::string languageFromLocale(std::string_view locale, std::span<const LanguageEntry> installed,
                               std::string_view fallback = "en");

/// A value as drawn, and where its arguments went.
struct ShapedValue {
    std::string text;
    /// For each printf conversion of `text` from the left, the argument that
    /// goes there; empty when they are in order.
    std::vector<u8> order;
};

/// What the viewer does to text in a script ImGui cannot draw a code point at a
/// time (text_shaping.h): @p shape turns a value as written into the text drawn,
/// in drawn order for a right-to-left language; @p unshape turns drawn text
/// back into text as written; @p rtl tells a language's direction from its
/// name. Unset, a value is drawn as written.
struct Shaping {
    ShapedValue (*shape)(std::string_view value, bool rtl) = nullptr;
    std::string (*unshape)(std::string_view text, bool rtl) = nullptr;
    bool (*rtl)(std::string_view name) = nullptr;
};

/// One argument of i18n::Format: a number or a string. Each is formatted with
/// its own conversion, its length modifier made to fit (`%d` reads a
/// `long long`), so an argument never reads as another type.
struct FormatArg {
    enum class Kind : u8 { Signed, Unsigned, Double, String };
    Kind kind = Kind::Signed;
    union {
        long long i = 0;
        unsigned long long u;
        double d;
        const char* s;
    };

    template <typename T>
    FormatArg(const T& v) { // NOLINT(google-explicit-constructor): built from Format's arguments
        if constexpr (std::is_same_v<T, std::string>) {
            kind = Kind::String;
            s = v.c_str();
        } else if constexpr (std::is_convertible_v<const T&, const char*>) {
            kind = Kind::String;
            s = v;
        } else if constexpr (std::is_enum_v<T>) {
            *this = FormatArg(static_cast<std::underlying_type_t<T>>(v));
        } else if constexpr (std::is_floating_point_v<T>) {
            kind = Kind::Double;
            d = static_cast<double>(v);
        } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
            kind = Kind::Signed;
            i = v;
        } else if constexpr (std::is_integral_v<T>) {
            kind = Kind::Unsigned;
            u = v;
        } else {
            static_assert(sizeof(T) == 0, "i18n::Format takes numbers and strings");
        }
    }
};

/// Holds the active and English-fallback string catalogs and resolves keys.
/// Single instance accessed via instance(); lives for the program duration.
class Localizer {
public:
    static Localizer& instance();

    Localizer(const Localizer&) = delete;
    Localizer& operator=(const Localizer&) = delete;

    /// Find the languages in @p shippedDir (the bundled `lang/`) and @p packDir
    /// (the user's packs), both UTF-8 and either empty or missing; read English;
    /// make @p code the active language.
    void load(std::string shippedDir, std::string packDir = {}, std::string_view code = "en");

    /// Make @p code the active language. One that is not installed, a pack
    /// since deleted say, is English.
    void setLanguage(std::string_view code);

    /// Shape every value, after the rules have read it as written: the active
    /// language's now, and every one loaded after.
    void setShaping(Shaping shaping);
    /// @p text as written, where it holds shaped text: what leaves ImGui for the
    /// window title, the clipboard, a file dialog or an agent (D14).
    std::string unshape(std::string_view text) const;

    /// Whether the active language is written right to left (D17).
    bool rtl() const {
        return rtl_;
    }

    /// Find the languages again and reload the active one: a pack was added,
    /// edited or removed.
    void rescan();

    /// The active language's code.
    const std::string& current() const {
        return current_;
    }

    /// The languages found: the shipped ones in their fixed order, then the
    /// packs by name. Valid until the next load() or rescan().
    std::span<const LanguageEntry> languages() const {
        return languages_;
    }

    /// Changes with every load, switch and rescan: what a cache of translated
    /// text compares.
    u32 generation() const {
        return generation_;
    }

    /// The text the active language can show: each of its values, and every
    /// language's name, which the Language menu lists. What the font atlas
    /// has to hold; English's own is baked whole.
    std::string shownText() const;

    /// A file to translate (LANGUAGE_PACKS_DESIGN.md §5): `en.ini` line for
    /// line, its comments kept, `language.name` left empty, each value
    /// English's under `# untranslated`. When the active language has a pack,
    /// its values as written fill the file: the pack's, else its bundled
    /// catalog's, and only a key with neither, or one the pack still marks, is
    /// marked; a pack value the rules drop is kept under `# dropped: <why>`.
    /// UTF-8 without a BOM, LF line ends.
    std::string translationTemplate() const;

    /// Translate @p key: active catalog -> English fallback -> @p key verbatim.
    /// The returned pointer is valid until the next load(), setLanguage() or rescan().
    /// A value with two or more conversions in a right-to-left language holds
    /// them in English's order from the left, wherever its arguments go; a
    /// debug build asserts on one (D19).
    const char* tr(const char* key) const;
    /// @p key in the English catalog whatever the active language: what an
    /// agent reads (MCP_SERVER_PLAN.md M2.3).
    const char* english(const char* key) const;

    /// @p key's value with @p args in its conversions, each argument in the
    /// slot it goes to: as drawn, or as written for @p logical (i18n::Format).
    std::string format(const char* key, std::span<const FormatArg> args, bool logical) const;

private:
    Localizer() = default;

    /// Transparent hashing so we can look up by const char* / string_view
    /// without allocating a temporary std::string per call.
    struct StrHash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };
    using StrMap = std::unordered_map<std::string, std::string, StrHash, std::equal_to<>>;

    void readEnglish();
    void discover();
    const LanguageEntry* find(std::string_view code) const;
    /// The values of @p entry's own catalogs, the bundled one then the pack,
    /// over what @p map holds: each as written, and only if it keeps the rules.
    void layer(StrMap& map, const LanguageEntry& entry) const;
    /// @p entry's direction and its name as drawn, through the hooks.
    void place(LanguageEntry& entry) const;

    std::string shippedDir_;
    std::string packDir_;
    std::string current_ = "en";
    std::vector<LanguageEntry> languages_;
    StrMap active_;     ///< Empty while English is active with no pack of its own.
    StrMap written_;    ///< An active value as written, where it is drawn otherwise.
    /// An active value's argument order, where it is not in order.
    std::unordered_map<std::string, std::vector<u8>, StrHash, std::equal_to<>> order_;
    StrMap english_;    ///< What tr() falls back on.
    StrMap englishRaw_; ///< English as written: what every value is checked against.
    /// English's keys with two or more conversions that take an argument.
    std::unordered_set<std::string, StrHash, std::equal_to<>> multi_;
    Shaping shaping_;
    bool rtl_ = false;
    u32 generation_ = 0;
};

/// The languages the Localizer found (Localizer::languages()).
inline std::span<const LanguageEntry> languages() {
    return Localizer::instance().languages();
}

/// Terse free-function form: i18n::tr("menu.file.open").
inline const char* tr(const char* key) {
    return Localizer::instance().tr(key);
}
inline const char* English(const char* key) {
    return Localizer::instance().english(key);
}
/// Localizer::unshape: translated text on its way out of ImGui.
inline std::string Unshape(std::string_view text) {
    return Localizer::instance().unshape(text);
}

/// snprintf of @p key's value, with each argument in its own slot: what a
/// value with two or more conversions is formatted with, since a
/// right-to-left language draws them in another order (D19). Arguments past
/// the value's conversions are left over, as snprintf leaves them. Returns
/// what snprintf would.
template <typename... A>
int Format(char* out, std::size_t size, const char* key, const A&... args) {
    const FormatArg list[] = {FormatArg(args)..., FormatArg(0)};
    const std::string text = Localizer::instance().format(key, std::span(list, sizeof...(A)), false);
    if (size > 0) {
        const std::size_t n = text.size() < size ? text.size() : size - 1;
        text.copy(out, n);
        out[n] = '\0';
    }
    return static_cast<int>(text.size());
}
/// Format's core as a pointer, for device-free code handed its words.
inline std::string FormatArgs(const char* key, std::span<const FormatArg> args) {
    return Localizer::instance().format(key, args, false);
}
/// Format into a string.
template <typename... A>
std::string Formatted(const char* key, const A&... args) {
    const FormatArg list[] = {FormatArg(args)..., FormatArg(0)};
    return Localizer::instance().format(key, std::span(list, sizeof...(A)), false);
}
/// Format as written, in logical order and unshaped: for text that leaves
/// ImGui (D14).
template <typename... A>
std::string FormattedLogical(const char* key, const A&... args) {
    const FormatArg list[] = {FormatArg(args)..., FormatArg(0)};
    return Localizer::instance().format(key, std::span(list, sizeof...(A)), true);
}

} // namespace whiteout::flakes::i18n
