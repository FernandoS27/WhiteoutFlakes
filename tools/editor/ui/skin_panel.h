#pragma once

// ============================================================================
// The Skin workspace's right-edge panel (EDIT_MODE_SKIN_DESIGN.md §5, laid out
// by EDIT_MODE_SKIN_UX_DESIGN.md §6-§7): the weight view as a strip of glyphs,
// the bone tree, the tool's own section under the bone it works with, the
// selection's weight table with its presets, Problems with a Fix per kind, and
// — in a Warcraft III session that carries a Classic profile — the Classic
// section. Mirror and Transfer are ribbon menus now.
// ============================================================================

#include "edit/skin_bone_tree.h"
#include "ui/bone_picker.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/skinning/mirror.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;
class SkinOverlay;

namespace edit {
class EditSession;
}

class SkinPanel {
public:
    SkinPanel(UiContext& ctx, SkinOverlay& overlay) : ctx_(ctx), overlay_(overlay), picker_(overlay) {}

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
    /// The weight view as glyphs, lit on the current one, and its opacity: the
    /// most-changed view setting, one click away (UX §7).
    void BuildViewStrip();
    /// The bone tree (UX §6.1, §6.2): filter, Used, order, the locks, and a
    /// row per bone with its padlock and count.
    void BuildBones();
    /// One row of it.
    void BuildBoneRow(edit::EditSession& session, const edit::BoneRow& row, bool reveal);
    /// A row's right-click menu (UX §6.2).
    void BuildBoneMenu(edit::EditSession& session, u32 node);
    void BuildWeights();
    /// What the last command did: written, locked and refused (§5.4, §6.1).
    void BuildStatus();
    /// The brush (§7.1), while the Paint tool is up: its mode, radius,
    /// strength, falloff and options as glyphs (UX §7).
    void BuildBrush();
    /// The primary bone's envelope (§8.2): its four radii, its falloff, the
    /// presets, and Apply. Only while the Envelopes tool is up.
    void BuildEnvelope();
    /// The Pose tool's Move and Rotate, which were keys alone, and Reset
    /// (UX §7).
    void BuildPoseTool();
    void BuildProblems();
    /// What the stress test found, worst first (§11.3). A click on a row poses
    /// that bone at its worst moment and selects the faces that tore.
    void BuildStress();
    /// The classic file: its groups, what it snapped, and the tools that fix it
    /// (§12.6). Only where the document carries `Wc3Classic`.
    void BuildClassic();
    /// The bone map, rebuilt when the document or the axis moves rather than
    /// per frame: it walks every node twice. What a row's tooltip says of its
    /// twin, and what Mirror's "show them" filters to.
    const std::vector<::whiteout::models::wem::skinning::BoneMirror>& Mirrors(const edit::EditSession& session);

    UiContext& ctx_;
    SkinOverlay& overlay_;
    /// Add bone, a row's Replace it with and its Mirror twin (UX §6.4).
    BonePicker picker_;
    /// The bone list's filter box.
    char filter_[64] = {};
    bool usedOnly_ = false;
    edit::BoneOrder order_ = edit::BoneOrder::Tree;
    /// Per node, folded in the tree; and what it was folded for, since a
    /// removal renumbers the nodes and another document has other ones.
    std::vector<u8> folded_;
    u32 foldedFor_ = ~0u;
    u64 foldedSession_ = 0;
    /// The primary bone the list last showed: a change from anywhere else —
    /// the wheel, I, the arrows, X — unfolds and scrolls to the new one.
    u32 revealed_ = ~0u;
    /// The tree's height, which its lower edge drags (UX §6.1). Zero until the
    /// first frame works out the default of fourteen rows.
    f32 listHeight_ = 0.0f;
    u32 shotBone_ = ~0u;
    /// The Classic section's tolerance, in the model's units. Zero means "not
    /// worked out yet": the default is 0.5 % of the bounding diagonal, which
    /// needs the model (§12.6).
    f32 tolerance_ = 0.0f;
    std::vector<::whiteout::models::wem::skinning::BoneMirror> mirrors_;
    u64 mirrorsSession_ = 0;
    u32 mirrorsFor_ = ~0u;
    u8 mirrorsAxis_ = 255;
};

} // namespace whiteout::flakes
