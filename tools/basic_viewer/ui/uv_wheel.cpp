#include "ui/uv_wheel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/uv_edits.h"
#include "export/uv_charts.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/uv_overlay.h"
#include "ui/uv_panel.h"
#include "ui/uv_window.h"

#include <vector>

namespace whiteout::flakes {

namespace {

using edit::UvSubmenu;
using C = edit::UvWheelCommand;
namespace uv = ::whiteout::models::wem::geom::uv;

std::vector<WheelEntry> EntriesOf(const edit::UvWheelRing& ring) {
    std::vector<WheelEntry> entries;
    entries.reserve(ring.items.size());
    for (const edit::UvWheelItem& item : ring.items) {
        WheelEntry entry;
        entry.item.icon = item.icon;
        entry.item.label = item.label.c_str();
        entry.item.enabled = item.enabled;
        entry.item.submenu = item.opens != UvSubmenu::None;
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

UvWheel::UvWheel(UiContext& ctx, UvOverlay& overlay, UvWindow& window, UvPanel& panel)
    : ctx_(ctx), overlay_(overlay), window_(window), panel_(panel) {}

edit::UvWheelState UvWheel::State(const edit::EditSession& session) const {
    edit::UvWheelState state;
    state.tr = [](const char* key) { return i18n::tr(key); };
    const edit::UvViewOptions& options = session.UvView();
    state.level = options.level;
    state.selection = !session.UvPicks().EmptyAt(options.level);
    const auto& model = session.Document().models[session.ModelIndex()];
    state.sets = std::max(1u, edit::UvSetCount(model));
    state.activeSet = options.set;
    state.exportedSets = edit::ExportedUvSets(session.Profile());
    state.checker = options.backdrop == edit::UvBackdrop::Checker;
    state.stretch = options.stretch;
    state.live = options.live;
    state.shapeCharts = ShapeChartsAvailable();
    return state;
}

void UvWheel::Build() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!overlay_.Active() || !session) {
        popup_.Close();
        session_ = nullptr;
        return;
    }
    if (session != session_) {
        popup_.Close();
        session_ = session;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!popup_.IsOpen()) {
        // Over the 3D view, when nothing else has the button; or over the UV
        // window's canvas, which asked this frame.
        const bool fromView = !io.WantCaptureMouse && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                              !overlay_.Dragging() && WheelPopup::QuickRightClick();
        if (!fromView && !window_.WheelRequested())
            return;
        at_ = io.MousePos;
        popup_.Open(at_, false);
    }
    const auto open = static_cast<UvSubmenu>(popup_.Submenu());
    const edit::UvWheelState state = State(*session);
    const edit::UvWheelRing first = edit::BuildUvRing(state);
    const edit::UvWheelRing child = open != UvSubmenu::None ? edit::BuildUvSubmenu(open, state) : edit::UvWheelRing{};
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

void UvWheel::Run(edit::EditSession& session, u32 id) {
    const u32 arg = edit::UvWheelArgOf(id);
    edit::UvViewOptions& options = session.UvView();
    const auto run = [&](auto command) { overlay_.Run(command); };
    const auto select = [&](edit::ElementCommand command) {
        run([command](const edit::ElementScope& s) { return edit::UvSelect(s, command); });
    };
    switch (edit::UvWheelCommandOf(id)) {
    case C::Unwrap:
        run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        break;
    case C::Cut:
        run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        break;
    case C::Sew:
        run([](const edit::ElementScope& s) { return edit::Sew(s); });
        break;
    case C::Pin:
        run([](const edit::ElementScope& s) { return edit::Pin(s); });
        break;
    case C::Pack: {
        uv::PackOptions pack;
        pack.resolution = options.packResolution != 0 ? options.packResolution : 1024;
        pack.padding = options.padding;
        pack.rotate = options.rotate;
        run([pack](const edit::ElementScope& s) { return edit::PackCmd(s, pack); });
        break;
    }
    case C::Relax: {
        const u32 passes = options.relaxPasses;
        run([passes](const edit::ElementScope& s) { return edit::RelaxCmd(s, passes); });
        break;
    }
    case C::Rotate: {
        const bool clockwise = arg == 0;
        run([clockwise](const edit::ElementScope& s) { return edit::Rotate90(s, clockwise); });
        break;
    }
    case C::Flip: {
        const auto axis = static_cast<edit::UvAxis>(arg);
        run([axis](const edit::ElementScope& s) { return edit::Flip(s, axis); });
        break;
    }
    case C::Align: {
        const auto to = static_cast<edit::UvAlign>(arg);
        run([to](const edit::ElementScope& s) { return edit::Align(s, to); });
        break;
    }
    case C::Straighten:
        run([](const edit::ElementScope& s) { return edit::StraightenCmd(s); });
        break;
    case C::Rectangle:
        run([](const edit::ElementScope& s) { return edit::RectangleCmd(s); });
        break;
    case C::Project: {
        const auto shape = static_cast<uv::ProjectShape>(arg);
        run([shape](const edit::ElementScope& s) {
            return edit::ProjectCmd(s, shape, edit::ProjectFrameOf(s, shape, edit::UvProjectAxis::Fit));
        });
        break;
    }
    case C::Stack:
        run([](const edit::ElementScope& s) { return edit::StackCmd(s); });
        break;
    case C::FreeLock:
        run([](const edit::ElementScope& s) { return edit::FreeLock(s); });
        break;
    case C::MatchDensity: {
        const u32 resolution = options.packResolution;
        run([resolution](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, resolution); });
        break;
    }
    case C::SeamsFromSkeleton:
        run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); });
        break;
    case C::SeamsFromShape: {
        const f32 detail = options.detail;
        run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); });
        break;
    }
    case C::MirrorSeams:
        run([](const edit::ElementScope& s) { return edit::MirrorMarksCmd(s); });
        break;
    case C::UnpinAll:
        run([](const edit::ElementScope& s) { return edit::UnpinAll(s); });
        break;
    case C::SetActive:
        if (options.set != arg) {
            options.set = arg;
            session.UvPicksToChange().KeepFacesOnly();
            session.RequestRebuild();
        }
        break;
    case C::AddSet:
        panel_.AddSet();
        break;
    case C::DeleteSet:
        panel_.DeleteSet();
        break;
    case C::Transfer:
        panel_.Transfer();
        break;
    case C::Occlusion:
        panel_.Occlusion();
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
    case C::Frame:
        window_.Frame();
        break;
    case C::Checker:
        options.backdrop =
            options.backdrop == edit::UvBackdrop::Checker ? edit::UvBackdrop::Texture : edit::UvBackdrop::Checker;
        break;
    case C::Stretch:
        options.stretch = !options.stretch;
        break;
    case C::Live:
        options.live = !options.live;
        break;
    case C::SetLevel:
        options.level = static_cast<edit::UvLevel>(arg);
        break;
    case C::None:
    case C::Count:
        break;
    }
}

} // namespace whiteout::flakes
