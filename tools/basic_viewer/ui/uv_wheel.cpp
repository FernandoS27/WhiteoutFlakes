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

/// A catalogue sentence with its one `%s` filled by hand: a translation is
/// data, never a format string.
std::string Fill(const char* key, const std::string& name) {
    const std::string text = i18n::tr(key);
    const usize at = text.find("%s");
    return at == std::string::npos ? text : text.substr(0, at) + name + text.substr(at + 2);
}

} // namespace

UvWheel::UvWheel(UiContext& ctx, UvOverlay& overlay, UvWindow& window, UvPanel& panel)
    : ctx_(ctx), overlay_(overlay), window_(window), panel_(panel) {}

edit::UvWheelState UvWheel::State(edit::EditSession& session) const {
    edit::UvWheelState state;
    state.tr = [](const char* key) { return i18n::tr(key); };
    const edit::UvViewOptions& options = session.UvView();
    state.level = options.level;
    state.autoLevel = options.autoLevel;
    state.meshLevel = options.meshLevel;
    state.kind = kind_;
    state.edgeAtPointer = edgeAtPointer_;
    const edit::ElementScope scope = overlay_.Scope(session);
    state.pending = kind_ != edit::UvRingKind::Nothing || edit::UnwrapHasWork(scope);
    const edit::UvProblems& problems = edit::CachedProblems(scope);
    for (u32 row = 0; row < edit::kUvCheckRows; ++row)
        state.problems[row] = static_cast<u32>(problems.Row(static_cast<edit::UvCheckRow>(row)).size());
    const auto& model = session.Document().models[session.ModelIndex()];
    state.sets = std::max(1u, edit::UvSetCount(model));
    state.activeSet = options.set;
    state.exportedSets = edit::ExportedUvSets(session.Profile());
    state.checker = options.backdrop == edit::UvBackdrop::Checker;
    state.stretch = options.stretch;
    state.live = options.live;
    state.mirror = options.mirror;
    state.snap = options.snap;
    state.overlaps = options.overlaps;
    state.window = fromWindow_;
    state.shapeCharts = ShapeChartsAvailable();
    state.lastProject = options.lastProject;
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
        const bool fromWindow = window_.WheelRequested();
        if (!fromView && !fromWindow)
            return;
        at_ = io.MousePos;
        fromWindow_ = !fromView;
        // The ring is the selection's kind as the wheel opens, and Path to
        // here aims at the edge under the click that opened it.
        const edit::UvViewOptions& options = session->UvView();
        kind_ = edit::ActiveUvPicks(*session).EmptyAt(options.level) ? edit::UvRingKind::Nothing
                : options.level == edit::UvLevel::Vertex                ? edit::UvRingKind::Vertices
                : options.level == edit::UvLevel::Edge                  ? edit::UvRingKind::Edges
                                                                        : edit::UvRingKind::Faces;
        edgeAtPointer_ = !fromWindow_ && overlay_.EdgeUnder(at_);
        popup_.Open(at_, false);
    }
    const auto open = static_cast<UvSubmenu>(popup_.Submenu());
    const edit::UvWheelState state = State(*session);
    const edit::UvWheelRing first = edit::BuildUvRing(state);
    const edit::UvWheelRing child = open != UvSubmenu::None ? edit::BuildUvSubmenu(open, state) : edit::UvWheelRing{};
    const std::vector<WheelEntry> firstEntries = EntriesOf(first);
    const std::vector<WheelEntry> childEntries = EntriesOf(child);
    // The centre: the last named command, again, on the selection as it is.
    const UvOverlay::Repeat& repeat = overlay_.LastRepeat();
    const edit::UvWheelItem again =
        edit::UvWheelCentre(state, repeat.command ? Fill("uv.wheel.again", repeat.label) : std::string(),
                            repeat.needsSelection);
    WheelEntry centre;
    centre.item.label = again.label.c_str();
    centre.item.enabled = again.enabled;
    centre.item.note = again.note.empty() ? nullptr : again.note.c_str();
    tools::WheelStyle style;
    style.radius = ui::kNodeWheelRadius;
    style.deadZone = ui::kNodeWheelDeadZone;
    style.reach = ui::kNodeWheelReach;
    style.rowWidth = ui::kSkinWheelRowWidth;
    const WheelPopup::Outcome outcome = popup_.Build(firstEntries, first.sectors, childEntries, child.sectors, style,
                                                     repeat.command ? &centre : nullptr);
    // The click that closed the ring picks nothing.
    overlay_.BlockForFrame();
    if (outcome.fired == tools::kCentre) {
        const UvOverlay::Repeat again = repeat;
        overlay_.Run(again.command, again.label, again.needsSelection);
    } else if (outcome.fired != tools::kNoSector) {
        const std::vector<WheelEntry>& from = outcome.ring == 0 ? firstEntries : childEntries;
        const WheelEntry& entry = from[static_cast<usize>(outcome.fired)];
        Run(*session, entry.id, entry.item.label ? entry.item.label : "");
    }
}

