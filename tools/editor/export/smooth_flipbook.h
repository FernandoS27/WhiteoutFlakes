#pragma once

// ============================================================================
// A flipbook whose frames fade into one another.
//
// A held frame jumps to the next, and only more frames make the jump smaller.
// Drawn twice, by two passes that show every other frame each and fade in and
// out against one another, a flipbook plays in between its frames, so a few do.
// Where the picture moves over the card as a whole, both passes slide along
// with it, each frame over its own cell and the margin baked round it, and what
// the fade would show twice stays one thing that moves.
//
// How many frames, and how large, is measured rather than assumed: `Choose`
// plays each choice against the moving picture itself and takes the smallest
// that stays close enough, or the closest where there is room for none.
// ============================================================================

#include "card_atlas.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/vector_types.h>

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::smooth_flipbook {

/// What the cards show, over one cycle.
struct Picture {
    /// The texel stored for a point whose UV in each set is @p uv, at @p t seconds.
    std::function<std::array<f32, 4>(std::span<const Vector2f> uv, f32 t)> shade;
    /// A stage whose UVs move: the set it reads, and where a UV of that set
    /// samples at @p t seconds.
    struct Stage {
        u32 set = 0;
        std::function<Vector2f(Vector2f uv, f32 t)> at;
    };
    std::vector<Stage> moving;
    bool adds = true; ///< its light is added to the scene; else it lies over it
    f32 cycle = 0.0f; ///< seconds
};

struct Limits {
    u32 held = 0;      ///< frames the held flipbook takes, which this is to be no worse than
    u32 minFrames = 0; ///< the fewest worth playing where none is close enough
    u32 maxFrames = 0;
    u64 texels = 0;    ///< what all the frames may take
    f32 scale = 1.0f;  ///< the reference layout's share of the source's texel density...
    f32 minScale = 0;  ///< ...and the least a frame may have
};

struct Plan {
    u32 frames = 0;
    f32 share = 1.0f;    ///< a frame's width and height, of the reference layout's
    /// Which of the moving stages the passes slide with; their number for the
    /// mean of them all, nothing for a flipbook that only fades.
    std::optional<u32> follows;
    u32 marginX = 0;     ///< texels a frame slides over, across and down
    u32 marginY = 0;
    f32 halfway = 0.5f;  ///< either pass's weight half way between two frames
    f32 error = 0.0f;    ///< off the moving picture, of its own strength (RMS)
    bool close = false;   ///< near enough to the picture, not just the nearest there is room for
};

/// The smallest flipbook of @p picture over @p reference that plays close
/// enough to it, or the closest inside @p limits where none does; nothing
/// where not even `minFrames` fit.
std::optional<Plan> Choose(const card_atlas::Layout& reference, const Picture& picture,
                           const Limits& limits);

/// How fast what @p follows picks moves over @p layout, in texels a second: a
/// frame sampled that much further on is the picture that much later.
Vector2f Drift(const card_atlas::Layout& layout, const Picture& picture, u32 follows);

/// How the frames lie in their sheets, and the loop they play on.
struct Grid {
    u32 frames = 0;
    u32 repeats = 1;  ///< times the frames play in one loop
    u32 perSheet = 0; ///< frames a sheet holds
    u32 columns = 1;
    u32 rows = 1;
    f32 period = 0.0f; ///< seconds of the loop
};

/// The keys of one of the two passes, over one loop.
struct PassKeys {
    std::vector<f32> weightTimes;
    std::vector<f32> weights; ///< linear
    std::vector<f32> moveTimes;
    std::vector<Vector3f> moves; ///< linear where it slides, else stepped
    std::vector<f32> sheetTimes;
    std::vector<u32> sheets; ///< stepped
};

/// Pass @p pass (0 the even frames, 1 the odd): its weight times @p strength,
/// the cell it shows, sliding @p drift sheet widths and heights a second, and
/// the sheet that cell is on. It changes frame where its weight is zero.
PassKeys KeysOf(u32 pass, const Grid& grid, std::optional<Vector2f> drift, f32 halfway, f32 strength);

/// Take the fades of @p slot's material off its first layer's alpha, which the
/// two passes key on a clock of their own, and onto its geosets'. Returns what
/// is left for the passes' weights to carry (@p weight, the layer's own, where
/// no track replaced it), or nothing, with the document as it was, where both
/// already fade.
std::optional<f32> FreeLayerAlpha(::whiteout::models::wem::Document& document, u32 model,
                                  ::whiteout::models::wem::ProfileId profile, u32 slot, u32 look,
                                  f32 weight);

} // namespace whiteout::flakes::smooth_flipbook
