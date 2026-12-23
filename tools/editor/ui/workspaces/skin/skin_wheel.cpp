#include "ui/workspaces/skin/skin_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_edits.h"
#include "edit/skin_view.h"
#include "edit/wheel_commands.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include <algorithm>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
using edit::SkinSubmenu;
using C = edit::SkinWheelCommand;

/// A packed bone colour as ImGui reads one; 0 stays 0, which draws no dot.
ImU32 SwatchOf(u32 packed) {
    return packed == 0 ? 0 : IM_COL32(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu, 255);
}

/// The popup's half of a ring. The items point into @p ring's strings, so the
/// ring outlives the entries for the length of the draw.
std::vector<WheelEntry> EntriesOf(const edit::SkinWheelRing& ring) {
    std::vector<WheelEntry> entries;
    entries.reserve(ring.items.size());
    for (const edit::SkinWheelItem& item : ring.items) {
        WheelEntry entry;
        entry.item.icon = item.icon;
        entry.item.label = item.label.c_str();
        entry.item.enabled = item.enabled;
        entry.item.submenu = item.opens != SkinSubmenu::None;
        entry.item.note = item.note.empty() ? nullptr : item.note.c_str();
        entry.item.check = item.check;
        entry.item.swatch = SwatchOf(item.swatch);
        entry.opens = static_cast<u8>(item.opens);
        entry.id = item.id;
        entry.sticky = item.sticky;
        entries.push_back(entry);
    }
    return entries;
}

} // namespace

SkinWheel::SkinWheel(UiContext& ctx, SkinOverlay& overlay) : ctx_(ctx), overlay_(overlay) {}

void SkinWheel::FindBonesHere(const edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const SkinOverlay::Under under = overlay_.UnderPointer(at_);
    here_ = edit::BonesHere(model.nodes, under.influences, under.marker, session.RecentBones());
    for (edit::SkinWheelBone& bone : here_) {
        bone.name = model.nodes.nodes[bone.node].name;
        bone.colour = overlay_.WeightColourOf(bone.node);
    }
}

edit::SkinWheelState SkinWheel::State(const edit::EditSession& session, SkinSubmenu open) const {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::SkinWheelState state;
    state.tr = &i18n::tr;
    state.tool = session.SkinTools().tool;
    state.selection = !session.SkinPicks().Empty();
    state.primary = session.PrimaryBone();
    if (state.primary < model.nodes.size())
        state.primaryName = model.nodes.nodes[state.primary].name;
    else
        state.primary = wem::kInvalidNode;
    state.brush = session.SkinTools().brush;
    state.view = session.SkinView();
    state.hierarchyRadius = session.View().hierarchyRadius;
    state.dimUnrelated = session.View().dimUnrelated;
    state.isolateFocus = session.View().isolateFocus;
    state.anyHidden = !ctx_.app.Documents().ActiveState().hiddenGeosets.empty();
    state.clipboard = overlay_.HasClipboard();
    const edit::SkinProblems& problems = overlay_.Frame().problems;
    state.problems.assign(std::begin(problems.points), std::end(problems.points));
    // What only one ring reads is found only while that ring is up: Soften's
    // partner and the carried bones walk the whole selection.
    if (ring_ == edit::SkinRing::Selection) {
        state.softenPartner = overlay_.SoftenPartner() != wem::kInvalidNode;
        const std::vector<edit::SkinWeightRow> rows =
            edit::SkinWeightRows(model, session.SkinPicks(), overlay_.Frame().written, session.AllPoints());
        for (const edit::SkinWeightRow& row : rows) {
            if (row.node == state.primary || row.node >= model.nodes.size())
                continue;
            edit::SkinWheelBone bone;
            bone.node = row.node;
            bone.name = model.nodes.nodes[row.node].name;
            bone.weight = row.value;
            bone.colour = overlay_.WeightColourOf(row.node);
            state.carried.push_back(std::move(bone));
        }
        std::stable_sort(state.carried.begin(), state.carried.end(),
                         [](const edit::SkinWheelBone& a, const edit::SkinWheelBone& b) { return a.weight > b.weight; });
    }
    if (open == SkinSubmenu::Select)
        state.sets = overlay_.SelectionSets();
    state.here = here_;
    return state;
}

