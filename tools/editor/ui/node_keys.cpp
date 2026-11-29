// The keys Nodes and Animations share, and Nodes' held ones: their sections of
// `ViewerUI::HandleShortcuts`.

#include "ui/viewer_ui.h"

#include "app/viewer_app.h"
#include "documents/repose_state.h"
#include "edit/auto_ik.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_commands.h"
#include "edit/node_edits.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"

#include <imgui.h>
#include <imgui_internal.h> // ImHashStr

#include <algorithm>
#include <utility>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

void ViewerUI::HoldIsolateFocus(edit::EditSession& session, const DocumentState& state,
                                const ImGuiIO& io) {
    const bool here = state.mode == ViewerMode::Edit &&
                      (state.workspace == Workspace::Nodes ||
                       state.workspace == Workspace::Animations);
    const bool down = here && !io.WantTextInput && hotkeys::Down(Hotkey::IsolateHold);
    if (down && !isolateByKey_ && !session.View().isolateFocus) {
        isolateByKey_ = true;
        edit::SetIsolateFocus(session.View(), true);
    } else if (!down && isolateByKey_) {
        isolateByKey_ = false;
        edit::SetIsolateFocus(session.View(), false);
    }
}

void ViewerUI::HoldReposeCompare(const DocumentState& state, const ImGuiIO& io) {
    ReposeState& repose = ctx_.app.Edit().Repose();
    repose.comparing = repose.open && state.mode == ViewerMode::Edit &&
                      state.workspace == Workspace::Nodes && !io.WantTextInput && !repose.gesturing &&
                      hotkeys::Down(Hotkey::ReposeCompare);
}

// Nodes' and Animations' first keys.
bool ViewerUI::NodeToolKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool editing = keys.editing;
    // Move, Rotate and Scale, 3ds Max's W, E and R. Nodes takes the first two
    // for its own tools, and has no Scale (EDIT_MODE_ANIMATIONS_DESIGN.md §2.4).
    const bool nodes = editing && state.workspace == Workspace::Nodes;
    const bool animations = editing && state.workspace == Workspace::Animations;
    // The TVAnim Editor's strip, the window's own while the pointer is over
    // its canvas (EDIT_MODE_TVANIM_DESIGN.md §2.2), as the UV window's is.
    if (animations && tvAnimWindow_.Hovered() && tvAnimWindow_.HandleKeys())
        return true;
    if (animations && Pressed(Hotkey::TvAnimOpen))
        ctx_.ToggleTvAnim();
    if (nodes || animations) {
        edit::TransformOptions& tools = session->Gizmo();
        // Auto IK, a switch on Move and Rotate (EDIT_MODE_AUTO_IK_DESIGN.md §4):
        // Animations', and Reposing's own while it is armed in Nodes.
        const bool reposing = nodes && ctx_.app.Edit().ReposeOpen();
        bool& autoIk = reposing ? tools.reposeAutoIk : tools.autoIk;
        if (Pressed(Hotkey::Move))
            tools.tool = edit::TransformTool::Move;
        else if (Pressed(Hotkey::Rotate))
            tools.tool = edit::TransformTool::Rotate;
        else if ((animations || (nodes && !reposing && session->Nodes() &&
                                 edit::ScalesRests(session->Profile(), *session->Nodes()))) &&
                 Pressed(Hotkey::Scale))
            tools.tool = edit::TransformTool::Scale;
        else if ((animations || reposing) && Pressed(Hotkey::AutoIk))
            autoIk = !autoIk;
        else if (nodes && Pressed(Hotkey::Rigging))
            tools.rigging = !tools.rigging;
        // The chain a node that is not a limb reaches with, during a drag or
        // between, wherever Auto IK is. The mouse wheel is the camera's zoom
        // and stays so.
        if ((animations || reposing) && autoIk) {
            if (Pressed(Hotkey::ChainLonger, true))
                tools.chainLength = std::min(tools.chainLength + 1, edit::kChainLengthMax);
            else if (Pressed(Hotkey::ChainShorter, true))
                tools.chainLength = std::max(tools.chainLength, edit::kChainLengthMin + 1) - 1;
        }
    }
    return false;
}

