#pragma once

// ============================================================================
// World of Warcraft multi-texture particles, baked into a sheet PRE2 plays.
//
// A multi-texture particle multiplies three maps in one draw
// (`particle_multitex.slang`): its sheet cell, and two layers that span a set
// number of tiles across the quad from an origin drawn at birth and scroll
// while it lives. PRE2 samples one texture through its sheet's cells, so the
// product is evaluated here, one frame per step of the particle's life, into a
// sheet of its own. The emitter becomes a single-texture WoW particle whose
// cell curve walks the frames, and the emitter crossing writes it as it writes
// any flipbook.
//
// One particle stands in for all of them: its layers scroll at the middle of
// their rate range, from the pair of origins whose frames carry the light the
// random origins carry on average. What those vary from one particle to the
// next, PRE2 has no per-particle draw for.
// ============================================================================

#include "baked_texture.h"
#include "export_options.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/textures/texture.h>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace io {
class IContentProvider;
}

/// How one particle is baked; `BakeMultiTexParticles` fills it from the export
/// options and the model's texel budget.
struct MultiTexParticleBakeSettings {
    /// A frame per step of the life; otherwise the layers hold where they are
    /// at the middle segment, and only the particle's own cells get frames.
    bool flipbook = true;
    f32 framesPerSecond = 12.0f;
    u32 minFrames = 4;
    u32 maxFrames = 32;
    /// Every frame of the sheet together.
    u64 texels = 1u << 20;
    /// Each frame at half the width and height.
    bool halve = false;
};

/// A particle's baked sheet and how its emitter plays it.
struct MultiTexParticleSheet {
    /// RGBA8, frames in rows of `columns`, with its whole chain: each level is
    /// averaged from the unclamped product and only then clamped, as the
    /// client filters its maps before it multiplies them.
    ::whiteout::textures::Texture pixels;
    u32 rows = 1;
    u32 columns = 1;
    /// A run's frames. A tail whose cells are not the head's has a second run
    /// after the first.
    u32 frames = 1;
    bool tailRun = false;
    /// The life fraction each frame of a run starts at; the one at the
    /// crossing's middle time is exactly that time.
    std::vector<f32> frameStarts;
    u32 frameWidth = 0;
    u32 frameHeight = 0;
    /// What the colour and alpha curves are multiplied by, the texels divided
    /// by: the ×2 and ×4 gains a texel cannot hold ride the vertex colour where
    /// it has room.
    f32 colorScale = 1.0f;
    f32 alphaScale = 1.0f;
};

/// Bake @p emitter from its three maps (RGBA8; `maps` are its `texture`,
/// `texture2` and `texture3`). Nothing, with @p whyNot, when a map is missing.
std::optional<MultiTexParticleSheet> BakeMultiTexParticle(
    const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
    const std::array<const ::whiteout::textures::Texture*, 3>& maps,
    const MultiTexParticleBakeSettings& settings, std::string& whyNot);

/// @p emitter as the single-texture particle that plays @p sheet, which is
/// document texture @p texture: one map, the sheet's grid, a cell key a frame,
/// its curves scaled and the multi-texture bits cleared.
void PlayMultiTexSheet(::whiteout::models::wem::M2ParticleEmitterPayload& emitter,
                       const MultiTexParticleSheet& sheet, u32 texture);

/// Bake every multi-texture `M2ParticleEmitter` of @p document, as @p options'
/// `effectCards`, `flipbookRate` and `bakeQuality` ask. Runs before the MDX
/// conversion; nothing without a provider or with the mode `Off`, and a
/// particle it refuses keeps its three maps for the crossing's mean fold.
void BakeMultiTexParticles(::whiteout::models::wem::Document& document,
                           io::IContentProvider* provider, const MdxExportOptions& options,
                           std::map<u32, BakedTexture>& baked,
                           ::whiteout::models::wem::Diagnostics& diagnostics);

} // namespace whiteout::flakes
