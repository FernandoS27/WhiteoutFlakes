// The Skin workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/skin/skin_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_bone_tree.h"
#include "edit/skin_edits.h"
#include "edit/skin_state.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/ui_layout.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include <imgui.h>
#include <imgui_internal.h> // ImHashStr

#include <algorithm>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Skin workspace's share of the same keys, over its own selection
// and the same hidden set (EDIT_MODE_SKIN_DESIGN.md §2.4), plus the
// eyedropper, the brush and the tools.
bool SkinWorkspace::Keys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const ImGuiIO& io = keys.io;
    const bool asking = keys.asking;
    const bool editing = keys.editing;
    const bool skinning = editing && state.workspace == Workspace::Skin;
    if (skinning) {
        edit::SkinToolState& tools = session->SkinTools();
        edit::BrushState& brush = tools.brush;
        // Drag the brush's radius or strength, Blender's radial control (UX §10).
        if (!overlay_.RadialActive()) {
            if (Pressed(Hotkey::SkinStrength)) {
                overlay_.BeginRadial(/*strength=*/true);
                return true;
            }
            if (Pressed(Hotkey::SkinRadius)) {
                overlay_.BeginRadial(/*strength=*/false);
                return true;
            }
        }
        // The brush's radius by 15 % and strength by 0.05 (§2.4), in the
        // panel's own ranges.
        if (Pressed(Hotkey::SkinRadiusDown, true)) {
            brush.radiusPixels = std::clamp(brush.radiusPixels / 1.15f, 2.0f, 400.0f);
            return true;
        }
        if (Pressed(Hotkey::SkinRadiusUp, true)) {
            brush.radiusPixels = std::clamp(brush.radiusPixels * 1.15f, 2.0f, 400.0f);
            return true;
        }
        if (Pressed(Hotkey::SkinStrengthDown, true)) {
            brush.strength = std::clamp(brush.strength - 0.05f, 0.0f, 1.0f);
            return true;
        }
        if (Pressed(Hotkey::SkinStrengthUp, true)) {
            brush.strength = std::clamp(brush.strength + 0.05f, 0.0f, 1.0f);
            return true;
        }
        if (Pressed(Hotkey::Hide)) {
            overlay_.HideSelected();
            return true;
        }
        if (Pressed(Hotkey::Isolate)) {
            overlay_.IsolateSelected();
            return true;
        }
        if (Pressed(Hotkey::ShowAll)) {
            overlay_.ShowAll();
            return true;
        }
    }
    // The walk keys move the primary bone through the Bones — up the parent,
    // down the first child, across the siblings — so a chain is worked joint
    // by joint with two keys a joint (EDIT_MODE_SKIN_UX_DESIGN.md §6.2).
    // Claimed every frame, as Nodes' pick-walk claims them, so ImGui's
    // navigation does not move first; a popup keeps them. Ctrl adds nothing
    // here, so it walks nothing either.
    if (skinning && !asking) {
        static const ImGuiID kBoneWalkOwner = ImHashStr("##skinBoneWalk");
        constexpr std::pair<Hotkey, edit::BoneStep> kSteps[] = {
            {Hotkey::WalkParent, edit::BoneStep::Parent},
            {Hotkey::WalkChild, edit::BoneStep::Child},
            {Hotkey::WalkPrevious, edit::BoneStep::Previous},
            {Hotkey::WalkNext, edit::BoneStep::Next},
        };
        for (const auto& [hotkey, step] : kSteps)
            hotkeys::ClaimKeys(hotkey, kBoneWalkOwner);
        for (const auto& [hotkey, step] : kSteps) {
            if (!io.KeyCtrl && Pressed(hotkey, true)) {
                const wem::NodeTree& tree = session->Document().models[session->ModelIndex()].nodes;
                session->SetPrimaryBone(edit::WalkBone(tree, session->PrimaryBone(), step));
                return true;
            }
        }
        // Back to the bone before this one — the joint painter's key.
        if (Pressed(Hotkey::SkinPreviousBone)) {
            if (!session->RecentBones().empty())
                session->SetPrimaryBone(session->RecentBones().front());
            return true;
        }
    }
    if (skinning) {
        // Cancel drops whatever is in flight: here, the click New Part is
        // waiting for (§2.4, §9.2).
        if (overlay_.NewPartArmed() && Pressed(Hotkey::Cancel)) {
            overlay_.CancelNewPart();
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            overlay_.FrameSelection();
            return true;
        }
        if (Pressed(Hotkey::SkinEyedropper)) {
            overlay_.Eyedropper();
            return true;
        }
        // The tools (§2.4): select, brush, envelopes, pose.
        edit::SkinToolState& tools = session->SkinTools();
        constexpr std::pair<Hotkey, edit::SkinTool> kTools[] = {
            {Hotkey::SkinSelectTool, edit::SkinTool::Select},
            {Hotkey::SkinPaintTool, edit::SkinTool::Paint},
            {Hotkey::SkinEnvelopesTool, edit::SkinTool::Envelopes},
            {Hotkey::SkinPoseTool, edit::SkinTool::Pose},
        };
        for (const auto& [hotkey, tool] : kTools) {
            if (Pressed(hotkey)) {
                // Pose's key is Test Pose's: in with it, and pressed again, out.
                if (tool == edit::SkinTool::Pose && tools.tool == tool)
                    overlay_.SetTestPose(false);
                else
                    tools.tool = tool;
                return true;
            }
        }
        // What a click picks, 3ds Max's sub-object keys (UX §5.3).
        constexpr Hotkey kPickKeys[4] = {Hotkey::Level1, Hotkey::Level2, Hotkey::Level3, Hotkey::Level4};
        for (u8 mode = 0; mode < 4; ++mode) {
            if (Pressed(kPickKeys[mode])) {
                session->SkinView().mode = mode;
                return true;
            }
        }
        // Apply takes the envelope preview (§8.2), where Cancel drops it --
        // and only with no widget holding the key (C26).
        if (tools.tool == edit::SkinTool::Envelopes && overlay_.EnvelopePreviewing() &&
            !ImGui::IsAnyItemActive() && !io.WantCaptureMouse && Pressed(Hotkey::Apply)) {
            overlay_.ApplyEnvelopeWeights();
            return true;
        }
        // Move and Rotate are the Pose gizmo's, as in Nodes, and only while it
        // is up: everywhere else in this workspace they are free (§2.4).
        if (tools.tool == edit::SkinTool::Pose) {
            if (Pressed(Hotkey::Move)) {
                tools.move = true;
                return true;
            }
            if (Pressed(Hotkey::Rotate)) {
                tools.move = false;
                return true;
            }
        }
        // All, None, Invert: 3ds Max's keys (UX §5.3); Grow and Shrink, one
        // ring of the welded adjacency each (§3.3); and the primary point's
        // weights copied, then pasted onto the selection (§7.4).
        const std::pair<Hotkey, void (SkinOverlay::*)()> kSelect[] = {
            {Hotkey::SelectAll, &SkinOverlay::SelectAll},       {Hotkey::SelectNone, &SkinOverlay::SelectNone},
            {Hotkey::SelectInvert, &SkinOverlay::SelectInvert}, {Hotkey::SelectGrow, &SkinOverlay::Grow},
            {Hotkey::SelectShrink, &SkinOverlay::Shrink},       {Hotkey::SkinCopy, &SkinOverlay::CopyWeights},
            {Hotkey::SkinPaste, &SkinOverlay::PasteWeights},   {Hotkey::SkinSoften, &SkinOverlay::SoftenJoint},
            {Hotkey::SkinMirror, &SkinOverlay::MirrorWeights}, {Hotkey::SkinSelectMirror, &SkinOverlay::SelectMirror},
        };
        for (const Hotkey loops : {Hotkey::SkinSelectLoop, Hotkey::SkinSelectRing})
            if (Pressed(loops)) {
                overlay_.SelectLoops(loops == Hotkey::SkinSelectRing);
                return true;
            }
        for (const auto& [hotkey, run] : kSelect) {
            if (Pressed(hotkey)) {
                (overlay_.*run)();
                return true;
            }
        }
        if (Pressed(Hotkey::RepeatCommand)) {
            overlay_.RunLast();
            return true;
        }
        // The weight commands, with the amounts the panel sets.
        constexpr std::pair<Hotkey, edit::SkinOp> kWeights[] = {
            {Hotkey::SkinRigid, edit::SkinOp::Rigid},
            {Hotkey::SkinSmooth, edit::SkinOp::Smooth},
            {Hotkey::SkinNormalize, edit::SkinOp::Normalize},
            {Hotkey::SkinPrune, edit::SkinOp::Prune},
        };
        for (const auto& [hotkey, op] : kWeights) {
            if (Pressed(hotkey)) {
                overlay_.RunCommand(edit::SkinRequest(op, session->PrimaryBone(), session->SkinTools().amounts));
                return true;
            }
        }
    }
    return false;
}

bool SkinWorkspace::SelectionBounds(ui::WorldBox& box) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->SkinPicks().Empty())
        return false;
    return ui::MeasureFrame(box, [this] { overlay_.FrameSelection(); });
}

} // namespace whiteout::flakes