// The view keys in Nodes and Animations, over the node selection and the
// view's own hidden set (EDIT_MODE_WHEEL_PLAN.md §7). Freeze gets none: a
// wheel sector is the thing it is for.
bool ViewerUI::NodeViewKeys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const ImGuiIO& io = keys.io;
    const bool asking = keys.asking;
    const bool nodes = keys.In(Workspace::Nodes);
    const bool animations = keys.In(Workspace::Animations);
    wem::NodeTree* nodeTree = (nodes || animations) ? session->Nodes() : nullptr;
    if (nodeTree) {
        // Copy and Paste, into this model or another (edit/node_clipboard.h).
        if (nodes && !asking && Pressed(Hotkey::CopyNodes)) {
            ctx_.clipCopyRequested = true;
            return true;
        }
        if (nodes && !asking && Pressed(Hotkey::PasteNodes)) {
            ctx_.clipPasteRequested = true;
            return true;
        }
        if (Pressed(Hotkey::Hide)) {
            edit::HideSelected(session->View(), session->Selection());
            return true;
        }
        if (Pressed(Hotkey::Isolate)) {
            edit::IsolateSelected(*nodeTree, session->View(), session->Selection());
            return true;
        }
        if (Pressed(Hotkey::ShowAll)) {
            edit::UnhideAll(session->View());
            return true;
        }
        if (Pressed(Hotkey::Frame)) {
            nodeOverlay_.FrameSelection();
            return true;
        }
        if (Pressed(Hotkey::SelectList)) {
            if (nodeList_.IsOpen())
                nodeList_.Close();
            else
                nodeList_.Open();
            return true;
        }
        // All, None and Invert, the keys every workspace's selection has, over
        // the set the Selection group's glyphs take.
        if (Pressed(Hotkey::SelectAll)) {
            edit::SelectAll(*nodeTree, session->View(), session->Selection());
            return true;
        }
        if (Pressed(Hotkey::SelectNone)) {
            edit::SelectNone(session->Selection());
            return true;
        }
        if (Pressed(Hotkey::SelectInvert)) {
            edit::SelectInverse(*nodeTree, session->View(), session->Selection());
            return true;
        }
        // Occlude, Ghost, X-Ray, round again — in the order of how much rig is
        // on screen, so the key reads as a dial and not a shuffle (§6). Isolate
        // Hold, the other half of this pair, is held and is handled above.
        if (Pressed(Hotkey::CycleDepth)) {
            edit::CycleDepth(session->View());
            return true;
        }
    }
    // Pick-walk (§10.1): up the parent, down the first child, left and right the
    // siblings, and Ctrl adds the hop instead of replacing. REPEATING, unlike
    // most keys here — a held arrow runs down a limb, which is what the
    // binding is for, and the alternative is orbiting until the next marker is
    // clear of the mesh.
    //
    // The keys are CLAIMED every frame rather than only when one is pressed:
    // ImGui's keyboard nav reads the arrows with `ImGuiKeyOwner_NoOwner`, and
    // an owner set during a frame is not seen until the next one, so claiming
    // them lazily would let the first press also move the focus rectangle. A
    // popup keeps them — arrows walk a menu, and the menu is what is on top.
    if (nodeTree && !asking) {
        static const ImGuiID kWalkOwner = ImHashStr("##nodePickWalk");
        constexpr std::pair<Hotkey, edit::WalkDirection> kWalks[] = {
            {Hotkey::WalkParent, edit::WalkDirection::Parent},
            {Hotkey::WalkChild, edit::WalkDirection::Child},
            {Hotkey::WalkPrevious, edit::WalkDirection::PreviousSibling},
            {Hotkey::WalkNext, edit::WalkDirection::NextSibling},
        };
        for (const auto& [hotkey, direction] : kWalks)
            hotkeys::ClaimKeys(hotkey, kWalkOwner);
        for (const auto& [hotkey, direction] : kWalks)
            if (Pressed(hotkey, true)) {
                edit::PickWalk(*nodeTree, session->View(), direction, io.KeyCtrl,
                               session->Selection());
                return true;
            }
    }
    return false;
}

} // namespace whiteout::flakes
