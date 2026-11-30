#include "ui/workspaces/normals/normals_wheel.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/normals_state.h"
#include "localization.h"
#include "ui/services/mesh_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/normals/normals_overlay.h"

#include <vector>

namespace whiteout::flakes {

namespace {

using edit::NormalsSubmenu;
using C = edit::NormalsWheelCommand;

/// The popup's half of a ring. The items point into @p ring's strings, so the
/// ring outlives the entries for the length of the draw.
std::vector<WheelEntry> EntriesOf(const edit::NormalsWheelRing& ring) {
    std::vector<WheelEntry> entries;
    entries.reserve(ring.items.size());
    for (const edit::NormalsWheelItem& item : ring.items) {
        WheelEntry entry;
        entry.item.icon = item.icon;
        entry.item.label = item.label.c_str();
        entry.item.enabled = item.enabled;
        entry.item.submenu = item.opens != NormalsSubmenu::None;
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

NormalsWheel::NormalsWheel(UiContext& ctx, NormalsOverlay& overlay, MeshOverlay& meshes)
    : ctx_(ctx), overlay_(overlay), meshes_(meshes) {}

edit::NormalsWheelState NormalsWheel::State(edit::EditSession& session) const {
    edit::NormalsWheelState state;
    state.tr = [](const char* key) { return i18n::tr(key); };
    const edit::NormalsViewOptions& options = overlay_.Options(session);
    state.level = session.Level();
    state.autoLevel = options.autoLevel;
    state.selection = state.level == edit::MeshLevel::Mesh ? !session.MeshPicks().Empty()
                                                           : !session.ElementPicks().EmptyAt(state.level);
    state.clay = options.clay;
    state.hardEdges = options.hardEdges;
    state.groups = options.groups;
    state.lines = options.lines;
    state.tangents = static_cast<u8>(options.tangents);
    return state;
}

void NormalsWheel::StandDown() {
    popup_.Close();
    shotHold_ = false;
    session_ = nullptr;
}

void NormalsWheel::Build() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!overlay_.Active() || !session) {
        StandDown();
        return;
    }
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const bool harness = shotHold_;
    if (!popup_.IsOpen()) {
        // Last on the button: not over a panel, not while a marquee or a
        // handle is held.
        const bool taken =
            io.WantCaptureMouse || ImGui::IsMouseDown(ImGuiMouseButton_Left) || overlay_.Dragging();
        if ((taken || !WheelPopup::QuickRightClick()) && !harness)
            return;
        popup_.Open(harness && shotAt_.x >= 0.0f ? shotAt_ : io.MousePos, harness);
        if (harness && shotSubmenu_ != NormalsSubmenu::None)
            popup_.OpenSubmenu(static_cast<u8>(shotSubmenu_));
    }
    const auto open = static_cast<NormalsSubmenu>(popup_.Submenu());
    const edit::NormalsWheelState state = State(*session);
    const edit::NormalsWheelRing first = edit::BuildNormalsRing(state);
    const edit::NormalsWheelRing child =
        open != NormalsSubmenu::None ? edit::BuildNormalsSubmenu(open, state) : edit::NormalsWheelRing{};
    const std::vector<WheelEntry> firstEntries = EntriesOf(first);
    const std::vector<WheelEntry> childEntries = EntriesOf(child);

    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kSkinWheelRowWidth;
    const WheelPopup::Outcome outcome = popup_.Build(firstEntries, first.sectors, childEntries, child.sectors, style);
    // The click that closed the ring picks nothing.
    overlay_.BlockForFrame();
    if (outcome.fired != tools::kNoSector) {
        const std::vector<WheelEntry>& from = outcome.ring == 0 ? firstEntries : childEntries;
        Run(*session, from[static_cast<usize>(outcome.fired)].id);
    }
}

void NormalsWheel::Run(edit::EditSession& session, u32 id) {
    edit::NormalsViewOptions& options = overlay_.Options(session);
    switch (edit::NormalsWheelCommandOf(id)) {
    case C::AutoSmooth:
        overlay_.AutoSmooth();
        break;
    case C::Hard:
        overlay_.Hard(true);
        break;
    case C::Soft:
        overlay_.Hard(false);
        break;
    case C::Group:
        overlay_.Group();
        break;
    case C::Reset:
        overlay_.Reset();
        break;
    case C::Favor:
        overlay_.Favor();
        break;
    case C::Keep:
        overlay_.Keep();
        break;
    case C::Flip:
        overlay_.Flip();
        break;
    case C::SetLevel:
        overlay_.SetLevel(static_cast<edit::MeshLevel>(edit::NormalsWheelArgOf(id)));
        break;
    case C::SetAuto:
        overlay_.SetAuto();
        break;
    case C::SelectAll:
        overlay_.Select(edit::ElementCommand::All);
        break;
    case C::SelectNone:
        overlay_.Select(edit::ElementCommand::None);
        break;
    case C::SelectInvert:
        overlay_.Select(edit::ElementCommand::Invert);
        break;
    case C::SelectHard:
        overlay_.SelectHardEdges();
        break;
    case C::Grow:
        overlay_.Select(edit::ElementCommand::Grow);
        break;
    case C::Shrink:
        overlay_.Select(edit::ElementCommand::Shrink);
        break;
    case C::Linked:
        overlay_.Select(edit::ElementCommand::Linked);
        break;
    case C::Loop:
        overlay_.Select(edit::ElementCommand::Loop);
        break;
    case C::SelectGroup:
        overlay_.SelectGroups();
        break;
    case C::Clay:
        options.clay = !options.clay;
        break;
    case C::HardEdges:
        options.hardEdges = !options.hardEdges;
        break;
    case C::Groups:
        options.groups = !options.groups;
        break;
    case C::Lines:
        options.lines = !options.lines;
        break;
    case C::Tangents:
        options.tangents = static_cast<edit::TangentShow>(edit::NormalsWheelArgOf(id));
        break;
    case C::Frame:
        // The key's own fallback: with nothing selected, the meshes.
        if (!overlay_.FrameSelection())
            meshes_.FrameSelection();
        break;
    case C::None:
    case C::Count:
        break;
    }
}

} // namespace whiteout::flakes
