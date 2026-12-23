// The Physics workspace's keys: its section of `ViewerUI::HandleShortcuts`.

#include "ui/workspaces/physics/physics_workspace.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "ui/ui_layout.h"
#include "edit/physics_click.h"
#include "edit/physics_modes.h"
#include "edit/physics_select.h"
#include "edit/physics_tune.h"
#include "edit/physics_wheel_commands.h"
#include "edit/transform_options.h"
#include "ui/hotkeys.h"
#include "ui/shortcut_frame.h"
#include "ui/workspaces/physics/physics_list_window.h"
#include "ui/workspaces/physics/physics_overlay.h"
#include "ui/workspaces/physics/physics_panel.h"
#include "ui/workspaces/physics/physics_ribbon.h"
#include "ui/workspaces/physics/physics_rig_panel.h"
#include "ui/workspaces/physics/physics_timeline.h"

#include <imgui.h>
#include <imgui_internal.h> // ImHashStr

#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using hotkeys::Hotkey;
using hotkeys::Pressed;

// The Physics workspace's selection keys (EDIT_MODE_PHYSICS_REDESIGN.md §5.4,
// §12.6): the pick filter on 1-4, All, None and Invert among what it lets
// through, the arrows along the joints or the bones, and Hide, Isolate, Show
// All and Frame over the records' drawing.
bool PhysicsWorkspace::SelectKeys(edit::EditSession& session, bool asking) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    constexpr std::pair<Hotkey, u8> kFilters[] = {
        {Hotkey::Level1, edit::kPickBones},
        {Hotkey::Level2, edit::kPickBodies},
        {Hotkey::Level3, edit::kPickJoints},
        {Hotkey::Level4, edit::kPickEverything},
    };
    for (const auto& [hotkey, filter] : kFilters)
        if (Pressed(hotkey)) {
            view.filter = filter;
            return true;
        }
    // The wheel's Select and View verbs, one of each.
    constexpr std::pair<Hotkey, edit::PhysicsSelectVerb> kSelects[] = {
        {Hotkey::SelectAll, edit::PhysicsSelectVerb::All},
        {Hotkey::SelectInvert, edit::PhysicsSelectVerb::Invert},
        {Hotkey::SelectNone, edit::PhysicsSelectVerb::None},
    };
    for (const auto& [hotkey, verb] : kSelects)
        if (Pressed(hotkey)) {
            // Invert of everything, or of nothing the filter lets through,
            // leaves nothing picked.
            picks.SetAll(edit::SelectedBy(model, picks, view.filter, verb).value_or(std::vector<edit::PhysicsPick>{}));
            return true;
        }
    constexpr std::pair<Hotkey, edit::PhysicsViewVerb> kViews[] = {
        {Hotkey::Hide, edit::PhysicsViewVerb::Hide},
        {Hotkey::Isolate, edit::PhysicsViewVerb::Isolate},
        {Hotkey::ShowAll, edit::PhysicsViewVerb::ShowAll},
    };
    for (const auto& [hotkey, verb] : kViews)
        if (Pressed(hotkey)) {
            edit::ApplyView(model, picks, verb, view);
            return true;
        }
    if (Pressed(Hotkey::Frame)) {
        overlay_.FrameSelection();
        return true;
    }
    if (Pressed(Hotkey::SelectList)) {
        if (list_.IsOpen())
            list_.Close();
        else
            list_.Open();
        return true;
    }
    // Up and down along the joints, or the bones from a bone; Ctrl adds the hop.
    if (asking)
        return false;
    static const ImGuiID kWalkOwner = ImHashStr("##physicsPickWalk");
    constexpr std::pair<Hotkey, edit::PhysicsWalk> kWalks[] = {
        {Hotkey::WalkParent, edit::PhysicsWalk::Parent},
        {Hotkey::WalkChild, edit::PhysicsWalk::Child},
        {Hotkey::WalkPrevious, edit::PhysicsWalk::Previous},
        {Hotkey::WalkNext, edit::PhysicsWalk::Next},
    };
    for (const auto& [hotkey, walk] : kWalks)
        hotkeys::ClaimKeys(hotkey, kWalkOwner);
    for (const auto& [hotkey, walk] : kWalks) {
        if (!Pressed(hotkey, true))
            continue;
        if (const std::optional<edit::PhysicsPick> to = edit::WalkOf(model, picks, walk)) {
            if (ImGui::GetIO().KeyCtrl)
                picks.Add(*to);
            else
                picks.Set(*to);
        }
        return true;
    }
    return false;
}

