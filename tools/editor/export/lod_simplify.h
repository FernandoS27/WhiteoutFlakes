#pragma once

// The levels-of-detail simplifier (EDIT_MODE_MODELLING_DESIGN.md §8.3): the one
// step of the `.mdx` export's ladder that calls meshoptimizer. The policy (which
// meshes, the order, all or nothing, the copies, the names) is
// `io::GenerateLodLadder`'s, in WhiteoutFlakesLib, which stays dependency-free;
// this makes the function it is handed through `MdxExportOptions::simplifyLod`.

#include "io/wem/wem_export.h"

namespace whiteout::flakes {

/// The simplifier both export callers set. Empty when this build has no
/// meshoptimizer (`WDX_ENABLE_MESHOPT` off), and an export then writes LOD 0
/// alone, which is valid.
io::LodSimplifier MakeLodSimplifier();

/// Whether `MakeLodSimplifier` makes one: what the UI asks, since the macro
/// is private to the library that links meshoptimizer (C14).
bool LodSimplifierAvailable();

/// The simplifier's own weights, relative to position error over the mesh's
/// extent: what G29's gates were tuned at.
struct LodWeights {
    f32 normal = 0.5f; ///< Each of the three normal components.
    f32 uv0 = 1.0f;    ///< Each of `uv0`'s two.
    f32 uv1 = 0.5f;    ///< Each of `uv1`'s two, when the geoset writes it.
};

} // namespace whiteout::flakes
