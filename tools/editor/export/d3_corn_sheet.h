#pragma once

// ============================================================================
// A Diablo III particle's material baked for a PopcornFX billboard
// (D3_CORN_EXPORT_DESIGN.md §7).
//
// The D3 particle samples up to four textures, each through its own
// per-particle UV state, and combines them in a chain (`d3_particle.slang`);
// the Warcraft III billboard samples one map. So the chain is baked into a
// sheet of cells, one per (flip-book frame, phase of the moving stage), and the
// particle picks its cell as its own UV state would have moved. What the sheet
// cannot hold — the gains, the vertex colour's place, the pass's blend — is
// said beside it for the effect to apply.
//
// Pure: textures in, a sheet out.
// ============================================================================

#include "whiteout/flakes/types.h"

#include "renderer/particle/d3/d3_particle_material.h"

#include <whiteout/textures/texture.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// How a particle reads its sheet, and what the sheet leaves to the effect.
struct D3CornSheet {
    /// The grid, `columns × rows ≥ frames × PhaseCells()`; phase `k` of frame
    /// `f` is cell `f·PhaseCells() + k`.
    u32 columns = 1;
    u32 rows = 1;
    /// The flip-book's frames (one when no stage plays one).
    u32 frames = 1;
    /// Phase samples of the moving stage over one period (one when none
    /// moves). Where `phaseFade`, each fades into the next, and a frame's
    /// last cell is the one its last phase fades into.
    u32 phases = 1;
    bool phaseFade = false;
    u32 PhaseCells() const {
        return phaseFade ? phases + 1 : phases;
    }

    /// The flip-book player (`Anim2D`, per particle): the first frame
    /// `base + rand % (range + 1)`, `rate + jitter · rand` frames a second, in
    /// the SOURCE's frames, `frameStep` of which make one of ours.
    f32 flipRate = 0.0f;
    f32 flipRateJitter = 0.0f;
    i32 flipBase = 0;
    i32 flipRange = 0;
    u32 flipCount = 1;
    u32 frameStep = 1;
    bool flipLoops = true;

    /// The moving stage: one cycle takes `phasePeriod` seconds (0: none
    /// moves), a particle's rate is `1 + phaseJitter · rand` of it, and it
    /// starts at a random phase or at 0.
    f32 phasePeriod = 0.0f;
    f32 phaseJitter = 0.0f;
    bool phaseRandom = false;
    /// The scroll clamps at its end instead of wrapping (`tAnim3.flAmount`).
    bool phaseClamped = false;

    /// The tile's height over its width: a non-square stage-0 tile makes a
    /// non-square quad.
    f32 aspect = 1.0f;

    /// The chain's gains, which D3 clamps (per stage where it says so, else at
    /// its UNORM target) and the billboard never does. The sheet holds them,
    /// clamped, wherever the vertex colour cannot move the clamp; otherwise
    /// the colour's rides the vertex colour, unclamped, and the alpha's is
    /// the AlphaRemap map's `min(1, g·a)` (`D3AlphaLutFor`): the vertex
    /// alpha stays within 1, or the blend would subtract the scene behind.
    f32 colourGain = 1.0f;
    f32 alphaMapGain = 1.0f;
    /// Whether the particle's colour and alpha reach the pixel at all: a
    /// replacing stage drops the vertex colour before it.
    bool colourFromVertex = true;
    bool alphaFromVertex = true;
    /// The program writes premultiplied colour: the vertex colour is scaled by
    /// its own alpha too.
    bool colourTimesAlpha = false;

    /// `Transparent.Type`; empty for `Additive`, the default.
    std::string blend;
    /// The scene-depth fade (`SoftBillboard.fx`), in `.prt` units; 0 for none.
    f32 softness = 0.0f;
    /// The distortion pass: not drawable (a refusal).
    bool distortion = false;
    /// The dissolve tail, `pow(alpha, 10·ch6)` on the chain's alpha
    /// (`ps_legacy`), and whether that alpha already holds the vertex's.
    bool erosion = false;
    bool erosionVertexFirst = false;

    /// What the bake only approximates, one line each.
    std::vector<std::string> notes;
};

/// A decoded texture by SNO id, RGBA8, or null when it does not decode.
using D3CornTextureFetch = std::function<const ::whiteout::textures::Texture*(i32 sno)>;

/// The sheet and how it is read.
struct D3CornSheetBake {
    std::optional<::whiteout::textures::Texture> pixels;
    D3CornSheet sheet;
};

/// Bakes @p material's chain into a sheet. With no texture to sample, the
/// sheet is white, which is what an unbound D3 stage draws.
D3CornSheetBake BakeD3CornSheet(const ::whiteout::flakes::renderer::particle::d3::MaterialDesc& material,
                                const D3CornTextureFetch& texture);

/// The gain, at most 1, that @p have's colour times gives @p want: every texel
/// within one of 255 and the alpha as it is, so one file does for both. Nothing
/// when no gain does.
std::optional<f32> D3CornSheetGain(const ::whiteout::textures::Texture& have,
                                   const ::whiteout::textures::Texture& want);

/// The `Transparent.Type` the pass's blend reads as, the vertex colour's
/// handling it needs, and a note when it is not exact.
void D3CornBlend(const ::whiteout::flakes::renderer::particle::d3::MaterialDesc& material, D3CornSheet& sheet);

} // namespace whiteout::flakes
