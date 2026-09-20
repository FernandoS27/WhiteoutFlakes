#pragma once

// ============================================================================
// The Skin workspace's right-edge panel (EDIT_MODE_SKIN_DESIGN.md §5): the
// bone list, the selection's weight table, the Problems section and — in a
// Warcraft III session that carries a Classic profile — the Classic section.
//
// SK0 builds the frame: the panel opens with the workspace and says what it
// will hold. SK1 fills the list, the table and Problems; SK3 the Classic
// section.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes {

struct UiContext;
class SkinOverlay;

class SkinPanel {
public:
    SkinPanel(UiContext& ctx, SkinOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

    void Build();

    /// The shots have no pointer: make this row of the bone list the primary
    /// bone on the next frame.
    void PrimaryBoneForShot(u32 node) {
        shotBone_ = node;
    }
    /// The same for the selection: @p vertices of @p mesh, as a click would
    /// have left them.
    void SelectForShot(u32 mesh, std::vector<u32> vertices);

private:
    void BuildBones();
    void BuildWeights();
    /// What the last command did: written, locked and refused (§5.4, §6.1).
    void BuildStatus();
    void BuildProblems();

    UiContext& ctx_;
    SkinOverlay& overlay_;
    /// The bone list's filter box.
    char filter_[64] = {};
    u32 shotBone_ = ~0u;
};

} // namespace whiteout::flakes
