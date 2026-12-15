// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

/**
 * @file catalog_rules.h
 * @brief How a UI catalog (`<code>.ini`) is read, and what a value must keep of
 * English's to be used.
 *
 * Shared by the Localizer, which drops a value that breaks a rule so English
 * shows in its place (LANGUAGE_PACKS_DESIGN.md D7), and by lang_parity_test,
 * which holds the shipped catalogs to the same rules. A value is a printf
 * format: a pack that adds a `%s` would read past snprintf's arguments, so
 * these are safety checks, not style checks.
 */

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::i18n {

/// One `key=value` line, as written: escapes like `\n` are not undone.
struct CatalogLine {
    std::string_view key;
    std::string_view value;
};

/// @p line (no line break) as a catalog line: none when it is empty, a comment
/// (`#`, `;`) or a section (`[`), or has no `=`. The key is everything before
/// the first `=`.
std::optional<CatalogLine> ParseLine(std::string_view line);

/// Every catalog line of @p text, a whole file, in order, duplicates kept: a
/// UTF-8 BOM dropped, each CR before a line break stripped. The views point
/// into @p text.
std::vector<CatalogLine> ParseCatalog(std::string_view text);

/// Whether @p code names a catalog: `[a-z]{2,3}(-[a-z0-9]{2,8})*`, as `pl`,
/// `pt-br` or `zh-hant`. A file whose name without `.ini` is not one is no
/// catalog (D1).
bool ValidCode(std::string_view code);

/// Whether @p bytes is well-formed UTF-8: no stray continuation byte, no
/// truncated sequence, no overlong form, nothing past U+10FFFF, no surrogate.
bool ValidUtf8(std::string_view bytes);

/// Every printf conversion in @p value, in order, as written ("%s", "%.2f",
/// "%zu", "%%"). A '%' that starts no conversion is kept as "%?", so a stray
/// percent sign in one language and not another is a difference too.
std::vector<std::string> Conversions(std::string_view value);

/// The length of the conversion Conversions reads at @p at, where @p value
/// has a '%': 2 for "%%", 0 when it starts none.
std::size_t ConversionLength(std::string_view value, std::size_t at);

/// How many of @p value's conversions take an argument: "%%" and a stray '%'
/// take none.
std::size_t ArgumentCount(std::string_view value);

/// The "##id" tail of @p value (an ImGui widget's identity), or empty.
std::string_view ImGuiId(std::string_view value);

/// Whether every `{mod.` in @p value is one of the two tokens the Localizer
/// replaces, `{mod.cmd}` and `{mod.alt}`, and @p value has each where
/// @p english has it.
bool ModifierTokensMatch(std::string_view english, std::string_view value);

/// Why a value is not used in place of English's.
enum class Drop {
    None,          ///< It is used.
    Utf8,          ///< Not well-formed UTF-8.
    Conversions,   ///< Its printf conversions are not English's, in English's order.
    ImGuiId,       ///< Its "##id" is not English's.
    ModifierToken, ///< A `{mod.*}` token missing, added or misspelt.
};

/// @p value, a translation of @p english, both as written, against the rules.
Drop Validate(std::string_view english, std::string_view value);

} // namespace whiteout::flakes::i18n