void SkinWheel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& doc = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    const bool shown = doc.mode == ViewerMode::Edit && session && doc.workspace == Workspace::Skin;
    if (!shown) {
        popup_.Close();
        shotHold_ = false;
        session_ = nullptr;
        return;
    }
    // Another document's buffer: a ring opened on one selection must not fire
    // on the next tab's model.
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }

    const ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!popup_.IsOpen()) {
        // UX §4's precedence, highest first: ImGui wants the mouse; a left drag
        // is in flight (a stroke, a marquee, the gizmo, a handle) or the radial
        // control is up; New Part is armed and a right click cancels it, as
        // Create's does. The wheel is last.
        const bool taken = io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Left) || overlay_.Painting() ||
                           overlay_.RadialActive();
        const bool clicked = !taken && WheelPopup::QuickRightClick();
        if (clicked && overlay_.NewPartArmed()) {
            overlay_.CancelNewPart();
            return;
        }
        if (!clicked && !harness)
            return;
        // The harness stands the ring where it was told, else on its pointer,
        // else in the middle of the view.
        at_ = io.MousePos;
        if (harness && shotAt_.x >= 0.0f)
            at_ = shotAt_;
        else if (harness && !ImGui::IsMousePosValid())
            at_ = ImGui::GetMainViewport()->GetCenter();
        // Which ring, decided HERE and not while it is up (§4.1).
        ring_ = edit::SkinRingFor(session->SkinTools().tool, !session->SkinPicks().Empty());
        // Bones Here ▸, from what is under the ring's centre as it opens
        // (§4.3). Nothing is selected by the click.
        FindBonesHere(*session);
        session_ = session;
        popup_.Open(at_, harness);
        if (harness && shotSubmenu_ != SkinSubmenu::None)
            popup_.OpenSubmenu(static_cast<u8>(shotSubmenu_));
    } else if (harness) {
        // The harness opens the ring on the first frame, before the model is
        // framed and cast, so what is under it is looked at again until the
        // capture.
        FindBonesHere(*session);
    }

    const auto open = static_cast<SkinSubmenu>(popup_.Submenu());
    const edit::SkinWheelState state = State(*session, open);
    const edit::SkinWheelRing first = edit::BuildSkinRing(ring_, state);
    const edit::SkinWheelRing child =
        open != SkinSubmenu::None ? edit::BuildSkinSubmenu(open, state) : edit::SkinWheelRing{};
    const std::vector<WheelEntry> firstEntries = EntriesOf(first);
    const std::vector<WheelEntry> childEntries = EntriesOf(child);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kSkinWheelRowWidth;
    const WheelPopup::Outcome outcome =
        popup_.Build(firstEntries, first.sectors, childEntries, child.sectors, style);
    // Up this frame or dismissed by this frame's click, the overlay keeps its
    // hands off the next one.
    overlay_.BlockForFrame();
    if (outcome.fired != tools::kNoSector) {
        const std::vector<WheelEntry>& from = outcome.ring == 0 ? firstEntries : childEntries;
        Run(*session, from[static_cast<usize>(outcome.fired)].id);
        return;
    }
    // A bone the pointer rests on in Bones Here ▸ or Replace ▸ shows its heat
    // in the Bone view, as a bone row does in the panel (UX §6.2).
    if (outcome.hovered != tools::kNoSector && outcome.ring != 0 &&
        static_cast<usize>(outcome.hovered) < childEntries.size()) {
        const u32 id = childEntries[static_cast<usize>(outcome.hovered)].id;
        const C command = edit::SkinWheelCommandOf(id);
        if (command == C::PickBone || command == C::ReplaceWith)
            overlay_.PreviewBone(edit::SkinWheelArgOf(id));
    }
}

