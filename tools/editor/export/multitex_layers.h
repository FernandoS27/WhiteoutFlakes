#pragma once

// ============================================================================
// What the bakes of World of Warcraft's scrolling-layer particles share: a
// multi-texture particle (multitex_particle_bake.h) and a distortion one
// (refraction_particle_bake.h) are one particle type in the client, which
// scrolls two layers over the quad from origins drawn at birth, and both
// become a sheet of frames and variants.
// ============================================================================

#include "cfx_text.h"
#include "export_options.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes::layers {

/// ...or as many as the particle's own cells take, up to this: a 64-cell sheet
/// keeps every cell.
inline constexpr u32 kMaxSheetFrames = 64;
/// A frame's side: the finest detail its maps put across the quad, a power of
/// two between these.
inline constexpr u32 kMinFrameSide = 16;
inline constexpr u32 kMaxFrameSide = 256;
/// The origin pairs a representative is chosen from.
inline constexpr u32 kCandidates = 32;
/// The smallest frame side a variant may take (its budget is the sheet's), and
/// the most variants a PopcornFX effect's sheet holds.
inline constexpr u32 kMinVariantSide = 32;
inline constexpr u32 kMaxCornVariants = 8;

/// The least power of two that is no less than @p v.
u32 Pow2Ceil(f32 v);
/// The power of two nearest @p frames, in ratio.
u32 NearestPow2(f32 frames);
/// What a flipbook's rate does to its frames and its texels.
f32 RateFactor(FlipbookRate rate);
/// The low-discrepancy sequence the origins are drawn from.
f32 Halton(u32 index, u32 base);

/// The cell of the first map a run shows over the life.
struct CellCurve {
    ::whiteout::models::cross::M2CellReader cells;
    /// No curve and a random cell per particle: the whole sheet over the life,
    /// which is how the crossing plays one (PRE2 has no per-particle draw).
    bool sweep = false;
    u32 count = 1;

    u32 at(f32 t) const;
};

CellCurve HeadCells(const ::whiteout::models::wem::M2ParticleEmitterPayload& emitter);
/// How many cells @p curve shows.
u32 CellsVisited(const CellCurve& curve);

/// A run's frames over the life: as many over the crossing's first segment as
/// its share of the life, the rest over the second, each evenly. PRE2 spreads
/// a segment's cells evenly, so a frame never straddles the two.
struct Frame {
    f32 start = 0.0f;
    f32 at = 0.0f; ///< Where it is sampled: its middle.
};
std::vector<Frame> Schedule(u32 frames, f32 middle);

/// The columns of the squarest grid of powers of two that holds @p total
/// frames of @p width by @p height.
u32 SquarestColumns(u32 total, u32 width, u32 height);

/// A layer's scroll for the representative: the middle of its range, or,
/// where the range outreaches the middle (a scroll either way), halfway out
/// along it: the speed a random draw averages to.
Vector2f RepresentativeRate(Vector2f mid, Vector2f range);

/// A lifetime track read as the client reads it (`CfxLifetimeKeys`).
class LifetimeTrack {
public:
    LifetimeTrack(const std::vector<f32>& times, const std::vector<std::vector<f32>>& values);

    bool empty() const {
        return keys_.empty();
    }
    /// Component @p c at life fraction @p t; @p fallback without a track.
    f32 at(f32 t, u32 c = 0, f32 fallback = 0.0f) const;
    /// Whether component 0 changes over the life.
    bool varies() const;

private:
    std::vector<CfxCurveKey> keys_;
};

/// The parts of a bake's key, so emitters that would bake one sheet share it.
class BakeKeyText {
public:
    void Put(f32 value);
    void Put(u32 value);
    void Put(const std::vector<f32>& values);
    void Put(const std::vector<u32>& values);
    const std::string& Text() const {
        return text_;
    }

private:
    std::string text_;
};

} // namespace whiteout::flakes::layers