// The Physics workspace's (WEM_PHYSICS_DESIGN.md §9): the mode, the gizmo's
// three, the preview's transport, and each mode's own verbs
// (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §9).
bool PhysicsWorkspace::Keys(const ShortcutFrame& keys) {
    edit::EditSession* session = keys.session;
    const DocumentState& state = keys.state;
    const bool asking = keys.asking;
    const bool editing = keys.editing;
    if (editing && state.workspace == Workspace::Physics) {
        edit::TransformOptions& tools = session->Gizmo();
        edit::PhysicsViewOptions& view = session->PhysicsView();
        using Mode = edit::PhysicsMode;
        constexpr std::pair<Hotkey, Mode> kModes[] = {
            {Hotkey::PhysicsModeRig, Mode::Rig},
            {Hotkey::PhysicsModeCloth, Mode::Cloth},
            {Hotkey::PhysicsModeTest, Mode::Test},
            {Hotkey::PhysicsModeSimulate, Mode::Simulate},
        };
        for (const auto& [hotkey, mode] : kModes)
            if (Pressed(hotkey)) {
                ctx_.app.Edit().SetPhysicsMode(mode);
                return true;
            }
        const bool rig = view.mode == Mode::Rig;
        const bool cloth = view.mode == Mode::Cloth;
        bool ran = true;
        // In Cloth 1-4 open its steps (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
        // §6.3); elsewhere they are the pick filter's.
        const auto stepKey = [&]() -> std::optional<edit::ClothStep> {
            constexpr std::pair<Hotkey, edit::ClothStep> kSteps[] = {
                {Hotkey::Level1, edit::ClothStep::Faces},
                {Hotkey::Level2, edit::ClothStep::Hang},
                {Hotkey::Level3, edit::ClothStep::Collide},
                {Hotkey::Level4, edit::ClothStep::Feel},
            };
            for (const auto& [hotkey, step] : kSteps)
                if (Pressed(hotkey))
                    return step;
            return std::nullopt;
        };
        // P and Shift+P turn a brush on without changing the step; from Faces,
        // whose own brush chooses faces, they open Hang (§6.4).
        const auto brush = [&](bool pin) {
            if (view.clothStep == edit::ClothStep::Faces)
                panel_.Cloth().OpenStep(*session, edit::ClothStep::Hang);
            ribbon_.ToggleBrush(pin);
        };
        // Simulate: the strip's transport; the other modes' verbs are inactive
        // (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §3.1, §5.5).
        if (view.mode == Mode::Simulate) {
            if (Pressed(Hotkey::PlayPause))
                timeline_.TogglePlay();
            else if (Pressed(Hotkey::GoToStart))
                timeline_.GoToStart();
            else if (Pressed(Hotkey::GoToEnd))
                timeline_.GoToEnd();
            else if (Pressed(Hotkey::StepBack, true))
                timeline_.Step(-1);
            else if (Pressed(Hotkey::StepForward, true))
                timeline_.Step(1);
            else if (Pressed(Hotkey::PreviousKey, true))
                timeline_.SeekAdjacentSwitch(-1);
            else if (Pressed(Hotkey::NextKey, true))
                timeline_.SeekAdjacentSwitch(1);
            else if (Pressed(Hotkey::PhysicsSwitch))
                timeline_.SwitchSelection();
            else if (Pressed(Hotkey::Cancel) && !session->PhysicsPicks().Empty())
                session->PhysicsPicks().Clear();
            else
                ran = SelectKeys(*session, asking);
        } else if ((rig || cloth) && Pressed(Hotkey::Move))
            tools.tool = edit::TransformTool::Move;
        else if ((rig || cloth) && Pressed(Hotkey::Rotate))
            tools.tool = edit::TransformTool::Rotate;
        else if ((rig || cloth) && Pressed(Hotkey::Scale))
            tools.tool = edit::TransformTool::Scale;
        // The Test plays in Rig, Cloth and Test alike (§7.3).
        else if (Pressed(Hotkey::PlayPause))
            ribbon_.TogglePreview();
        else if (Pressed(Hotkey::GoToStart))
            ribbon_.ResetPreview();
        // With nothing picked to make it of, a tool's key lights the tool.
        else if (rig && session->PhysicsPicks().Empty() && Pressed(Hotkey::PhysicsAddBody))
            panel_.Rig().Press(*session, edit::PhysicsTool::Body);
        else if (rig && session->PhysicsPicks().Empty() && Pressed(Hotkey::PhysicsConnect))
            panel_.Rig().Press(*session, edit::PhysicsTool::Joint);
        else if (rig && session->PhysicsPicks().Empty() && Pressed(Hotkey::PhysicsRagdoll))
            panel_.Rig().Press(*session, edit::PhysicsTool::Auto);
        else if (rig && Pressed(Hotkey::PhysicsAddBody))
            ribbon_.AddBodies();
        else if (rig && Pressed(Hotkey::PhysicsRagdoll))
            ribbon_.Ragdoll();
        else if (const std::optional<edit::ClothStep> step = cloth ? stepKey() : std::nullopt; step)
            panel_.Cloth().OpenStep(*session, *step);
        // `C` opens Collide with *Fit on click* armed: Cloth has no bone to
        // pick first (§6.4).
        else if (cloth && Pressed(Hotkey::PhysicsAddCollider)) {
            panel_.Cloth().OpenStep(*session, edit::ClothStep::Collide);
            overlay_.Create().Disarm();
            edit::ArmClothClick(view, edit::ClothClick::FitOnClick);
        }
        else if (rig && Pressed(Hotkey::PhysicsFit))
            ribbon_.Fit();
        else if (rig && Pressed(Hotkey::PhysicsMirror))
            ribbon_.Mirror();
        else if (cloth && Pressed(Hotkey::PhysicsPinBrush))
            brush(true);
        else if (cloth && Pressed(Hotkey::PhysicsFreeBrush))
            brush(false);
        else if (rig && Pressed(Hotkey::PhysicsConnect))
            ribbon_.Connect();
        else if (rig && Pressed(Hotkey::PhysicsGrow))
            ribbon_.Scale(true);
        else if (rig && Pressed(Hotkey::PhysicsShrink))
            ribbon_.Scale(false);
        else if (rig && Pressed(Hotkey::PhysicsSymmetric))
            view.symmetric = !view.symmetric;
        else if (rig && Pressed(Hotkey::PhysicsAnchor))
            panel_.AnchorPicked(*session);
        // Ctrl+L locks what is picked, or unlocks it when all of it is (R§8.7).
        else if (rig && Pressed(Hotkey::PhysicsLock)) {
            const wem::Model& model = session->Document().models[session->ModelIndex()];
            const std::vector<u32> records =
                edit::Resolve(model, session->PhysicsPicks(), edit::PhysicsNeed::Records).ids;
            session->Commit(edit::SetLocked(session->Document(), session->ModelIndex(), records,
                                            !edit::AllLocked(model.physics, records)));
        }
        // Enter makes the chosen faces a cloth in Cloth; in Rig it finishes
        // the Create tool's step in hand, else applies the Ragdoll tab (R§8.1).
        else if (cloth && Pressed(Hotkey::Apply) && view.chooseFaces)
            ribbon_.MakeCloth();
        else if (rig && Pressed(Hotkey::Apply) && overlay_.Create().Pending())
            overlay_.Create().Finish();
        else if (rig && Pressed(Hotkey::Apply) && panel_.RagdollShowing())
            panel_.ApplyRagdoll();
        // Escape puts the tool in hand down first, then the brush, then the
        // picks; in Cloth *By bone*, *Fit on click*, *From bodies* and *Draw*
        // before *Choose faces*.
        else if (cloth && Pressed(Hotkey::Cancel) &&
                 (view.byBone || view.fitOnClick || view.fromBodies || overlay_.Create().Armed())) {
            view.byBone = view.fitOnClick = view.fromBodies = false;
            overlay_.Create().Disarm();
        } else if (cloth && Pressed(Hotkey::Cancel) && view.chooseFaces) {
            view.chooseFaces = false;
            overlay_.Faces().Cancel();
        } else if (rig && Pressed(Hotkey::Cancel) && overlay_.Create().Armed())
            overlay_.Create().Disarm();
        else if (rig && Pressed(Hotkey::Cancel) && panel_.Rig().Lit() == edit::PhysicsTool::Auto)
            panel_.Rig().LightAuto(false);
        else if (Pressed(Hotkey::Cancel) && view.brush != edit::PhysicsViewOptions::Brush::None)
            view.brush = edit::PhysicsViewOptions::Brush::None;
        else if (Pressed(Hotkey::Cancel) && !session->PhysicsPicks().Empty())
            session->PhysicsPicks().Clear();
        else
            ran = SelectKeys(*session, asking);
        if (ran)
            return true;
    }
    return false;
}

bool PhysicsWorkspace::SelectionBounds(ui::WorldBox& box) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || session->PhysicsPicks().Empty())
        return false;
    return ui::MeasureFrame(box, [this] { overlay_.FrameSelection(); });
}

} // namespace whiteout::flakes
