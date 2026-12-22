#include "ui/workspaces/mesh/mesh_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "edit/mesh_view.h"
#include "edit/symmetry_tool.h"
#include "localization.h"
#include "ui/services/element_overlay.h"
#include "ui/services/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/mesh/mesh_panel.h"

#include <vector>

namespace whiteout::flakes {

namespace {

using edit::MeshSubmenu;
using C = edit::MeshWheelCommand;

/// The popup's half of a ring. The items point into @p ring's strings, so the
/// ring outlives the entries for the length of the draw.
std::vector<WheelEntry> EntriesOf(const edit::MeshWheelRing& ring) {
    std::vector<WheelEntry> entries;
    entries.reserve(ring.items.size());
    for (const edit::MeshWheelItem& item : ring.items) {
        WheelEntry entry;
        entry.item.icon = item.icon;
        entry.item.label = item.label.c_str();
        entry.item.enabled = item.enabled;
        entry.item.submenu = item.opens != MeshSubmenu::None;
        entry.item.note = item.note.empty() ? nullptr : item.note.c_str();
        entry.item.check = item.check;
        entry.opens = static_cast<u8>(item.opens);
        entry.id = item.id;
        entry.sticky = item.sticky;
        entries.push_back(entry);
    }
    return entries;
}

} // namespace

MeshWheel::MeshWheel(UiContext& ctx, ElementOverlay& elements, MeshOverlay& meshes, MeshPanel& panel)
    : ctx_(ctx), elements_(elements), meshes_(meshes), panel_(panel) {}

edit::MeshWheelState MeshWheel::State(const edit::EditSession& session) const {
    edit::MeshWheelState state;
    state.tr = [](const char* key) { return i18n::tr(key); };
    state.level = session.Level();
    // At the Mesh level the selection is the picked meshes; at a level, the
    // elements picked at that level.
    state.selection = state.level == edit::MeshLevel::Mesh
                          ? !session.MeshPicks().Empty()
                          : !session.ElementPicks().EmptyAt(state.level);
    state.anyHidden = elements_.HasHiddenComponents() || !ctx_.app.Documents().ActiveState().hiddenGeosets.empty();
    state.anyFrozen = meshes_.AnyFrozen();
    state.anySeeThrough = meshes_.AnySeeThrough();
    state.selectionSeeThrough = meshes_.SelectionSeeThrough();
    state.hiddenMeshes = session.MeshView().hiddenMeshes;
    // An armed press is a tool in flight too, so the ring says the same thing
    // about it: starting another would settle this one.
    state.previewing = session.HasLive() || elements_.ToolArmed();
    state.canMerge = panel_.CheckMerge().refusal == edit::MergeRefusal::None;
    const edit::ElementTools& tools = session.ElementToolState();
    state.mirrorFromPositive = tools.symmetryFrom[edit::SymmetryAxes(tools).front()];
    state.symmetryOn = elements_.SymmetryOn();
    state.softOn = elements_.SoftOn();
    return state;
}

void MeshWheel::StandDown() {
    popup_.Close();
    shotHold_ = false;
    session_ = nullptr;
}

void MeshWheel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& doc = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    // Not while Preview level draws meshes that are not the document's (§8.3),
    // as the level keys are also guarded: every tool in the ring would act on
    // geometry the document does not have.
    const bool shown = doc.mode == ViewerMode::Edit && session && doc.workspace == Workspace::Mesh &&
                       !app.Edit().LodPreviewing();
    if (!shown) {
        StandDown();
        return;
    }
    // Another document's buffer: a ring opened on one model must not fire on the
    // next tab's.
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }

    const ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!popup_.IsOpen()) {
        // The precedence, highest first: ImGui wants the mouse; a left drag is
        // in flight (a marquee, a lasso, the gizmo); the overlay has the right
        // button already, which it has over an open preview (right click
        // cancels) and in a click mode (right click ends it, or commits a cut).
        // The wheel is last.
        const bool taken = io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
                           session->HasLive() || elements_.ClickModeArmed() || elements_.ToolArmed();
        if ((taken || !WheelPopup::QuickRightClick()) && !harness)
            return;
        // The harness stands the ring where it was told, else on its pointer,
        // else in the middle of the view.
        at_ = io.MousePos;
        if (harness && shotAt_.x >= 0.0f)
            at_ = shotAt_;
        else if (harness && !ImGui::IsMousePosValid())
            at_ = ImGui::GetMainViewport()->GetCenter();
        session_ = session;
        popup_.Open(at_, harness);
        if (harness && shotSubmenu_ != MeshSubmenu::None)
            popup_.OpenSubmenu(static_cast<u8>(shotSubmenu_));
    }

    const auto open = static_cast<MeshSubmenu>(popup_.Submenu());
    const edit::MeshWheelState state = State(*session);
    const edit::MeshWheelRing first = edit::BuildMeshRing(state);
    const edit::MeshWheelRing child =
        open != MeshSubmenu::None ? edit::BuildMeshSubmenu(open, state) : edit::MeshWheelRing{};
    const std::vector<WheelEntry> firstEntries = EntriesOf(first);
    const std::vector<WheelEntry> childEntries = EntriesOf(child);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kSkinWheelRowWidth;
    const WheelPopup::Outcome outcome =
        popup_.Build(firstEntries, first.sectors, childEntries, child.sectors, style);
    // Up this frame, or dismissed by this frame's click: the overlay keeps its
    // hands off the next one, so a click that closed the ring selects nothing.
    elements_.BlockForFrame();
    if (outcome.fired != tools::kNoSector) {
        const std::vector<WheelEntry>& from = outcome.ring == 0 ? firstEntries : childEntries;
        Run(*session, from[static_cast<usize>(outcome.fired)].id);
    }
}

