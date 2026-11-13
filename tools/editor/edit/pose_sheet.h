#pragma once

// ============================================================================
// The pose sheet (MCP_SERVER_PLAN.md M3.5): the joints a skin is judged at --
// shoulders, elbows, hips, knees -- bent to set angles, one pose per tile, in
// a scratch clip staged into a COPY of the document, so the agent sees how
// the skin deforms without a key landing in the user's model. And the bones
// as segments an overlay can draw, posed as the clip poses them.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

struct PoseSheetTile {
    std::string label;
    u32 ms = 0; ///< Into the staged clip.
};

/// The staged poses: the clip's index in `document.clips` and its name, and
/// one tile per pose, rest first. No tile but rest when the rig names no limb.
struct PoseSheet {
    u32 clip = wem::kInvalidIndex;
    std::string name;
    std::vector<PoseSheetTile> tiles;
};

/// Appends the scratch clip to @p document (a copy) and keys each pose into it:
/// arms raised 60 degrees, elbows bent 90, hips forward 60, knees bent 90.
PoseSheet StagePoseSheet(wem::Document& document, u32 model);

/// A bone's segment, parent joint to child joint, document space.
struct RigSegment {
    Vector3f from{0, 0, 0};
    Vector3f to{0, 0, 0};
};

/// Every bone's joint and its segment to its bone parent, posed at @p ms of
/// @p clip (`kInvalidIndex` for the rest pose).
std::vector<RigSegment> RigSegments(const wem::Document& document, u32 model, u32 clip, u32 ms,
                                      std::vector<Vector3f>& joints);

} // namespace whiteout::flakes::edit