void UvWheel::Run(edit::EditSession& session, u32 id, const std::string& label) {
    const u32 arg = edit::UvWheelArgOf(id);
    const C command = edit::UvWheelCommandOf(id);
    edit::UvViewOptions& options = session.UvView();
    // A named command, which the centre then offers again.
    const auto run = [&](auto body) { overlay_.Run(body, label, edit::UvWheelNeedsSelection(command)); };
    const auto select = [&](edit::ElementCommand which) { overlay_.Select(which); };
    switch (command) {
    case C::Unwrap:
        run([](const edit::ElementScope& s) { return edit::Unwrap(s); });
        break;
    case C::Cut:
        run([](const edit::ElementScope& s) { return edit::MarkSelection(s, true); });
        break;
    case C::ClearSeam:
        run([](const edit::ElementScope& s) { return edit::MarkSelection(s, false); });
        break;
    case C::PathToHere:
        overlay_.SelectPathTo(at_);
        break;
    case C::Pin:
        run([](const edit::ElementScope& s) { return edit::Pin(s); });
        break;
    case C::Pack: {
        const uv::PackOptions pack = edit::PackOptionsOf(options);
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
        options.lastProject = arg;
        const bool fromView = arg == edit::kProjectView;
        const auto shape = fromView ? uv::ProjectShape::Planar : static_cast<uv::ProjectShape>(arg);
        const edit::UvProjectAxis axis = fromView ? edit::UvProjectAxis::View : edit::UvProjectAxis::Fit;
        const edit::UvProjectView camera = overlay_.ProjectView(session);
        run([shape, axis, camera](const edit::ElementScope& s) {
            return edit::ProjectCmd(s, shape, edit::ProjectFrameOf(s, shape, axis, camera));
        });
        break;
    }
    case C::StackMirrored:
        run([](const edit::ElementScope& s) { return edit::StackMirroredCmd(s); });
        break;
    case C::Orient:
        run([](const edit::ElementScope& s) { return edit::OrientCmd(s); });
        break;
    case C::Lock:
        run([](const edit::ElementScope& s) { return edit::LockCmd(s); });
        break;
    case C::MatchDensity: {
        const u32 resolution = options.packResolution;
        run([resolution](const edit::ElementScope& s) { return edit::MatchDensityCmd(s, resolution); });
        break;
    }
    case C::ClearInside:
        run([](const edit::ElementScope& s) { return edit::ClearSeamsInsideCmd(s); });
        break;
    case C::SeamsFromSkeleton:
        run([](const edit::ElementScope& s) { return edit::SeamsFromSkeletonCmd(s); });
        break;
    case C::SeamsFromShape: {
        const f32 detail = options.detail;
        run([detail](const edit::ElementScope& s) { return edit::SeamsFromShapeCmd(s, detail); });
        break;
    }
    case C::SeamsByAngle: {
        const f32 angle = options.seamAngle;
        run([angle](const edit::ElementScope& s) { return edit::SeamsByAngleCmd(s, angle); });
        break;
    }
    case C::Mirror:
        options.mirror = !options.mirror;
        break;
    case C::UnpinAll:
        run([](const edit::ElementScope& s) { return edit::UnpinAll(s); });
        break;
    case C::CutBrush:
        options.tool = edit::UvTool::CutBrush;
        options.meshLevel = false;
        break;
    case C::Preset:
        panel_.AskPreset(static_cast<edit::UvPreset>(arg));
        break;
    case C::StartOver:
        panel_.AskStartOver();
        break;
    case C::SelectProblem:
        panel_.SelectProblem(static_cast<edit::UvCheckRow>(arg));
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
    case C::Snap:
        options.snap = !options.snap;
        break;
    case C::Overlaps:
        options.overlaps = !options.overlaps;
        break;
    case C::SetLevel:
        options.level = static_cast<edit::UvLevel>(arg);
        options.autoLevel = false;
        options.meshLevel = false;
        break;
    case C::SetAuto:
        options.autoLevel = true;
        options.meshLevel = false;
        break;
    case C::SetMesh:
        overlay_.SetMeshLevel(true);
        break;
    case C::None:
    case C::Count:
        break;
    }
}

} // namespace whiteout::flakes
