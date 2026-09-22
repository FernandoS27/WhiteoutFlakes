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

#include <whiteout/models/wem/skinning/mirror.h>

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
    /// The brush's settings (§7.1). Only while the Paint tool is up: they are
    /// what a drag does, and a drag does nothing else under any other tool.
    void BuildBrush();
    /// The primary bone's envelope (§8.2): its four radii, its falloff, the
    /// presets, and Apply. Only while the Envelopes tool is up.
    void BuildEnvelope();
    /// Mirror (§7.5): the axis, the direction, the two commands, and the bone
    /// map with an override per row.
    void BuildMirror();
    /// Transfer and To LODs (§7.6): which meshes to take from, and how far.
    void BuildTransfer();
    void BuildProblems();
    /// What the stress test found, worst first (§11.3). A click on a row poses
    /// that bone at its worst moment and selects the faces that tore.
    void BuildStress();
    /// The classic file: its groups, what it snapped, and the tools that fix it
    /// (§12.6). Only where the document carries `Wc3Classic`.
    void BuildClassic();

    UiContext& ctx_;
    SkinOverlay& overlay_;
    /// The bone list's filter box.
    char filter_[64] = {};
    u32 shotBone_ = ~0u;
    /// The Classic section's tolerance, in the model's units. Zero means "not
    /// worked out yet": the default is 0.5 % of the bounding diagonal, which
    /// needs the model (§12.6).
    f32 tolerance_ = 0.0f;
    /// Which meshes Transfer takes from, one byte per mesh (§7.6). Filled with
    /// the default -- every LOD 0 mesh outside the selection -- the first time
    /// the section is drawn for a model, and by the Reset button after that.
    std::vector<u8> transferSources_;
    u32 transferFor_ = ~0u;
    /// The Mirror section's bone map, rebuilt when the document or the axis
    /// moves rather than per frame: it walks every node twice.
    std::vector<::whiteout::models::wem::skinning::BoneMirror> mirrors_;
    u64 mirrorsSession_ = 0;
    u32 mirrorsFor_ = ~0u;
    u8 mirrorsAxis_ = 255;

};

} // namespace whiteout::flakes
