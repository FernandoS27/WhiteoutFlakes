// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#pragma once

/**
 * @file text_shaping.h
 * @brief Catalog text shaped into the font atlas (LANGUAGE_PACKS_DESIGN.md
 * D13, D14, D18, D20).
 *
 * Dear ImGui draws one glyph per code point, at the pen, from left to right.
 * Thai, Devanagari, Arabic and Hebrew need the font's own rules, which choose a
 * cluster's glyphs and place them. So each run of those scripts in a catalog
 * value is shaped with HarfBuzz as it loads, and every glyph that comes out,
 * with its offsets and advance, takes a code point of the Private Use Area. The
 * atlas bakes each one as HarfBuzz placed it (AddAtlasSource), and ImGui draws
 * the value like any other string.
 *
 * A right-to-left value is also put in the order it is drawn in (D18): each
 * line's levels are resolved by the Unicode Bidirectional Algorithm, with each
 * printf conversion and `{token}` standing as one character (a digit for a
 * number, else a neutral), and the line is written out left to right. Where its arguments went is
 * the value's slot order, which i18n::Format follows (D19).
 *
 * Shaped text means nothing outside ImGui: Unshape gives back the text as
 * written, for the window title, the clipboard and the other ways out (D14).
 */

#include "whiteout/flakes/types.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::i18n {
struct ShapedValue;
}

namespace whiteout::flakes::shaping {

/// The scripts shaped, each from its font of `resources/fonts/`, in the order
/// their pre-baked sets are assigned.
enum class Script : u8 { Thai, Devanagari, Arabic, Hebrew, Count };

/// One glyph as HarfBuzz placed it, in font units with y up: what one private
/// code point draws.
struct Glyph {
    Script script = Script::Thai; ///< Whose font.
    u32 id = 0;                   ///< The glyph's index in that font.
    i32 dx = 0;                   ///< Offset from the pen.
    i32 dy = 0;
    i32 advance = 0; ///< How far the pen then moves.
    bool operator==(const Glyph&) const = default;
};

/// The code points the glyphs take, in the order they are assigned.
inline constexpr char32_t kFirstCode = 0xE000;
inline constexpr std::size_t kCapacity = 0xF8FF - 0xE000 + 1;

/// The fonts, the glyph table, and what each shaped run was written as.
class Shaper {
public:
    Shaper();
    ~Shaper();
    Shaper(const Shaper&) = delete;
    Shaper& operator=(const Shaper&) = delete;

    /// Read the script fonts from @p fontsDir and empty the table. False when
    /// none could be read: nothing is shaped then.
    bool Load(const std::filesystem::path& fontsDir);
    bool Loaded() const;

    /// Assign the pre-baked set (D13.4), in a fixed order, if nothing is
    /// assigned yet: each letter alone; every Thai consonant with every vowel
    /// and tone mark, and after each leading vowel; every Devanagari consonant
    /// and two-consonant conjunct with every matra and sign; every letter of
    /// Arabic, Persian and Urdu in its four joining forms, in every pair, and
    /// with the common marks; every Hebrew letter and pair. Shaping it all
    /// takes a fifth of a second, so the table is read from @p cacheFile when
    /// that holds it for these fonts and words, and written there when not. No
    /// file: always shaped. True when it came from the file.
    bool Prebake(const std::filesystem::path& cacheFile = {});

    /// Assign the glyphs the values of a catalog file need, in the catalog's
    /// direction (its `language.direction`, else its name's first strong
    /// letter): one read ahead of the Localizer, so the atlas already holds
    /// what it will shape.
    void AddCatalog(std::string_view fileText);

    /// @p value with each run of a shaped script replaced by its glyphs' code
    /// points, assigning any new one; each run is kept for Unshape. A run whose
    /// glyphs do not all fit in the table stays as written.
    ///
    /// A value of a right-to-left catalog (@p rtl), or one holding a
    /// right-to-left letter, is also written in drawn order (D18). @p order
    /// then receives, for each of its printf conversions from the left, the
    /// argument that goes there, and stays empty when they are in order. Each
    /// slot holds the conversion of the argument at its own index: snprintf
    /// reads the right types from it, if not into the right places (D19).
    std::string Shape(std::string_view value, bool rtl = false, std::vector<u8>* order = nullptr);

    /// @p text with each shaped run back as written. Text that is a value
    /// Shape wrote comes back as that value; text with shaped glyphs that is
    /// such a value with its slots filled, as the value with each slot's text
    /// in its written place; other text holding right-to-left glyphs, in
    /// logical order by D20's rule, at the base direction @p rtl. The rest,
    /// the user's own text included, is left as it is.
    std::string Unshape(std::string_view text, bool rtl = false) const;

    /// One piece of a drawn line: a shaped run, or one other character.
    struct Piece {
        std::string_view text; ///< As drawn, a view into the line read.
        u32 stretch = 0;       ///< Pieces sharing a number other than 0 keep their drawn order.
    };
    /// @p line, one line of drawn text (no '\n') at a right-to-left base, as
    /// its pieces in the order they are read, by D20's rule: from the right,
    /// each left-to-right stretch whole and in its own order. A line with no
    /// right-to-left glyph is one stretch. Lines are broken in this order and
    /// each drawn with its stretches' order kept (ui::BreakLines).
    std::vector<Piece> Read(std::string_view line) const;
    /// Whether @p text holds a glyph of a right-to-left script.
    bool HasRtlGlyph(std::string_view text) const;

    /// The glyphs assigned, from kFirstCode on.
    std::size_t size() const;
    /// Of size(), how many the pre-baked set gave @p script.
    std::size_t Prebaked(Script script) const;
    /// What @p code draws, or null when it was never assigned.
    const Glyph* Find(char32_t code) const;

private:
    friend struct AtlasSource;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The viewer's shaper, which the atlas and the Localizer share.
Shaper& Viewer();

/// The viewer's FontExtras::addSources. Loads Viewer() from @p fontsDir once
/// and pre-bakes it through @p cacheFile, assigns what the catalogs in
/// @p catalogDirs use, then adds the glyphs to the atlas being built as one more
/// merged source. @p unitScale is the script fonts' pixels per font unit per
/// pixel of font size, as the atlas sizes them.
void AddAtlasSource(const std::filesystem::path& fontsDir, const std::filesystem::path& cacheFile,
                    const std::vector<std::string>& catalogDirs, float unitScale);

/// The Localizer's hooks (i18n::Shaping): Viewer().Shape and Viewer().Unshape.
i18n::ShapedValue ShapeValue(std::string_view value, bool rtl);
std::string UnshapeText(std::string_view text, bool rtl);

/// Whether the first strong letter of @p text is right to left, as the
/// Unicode Bidirectional Algorithm reads it; false when it has none.
bool FirstStrongRtl(std::string_view text);

} // namespace whiteout::flakes::shaping
