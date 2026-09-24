#pragma once

// Charting by shape (EDIT_MODE_UV_DESIGN.md §9.2): the one step of the UV
// workspace that calls xatlas. Everything around it -- the islands, the solve,
// the pack -- is WhiteoutLib's and dependency-free; this is the seam-finder the
// library has no answer for, and the occlusion pipeline that strings the two
// together.
//
// Like `lod_simplify.h`, the dependency reaches the viewer and the tests through
// WhiteoutFlakesConvert alone and never WhiteoutFlakesLib, WhiteoutLib or the
// renderer. Off (`WDX_ENABLE_XATLAS` off), both functions refuse with a
// catalogue key and nothing else changes.

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/mesh.h>

#include <span>
#include <string>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

/// Whether this build can chart by shape: what the UI asks, since the macro is
/// private to the library that links xatlas (C14).
bool ShapeChartsAvailable();

struct ChartsResult {
    /// How many charts the faces came out as.
    u32 charts = 0;
    /// A catalogue key when the charting did not run, empty when it did.
    std::string whyNot;

    bool ok() const {
        return whyNot.empty();
    }
};

/// Charts @p faces of the prepared @p view by shape and adds the chart borders
/// to `uvSeamN` of @p set.
///
/// The charting is walled by the regions the mesh already makes: a mark a
/// modeller placed, a section border, a mesh border. xatlas is asked to keep
/// those apart rather than trusted to find them, so a run never crosses a
/// decision someone has already taken.
///
/// @p detail is xatlas's `maxCost`: lower charts more finely.
ChartsResult ChartsFromShape(wem::Mesh& view, std::span<const wem::geom::FaceId> faces, u32 set,
                             f32 detail);

struct OcclusionResult {
    u32 islands = 0;
    /// The share of the tile the layout covers, `[0, 1]`.
    f32 coverage = 0.0f;
    /// The share of covered texels that two islands both claim. Zero is what a
    /// baked map needs; it is measured rather than assumed because a packer
    /// that has a bug here bakes one part's light onto another.
    f32 overlap = 0.0f;
    std::string whyNot;

    bool ok() const {
        return whyNot.empty();
    }
};

/// D§9.2 steps 2--4 on one view: chart by shape, flatten each island, free them
/// all, and pack at @p padding texels of clear space.
///
/// Device-free and session-free, so the workspace's button and the gate run the
/// same function. Creating the set is the caller's (U6's `AddUvSet`); this
/// fills one that is already there.
OcclusionResult UnwrapForOcclusion(wem::Mesh& view, u32 set, u32 padding, f32 detail);

} // namespace whiteout::flakes