void MeshWheel::Run(edit::EditSession& session, u32 id) {
    const u32 arg = edit::MeshWheelArgOf(id);
    edit::ElementTools& tools = session.ElementToolState();
    const auto select = [&](edit::ElementCommand command) { elements_.Run(command); };
    switch (edit::MeshWheelCommandOf(id)) {
    case C::Extrude:
        elements_.Extrude();
        break;
    case C::Inset:
        elements_.Inset();
        break;
    case C::Hinge:
        elements_.Hinge();
        break;
    case C::Chamfer:
        elements_.Chamfer();
        break;
    case C::Weld:
        elements_.Weld();
        break;
    case C::TargetWeld:
        elements_.ArmTargetWeld();
        break;
    case C::Collapse:
        elements_.Collapse();
        break;
    case C::Remove:
        elements_.Remove();
        break;
    case C::Delete:
        elements_.Delete();
        break;
    case C::Cap:
        elements_.Cap();
        break;
    case C::Flip:
        elements_.Flip();
        break;
    case C::Bridge:
        elements_.Bridge();
        break;
    case C::CreatePolygon:
        elements_.CreatePolygon();
        break;
    case C::Cut:
        elements_.ArmCut();
        break;
    case C::Connect:
        elements_.Connect();
        break;
    case C::LoopCut:
        elements_.ArmLoopCut();
        break;
    case C::InsertVertex:
        elements_.ArmInsertVertex();
        break;
    case C::Divide:
        elements_.Divide();
        break;
    case C::Slice:
        elements_.Slice();
        break;
    case C::Turn:
        elements_.ArmTurn();
        break;
    case C::Sharpen:
        elements_.Sharpen(arg != 0);
        break;
    case C::Duplicate:
        elements_.Duplicate();
        break;
    case C::Detach:
        elements_.Detach(static_cast<edit::DetachTo>(arg));
        break;
    case C::Primitive:
        elements_.Primitive(static_cast<edit::PrimitiveKind>(arg));
        break;
    // The axis rings start either one facing that way: the tool state carries
    // it, and the caddy the tool puts up holds the rest.
    case C::Symmetrize:
        tools.symmetryRadial = arg > 2;
        if (arg <= 2)
            tools.symmetryPlanes = arg;
        elements_.Symmetrize();
        break;
    case C::Symmetry:
        elements_.Symmetry();
        break;
    case C::MakePlanar:
        tools.planarAxis = arg;
        elements_.MakePlanar();
        break;
    case C::MirrorFlip:
        for (const u32 axis : edit::SymmetryAxes(tools))
            tools.symmetryFrom[axis] = !tools.symmetryFrom[axis];
        break;
    case C::ToQuads:
        elements_.ToQuads();
        break;
    case C::ToPolygons:
        elements_.ToPolygons();
        break;
    case C::Retriangulate:
        elements_.Retriangulate();
        break;
    case C::Triangulate:
        elements_.Triangulate();
        break;
    case C::EditTriangulation:
        elements_.ArmEditTriangulation();
        break;
    case C::ControlGizmo:
        elements_.ControlGizmo();
        break;
    case C::Mirror:
        elements_.Mirror();
        break;
    case C::Merge:
        panel_.RequestMerge();
        break;
    case C::Shape:
        elements_.StartToolById(static_cast<edit::ToolId>(arg));
        break;
    case C::SoftSelection:
        elements_.SwitchSoft();
        break;
    case C::SelectAll:
        select(edit::ElementCommand::All);
        break;
    case C::SelectNone:
        select(edit::ElementCommand::None);
        break;
    case C::SelectInvert:
        select(edit::ElementCommand::Invert);
        break;
    case C::Grow:
        select(edit::ElementCommand::Grow);
        break;
    case C::Shrink:
        select(edit::ElementCommand::Shrink);
        break;
    case C::Linked:
        select(edit::ElementCommand::Linked);
        break;
    case C::Loop:
        select(edit::ElementCommand::Loop);
        break;
    case C::Ring:
        select(edit::ElementCommand::Ring);
        break;
    case C::Sharp:
        select(edit::ElementCommand::Sharp);
        break;
    case C::Hide:
        if (!elements_.HideComponents(false))
            meshes_.HideSelected();
        break;
    case C::Isolate:
        if (!elements_.HideComponents(true))
            meshes_.IsolateSelected();
        break;
    case C::ShowAll:
        if (!elements_.ShowComponents())
            meshes_.ShowAll();
        break;
    case C::Freeze:
        meshes_.FreezeSelected();
        break;
    case C::UnfreezeAll:
        meshes_.UnfreezeAll();
        break;
    case C::SeeThrough:
        meshes_.ToggleSeeThrough();
        break;
    case C::ClearSeeThrough:
        meshes_.ClearSeeThrough();
        break;
    case C::HiddenMeshes:
        session.MeshView().hiddenMeshes = !session.MeshView().hiddenMeshes;
        break;
    case C::Frame:
        // The element selection when it has one, else the meshes: Z's rule.
        if (!elements_.FrameSelection())
            meshes_.FrameSelection();
        break;
    case C::SetLevel:
        session.SetLevel(static_cast<edit::MeshLevel>(arg));
        break;
    case C::None:
    case C::Count:
        break;
    }
}

} // namespace whiteout::flakes
