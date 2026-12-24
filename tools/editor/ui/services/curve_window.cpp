#include "edit/texture_set_view.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "ui/hotkeys.h"
#include "ui/services/curve_window.h"

#include "app/viewer_app.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "ui/form_kit.h"
#include "ui/game_names_ui.h"
#include "ui/services/curve_editor.h"
#include "ui/services/curve_tree.h"
#include "ui/services/curve_window_shared.h"
#include "ui/services/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace curves = tools::curves;
using tools::CurveDot;
using tools::CurveGraph;
using tools::CurveGraphInput;
using tools::CurveGraphResult;
using tools::CurveHandle;
using tools::CurveLine;

using form_kit::T;
using curve_ui::Colour;
using curve_ui::Floats;
using curve_ui::Flow;

/// Whether @p track's keys carry per-component tangents a handle can hold
/// (§5.4): a Hermite or Bezier track that is not a rotation, an integer or TCB.
bool HasHandles(const wem::SubTrack& track, wem::geom::AttrType type) {
    const edit::Controller controller = edit::ControllerOfTrack(track);
    return type != wem::geom::AttrType::Quat && type != wem::geom::AttrType::U32 &&
           (controller == edit::Controller::Hermite || controller == edit::Controller::Bezier);
}

} // namespace

CurveWindow::CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor,
                         edit::EditSession& session, std::span<const edit::TrackRow> rows, u32 serial)
    : ctx_(ctx), keyProperties_(keyProperties), editor_(editor), session_(&session), tool_(false), serial_(serial),
      rows_(rows.begin(), rows.end()), numbering_(session.Numbering()),
      materialNumbering_(session.MaterialNumbering()), meshNumbering_(session.MeshNumbering()) {
    // A texture animation's rotation turns a texture about Z alone (§4.4).
    if (rows.size() == 1 && rows.front().target.channel == wem::Channel::UvRotate)
        componentOn_ = {false, false, true, true};
}

CurveWindow::CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor,
                         edit::EditSession& session)
    : ctx_(ctx), keyProperties_(keyProperties), editor_(editor), session_(&session), tool_(true),
      tree_(std::make_unique<CurveTree>()) {}

CurveWindow::~CurveWindow() = default;

bool CurveWindow::Shows(const wem::TrackTarget& target) const {
    return !tool_ && rows_.size() == 1 && edit::SameTarget(rows_.front().target, target);
}

bool CurveWindow::Shows(std::span<const edit::TrackRow> rows) const {
    return !tool_ && std::equal(rows_.begin(), rows_.end(), rows.begin(), rows.end(),
                                [](const edit::TrackRow& a, const edit::TrackRow& b) {
                                    return edit::SameTarget(a.target, b.target);
                                });
}

// ---- The tracks ------------------------------------------------------------------

// ---- The window ----------------------------------------------------------------------

void CurveWindow::Hide(edit::EditSession* session) {
    if (gesture_ != Gesture::None && session && session == session_)
        EndGesture(*session, false);
    if (field_ && session && session == session_)
        EndField(*session);
    focused_ = false;
}

