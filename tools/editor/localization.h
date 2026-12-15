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
 */

#include "whiteout/flakes/types.h"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::i18n {

/// A language the viewer can show: a shipped catalog, a pack, or both.
struct LanguageEntry {
    std::string code;     ///< "de", "pt-br", "pl": the file's name, and the saved setting.
    std::string name;     ///< Its `language.name`, in its own script; the code when it names none.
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
    const char* tr(const char* key) const;
    /// @p key in the English catalog whatever the active language: what an
    /// agent reads (MCP_SERVER_PLAN.md M2.3).
    const char* english(const char* key) const;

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

    std::string shippedDir_;
    std::string packDir_;
    std::string current_ = "en";
    std::vector<LanguageEntry> languages_;
    StrMap active_;     ///< Empty while English is active with no pack of its own.
    StrMap english_;    ///< What tr() falls back on.
    StrMap englishRaw_; ///< English as written: what every value is checked against.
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

} // namespace whiteout::flakes::i18n
