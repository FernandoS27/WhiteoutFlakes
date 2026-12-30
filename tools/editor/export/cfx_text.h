#pragma once

// ============================================================================
// Writing CFX, CornSyrup's text form of a PopcornFX effect: the pieces every
// generated bundle is spelled with (M2_CORN_EMITTER_DESIGN.md §2, §15).
//
// Everything here is deterministic — the same input spells the same bytes — so
// a bundle can be golden-tested and two identical emitters share one `.pkb` by
// the hash of their text.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

/// Indented lines, and `{ … }` blocks around them.
class CfxWriter {
public:
    void Line(std::string_view text);
    /// `head {`, one level in.
    void Open(std::string_view head);
    /// `}`, one level out.
    void Close();
    void Blank();
    const std::string& Text() const {
        return text_;
    }

private:
    std::string text_;
    u32 depth_ = 0;
};

/// The first lines of a @p geometry renderer ("Billboard" or "Ribbon"): what it
/// is, and whether its map colours it or, where it @p distorts, bends the scene.
/// The game bends by a renderer that names no colour map, as a geometry's
/// default material does, and that is opaque: a transparent one draws in the
/// translucent pass as well (`pkSystem::FilterTranslucent` 0x1402ffcb0), where
/// it turns the target to the distortion buffer (`GBuffer::BeginDistortionDraws`
/// 0x1401ab770) and every effect after it, of any model, is drawn into that.
void CfxOpenLook(CfxWriter& w, std::string_view geometry, bool distorts);

/// How a renderer blends: @p type, nothing for the default, and by its `SortKey`
/// where it is @p sorted. Nothing for one that @p distorts, which is opaque.
void CfxBlend(CfxWriter& w, std::string_view type, bool sorted, bool distorts);

/// A float as CFX reads it back bit-exact: the shortest decimal that
/// round-trips (cornsyrup parses those exactly, §15 P0.1), always with a
/// decimal point or exponent so it reads as a float; `inf` / `-inf` spelled so.
std::string CfxFloat(f32 value);

/// `#f32x3(x, y, z)`.
std::string CfxVec3(f32 x, f32 y, f32 z);

/// Whether @p word is a cornsyrup reserved word or namespace segment (§15 P0.1).
bool CfxReserved(std::string_view word);

/// An identifier from any name: `[A-Za-z0-9_]` only, the rest turned into
/// `_`, behind @p prefix (`w_`, `p_`) so it can never be a reserved word,
/// a namespace segment or a generated temp (`v12`).
std::string CfxIdent(std::string_view prefix, std::string_view name);

/// One file of a CFX library, as a bundle imports it (`wow/look.cfx`).
struct CfxLibraryFile {
    std::string_view path;
    std::string_view text;
};

/// A curve's keys: `(time, values)`, 1–4 channels, in time order.
struct CfxCurveKey {
    f32 time = 0.0f;
    std::vector<f32> values;
};

/// `sampler <name> : Curve { … }` with `Linear` keys. @p channels is the value
/// count of every key.
std::string CfxCurve(std::string_view name, u32 channels, const std::vector<CfxCurveKey>& keys);

/// The key times the client's key finder reads a lifetime track at
/// (`FindTrackKeys` 0x141962160), as a curve that PopcornFX interpolates the
/// same way: two keys span the life whatever their times, three split at the
/// middle key, and more are read at their own times with the lines past the
/// first and last extended to 0 and 1.
std::vector<CfxCurveKey> CfxLifetimeKeys(const std::vector<f32>& times,
                                         const std::vector<std::vector<f32>>& values);

/// The 64-bit FNV-1a of `(path, text)` pairs, sorted by path: identical
/// bundles hash alike whatever order their files were made in.
u64 ContentHash(std::vector<std::pair<std::string, std::string>> files);

} // namespace whiteout::flakes