bool CurveWindow::Build(edit::EditSession& session) {
    if (!open_)
        return false;
    ViewerApp& app = ctx_.app;
    // A field let go with no widget left active to close its gesture.
    if (field_ && !ImGui::IsAnyItemActive())
        EndField(session);
    if (!ResolveTracks(session))
        return false;

    const ui::Rect view = ui::ViewportRect(app);
    const ImVec2 viewSize(view.max.x - view.min.x, view.max.y - view.min.y);
    std::string title;
    const char* sizeKey = tool_ ? "curvetool" : "curvetrack";
    if (tool_) {
        // Above the timeline, as wide as the view and 40 % of its height
        // (§3.3), or as the user last left it.
        const ImVec2 size = ui::SetNextWindowSavedSize(sizeKey, ImVec2(viewSize.x, viewSize.y * 0.4f), ImGuiCond_Once);
        ImGui::SetNextWindowPos(ImVec2(view.min.x, std::max(view.min.y, view.max.y - size.y)), ImGuiCond_Once);
        title = std::string(T("curves.title")) + "###curvetool";
    } else {
        // 480 × 260 until one is resized, each down and to the right of the last.
        const f32 step = ImGui::GetFrameHeight() * 1.25f;
        const f32 offset = step * static_cast<f32>(serial_ % 8);
        ImGui::SetNextWindowPos(ImVec2(view.min.x + step + offset, view.min.y + step + offset), ImGuiCond_Once);
        ui::SetNextWindowSavedSize(sizeKey, ImVec2(ui::kCurveTrackWindowWidth, ui::kCurveTrackWindowHeight),
                                   ImGuiCond_Once);
        std::string names;
        for (const edit::TrackRow& row : rows_)
            names += (names.empty() ? "" : ", ") + track_ui::TrackName(row);
        char line[256];
        i18n::Format(line, sizeof(line), "curves.track_title", names.c_str(),
                     track_ui::OwnerName(session, rows_.front().target).c_str());
        title = std::string(line) + "###curvetrack" + std::to_string(serial_);
    }
    if (place_) {
        ImGui::SetNextWindowPos(ImVec2(view.min.x + placeOffset_.x, view.min.y + placeOffset_.y), ImGuiCond_Always);
        place_ = false;
    }
    if (raise_) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
        raise_ = false;
    }
    bool open = true;
    const bool visible = ui::BeginToolWindow(title.c_str(), &open,
                                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                                                 ImGuiWindowFlags_NoScrollWithMouse);
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (visible) {
        ui::KeepWindowSize(sizeKey);
        BuildToolbar(session);
        const f32 keyBar = std::max(keyBarHeight_, ImGui::GetFrameHeightWithSpacing()) + ImGui::GetStyle().ItemSpacing.y;
        ImVec2 avail = ImGui::GetContentRegionAvail();
        avail.y = std::max(avail.y - keyBar, ImGui::GetFrameHeight() * 4.0f);
        if (tool_) {
            // The tree, the divider and the graph (§3.2).
            const f32 widest = std::max(120.0f, avail.x - 200.0f);
            const f32 treeWidth = ui::SavedLength("curves.tree", ui::kCurveTreeWidth, ui::Dp(120.0f), widest);
            tree_->Build(session, editor_, *this, ImVec2(treeWidth, avail.y));
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::InvisibleButton("##curvesplit", ImVec2(6.0f, avail.y));
            if (ImGui::IsItemActive())
                ui::SetSavedLength("curves.tree", std::clamp(treeWidth + ImGui::GetIO().MouseDelta.x, f32{ui::Dp(120.0f)}, widest));
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::SameLine(0.0f, 0.0f);
            // The tree's rows may have changed this frame.
            ResolveTracks(session);
            BuildGraph(session, ImVec2(ImGui::GetContentRegionAvail().x, avail.y));
        } else {
            BuildGraph(session, avail);
        }
        const f32 barTop = ImGui::GetCursorPosY();
        BuildKeyBar(session);
        keyBarHeight_ = ImGui::GetCursorPosY() - barTop;
        BuildContextMenu(session);
        track_ui::BuildNoneConfirm(session, noneConfirm_);
        track_ui::BuildDefaultValue(session, defaultValue_);
        track_ui::BuildClearKeys(session, clearKeys_);
    }
    ImGui::End();
    if (!open) {
        if (gesture_ != Gesture::None)
            EndGesture(session, false);
        open_ = false;
        return false;
    }
    return true;
}

void CurveWindow::PickMove(MoveMode mode) {
    toolMode_ = Tool::Move;
    moveMode_ = mode;
    addMode_ = false;
}

void CurveWindow::ToggleScale(Tool tool) {
    toolMode_ = toolMode_ == tool && !addMode_ ? Tool::Move : tool;
    addMode_ = false;
}

void CurveWindow::ToggleNormalize() {
    normalize_ = !normalize_;
    refitValues_ = true;
}

bool CurveWindow::SelectionHasHandles(const edit::EditSession& session) const {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, clip))
        return false;
    for (const edit::CurveKeyRef& ref : selection_) {
        const wem::AnimChannel* channel = document.models[model].animChannels.find(ref.key.channel);
        const wem::SubTrack* track = channel ? edit::FindSubTrack(document.clips[clip], channel->id) : nullptr;
        if (channel && track && HasHandles(*track, channel->valueType))
            return true;
    }
    return false;
}

