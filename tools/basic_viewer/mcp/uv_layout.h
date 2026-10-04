#pragma once

// ============================================================================
// `render {uv_layout}` (MCP_SERVER_PLAN.md M2.6, R§6.4): one UV set drawn on
// the CPU from the editor's own islands -- each island filled in a colour of
// its own, its cuts in white and its inner edges grey, texels two islands
// share in red, and the 0-1 square in yellow. u runs right and v down, as a
// texture's rows do. No device, so it answers without waiting for a frame.
//
// Red is Check's overlaps only: islands stacked on purpose (identical, as a
// primitive's caps or mirrored halves) are no problem, and are not painted so.
// ============================================================================

#include "edit/edit_session.h"

#include <string>
#include <vector>

namespace whiteout::flakes::mcp {

struct UvLayoutImage {
    std::vector<u8> png;
    i32 size = 0;
    u32 islands = 0;
    u32 faces = 0;
    /// The share of the drawn texels two overlapping islands cover (Check's
    /// overlaps, not its stacks).
    f32 overlap = 0.0f;
    /// Meshes with no such set, by handle.
    std::vector<std::string> unmapped;
    std::string error;
};

UvLayoutImage RenderUvLayout(edit::EditSession& session, const std::vector<u32>& meshes, u32 set, i32 size);

} // namespace whiteout::flakes::mcp