void SkinWheel::Run(edit::EditSession& session, u32 id) {
    const u32 arg = edit::SkinWheelArgOf(id);
    const u32 primary = session.PrimaryBone();
    edit::BrushState& brush = session.SkinTools().brush;
    edit::SkinViewOptions& view = session.SkinView();
    // A weight command, exactly as the ribbon builds it.
    const auto op = [&](edit::SkinOp kind, f32 value = 0.0f, u32 target = wem::kInvalidNode) {
        edit::SkinOpRequest request = edit::SkinRequest(kind, primary, session.SkinTools().amounts);
        if (kind == edit::SkinOp::Set || kind == edit::SkinOp::Add)
            request.value = value;
        request.target = target;
        overlay_.RunCommand(request);
    };
    switch (edit::SkinWheelCommandOf(id)) {
    case C::Rigid:
        op(edit::SkinOp::Rigid);
        return;
    case C::Smooth:
        op(edit::SkinOp::Smooth);
        return;
    case C::MirrorWeights:
    case C::MirrorModel:
        // Mirror takes its source from the selection, and asks first over the
        // whole model when nothing is selected (UX §5.5, §9).
        overlay_.MirrorWeights();
        return;
    case C::Normalize:
        op(edit::SkinOp::Normalize);
        return;
    case C::Prune:
        op(edit::SkinOp::Prune);
        return;
    case C::Limit:
        op(edit::SkinOp::Limit);
        return;
    case C::Unify:
        op(edit::SkinOp::Unify);
        return;
    case C::Soften:
        overlay_.SoftenJoint();
        return;
    case C::RemoveBone:
        op(edit::SkinOp::Remove);
        return;
    case C::CopyWeights:
        overlay_.CopyWeights();
        return;
    case C::PasteWeights:
        overlay_.PasteWeights();
        return;
    case C::PasteNearest:
        overlay_.PasteNearestWeights();
        return;
    case C::Hide:
        overlay_.HideSelected();
        return;
    case C::Isolate:
        overlay_.IsolateSelected();
        return;
    case C::Frame:
    case C::FrameAll:
        // With nothing selected, Frame is the whole model.
        overlay_.FrameSelection();
        return;
    case C::LockPoints:
        op(edit::SkinOp::Lock);
        return;
    case C::UnlockPoints:
        op(edit::SkinOp::Unlock);
        return;
    case C::SetWeight:
        op(edit::SkinOp::Set, static_cast<f32>(arg) / 100.0f);
        return;
    case C::AddTenth:
        op(edit::SkinOp::Add, 0.1f);
        return;
    case C::SubtractTenth:
        op(edit::SkinOp::Add, -0.1f);
        return;
    case C::SelectAll:
        overlay_.SelectAll();
        return;
    case C::SelectNone:
        overlay_.SelectNone();
        return;
    case C::SelectInvert:
        overlay_.SelectInvert();
        return;
    case C::Grow:
        overlay_.Grow();
        return;
    case C::Shrink:
        overlay_.Shrink();
        return;
    case C::Islands:
        overlay_.GrowToIslands();
        return;
    case C::Loop:
        overlay_.SelectLoops(false);
        return;
    case C::Ring:
        overlay_.SelectLoops(true);
        return;
    case C::SelectByBone:
        overlay_.SelectByBone();
        return;
    case C::SelectMirror:
        overlay_.SelectMirror();
        return;
    case C::RecallSet: {
        const std::vector<std::string> sets = overlay_.SelectionSets();
        if (arg < sets.size())
            overlay_.RecallSet(sets[arg], SkinOverlay::SetAction::Replace);
        return;
    }
    case C::PickBone:
        session.SetPrimaryBone(arg);
        return;
    case C::ReplaceWith:
        op(edit::SkinOp::Replace, 0.0f, arg);
        return;
    case C::SetView:
        view.view = arg;
        return;
    case C::Contours:
        view.contours = !view.contours;
        return;
    case C::PointsShown:
        view.points = static_cast<u8>(arg);
        return;
    case C::HiddenMeshes:
        view.hiddenMeshes = !view.hiddenMeshes;
        return;
    case C::ShowBones:
        view.bones = !view.bones;
        return;
    case C::ShowDepth:
        view.depth = static_cast<u8>(arg);
        return;
    case C::ShowRig: {
        // The node wheel's own function, on the view the two share.
        edit::NodeSelection none;
        if (const wem::NodeTree* tree = session.Nodes())
            edit::ApplyViewCommand(*tree, edit::wheel::Menu::Show, arg, session.View(), none);
        return;
    }
    case C::Generate:
        switch (static_cast<edit::SkinAutoMethod>(arg)) {
        case edit::SkinAutoMethod::Heat:
            overlay_.Generate(edit::SkinGenerator::Heat);
            return;
        case edit::SkinAutoMethod::Geodesic:
            overlay_.Generate(edit::SkinGenerator::Geodesic);
            return;
        case edit::SkinAutoMethod::Envelopes:
            overlay_.GenerateEnvelopes();
            return;
        case edit::SkinAutoMethod::RigidPerIsland:
            overlay_.RigidPerIsland(false);
            return;
        }
        return;
    case C::ShowAll:
        overlay_.ShowAll();
        return;
    case C::SetTool:
        session.SkinTools().tool = static_cast<edit::SkinTool>(arg);
        return;
    case C::SelectProblem:
        overlay_.SelectProblem(static_cast<u8>(arg));
        return;
    case C::BrushMode:
        brush.mode = static_cast<edit::BrushMode>(arg);
        return;
    case C::Symmetry:
        brush.symmetry = !brush.symmetry;
        return;
    case C::FrontFaces:
        brush.frontFacesOnly = !brush.frontFacesOnly;
        return;
    case C::Through:
        brush.footprint = brush.footprint == edit::BrushFootprint::Through ? edit::BrushFootprint::Connected
                                                                           : edit::BrushFootprint::Through;
        return;
    case C::PaintLimit:
        brush.limit = !brush.limit;
        return;
    case C::Falloff:
        brush.falloff = static_cast<edit::BrushFalloff>(arg);
        return;
    case C::Strength:
        brush.strength = static_cast<f32>(arg) / 100.0f;
        return;
    case C::None:
    case C::Count:
        return;
    }
}

} // namespace whiteout::flakes