void CurveWindow::RunTangents(edit::EditSession& session, Tangents to) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    switch (to) {
    case Tangents::Smooth:
        session.Commit(edit::SmoothKeys(document, model, clip, std::span<const edit::CurveKeyRef>(selection_)));
        break;
    case Tangents::Flat:
        session.Commit(edit::FlattenKeys(document, model, clip, selection_));
        break;
    case Tangents::Linear:
        session.Commit(edit::LinearizeKeys(document, model, clip, selection_));
        break;
    }
}

bool CurveWindow::TakeKeys(edit::EditSession& session) {
    using hotkeys::Hotkey;
    using hotkeys::Pressed;
    // Its own dots, where Copy is the timeline's keys': Paste is the timeline's.
    if (!(selection_.empty() && eventSelection_.empty()) && Pressed(Hotkey::KeysCopy)) {
        CopySelected(session);
        return true;
    }
    if (Pressed(Hotkey::CurveMove)) {
        // Again on the tool it already is: Move's next way.
        const bool again = toolMode_ == Tool::Move && !addMode_;
        PickMove(again ? static_cast<MoveMode>((static_cast<u32>(moveMode_) + 1) % 3) : moveMode_);
        return true;
    }
    if (Pressed(Hotkey::CurveAdd)) {
        addMode_ = !addMode_;
        return true;
    }
    if (Pressed(Hotkey::CurveScaleTime) || Pressed(Hotkey::CurveScaleValues)) {
        ToggleScale(Pressed(Hotkey::CurveScaleTime) ? Tool::ScaleTime : Tool::ScaleValues);
        return true;
    }
    if (Pressed(Hotkey::CurveNormalize)) {
        ToggleNormalize();
        return true;
    }
    static constexpr std::pair<Hotkey, Tangents> kTangents[] = {{Hotkey::CurveSmooth, Tangents::Smooth},
                                                                {Hotkey::CurveFlat, Tangents::Flat},
                                                                {Hotkey::CurveLinear, Tangents::Linear}};
    for (const auto& [hotkey, to] : kTangents) {
        if (!Pressed(hotkey))
            continue;
        // As the buttons: nothing to set without handles, and never under a playing timeline.
        if (SelectionHasHandles(session) && !ctx_.app.Edit().TimelinePlaying())
            RunTangents(session, to);
        return true;
    }
    return false;
}

void CurveWindow::BuildGraph(edit::EditSession& session, ImVec2 size) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    EditService& editor = ctx_.app.Edit();
    const bool clipOk = edit::IsModelClip(document, model, timeline.clip);
    const u32 duration = clipOk ? edit::ClipMs(document.clips[timeline.clip]) : 0;

    // Another animation: the selection was chosen on the last one (§5.1).
    if (selectionClip_ != timeline.clip) {
        selection_.clear();
        eventSelection_.clear();
        selectionClip_ = timeline.clip;
    }

    // The first view spans the animation (§4.1), and after that moves only
    // when asked (§10).
    if (!graph_.fitted && clipOk) {
        graph_.view.t0 = 0.0;
        graph_.view.t1 = std::max<f64>(duration, 1.0);
    }
    const f32 labels = normalize_ ? 0.0f : ImGui::CalcTextSize("-0000.00").x + ImGui::GetStyle().ItemInnerSpacing.x;
    const f32 width = std::max(1.0f, size.x - labels - 4.0f);
    for (Shown& shown : shown_)
        Sample(session, shown, graph_.view.t0, graph_.view.t1, width);
    // Normalize's maps, from what is in view, frozen during a drag (§4.8).
    const auto normalsOf = [&] {
        if (gesture_ != Gesture::None && normals_.size() == shown_.size())
            return;
        normals_.assign(shown_.size(), {});
        for (usize t = 0; t < shown_.size(); ++t) {
            for (u32 c = 0; c < shown_[t].components; ++c) {
                f32 lo = FLT_MAX;
                f32 hi = -FLT_MAX;
                for (const ImVec2& p : shown_[t].points[c]) {
                    lo = std::min(lo, p.y);
                    hi = std::max(hi, p.y);
                }
                if (shown_[t].state == Shown::State::Rest) {
                    lo = std::min(lo, shown_[t].rest[c]);
                    hi = std::max(hi, shown_[t].rest[c]);
                }
                normals_[t][c] = lo <= hi ? curves::NormalOf(lo, hi) : curves::Normal{};
            }
        }
    };
    const auto resample = [&] {
        for (Shown& shown : shown_)
            Sample(session, shown, graph_.view.t0, graph_.view.t1, width);
        normalsOf();
    };
    normalsOf();
    const bool drawable = std::any_of(shown_.begin(), shown_.end(), [](const Shown& shown) {
        return shown.state == Shown::State::Keyed || shown.state == Shown::State::Rest;
    });
    // Another set of rows with nothing of its own in view: the value axis is
    // fitted again, so a new selection is not left off-screen (§4.1). The view
    // is otherwise left where it was put (§10).
    if (rowsChanged_ && graph_.fitted && drawable && !AnyValueInView())
        refitValues_ = true;
    rowsChanged_ = false;
    if (!graph_.fitted && clipOk && drawable) {
        FitView(session, false);
        graph_.fitted = true;
        resample();
    } else if (refitValues_ && drawable) {
        // Normalize changed the values' unit: the value axis refitted, the
        // time axis where it was.
        const f64 t0 = graph_.view.t0;
        const f64 t1 = graph_.view.t1;
        FitView(session, false);
        graph_.view.t0 = t0;
        graph_.view.t1 = t1;
    }
    refitValues_ = false;
    PruneSelection(session);
    if (shotPending_) {
        for (const Shown& shown : shown_) {
            if (shown.state != Shown::State::Keyed || !edit::SameTarget(shown.row.target, shotTarget_))
                continue;
            u8 mask = 0;
            for (u32 c = 0; c < shown.components; ++c)
                mask |= static_cast<u8>(1u << c);
            selection_.clear();
            for (usize k = shotFirst_; k < shown.keyMs.size() && k < shotFirst_ + shotCount_; ++k)
                selection_.push_back({{shown.row.channel, shown.keyMs[k]}, mask});
            shotPending_ = false;
            if (shotFrame_) {
                FitView(session, true);
                resample();
            }
            break;
        }
    }
    if (pending_ != Pending::None) {
        const Pending pending = pending_;
        pending_ = Pending::None;
        if (pending == Pending::Frame)
            FrameTrack(session, pendingTarget_);
        else
            SelectKeysOf(session, pendingTarget_);
        pending_ = Pending::None;
    }

    // What the graph is handed: lines, dots, handles, bands and rests.
    display_.assign(shown_.size(), {});
    lines_.clear();
    dots_.clear();
    dotRefs_.clear();
    handles_.clear();
    handleRefs_.clear();
    bands_.clear();
    rests_.clear();
    restRefs_.clear();
    restLabels_.clear();
    marks_.clear();
    markRefs_.clear();
    lanes_.clear();
    laneLabels_.clear();
    laneTracks_.clear();
    lineLabels_.clear();
    lineRefs_.clear();
    note_.clear();
    noteClock_ = wem::kInvalidIndex;
    const bool several = shown_.size() > 1;
    // The owner every shown track shares — the one node they all belong to — is
    // said by the tree, not once more on every curve: "Position · X" then, and
    // "Head · Position · X" only when the curves are of more than one owner.
    usize owner = 0;
    if (several) {
        const std::string separator = " · ";
        const std::string& first = shown_.front().label;
        if (const usize cut = first.find(separator); cut != std::string::npos) {
            owner = cut + separator.size();
            for (const Shown& shown : shown_)
                if (shown.label.compare(0, owner, first, 0, owner) != 0)
                    owner = 0;
        }
    }
    for (u32 t = 0; t < shown_.size(); ++t) {
        const Shown& shown = shown_[t];
        if (shown.state == Shown::State::OtherClock && note_.empty() && shown.clock < document.clips.size()) {
            char line[256];
            if (edit::IsGlobalLoop(document.clips[shown.clock]))
                std::snprintf(line, sizeof(line), T("curves.on_loop"), document.clips[shown.clock].name.c_str());
            else
                std::snprintf(line, sizeof(line), "%s", T("curves.on_animations"));
            note_ = line;
            noteClock_ = shown.clock;
        }
        if (shown.events) {
            // A lane of its own, one mark per event (§4.11).
            if (shown.state != Shown::State::Keyed)
                continue;
            const u32 lane = static_cast<u32>(laneTracks_.size());
            laneTracks_.push_back(t);
            laneLabels_.push_back(shown.label.substr(owner));
            for (u32 k = 0; k < shown.eventMs.size(); ++k) {
                tools::CurveMark mark;
                mark.ms = static_cast<f32>(shown.eventMs[k]);
                mark.lane = lane;
                mark.color = Colour(ui::kCurveEvent);
                mark.selected = MarkSelected({shown.row.target.node, shown.eventMs[k]});
                mark.dimmed = !shown.refusal.empty();
                marks_.push_back(mark);
                markRefs_.push_back({t, k});
            }
            continue;
        }
        if (shown.state == Shown::State::Rest) {
            char line[256];
            std::snprintf(line, sizeof(line), T("curves.rest"),
                          clipOk ? document.clips[timeline.clip].name.c_str() : "");
            bool labelled = false;
            for (u32 c = 0; c < shown.components; ++c) {
                if (!ComponentShown(shown, c))
                    continue;
                restLabels_.push_back(labelled  ? std::string()
                                      : several ? shown.label.substr(owner) + " · " + line
                                                : std::string(line));
                labelled = true;
                rests_.push_back({static_cast<f32>(curves::ToNormal(NormalOf(t, c), shown.rest[c])),
                                  ComponentColour(shown, c), nullptr});
                restRefs_.push_back({t, c});
            }
        }
        if (shown.state != Shown::State::Keyed)
            continue;
        const bool dimmed = !shown.refusal.empty();
        f32 first = FLT_MAX;
        f32 last = -FLT_MAX;
        for (const u32 ms : shown.keyMs) {
            first = std::min(first, static_cast<f32>(ms));
            last = std::max(last, static_cast<f32>(ms));
        }
        for (u32 c = 0; c < shown.components; ++c) {
            if (!ComponentShown(shown, c))
                continue;
            const curves::Normal normal = NormalOf(t, c);
            std::vector<ImVec2>& points = display_[t][c];
            points = shown.points[c];
            if (normalize_)
                for (ImVec2& p : points)
                    p.y = static_cast<f32>(curves::ToNormal(normal, p.y));
            CurveLine line;
            line.points = points;
            line.color = ComponentColour(shown, c);
            line.dimmed = dimmed;
            line.solidFromMs = first;
            line.solidToMs = last;
            lines_.push_back(line);
            // "Rotation · X" at its left end, when there are several.
            std::string label = shown.label.substr(owner);
            if (shown.components > 1)
                label += std::string(" · ") + (shown.colour ? "RGBA" : "XYZW")[c];
            lineLabels_.push_back(several ? label : std::string());
            lineRefs_.push_back({t, c});
            for (u32 k = 0; k < shown.keyMs.size(); ++k) {
                const DotRef ref{t, k, c};
                CurveDot dot;
                dot.ms = static_cast<f32>(shown.keyMs[k]);
                dot.value = static_cast<f32>(curves::ToNormal(normal, shown.keyValue[k][c]));
                dot.color = line.color;
                dot.selected = DotSelected(ref);
                dot.dimmed = dimmed;
                dot.line = static_cast<i32>(lines_.size()) - 1;
                dots_.push_back(dot);
                dotRefs_.push_back(ref);
            }
        }
        bands_.insert(bands_.end(), shown.bands.begin(), shown.bands.end());
    }
    // The labels, once every one is placed and the strings no longer move.
    for (usize l = 0; l < lines_.size(); ++l)
        lines_[l].label = lineLabels_[l].empty() ? nullptr : lineLabels_[l].c_str();
    for (usize r = 0; r < rests_.size(); ++r)
        rests_[r].label = restLabels_[r].empty() ? nullptr : restLabels_[r].c_str();
    lanes_.resize(laneLabels_.size());
    for (usize l = 0; l < lanes_.size(); ++l)
        lanes_[l].label = laneLabels_[l].c_str();

    // The selected keys' handles (§5.4).
    if (clipOk) {
        const wem::Clip& clip = document.clips[timeline.clip];
        const bool wraps = edit::KeepsWindow(clip);
        for (u32 t = 0; t < shown_.size(); ++t) {
            const Shown& shown = shown_[t];
            if (shown.state != Shown::State::Keyed || shown.row.channel == edit::kNoChannel ||
                !shown.refusal.empty())
                continue;
            const wem::SubTrack* track = edit::FindSubTrack(clip, shown.row.channel);
            if (!track || !HasHandles(*track, shown.row.type))
                continue;
            const usize n = shown.keyMs.size();
            const f64 wrap = n > 0 ? static_cast<f64>(duration - shown.keyMs.back() + shown.keyMs.front()) : 0.0;
            for (u32 k = 0; k < n; ++k) {
                u8 mask = 0;
                for (const edit::CurveKeyRef& ref : selection_)
                    if (ref.key.channel == shown.row.channel && ref.key.ms == shown.keyMs[k])
                        mask |= ref.components;
                if (mask == 0)
                    continue;
                const std::optional<edit::KeyView> key =
                    edit::ReadKey(document, model, timeline.clip, {shown.row.channel, shown.keyMs[k]});
                if (!key || key->in.size() != key->value.size() || key->out.size() != key->value.size())
                    continue;
                const std::array<f32, 4> p = Floats(shown.row.type, key->value.data());
                const std::array<f32, 4> in = Floats(shown.row.type, key->in.data());
                const std::array<f32, 4> out = Floats(shown.row.type, key->out.data());
                // An end handle is drawn only where its span plays.
                const f64 spanIn = k > 0 ? static_cast<f64>(shown.keyMs[k] - shown.keyMs[k - 1]) : (wraps ? wrap : 0.0);
                const f64 spanOut =
                    k + 1 < n ? static_cast<f64>(shown.keyMs[k + 1] - shown.keyMs[k]) : (wraps ? wrap : 0.0);
                for (u32 c = 0; c < shown.components; ++c) {
                    if (!(mask & (1u << c)) || !ComponentShown(shown, c))
                        continue;
                    const curves::Normal normal = NormalOf(t, c);
                    for (const edit::HandleSide side : {edit::HandleSide::In, edit::HandleSide::Out}) {
                        const f64 span = side == edit::HandleSide::In ? spanIn : spanOut;
                        if (span <= 0.0)
                            continue;
                        const f32 tangent = side == edit::HandleSide::In ? in[c] : out[c];
                        CurveHandle handle;
                        handle.keyMs = static_cast<f32>(shown.keyMs[k]);
                        handle.keyValue = static_cast<f32>(curves::ToNormal(normal, shown.keyValue[k][c]));
                        handle.ms = static_cast<f32>(
                            curves::HandleMs(shown.keyMs[k], span, side == edit::HandleSide::Out));
                        handle.value = static_cast<f32>(
                            curves::ToNormal(normal, edit::HandleValue(track->interp, side, p[c], tangent)));
                        handle.color = ComponentColour(shown, c);
                        handles_.push_back(handle);
                        handleRefs_.push_back({t, k, c, side});
                    }
                }
            }
        }
    }

    CurveGraphInput in;
    in.lines = lines_;
    in.dots = dots_;
    in.handles = handles_;
    in.bands = bands_;
    in.rests = rests_;
    in.marks = marks_;
    in.lanes = lanes_;
    in.laneHeight = ImGui::GetFrameHeight();
    // Events alone: their lanes are the graph, so a click anywhere in it is on
    // one. As a strip over an empty value axis, the rest of it added nothing.
    in.lanesFill = clipOk && lines_.empty() && rests_.empty() && note_.empty();
    in.playheadMs = static_cast<f32>(timeline.ms);
    in.durationMs = duration;
    in.editable = clipOk && !editor.TimelinePlaying();
    in.addMode = addMode_;
    in.valueLabels = !normalize_;
    in.minLabelSpacing = ui::kTimelineLabelSpacing;
    in.note = !clipOk ? T("timeline.refused.no_animation") : (note_.empty() ? nullptr : note_.c_str());
    const ImVec2 graphAt = ImGui::GetCursorScreenPos();
    const CurveGraphResult result = CurveGraph("##curvegraph", in, graph_, size);
    const ImVec2 graphEnd = ImGui::GetCursorScreenPos();

    // Go There, under the note: the timeline on the clock the track runs on.
    if (noteClock_ < document.clips.size()) {
        const char* label = T("curves.go_there");
        const ImVec2 button(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f,
                            ImGui::GetFrameHeight());
        ImGui::SetCursorScreenPos(ImVec2(graphAt.x + (size.x - button.x) * 0.5f,
                                         graphAt.y + size.y * 0.5f + ImGui::GetTextLineHeight()));
        if (ImGui::Button(label))
            editor.SetTimelineClip(noteClock_);
        ImGui::SetCursorScreenPos(graphEnd);
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
    BuildEventForm(session);
    // Hovering names a curve when there are several, and a rest line says
    // where its value is edited (§4.7).
    if (result.hovered && gesture_ == Gesture::None && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        if (result.hoveredMark >= 0 && static_cast<usize>(result.hoveredMark) < markRefs_.size()) {
            // The event's name, which is what the game reads: its code.
            const edit::EventRef event = EventOf(static_cast<u32>(result.hoveredMark));
            const wem::EventPayload* object = edit::Sc2EventObject(document, model, event.node);
            std::string names;
            for (const wem::ClipEvent& e : document.clips[timeline.clip].events) {
                const std::string& name = object ? object->sc2Event : e.name;
                if (e.node == event.node && edit::Milliseconds(e.time) == event.ms &&
                    names.find(name) == std::string::npos)
                    names += (names.empty() ? "" : ", ") + name;
            }
            ImGui::SetTooltip("%s\n%.3f s  %s\n%s", shown_[markRefs_[static_cast<usize>(result.hoveredMark)].first].label.c_str(),
                              static_cast<double>(event.ms) / 1000.0, names.c_str(), T("curves.event.hint"));
            // A double-click opens what it hands the game (S6.5).
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                if (const std::optional<edit::EventFields> fields =
                        edit::EventFieldsOf(document, timeline.clip, event)) {
                    formEvent_ = event;
                    formFields_ = *fields;
                    ImGui::OpenPopup("##eventform");
                }
        } else if (result.hoveredRest >= 0 && static_cast<usize>(result.hoveredRest) < restRefs_.size()) {
            const Shown& shown = shown_[restRefs_[static_cast<usize>(result.hoveredRest)].first];
            const wem::AnimChannel* channel = shown.row.channel != edit::kNoChannel
                                                  ? document.models[model].animChannels.find(shown.row.channel)
                                                  : nullptr;
            const bool keyedElsewhere = channel && edit::KeyedAnywhere(document, model, channel->id);
            const char* where = "curves.rest.node";
            if (shown.row.target.kind == wem::TrackTarget::Kind::Section)
                where = keyedElsewhere ? "curves.rest.geoset_keyed" : "curves.rest.mesh";
            else if (keyedElsewhere)
                where = "curves.rest.keyed";
            else if (wem::IsMaterialTarget(shown.row.target.kind))
                where = "curves.rest.material";
            ImGui::SetTooltip("%s\n%s", restLabels_[static_cast<usize>(result.hoveredRest)].c_str(), T(where));
        } else if (result.hoveredLine >= 0 && static_cast<usize>(result.hoveredLine) < lines_.size()) {
            const LineRef& ref = lineRefs_[static_cast<usize>(result.hoveredLine)];
            const Shown& shown = shown_[ref.first];
            std::string name = shown.label;
            if (shown.components > 1)
                name += std::string(" · ") + (shown.colour ? "RGBA" : "XYZW")[ref.second];
            if (!shown.refusal.empty())
                name += "\n" + shown.refusal;
            ImGui::SetTooltip("%s", name.c_str());
        }
    }
    HandleResult(session, result);
}

// ---- Selecting (§5.1, §5.2) ---------------------------------------------------------

void CurveWindow::SelectForShot(const wem::TrackTarget& target, usize first, usize count, bool frame) {
    shotPending_ = true;
    shotFrame_ = frame;
    shotTarget_ = target;
    shotFirst_ = first;
    shotCount_ = count;
}

void CurveWindow::DefaultForShot(const edit::EditSession& session, const edit::TrackRow& row, std::string token) {
    track_ui::OpenDefaultValue(session, defaultValue_, {row});
    defaultValue_.named = true;
    defaultValue_.token = std::move(token);
}

void CurveWindow::ClearForShot(const edit::TrackRow& row) {
    track_ui::OpenClearKeys(clearKeys_, {row});
}

// ---- Framing (§10) --------------------------------------------------------------------

void CurveWindow::FitView(const edit::EditSession& session, bool selectedOnly) {
    const wem::Document& document = session.Document();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, session.ModelIndex(), clip))
        return;
    const f64 duration = std::max<f64>(edit::ClipMs(document.clips[clip]), 1.0);
    f64 t0 = selectedOnly ? DBL_MAX : 0.0;
    f64 t1 = selectedOnly ? -DBL_MAX : duration;
    f64 lo = DBL_MAX;
    f64 hi = -DBL_MAX;
    // A non-finite sample is passed over rather than let into the view: a NaN
    // there compares false against every bound below, and would stay in it.
    const auto note = [&](f64 v) {
        if (!std::isfinite(v))
            return;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    };
    for (u32 t = 0; t < shown_.size(); ++t) {
        const Shown& shown = shown_[t];
        for (u32 c = 0; c < shown.components; ++c) {
            if (!ComponentShown(shown, c))
                continue;
            const curves::Normal normal = NormalOf(t, c);
            if (selectedOnly) {
                for (u32 k = 0; k < shown.keyMs.size(); ++k) {
                    if (!DotSelected({t, k, c}))
                        continue;
                    t0 = std::min<f64>(t0, shown.keyMs[k]);
                    t1 = std::max<f64>(t1, shown.keyMs[k]);
                    note(curves::ToNormal(normal, shown.keyValue[k][c]));
                }
                continue;
            }
            if (shown.state == Shown::State::Rest)
                note(curves::ToNormal(normal, shown.rest[c]));
            for (const ImVec2& p : shown.points[c])
                note(curves::ToNormal(normal, p.y));
        }
    }
    for (const edit::EventRef& event : selectedOnly ? eventSelection_ : std::vector<edit::EventRef>{}) {
        t0 = std::min<f64>(t0, event.ms);
        t1 = std::max<f64>(t1, event.ms);
    }
    if (t0 > t1) {
        t0 = 0.0;
        t1 = duration;
    } else if (t1 - t0 < duration * 0.05) {
        // One key: a stretch around it, not a millisecond.
        const f64 mid = (t0 + t1) * 0.5;
        t0 = mid - duration * 0.1;
        t1 = mid + duration * 0.1;
    }
    // Events alone have no value to frame: the value axis stays where it is.
    const bool valued = lo <= hi;
    const f64 v0 = graph_.view.v0;
    const f64 v1 = graph_.view.v1;
    if (!valued) {
        lo = -1.0;
        hi = 1.0;
    }
    curves::Fit(graph_.view, t0, t1, lo, hi, 0.08f);
    if (!valued && selectedOnly) {
        graph_.view.v0 = v0;
        graph_.view.v1 = v1;
    }
}

bool CurveWindow::AnyValueInView() const {
    const f64 v0 = std::min(graph_.view.v0, graph_.view.v1);
    const f64 v1 = std::max(graph_.view.v0, graph_.view.v1);
    for (u32 t = 0; t < shown_.size(); ++t) {
        const Shown& shown = shown_[t];
        for (u32 c = 0; c < shown.components; ++c) {
            if (!ComponentShown(shown, c))
                continue;
            const curves::Normal normal = NormalOf(t, c);
            const auto holds = [&](f32 value) {
                const f64 v = curves::ToNormal(normal, value);
                return v >= v0 && v <= v1;
            };
            if (shown.state == Shown::State::Rest && holds(shown.rest[c]))
                return true;
            for (const ImVec2& p : shown.points[c])
                if (holds(p.y))
                    return true;
        }
    }
    return false;
}

void CurveWindow::Frame(edit::EditSession& session) {
    FitView(session, !selection_.empty() || !eventSelection_.empty());
}

void CurveWindow::FrameTrack(edit::EditSession& session, const wem::TrackTarget& target) {
    SelectKeysOf(session, target);
    if (pending_ == Pending::SelectKeys) {
        pending_ = Pending::Frame;
        return;
    }
    FitView(session, !selection_.empty() || !eventSelection_.empty());
}

// ---- Gestures (§5) ------------------------------------------------------------------------

// ---- The key bar (§5.8) ---------------------------------------------------------------------

// ---- The context menu (§5.2) ---------------------------------------------------------------

} // namespace whiteout::flakes
