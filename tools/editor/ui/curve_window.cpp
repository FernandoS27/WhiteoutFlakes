#include "ui/curve_window.h"
#include "imgui_window_chrome.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/sc2_events.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "imgui_timeline.h"
#include "localization.h"
#include "ui/color_theme.h"
#include "ui/curve_editor.h"
#include "ui/curve_tree.h"
#include "ui/game_names_ui.h"
#include "ui/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace curves = tools::curves;
using tools::CurveBand;
using tools::CurveDot;
using tools::CurveGraph;
using tools::CurveGraphInput;
using tools::CurveGraphResult;
using tools::CurveHandle;
using tools::CurveLine;
using tools::CurveRest;

const char* T(const char* key) {
    return i18n::tr(key);
}

constexpr f32 kRadToDeg = 57.2957795130823f;
/// One sample every this many pixels (§4.3).
constexpr f32 kSamplePx = 2.0f;
/// Pixels of horizontal drag that double a scale (§5.3).
constexpr f32 kScalePx = 200.0f;

ImU32 Colour(const ui::Rgba& c, f32 alpha = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a * alpha));
}

bool IsTransform(const wem::TrackTarget& target) {
    return target.kind == wem::TrackTarget::Kind::Node &&
           (target.channel == wem::Channel::Translation || target.channel == wem::Channel::Rotation ||
            target.channel == wem::Channel::Scale);
}

/// The first clip of @p model that keys @p channel: its clock (ANIM §1.4).
u32 ClockOf(const wem::Document& document, u32 model, u32 channel) {
    for (u32 c = 0; c < document.clips.size(); ++c) {
        if (document.clips[c].model != model)
            continue;
        const wem::SubTrack* track = edit::FindSubTrack(document.clips[c], channel);
        if (track && !track->times.empty())
            return c;
    }
    return wem::kInvalidIndex;
}

/// One element of @p type as up to four floats: a rotation's quaternion, an
/// integer as its number.
std::array<f32, 4> Floats(wem::geom::AttrType type, const u8* bytes) {
    std::array<f32, 4> out{};
    if (type == wem::geom::AttrType::U32) {
        u32 v = 0;
        std::memcpy(&v, bytes, sizeof(v));
        out[0] = static_cast<f32>(v);
    } else {
        std::memcpy(out.data(), bytes, std::min<usize>(wem::geom::AttrTypeSize(type), sizeof(out)));
    }
    return out;
}

Quaternion QuatAt(const u8* bytes) {
    Quaternion q{};
    std::memcpy(&q, bytes, sizeof(q));
    return q;
}

/// Whether @p track's keys carry per-component tangents a handle can hold
/// (§5.4): a Hermite or Bezier track that is not a rotation, an integer or TCB.
bool HasHandles(const wem::SubTrack& track, wem::geom::AttrType type) {
    const edit::Controller controller = edit::ControllerOfTrack(track);
    return type != wem::geom::AttrType::Quat && type != wem::geom::AttrType::U32 &&
           (controller == edit::Controller::Hermite || controller == edit::Controller::Bezier);
}

/// The next toolbar item beside the last, @p spacing after it (the style's when
/// negative), when @p width still fits, and at the start of the next line
/// otherwise.
void Flow(f32 width, f32 spacing = -1.0f) {
    ImGui::SameLine(0.0f, spacing);
    if (ImGui::GetContentRegionAvail().x < width)
        ImGui::NewLine();
}

/// A rule between two groups before an item of @p width, or a new line in its
/// place.
void Divider(f32 width) {
    ImGui::SameLine();
    const f32 h = ImGui::GetFrameHeight();
    if (ImGui::GetContentRegionAvail().x < 1.0f + ImGui::GetStyle().ItemSpacing.x + width) {
        ImGui::NewLine();
        return;
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(1.0f, h));
    const f32 x = std::floor(at.x) + 0.5f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, at.y + h * 0.15f), ImVec2(x, at.y + h * 0.85f),
                                        ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::SameLine();
}

constexpr edit::Controller kControllers[] = {edit::Controller::None,    edit::Controller::Step,
                                             edit::Controller::Linear,  edit::Controller::Hermite,
                                             edit::Controller::Tcb,     edit::Controller::Bezier};

} // namespace

CurveWindow::CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor,
                         edit::EditSession& session, const edit::TrackRow& row, u32 serial)
    : ctx_(ctx), keyProperties_(keyProperties), editor_(editor), session_(&session), tool_(false), serial_(serial),
      row_(row), numbering_(session.Numbering()), materialNumbering_(session.MaterialNumbering()),
      meshNumbering_(session.MeshNumbering()) {
    // A texture animation's rotation turns a texture about Z alone (§4.4).
    if (row.target.channel == wem::Channel::UvRotate)
        componentOn_ = {false, false, true, true};
}

CurveWindow::CurveWindow(UiContext& ctx, KeyProperties& keyProperties, CurveEditor& editor,
                         edit::EditSession& session)
    : ctx_(ctx), keyProperties_(keyProperties), editor_(editor), session_(&session), tool_(true),
      tree_(std::make_unique<CurveTree>()), treeWidth_(ui::kCurveTreeWidth) {}

CurveWindow::~CurveWindow() = default;

bool CurveWindow::Shows(const wem::TrackTarget& target) const {
    return !tool_ && edit::SameTarget(row_.target, target);
}

// ---- The tracks ------------------------------------------------------------------

bool CurveWindow::ResolveTracks(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return false;
    const wem::Model& source = document.models[model];
    std::vector<edit::TrackRow> rows;
    if (tool_) {
        rows = tree_->Shown();
    } else {
        // Its channel, which a renumbering carries along; or, before it has
        // one, its target, which a renumbering leaves meaning something else.
        const wem::AnimChannel* channel =
            row_.channel != edit::kNoChannel ? source.animChannels.find(row_.channel) : nullptr;
        if (channel && channel->valueType != row_.type)
            channel = nullptr;
        const bool renumbered = session.Numbering() != numbering_ ||
                                session.MaterialNumbering() != materialNumbering_ ||
                                session.MeshNumbering() != meshNumbering_;
        if (channel) {
            row_.target = channel->target;
        } else if (renumbered) {
            return false;
        } else {
            channel = edit::FindChannel(source, row_.target);
            if (channel && channel->valueType != row_.type)
                channel = nullptr;
        }
        numbering_ = session.Numbering();
        materialNumbering_ = session.MaterialNumbering();
        meshNumbering_ = session.MeshNumbering();
        // Its owner gone — a node or a material deleted — and it closes (§3.3).
        std::optional<edit::TrackRow> row = edit::RowOf(document, model, row_.target);
        if (!row) {
            const std::vector<u32> unlisted = channel ? edit::UnlistedChannels(document, model) : std::vector<u32>{};
            const bool other =
                channel && std::find(unlisted.begin(), unlisted.end(), channel->id) != unlisted.end();
            if (!other || (row_.target.kind == wem::TrackTarget::Kind::Node && row_.target.node >= source.nodes.size()))
                return false;
            row = edit::RowOfChannel(document, model, *channel);
        }
        row->channel = channel ? channel->id : edit::kNoChannel;
        row_ = *row;
        rows.push_back(row_);
    }
    // The samples of a track that stays are kept: the cache follows it. Each
    // old row is taken once, so a row that somehow appears twice does not get a
    // moved-from cache that still looks filled.
    std::vector<Shown> next;
    next.reserve(rows.size());
    std::vector<bool> taken(shown_.size(), false);
    bool changed = rows.size() != shown_.size();
    for (const edit::TrackRow& row : rows) {
        Shown shown;
        bool kept = false;
        for (usize o = 0; o < shown_.size(); ++o) {
            if (taken[o] || !edit::SameTarget(shown_[o].row.target, row.target) || shown_[o].row.type != row.type)
                continue;
            changed = changed || o != next.size();
            shown = std::move(shown_[o]);
            taken[o] = true;
            kept = true;
            break;
        }
        changed = changed || !kept;
        shown.row = row;
        next.push_back(std::move(shown));
    }
    shown_ = std::move(next);
    rowsChanged_ = rowsChanged_ || changed;
    return true;
}

void CurveWindow::Sample(const edit::EditSession& session, Shown& shown, f64 t0, f64 t1, f32 width) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clipIndex = session.Timeline().clip;
    const wem::AnimChannel* channel =
        shown.row.channel != edit::kNoChannel ? document.models[model].animChannels.find(shown.row.channel) : nullptr;
    const u32 channelId = channel ? channel->id : ~0u;
    const int language = static_cast<int>(i18n::Localizer::instance().current());
    // The cache (§4.3): a write, another animation, a zoom or a pan resamples.
    if (shown.generation == session.Generation() && shown.clip == clipIndex && shown.channel == channelId &&
        shown.t0 == t0 && shown.t1 == t1 && shown.width == width && shown.language == language)
        return;
    shown.generation = session.Generation();
    shown.clip = clipIndex;
    shown.channel = channelId;
    shown.t0 = t0;
    shown.t1 = t1;
    shown.width = width;
    shown.language = language;
    Resample(session, shown, channel, t0, t1, width);
    // Why the track refuses a key (§4.7). It walks every channel and every clip
    // to find out, so it is not asked once a frame per curve: it moves with the
    // document, the animation and the language, which the cache key holds.
    shown.refusal = shown.state == Shown::State::Keyed || shown.state == Shown::State::Rest
                        ? track_ui::KeyRefusal(session, shown.row)
                        : std::string();
}

void CurveWindow::Resample(const edit::EditSession& session, Shown& shown, const wem::AnimChannel* channel, f64 t0,
                           f64 t1, f32 width) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clipIndex = session.Timeline().clip;
    for (std::vector<ImVec2>& points : shown.points)
        points.clear();
    shown.keyMs.clear();
    shown.keyValue.clear();
    shown.keyEuler.clear();
    shown.bands.clear();
    shown.clock = wem::kInvalidIndex;

    const wem::geom::AttrType type = shown.row.type;
    shown.rotation = type == wem::geom::AttrType::Quat;
    shown.colour = shown.row.target.channel == wem::Channel::Color && type == wem::geom::AttrType::F32x3;
    shown.visibility = shown.row.target.channel == wem::Channel::Visibility;
    shown.events = edit::IsEventsTarget(shown.row.target);
    shown.eventMs.clear();
    shown.components = edit::CurveComponents(type);
    shown.label = track_ui::OwnerName(session, shown.row.target) + " · " + track_ui::TrackName(shown.row);

    if (!edit::IsModelClip(document, model, clipIndex)) {
        shown.state = Shown::State::NoClip;
        return;
    }
    const wem::Clip& clip = document.clips[clipIndex];
    const u32 duration = edit::ClipMs(clip);
    if (shown.events) {
        // Its times, and no curve (§4.11); on another clock, the note.
        const u32 node = shown.row.target.node;
        const edit::KeyGate gate = edit::CanKeyEvents(document, model, clipIndex, node);
        if (gate.refusal == edit::KeyRefusal::OnGlobalLoop || gate.refusal == edit::KeyRefusal::OnAnimations) {
            shown.state = Shown::State::OtherClock;
            shown.clock = gate.loop;
            for (u32 c = 0; c < document.clips.size() && shown.clock == wem::kInvalidIndex; ++c)
                if (document.clips[c].model == model && !edit::IsGlobalLoop(document.clips[c]) &&
                    !edit::EventTimes(document, c, node).empty())
                    shown.clock = c;
            return;
        }
        shown.state = Shown::State::Keyed;
        for (const u32 ms : edit::EventTimes(document, clipIndex, node))
            if (ms <= duration)
                shown.eventMs.push_back(ms);
        return;
    }
    const wem::SubTrack* track = channel ? edit::FindSubTrack(clip, channel->id) : nullptr;
    const std::vector<u32> keyTimes =
        channel && track ? edit::KeyTimes(document, clipIndex, channel->id) : std::vector<u32>{};
    if (!track || track->times.empty()) {
        // On another clock: a note, and nothing drawn (§4.7).
        const edit::KeyGate gate = edit::CanKeyTrack(document, model, clipIndex, shown.row.target);
        if (gate.refusal == edit::KeyRefusal::OnGlobalLoop || gate.refusal == edit::KeyRefusal::OnAnimations) {
            shown.state = Shown::State::OtherClock;
            shown.clock = gate.refusal == edit::KeyRefusal::OnGlobalLoop
                              ? gate.loop
                              : (channel ? ClockOf(document, model, channel->id) : wem::kInvalidIndex);
            return;
        }
        // Not keyed in this animation: its rest, as a dashed line.
        shown.state = Shown::State::Rest;
        const std::vector<u8> rest = channel ? edit::RestValue(document, model, *channel)
                                             : edit::RestValue(document, model, shown.row);
        if (rest.size() == wem::geom::AttrTypeSize(type)) {
            if (shown.rotation) {
                const Vector3f e = edit::EulerOf(QuatAt(rest.data())) * kRadToDeg;
                shown.rest = {e.x, e.y, e.z, 0.0f};
            } else {
                shown.rest = Floats(type, rest.data());
            }
        }
        return;
    }
    shown.state = Shown::State::Keyed;
    shown.held = type == wem::geom::AttrType::U32 || edit::ControllerOfTrack(*track) == edit::Controller::Step ||
                 edit::HeldByRenderer(document, model, *channel);

    // One sample every two pixels over the part of [0, duration] in view, and
    // one at every key, so a dot sits on its curve (§4.4).
    const f64 from = std::max(0.0, t0);
    const f64 to = std::min(static_cast<f64>(duration), t1);
    std::vector<i32> times;
    if (from <= to) {
        const f64 step = std::max(1.0, (t1 - t0) / std::max(1.0, static_cast<f64>(width) / kSamplePx));
        for (f64 t = from; t < to; t += step)
            times.push_back(static_cast<i32>(std::llround(t)));
        times.push_back(static_cast<i32>(std::llround(to)));
        for (const u32 ms : keyTimes)
            if (ms >= from && ms <= to)
                times.push_back(static_cast<i32>(ms));
    }
    // Every key is sampled even out of view: its dot's value is read here.
    for (const u32 ms : keyTimes)
        times.push_back(static_cast<i32>(ms));
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    if (times.empty())
        return;
    const std::vector<u8> fallback = edit::RestValue(document, model, *channel);
    // A global loop is drawn on its own timeline, whose last frame is its end:
    // the game's wrap would put the last key's dot on the first key's value.
    const std::vector<u8> bytes = edit::SampleSubTrackBatch(clip, *track, type, times, fallback,
                                                            edit::HeldByRenderer(document, model, *channel),
                                                            /*holdEnd=*/true);
    const usize size = wem::geom::AttrTypeSize(type);
    if (bytes.size() != times.size() * size)
        return;

    std::vector<std::array<f32, 4>> values(times.size());
    std::vector<Vector3f> euler(shown.rotation ? times.size() : 0);
    for (usize i = 0; i < times.size(); ++i) {
        const u8* at = bytes.data() + i * size;
        if (shown.rotation) {
            // Unwrapped: each sample the triple nearest the one before (§4.4).
            const Quaternion q = QuatAt(at);
            euler[i] = i == 0 ? edit::EulerOf(q) * kRadToDeg : edit::UnwrapEuler(euler[i - 1], q);
            values[i] = {euler[i].x, euler[i].y, euler[i].z, 0.0f};
        } else {
            values[i] = Floats(type, at);
        }
    }
    const auto inView = [&](i32 ms) { return ms >= from && ms <= to; };
    for (usize i = 0; i < times.size(); ++i) {
        if (!inView(times[i]))
            continue;
        const f32 ms = static_cast<f32>(times[i]);
        // Stairs: the old value runs up to the key, then the step (§4.5). The
        // decision is one per sample, not one per component, so the components
        // keep the same number of points and index alike.
        bool step = false;
        for (u32 c = 0; shown.held && !step && c < shown.components; ++c)
            step = !shown.points[c].empty() && shown.points[c].back().y != values[i][c];
        for (u32 c = 0; c < shown.components; ++c) {
            std::vector<ImVec2>& points = shown.points[c];
            if (step && !points.empty())
                points.push_back(ImVec2(ms, points.back().y));
            points.push_back(ImVec2(ms, values[i][c]));
        }
    }
    // A hidden stretch shaded along the bottom (§4.6); a colour's strip (§4.2).
    for (usize i = 0; i + 1 < times.size(); ++i) {
        if (!inView(times[i]) || !inView(times[i + 1]))
            continue;
        if (shown.visibility && values[i][0] < 1e-4f)
            shown.bands.push_back({static_cast<f32>(times[i]), static_cast<f32>(times[i + 1]),
                                   IM_COL32(220, 70, 60, 150), true});
        if (shown.colour) {
            const ImVec4 c(std::clamp(values[i][0], 0.0f, 1.0f), std::clamp(values[i][1], 0.0f, 1.0f),
                           std::clamp(values[i][2], 0.0f, 1.0f), 1.0f);
            shown.bands.push_back({static_cast<f32>(times[i]), static_cast<f32>(times[i + 1]),
                                   ImGui::ColorConvertFloat4ToU32(c), true});
        }
    }
    for (const u32 ms : keyTimes) {
        const auto it = std::lower_bound(times.begin(), times.end(), static_cast<i32>(ms));
        if (it == times.end() || *it != static_cast<i32>(ms))
            continue;
        const usize i = static_cast<usize>(it - times.begin());
        shown.keyMs.push_back(ms);
        shown.keyValue.push_back(values[i]);
        if (shown.rotation)
            shown.keyEuler.push_back(euler[i]);
    }
}

curves::Normal CurveWindow::NormalOf(u32 track, u32 c) const {
    if (!normalize_ || track >= normals_.size())
        return {};
    return normals_[track][c];
}

ImU32 CurveWindow::ComponentColour(const Shown& shown, u32 c) const {
    if (shown.components == 1)
        return Colour(ui::kCurveSingle);
    switch (c) {
    case 0:
        return Colour(ui::Colors().translation);
    case 1:
        return Colour(ui::Colors().rotation);
    case 2:
        return Colour(ui::Colors().scale);
    default:
        return IM_COL32(200, 200, 200, 255);
    }
}

bool CurveWindow::ComponentShown(const Shown& shown, u32 c) const {
    return shown.components == 1 || componentOn_[c];
}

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
    if (tool_) {
        // Above the timeline, as wide as the view and 40 % of its height (§3.3).
        ImGui::SetNextWindowPos(ImVec2(view.min.x, view.max.y - viewSize.y * 0.4f), ImGuiCond_Once);
        ImGui::SetNextWindowSize(ImVec2(viewSize.x, viewSize.y * 0.4f), ImGuiCond_Once);
        title = std::string(T("curves.title")) + "###curvetool";
    } else {
        // 480 × 260, each down and to the right of the last.
        const f32 step = ImGui::GetFrameHeight() * 1.25f;
        const f32 offset = step * static_cast<f32>(serial_ % 8);
        ImGui::SetNextWindowPos(ImVec2(view.min.x + step + offset, view.min.y + step + offset), ImGuiCond_Once);
        ImGui::SetNextWindowSize(ImVec2(ui::kCurveTrackWindowWidth, ui::kCurveTrackWindowHeight), ImGuiCond_Once);
        char line[256];
        std::snprintf(line, sizeof(line), T("curves.track_title"), track_ui::TrackName(row_).c_str(),
                      track_ui::OwnerName(session, row_.target).c_str());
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
        BuildToolbar(session);
        const f32 keyBar = std::max(keyBarHeight_, ImGui::GetFrameHeightWithSpacing()) + ImGui::GetStyle().ItemSpacing.y;
        ImVec2 avail = ImGui::GetContentRegionAvail();
        avail.y = std::max(avail.y - keyBar, ImGui::GetFrameHeight() * 4.0f);
        if (tool_) {
            // The tree, the divider and the graph (§3.2).
            treeWidth_ = std::clamp(treeWidth_, 120.0f, std::max(120.0f, avail.x - 200.0f));
            tree_->Build(session, editor_, *this, ImVec2(treeWidth_, avail.y));
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::InvisibleButton("##curvesplit", ImVec2(6.0f, avail.y));
            if (ImGui::IsItemActive())
                treeWidth_ += ImGui::GetIO().MouseDelta.x;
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

void CurveWindow::BuildToolbar(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    EditService& editor = ctx_.app.Edit();

    // The timeline's animation, and choosing here moves the timeline (§3.4).
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    ImGui::SetNextItemWidth(ui::kTimelineClipComboWidth * 0.8f);
    const char* current =
        edit::IsModelClip(document, model, timeline.clip) ? document.clips[timeline.clip].name.c_str() : "";
    if (ImGui::BeginCombo("##curveclip", current)) {
        for (const std::vector<u32>* list : {&clips.animations, &clips.globalLoops}) {
            for (const u32 c : *list) {
                ImGui::PushID(static_cast<int>(c));
                if (ImGui::Selectable(document.clips[c].name.c_str(), c == timeline.clip) && c != timeline.clip)
                    editor.SetTimelineClip(c);
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }

    if (ImGui::IsItemHovered())
        ui::Tooltip(T("curves.clip.tip"));

    // The key tools (§5.3–5.5), an icon each and named by its tooltip, which
    // closes on its key (§10); Move's three ways are three buttons on one key.
    // A track window is narrow: the row wraps rather than clips.
    using hotkeys::Hotkey;
    const f32 side = ImGui::GetFrameHeight();
    const f32 gap = track_ui::ToolGap();
    static constexpr ui::Icon kMoveIcons[] = {ui::Icon::MoveKeys, ui::Icon::MoveKeysTime, ui::Icon::MoveKeysValue};
    static constexpr const char* kMoveKeys[] = {"curves.move.free", "curves.move.time", "curves.move.value"};
    static constexpr const char* kMoveTips[] = {"curves.move.free.tip", "curves.move.time.tip",
                                                "curves.move.value.tip"};
    for (u32 m = 0; m < 3; ++m) {
        char name[96];
        std::snprintf(name, sizeof(name), "%s: %s", T("curves.move"), T(kMoveKeys[m]));
        std::string tip = T(kMoveTips[m]);
        if (!hotkeys::Bindings(Hotkey::CurveMove).empty())
            tip += std::string("\n") + T("curves.move.again");
        if (m == 0)
            Divider(side);
        else
            Flow(side, gap);
        ImGui::PushID(static_cast<int>(m));
        const MoveMode mode = static_cast<MoveMode>(m);
        if (track_ui::ToolButton("##curvemove", kMoveIcons[m], toolMode_ == Tool::Move && moveMode_ == mode && !addMode_,
                                 name, hotkeys::WithKeys(tip.c_str(), Hotkey::CurveMove).c_str()))
            PickMove(mode);
        ImGui::PopID();
    }
    Flow(side, gap);
    if (track_ui::ToolButton("##curveadd", ui::Icon::AddKey, addMode_, T("curves.add"),
                             hotkeys::WithKeys(T("curves.add.tip"), Hotkey::CurveAdd).c_str()))
        addMode_ = !addMode_;
    Flow(side, gap);
    if (track_ui::ToolButton("##curvescaletime", ui::Icon::ScaleTime, toolMode_ == Tool::ScaleTime && !addMode_,
                             T("curves.scale_time"),
                             hotkeys::WithKeys(T("curves.scale_time.tip"), Hotkey::CurveScaleTime).c_str()))
        ToggleScale(Tool::ScaleTime);
    Flow(side, gap);
    if (track_ui::ToolButton("##curvescalevalues", ui::Icon::ScaleValues, toolMode_ == Tool::ScaleValues && !addMode_,
                             T("curves.scale_values"),
                             hotkeys::WithKeys(T("curves.scale_values.tip"), Hotkey::CurveScaleValues).c_str()))
        ToggleScale(Tool::ScaleValues);

    // The tangent commands (§5.7), greyed with the reason when nothing selected
    // has handles.
    const bool handles = SelectionHasHandles(session);
    const bool tangents = handles && !editor.TimelinePlaying();
    const auto tangentTip = [&](const char* key, Hotkey hotkey) {
        return hotkeys::WithKeys(handles ? T(key) : T("curves.tangents.none"), hotkey);
    };
    Divider(side);
    if (track_ui::ToolButton("##curvesmooth", ui::Icon::TangentSmooth, false, T("curves.smooth"),
                             tangentTip("key.smooth.tip", Hotkey::CurveSmooth).c_str(), tangents))
        RunTangents(session, Tangents::Smooth);
    Flow(side, gap);
    if (track_ui::ToolButton("##curveflat", ui::Icon::TangentFlat, false, T("curves.flat"),
                             tangentTip("curves.flat.tip", Hotkey::CurveFlat).c_str(), tangents))
        RunTangents(session, Tangents::Flat);
    Flow(side, gap);
    if (track_ui::ToolButton("##curvelinear", ui::Icon::TangentLinear, false, T("curves.linear"),
                             tangentTip("curves.linear.tip", Hotkey::CurveLinear).c_str(), tangents))
        RunTangents(session, Tangents::Linear);

    // One toggle per component, over every shown track (§3.2).
    u32 components = 1;
    bool colour = false;
    for (const Shown& shown : shown_) {
        components = std::max(components, edit::CurveComponents(shown.row.type));
        colour = colour || shown.row.target.channel == wem::Channel::Color;
    }
    if (components > 1) {
        Divider(side * static_cast<f32>(components) + gap * static_cast<f32>(components - 1));
        static const char* kXyz[] = {"X", "Y", "Z", "W"};
        static const char* kRgb[] = {"R", "G", "B", "A"};
        const ui::ThemeColors& theme = ui::Colors();
        const ui::Rgba tints[] = {theme.translation, theme.rotation, theme.scale, ui::kCurveSingle};
        for (u32 c = 0; c < components; ++c) {
            if (c > 0)
                ImGui::SameLine(0.0f, gap);
            ImGui::PushID(static_cast<int>(c));
            ImGui::PushStyleColor(ImGuiCol_Button, componentOn_[c] ? Colour(tints[c], 0.75f)
                                                                   : ImGui::GetColorU32(ImGuiCol_Button));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colour(tints[c], componentOn_[c] ? 0.9f : 0.45f));
            // On, the chip is its colour over the window, which in some themes
            // is a light one: the letter takes whichever ink reads on it.
            const ImVec4& under = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            const ui::Rgba chip{under.x + (tints[c].r - under.x) * 0.75f, under.y + (tints[c].g - under.y) * 0.75f,
                                under.z + (tints[c].b - under.z) * 0.75f, 1.0f};
            const bool dark = componentOn_[c] && ui::ReadsDarkOn(chip);
            if (dark)
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(16, 22, 26, 255));
            if (ImGui::Button(colour ? kRgb[c] : kXyz[c], ImVec2(side, 0.0f)))
                componentOn_[c] = !componentOn_[c];
            ImGui::PopStyleColor(dark ? 3 : 2);
            if (ImGui::IsItemHovered()) {
                char tip[128];
                std::snprintf(tip, sizeof(tip), T("curves.component.tip"), colour ? kRgb[c] : kXyz[c]);
                ui::Tooltip(tip);
            }
            ImGui::PopID();
        }
    }

    // Normalize and Frame, and a track window's way into the tool window.
    Divider(side);
    if (track_ui::ToolButton("##curvenormalize", ui::Icon::Normalize, normalize_, T("curves.normalize"),
                             hotkeys::WithKeys(T("curves.normalize.tip"), Hotkey::CurveNormalize).c_str()))
        ToggleNormalize();
    Flow(side, gap);
    if (track_ui::ToolButton("##curveframe", ui::Icon::FrameKeys, false, T("curves.frame"),
                             hotkeys::WithKeys(T("curves.frame.tip"), hotkeys::Hotkey::FrameWindow).c_str()))
        Frame(session);
    if (!tool_) {
        Flow(side, gap);
        if (track_ui::ToolButton("##curveshow", ui::Icon::Curve, false, T("curves.show_in_editor")))
            editor_.OpenTool(std::span<const edit::TrackRow>(&row_, 1));
    }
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

bool CurveWindow::DotSelected(const DotRef& dot) const {
    const Shown& shown = shown_[dot.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[dot.key]};
    for (const edit::CurveKeyRef& ref : selection_)
        if (ref.key == key && (ref.components & (1u << dot.component)))
            return true;
    return false;
}

void CurveWindow::SelectDot(const DotRef& dot, bool ctrl, bool shift) {
    const Shown& shown = shown_[dot.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[dot.key]};
    const u8 bit = static_cast<u8>(1u << dot.component);
    if (!ctrl && !shift)
        ClearSelection();
    for (edit::CurveKeyRef& ref : selection_) {
        if (ref.key != key)
            continue;
        ref.components = ctrl ? static_cast<u8>(ref.components ^ bit) : static_cast<u8>(ref.components | bit);
        std::erase_if(selection_, [](const edit::CurveKeyRef& r) { return r.components == 0; });
        return;
    }
    selection_.push_back({key, bit});
}

void CurveWindow::BuildEventForm(edit::EditSession& session) {
    if (!ImGui::BeginPopup("##eventform"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const std::optional<edit::EventFields> now = edit::EventFieldsOf(document, clip, formEvent_);
    if (!now) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    // A StarCraft II event object's event and option are the object's, for all
    // its keys: set on the node, as its Event form sets them.
    const bool object = edit::Sc2EventObject(document, model, formEvent_.node) != nullptr;
    const auto commit = [&] {
        wem::NodeTree& tree = document.models[model].nodes;
        if (object && (formFields_.name != now->name || formFields_.option != now->option))
            session.Commit(edit::SetNodeProps(tree, formEvent_.node,
                                              edit::WithSc2Event(tree, formEvent_.node, formFields_.name,
                                                                 formFields_.option)));
        else if (formFields_.name != now->name || formFields_.option != now->option ||
                 formFields_.value != now->value || formFields_.extra != now->extra)
            session.Commit(edit::SetEventFields(document, model, clip, formEvent_, formFields_));
    };
    const wem::ProfileId profile = session.DrawnProfile();
    const bool starcraft = wem::IsStarCraft(profile);
    ImGui::TextDisabled("%.3f s", static_cast<double>(formEvent_.ms) / 1000.0);
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputText(T("curves.event.name"), &formFields_.name);
    if (ImGui::IsItemDeactivatedAfterEdit())
        commit();
    // StarCraft II's and Heroes' event names (S6.0).
    if (ui::GameNamePicker(ctx_.app, "eventname", formFields_.name, profile, edit::GameNameList::Events))
        commit();
    if (starcraft) {
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputText(T("curves.event.option"), &formFields_.option);
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit();
    }
    const auto number = [&](const char* key, u32& field) {
        int typed = static_cast<int>(field);
        ImGui::SetNextItemWidth(220.0f);
        if (ImGui::InputInt(key, &typed, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) && typed >= 0) {
            field = static_cast<u32>(typed);
            commit();
        }
    };
    number(T("curves.event.value"), formFields_.value);
    if (starcraft) {
        number(T("curves.event.extra"), formFields_.extra);
        // What the game is handed beside it, carried as the file had it.
        for (const wem::ClipEvent& firing : document.clips[clip].events)
            if (firing.node == formEvent_.node && edit::Milliseconds(firing.time) == formEvent_.ms) {
                const Matrix44f& m = firing.transform;
                ImGui::TextDisabled("%s  %.3f %.3f %.3f", T("curves.event.transform"),
                                    static_cast<double>(m.data[3][0]), static_cast<double>(m.data[3][1]),
                                    static_cast<double>(m.data[3][2]));
                break;
            }
    }
    ImGui::EndPopup();
}

edit::EventRef CurveWindow::EventOf(u32 mark) const {
    const auto [track, index] = markRefs_[mark];
    return {shown_[track].row.target.node, shown_[track].eventMs[index]};
}

bool CurveWindow::MarkSelected(const edit::EventRef& event) const {
    return std::find(eventSelection_.begin(), eventSelection_.end(), event) != eventSelection_.end();
}

void CurveWindow::SelectMark(u32 mark, bool ctrl, bool shift) {
    const edit::EventRef event = EventOf(mark);
    if (!ctrl && !shift)
        ClearSelection();
    const auto at = std::find(eventSelection_.begin(), eventSelection_.end(), event);
    if (at == eventSelection_.end())
        eventSelection_.push_back(event);
    else if (ctrl)
        eventSelection_.erase(at);
}

void CurveWindow::PruneSelection(const edit::EditSession& session) {
    if (gesture_ != Gesture::None)
        return;
    const u32 clip = session.Timeline().clip;
    std::erase_if(selection_, [&](const edit::CurveKeyRef& ref) {
        if (!edit::HasKey(session.Document(), clip, ref))
            return true;
        return std::none_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
            return shown.state == Shown::State::Keyed && shown.row.channel == ref.key.channel;
        });
    });
    std::erase_if(eventSelection_, [&](const edit::EventRef& event) {
        if (!edit::HasEvent(session.Document(), clip, event))
            return true;
        return std::none_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
            return shown.events && shown.state == Shown::State::Keyed && shown.row.target.node == event.node;
        });
    });
}

void CurveWindow::SelectAll(edit::EditSession& session) {
    (void)session;
    ClearSelection();
    for (const Shown& shown : shown_) {
        if (shown.events && shown.state == Shown::State::Keyed)
            for (const u32 ms : shown.eventMs)
                eventSelection_.push_back({shown.row.target.node, ms});
        if (shown.state != Shown::State::Keyed || shown.row.channel == edit::kNoChannel)
            continue;
        u8 mask = 0;
        for (u32 c = 0; c < shown.components; ++c)
            if (ComponentShown(shown, c))
                mask |= static_cast<u8>(1u << c);
        for (const u32 ms : shown.keyMs)
            selection_.push_back({{shown.row.channel, ms}, mask});
    }
}

void CurveWindow::SelectKeysOf(edit::EditSession& session, const wem::TrackTarget& target) {
    (void)session;
    // A row the graph does not show yet: done once it does.
    if (std::none_of(shown_.begin(), shown_.end(),
                     [&](const Shown& shown) { return edit::SameTarget(shown.row.target, target); })) {
        pending_ = Pending::SelectKeys;
        pendingTarget_ = target;
        return;
    }
    ClearSelection();
    for (const Shown& shown : shown_) {
        if (!edit::SameTarget(shown.row.target, target) || shown.state != Shown::State::Keyed)
            continue;
        for (const u32 ms : shown.events ? shown.eventMs : std::vector<u32>{})
            eventSelection_.push_back({shown.row.target.node, ms});
        u8 mask = 0;
        for (u32 c = 0; c < shown.components; ++c)
            mask |= static_cast<u8>(1u << c);
        for (const u32 ms : shown.keyMs)
            selection_.push_back({{shown.row.channel, ms}, mask});
    }
}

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

u32 CurveWindow::Snapped(const edit::EditSession& session, f32 ms, bool invert) const {
    const edit::TimelineState& timeline = session.Timeline();
    return tools::timeline::SnapMs(ms, edit::SnapStepMs(timeline), edit::SnapOn(timeline) != invert);
}

void CurveWindow::HandleResult(edit::EditSession& session, const CurveGraphResult& result) {
    EditService& editor = ctx_.app.Edit();
    if (result.seek)
        editor.SeekTimeline(Snapped(session, result.seekMs, ImGui::GetIO().KeyCtrl));
    const auto dotOf = [&](i32 index) -> const DotRef* {
        return index >= 0 && static_cast<usize>(index) < dotRefs_.size() ? &dotRefs_[static_cast<usize>(index)]
                                                                         : nullptr;
    };
    const auto markOf = [&](i32 index) {
        return index >= 0 && static_cast<usize>(index) < markRefs_.size() ? index : -1;
    };
    if (const DotRef* dot = dotOf(result.clickedDot))
        SelectDot(*dot, result.ctrl, result.shift);
    if (const i32 mark = markOf(result.clickedMark); mark >= 0)
        SelectMark(static_cast<u32>(mark), result.ctrl, result.shift);
    if (result.clickedEmpty && !result.ctrl)
        ClearSelection();
    if (result.marqueeEnded) {
        if (!result.ctrl)
            ClearSelection();
        if (result.marqueeLane0 >= 0) {
            const f32 m0 = std::min(result.marqueeMs0, result.marqueeMs1);
            const f32 m1 = std::max(result.marqueeMs0, result.marqueeMs1);
            for (usize m = 0; m < marks_.size(); ++m) {
                const i32 lane = static_cast<i32>(marks_[m].lane);
                if (!marks_[m].dimmed && marks_[m].ms >= m0 && marks_[m].ms <= m1 && lane >= result.marqueeLane0 &&
                    lane <= result.marqueeLane1 && !MarkSelected(EventOf(static_cast<u32>(m))))
                    eventSelection_.push_back(EventOf(static_cast<u32>(m)));
            }
        }
        const f32 m0 = std::min(result.marqueeMs0, result.marqueeMs1);
        const f32 m1 = std::max(result.marqueeMs0, result.marqueeMs1);
        const f32 v0 = std::min(result.marqueeValue0, result.marqueeValue1);
        const f32 v1 = std::max(result.marqueeValue0, result.marqueeValue1);
        for (usize d = 0; d < dots_.size(); ++d)
            if (!dots_[d].dimmed && dots_[d].ms >= m0 && dots_[d].ms <= m1 && dots_[d].value >= v0 &&
                dots_[d].value <= v1 && !DotSelected(dotRefs_[d]))
                SelectDot(dotRefs_[d], false, true);
    }
    if (const DotRef* dot = dotOf(result.doubleClickedDot)) {
        const Shown& shown = shown_[dot->track];
        keyProperties_.Open({shown.row.channel, shown.keyMs[dot->key]});
    }
    if (result.rightClicked) {
        if (const DotRef* dot = dotOf(result.rightClickedDot); dot && !DotSelected(*dot))
            SelectDot(*dot, false, false);
        if (const i32 mark = markOf(result.rightClickedMark); mark >= 0 && !MarkSelected(EventOf(static_cast<u32>(mark))))
            SelectMark(static_cast<u32>(mark), false, false);
        openMenu_ = true;
    }

    if (result.cancelled) {
        EndGesture(session, false);
        return;
    }
    if (result.handleBegan && result.handle >= 0 && static_cast<usize>(result.handle) < handleRefs_.size())
        BeginHandle(session, handleRefs_[static_cast<usize>(result.handle)]);
    if (gesture_ == Gesture::Handle && result.handleDragging)
        UpdateHandle(session, result);
    if (result.handleEnded && gesture_ == Gesture::Handle)
        EndGesture(session, true);

    if (result.add && result.addLane >= 0)
        BeginAddEvent(session, result);
    else if (result.add)
        BeginAdd(session, result);
    if (result.moveBegan) {
        // A press on a dot or a mark outside the selection moves it alone.
        if (const DotRef* dot = dotOf(result.moveDot); dot && !DotSelected(*dot))
            SelectDot(*dot, false, false);
        if (const i32 mark = markOf(result.moveMark); mark >= 0 && !MarkSelected(EventOf(static_cast<u32>(mark))))
            SelectMark(static_cast<u32>(mark), false, false);
        BeginMove(session, result.copy);
    }
    if ((gesture_ == Gesture::Move || gesture_ == Gesture::Add) && result.moving)
        UpdateMove(session, result);
    if (result.moveEnded && (gesture_ == Gesture::Move || gesture_ == Gesture::Add))
        EndGesture(session, true);
}

std::vector<u32> CurveWindow::TransformNodes(const edit::EditSession& session,
                                             std::span<const edit::CurveKeyRef> refs) const {
    std::vector<u32> nodes;
    const wem::AnimChannelTable& table = session.Document().models[session.ModelIndex()].animChannels;
    for (const edit::CurveKeyRef& ref : refs) {
        const wem::AnimChannel* channel = table.find(ref.key.channel);
        if (channel && IsTransform(channel->target) &&
            std::find(nodes.begin(), nodes.end(), channel->target.node) == nodes.end())
            nodes.push_back(channel->target.node);
    }
    return nodes;
}

void CurveWindow::BeginMove(edit::EditSession& session, bool copy) {
    if ((selection_.empty() && eventSelection_.empty()) || gesture_ != Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    // One ref per component: under Normalize each has its own scale (§4.8).
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    for (const edit::CurveKeyRef& ref : selection_) {
        const Shown* shown = nullptr;
        u32 track = 0;
        for (u32 t = 0; t < shown_.size(); ++t)
            if (shown_[t].row.channel == ref.key.channel && shown_[t].state == Shown::State::Keyed)
                shown = &shown_[(track = t)];
        if (!shown || !shown->refusal.empty())
            continue;
        Vector3f near{};
        for (usize k = 0; k < shown->keyMs.size(); ++k)
            if (shown->keyMs[k] == ref.key.ms && k < shown->keyEuler.size())
                near = shown->keyEuler[k];
        for (u32 c = 0; c < 4; ++c) {
            if (!(ref.components & (1u << c)))
                continue;
            dragRefs_.push_back({ref.key, static_cast<u8>(1u << c)});
            dragNear_.push_back(near);
            const curves::Normal normal = NormalOf(track, c);
            dragScale_.push_back(static_cast<f32>(1.0 / normal.scale));
        }
    }
    // The events whose lanes take them.
    dragEvents_.clear();
    for (const edit::EventRef& event : eventSelection_)
        if (std::any_of(shown_.begin(), shown_.end(), [&](const Shown& shown) {
                return shown.events && shown.state == Shown::State::Keyed && shown.refusal.empty() &&
                       shown.row.target.node == event.node;
            }))
            dragEvents_.push_back(event);
    dragLanded_ = dragEvents_;
    if (dragRefs_.empty() && dragEvents_.empty())
        return;
    drag_ = edit::BeginKeyDrag(document, model, clip, !dragRefs_.empty());
    dragCopy_ = copy;
    dragChanged_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    gesture_ = Gesture::Move;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::UpdateMove(edit::EditSession& session, const CurveGraphResult& result) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const u32 clip = timeline.clip;
    if (!edit::IsModelClip(document, model, clip))
        return;
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const std::vector<edit::KeyRef> keys = edit::KeysOf(dragRefs_);
    const f32 pxPerMs = static_cast<f32>((graph_.view.x1 - graph_.view.x0) /
                                         std::max(1e-6, graph_.view.t1 - graph_.view.t0));
    const bool add = gesture_ == Gesture::Add;
    const Tool tool = add ? Tool::Move : toolMode_;
    // An added key is pulled to its value, an added event along in time.
    const MoveMode mode = add ? (dragRefs_.empty() ? MoveMode::Time : MoveMode::Value) : moveMode_;

    i32 offset = 0;
    f32 value = 0.0f;
    f32 factor = 1.0f;
    if (tool == Tool::Move) {
        if (mode != MoveMode::Value && (!keys.empty() || !dragEvents_.empty())) {
            u32 earliest = ~0u;
            u32 latest = 0;
            for (const edit::KeyRef& key : keys) {
                earliest = std::min(earliest, key.ms);
                latest = std::max(latest, key.ms);
            }
            for (const edit::EventRef& event : dragEvents_) {
                earliest = std::min(earliest, event.ms);
                latest = std::max(latest, event.ms);
            }
            offset = tools::timeline::MoveOffsetMs(result.moveMs, edit::SnapStepMs(timeline),
                                                   edit::SnapOn(timeline) != result.invertSnap, earliest, latest,
                                                   duration, earliest);
        }
        if (mode != MoveMode::Time)
            value = result.moveValue;
    } else {
        factor = 1.0f + result.moveMs * pxPerMs / kScalePx;
        if (tool == Tool::ScaleTime)
            factor = std::max(0.0f, factor);
    }
    if (offset == dragOffset_ && value == dragValue_ && factor == dragFactor_)
        return;
    dragOffset_ = offset;
    dragValue_ = value;
    dragFactor_ = factor;
    dragChanged_ = offset != 0 || value != 0.0f || factor != 1.0f || add;

    // Each frame writes over the press's state (ANIM §5.4).
    if (add)
        document.clips[drag_.clip] = drag_.base;
    else
        edit::ResetKeyDrag(document, model, drag_);
    if (tool == Tool::ScaleTime) {
        edit::ScaleKeyTimes(document, model, clip, keys, static_cast<i32>(timeline.ms), factor);
    } else if (tool == Tool::ScaleValues) {
        edit::ScaleKeyValues(document, model, clip, dragRefs_, factor);
    } else {
        if (offset != 0 || dragCopy_)
            edit::ShiftKeys(document, model, clip, keys, offset, dragCopy_);
        if (value != 0.0f) {
            // The keys where the shift put them, each component by its own
            // scale's worth of the pointer's travel.
            std::vector<edit::CurveKeyRef> moved = dragRefs_;
            for (edit::CurveKeyRef& ref : moved)
                ref.key.ms = static_cast<u32>(static_cast<i64>(ref.key.ms) + offset);
            std::vector<f32> deltas(moved.size());
            for (usize r = 0; r < moved.size(); ++r)
                deltas[r] = value * dragScale_[r];
            edit::OffsetKeyValues(document, model, clip, moved, deltas, dragNear_);
        }
    }
    // The events along in time; a value moves none of them.
    if (tool == Tool::ScaleTime)
        dragLanded_ = edit::ScaleEventTimes(document, clip, dragEvents_, static_cast<i32>(timeline.ms), factor);
    else if (tool == Tool::Move && (offset != 0 || dragCopy_))
        dragLanded_ = edit::ShiftEvents(document, clip, dragEvents_, offset, dragCopy_);
    else
        dragLanded_ = dragEvents_;
    session.MarkWritten();
}

void CurveWindow::BeginHandle(edit::EditSession& session, const HandleRef& handle) {
    if (gesture_ != Gesture::None || handle.track >= shown_.size())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const Shown& shown = shown_[handle.track];
    const edit::KeyRef key{shown.row.channel, shown.keyMs[handle.key]};
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    drag_ = edit::BeginKeyDrag(document, model, clip);
    // The first edit detaches the animation (ANIM §1.5): the spans are read
    // after it, as the write will see them.
    const std::optional<edit::KeyView> view = edit::ReadKey(document, model, clip, key);
    const wem::SubTrack* track = edit::FindSubTrack(document.clips[clip], key.channel);
    if (!view || !track || view->in.size() != view->value.size()) {
        edit::CancelKeyDrag(document, model, drag_);
        return;
    }
    const std::vector<u32> times = edit::KeyTimes(document, clip, key.channel);
    const auto at = std::find(times.begin(), times.end(), key.ms);
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const f32 wrap = times.empty() ? 1.0f : static_cast<f32>(duration - times.back() + times.front()) / 1000.0f;
    f32 before = wrap;
    f32 after = wrap;
    if (at != times.end()) {
        if (at != times.begin())
            before = static_cast<f32>(*at - *(at - 1)) / 1000.0f;
        if (at + 1 != times.end())
            after = static_cast<f32>(*(at + 1) - *at) / 1000.0f;
    }
    dragSpanIn_ = before > 0.0f ? before : after;
    dragSpanOut_ = after > 0.0f ? after : before;
    dragHandle_ = handle;
    dragInterp_ = track->interp;
    dragValueAt_ = Floats(shown.row.type, view->value.data())[handle.component];
    dragIn_ = Floats(shown.row.type, view->in.data())[handle.component];
    dragOut_ = Floats(shown.row.type, view->out.data())[handle.component];
    dragRefs_ = {{key, static_cast<u8>(1u << handle.component)}};
    dragChanged_ = false;
    gesture_ = Gesture::Handle;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::UpdateHandle(edit::EditSession& session, const CurveGraphResult& result) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const curves::Normal normal = NormalOf(dragHandle_.track, dragHandle_.component);
    const f32 h = static_cast<f32>(curves::FromNormal(normal, result.handleValue));
    const edit::HandleSide side = dragHandle_.side;
    const bool out = side == edit::HandleSide::Out;
    const f32 moved = edit::TangentFromHandle(dragInterp_, side, dragValueAt_, h);
    // Unified by default: the other side takes the same slope; Shift at the
    // press breaks them (§5.4).
    const f32 other = result.broken ? (out ? dragIn_ : dragOut_)
                                    : edit::MirroredTangent(dragInterp_, side, dragValueAt_, moved,
                                                            out ? dragSpanOut_ : dragSpanIn_,
                                                            out ? dragSpanIn_ : dragSpanOut_);
    edit::ResetKeyDrag(document, model, drag_);
    edit::WriteKeyComponentTangents(document, model, clip, dragRefs_.front().key, dragHandle_.component,
                                    out ? other : moved, out ? moved : other);
    dragChanged_ = true;
    session.MarkWritten();
}

void CurveWindow::BeginAdd(edit::EditSession& session, const CurveGraphResult& result) {
    if (gesture_ != Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, clip) || ctx_.app.Edit().TimelinePlaying())
        return;
    // Which track and component was clicked: a curve, or a rest line.
    u32 track = ~0u;
    u32 component = 0;
    if (result.addLine >= 0 && static_cast<usize>(result.addLine) < lineRefs_.size()) {
        track = lineRefs_[static_cast<usize>(result.addLine)].first;
        component = lineRefs_[static_cast<usize>(result.addLine)].second;
    } else if (result.addRest >= 0 && static_cast<usize>(result.addRest) < restRefs_.size()) {
        track = restRefs_[static_cast<usize>(result.addRest)].first;
        component = restRefs_[static_cast<usize>(result.addRest)].second;
    }
    if (track >= shown_.size() || !shown_[track].refusal.empty())
        return;
    const Shown& shown = shown_[track];
    const u32 duration = edit::ClipMs(document.clips[clip]);
    const u32 ms = std::min(Snapped(session, result.addMs, ImGui::GetIO().KeyCtrl), duration);
    const edit::TrackRow row = shown.row;

    // The value on the curve there, which the key keeps (§5.5), or the rest.
    const wem::AnimChannel* channel =
        row.channel != edit::kNoChannel ? document.models[model].animChannels.find(row.channel) : nullptr;
    std::vector<u8> value = channel ? edit::RestValue(document, model, *channel) : edit::RestValue(document, model, row);
    const std::vector<u8> rest = value;
    const wem::SubTrack* sub = channel ? edit::FindSubTrack(document.clips[clip], channel->id) : nullptr;
    const bool onCurve = shown.state == Shown::State::Keyed && sub;
    if (onCurve) {
        const i32 at[] = {static_cast<i32>(ms)};
        value = edit::SampleSubTrackBatch(document.clips[clip], *sub, row.type, at, rest,
                                          edit::HeldByRenderer(document, model, *channel), /*holdEnd=*/true);
    }
    Vector3f near{};
    if (shown.rotation && value.size() == sizeof(Quaternion)) {
        near = edit::EulerOf(QuatAt(value.data())) * kRadToDeg;
        // Nearest the curve as drawn, so the pulled angle is the one seen. All
        // three components are read at one index, so the shortest bounds it.
        usize length = shown.points[0].size();
        for (u32 c = 1; c < 3; ++c)
            length = std::min(length, shown.points[c].size());
        for (usize i = 0; i < length; ++i) {
            if (static_cast<u32>(shown.points[0][i].x) < ms)
                continue;
            near = edit::UnwrapEuler(Vector3f{shown.points[0][i].y, shown.points[1][i].y, shown.points[2][i].y},
                                     QuatAt(value.data()));
            break;
        }
    }

    // Every clip the write may touch, before it (§7.2), and the added key as
    // the base a drag after it writes over.
    drag_ = {};
    drag_.before = edit::CaptureClips(document, model, edit::ClipsForTrack(document, model, clip, row.target, row.type));
    edit::WriteTrackKey(document, model, clip, row.target, row.type, ms, value, rest, onCurve,
                        session.Timeline().container);
    drag_.clip = clip;
    drag_.base = document.clips[clip];
    const wem::AnimChannel* made = edit::FindChannel(document.models[model], row.target);
    if (!made) {
        edit::Undo(document, edit::DiffClips(document, model, drag_.before), model);
        return;
    }
    selection_ = {{{made->id, ms}, static_cast<u8>(1u << component)}};
    selectionClip_ = clip;
    dragRefs_ = selection_;
    dragNear_ = {near};
    dragScale_ = {static_cast<f32>(1.0 / NormalOf(track, component).scale)};
    dragCopy_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    dragChanged_ = true;
    gesture_ = Gesture::Add;
    const std::vector<u32> nodes = TransformNodes(session, dragRefs_);
    dragTransform_ = !nodes.empty();
    session.MarkWritten();
}

void CurveWindow::BeginAddEvent(edit::EditSession& session, const CurveGraphResult& result) {
    if (gesture_ != Gesture::None || result.addLane < 0 || static_cast<usize>(result.addLane) >= laneTracks_.size())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, model, clip) || ctx_.app.Edit().TimelinePlaying())
        return;
    const Shown& shown = shown_[laneTracks_[static_cast<usize>(result.addLane)]];
    if (!shown.refusal.empty())
        return;
    const u32 ms = std::min(Snapped(session, result.addMs, ImGui::GetIO().KeyCtrl), edit::ClipMs(document.clips[clip]));
    const edit::EventRef event{shown.row.target.node, ms};
    ClearSelection();
    selectionClip_ = clip;
    eventSelection_ = {event};
    if (edit::HasEvent(document, clip, event))
        return;
    // The event added, and the clip with it the base a drag writes over; the
    // entry is the release's diff.
    drag_ = {};
    drag_.clip = clip;
    drag_.before = edit::CaptureClips(document, model, {clip});
    edit::AddEvent(document, model, clip, event.node, event.ms);
    drag_.base = document.clips[clip];
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    dragEvents_ = eventSelection_;
    dragLanded_ = dragEvents_;
    dragCopy_ = false;
    dragOffset_ = 0;
    dragValue_ = 0.0f;
    dragFactor_ = 1.0f;
    dragChanged_ = true;
    dragTransform_ = false;
    gesture_ = Gesture::Add;
    session.MarkWritten();
}

void CurveWindow::EndGesture(edit::EditSession& session, bool keep) {
    if (gesture_ == Gesture::None)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const Gesture gesture = gesture_;
    gesture_ = Gesture::None;
    if (keep && dragChanged_) {
        edit::AnimEdit edit = edit::DiffClips(document, model, drag_.before);
        std::vector<edit::KeyMove> moves;
        if (gesture == Gesture::Move && toolMode_ == Tool::Move && dragOffset_ != 0)
            moves = edit::MovesOf(edit::KeysOf(dragRefs_), dragOffset_);
        else if (gesture == Gesture::Move && toolMode_ == Tool::ScaleTime) {
            // The moves the scale made, for the selection to follow.
            const edit::TimelineState& timeline = session.Timeline();
            for (const edit::KeyRef& key : edit::KeysOf(dragRefs_)) {
                const f64 scaled = static_cast<f64>(timeline.ms) +
                                   (static_cast<f64>(key.ms) - timeline.ms) * static_cast<f64>(dragFactor_);
                const u32 duration = edit::ClipMs(document.clips[drag_.clip]);
                moves.push_back({key.channel, key.ms,
                                 static_cast<u32>(std::clamp<i64>(std::llround(scaled), 0, duration))});
            }
        }
        if (!edit.empty())
            edit.moved = moves;
        session.Commit(std::move(edit));
        if (!moves.empty() && !dragCopy_)
            edit::FollowMoves(selection_, moves, true);
        if (!dragCopy_ && !dragEvents_.empty())
            eventSelection_ = dragLanded_;
    } else {
        // Everything since the press put back, the added key and its hold
        // keys included.
        edit::Undo(document, edit::DiffClips(document, model, drag_.before), model);
        if (gesture == Gesture::Add)
            ClearSelection();
    }
    session.MarkWritten();
    drag_ = {};
    dragRefs_.clear();
    dragNear_.clear();
    dragScale_.clear();
    dragEvents_.clear();
    dragLanded_.clear();
    dragTransform_ = false;
}

void CurveWindow::EraseSelected(edit::EditSession& session) {
    if (gesture_ != Gesture::None || (selection_.empty() && eventSelection_.empty()) ||
        ctx_.app.Edit().TimelinePlaying())
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    // Whole keys: a key is atomic (§5.6).
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);
    if (eventSelection_.empty()) {
        session.Commit(edit::EraseKeys(document, model, clip, keys));
    } else if (keys.empty()) {
        session.Commit(edit::EraseEvents(document, model, clip, eventSelection_));
    } else {
        // Both as one entry. The keys' erase can key the other animations
        // (CURVE §7.2), so every clip of the model is captured.
        const edit::TimelineClips all = edit::ListTimelineClips(document, model);
        std::vector<u32> clips = all.animations;
        clips.insert(clips.end(), all.globalLoops.begin(), all.globalLoops.end());
        const edit::AnimCapture capture = edit::CaptureClips(document, model, clips);
        edit::EraseKeys(document, model, clip, keys);
        edit::RemoveEvents(document, clip, eventSelection_);
        session.Commit(edit::DiffClips(document, model, capture));
    }
    ClearSelection();
}

// ---- The key bar (§5.8) ---------------------------------------------------------------------

void CurveWindow::BeginField(edit::EditSession& session) {
    if (field_)
        return;
    field_ = true;
    fieldCapture_ = edit::CaptureClips(session.Document(), session.ModelIndex(), {session.Timeline().clip});
}

void CurveWindow::EndField(edit::EditSession& session) {
    if (!field_)
        return;
    field_ = false;
    session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), fieldCapture_));
    fieldCapture_ = {};
}

void CurveWindow::BuildKeyBar(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    const u32 clip = timeline.clip;
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);
    const usize total = keys.size() + eventSelection_.size();
    ImGui::AlignTextToFramePadding();
    if (total == 0 || !edit::IsModelClip(document, model, clip)) {
        ImGui::TextDisabled(" ");
        return;
    }
    // Whether every selected key is a visibility's: those take one value together.
    const auto visibility = [&](const edit::KeyRef& one) {
        const wem::AnimChannel* entry = document.models[model].animChannels.find(one.channel);
        return entry && entry->valueType == wem::geom::AttrType::F32 &&
               entry->target.channel == wem::Channel::Visibility;
    };
    // And every key of ONE layer's texture track: one set to pick from.
    const auto texture = [&](const edit::KeyRef& one) {
        const wem::AnimChannel* entry = document.models[model].animChannels.find(one.channel);
        return entry && one.channel == keys.front().channel && edit::IsTextureTrack(entry->target, entry->valueType);
    };
    if (total > 1) {
        ImGui::TextDisabled(T("curves.keys_selected"), static_cast<int>(total));
        const bool visibilities = std::all_of(keys.begin(), keys.end(), visibility);
        if (eventSelection_.empty() && (visibilities || std::all_of(keys.begin(), keys.end(), texture))) {
            ImGui::SameLine();
            ImGui::BeginDisabled(ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None);
            if (visibilities)
                BuildVisibilityField(session, keys);
            else
                BuildTextureField(session, keys);
            ImGui::EndDisabled();
        }
        return;
    }
    if (keys.empty()) {
        BuildEventBar(session);
        return;
    }
    const edit::KeyRef key = keys.front();
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key.channel);
    const std::optional<edit::KeyView> view = edit::ReadKey(document, model, clip, key);
    if (!channel || !view)
        return;
    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
    const bool locked = ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None;
    if (tool_) {
        ImGui::TextUnformatted((track_ui::OwnerName(session, row.target) + " · " + track_ui::TrackName(row)).c_str());
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(locked);

    // The time: a move of this key, snapped as a typed time is.
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    f32 seconds = static_cast<f32>(key.ms) / 1000.0f;
    if (ImGui::InputFloat("##keytime", &seconds, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 duration = edit::ClipMs(document.clips[clip]);
        const u32 to = std::min(Snapped(session, seconds * 1000.0f, false), duration);
        if (to != key.ms) {
            const edit::AnimEdit edit =
                edit::MoveKeys(document, model, clip, std::span<const edit::KeyRef>(&key, 1),
                               static_cast<i32>(to) - static_cast<i32>(key.ms), false);
            const std::vector<edit::KeyMove> moves = edit.moved;
            if (session.Commit(edit))
                edit::FollowMoves(selection_, moves, true);
        }
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("key.time"));

    // The value, in the curve's unit: a field of the track's own kind.
    ImGui::SameLine();
    if (eulerKey_ != key) {
        euler_ = {};
        eulerKey_ = key;
    }
    if (visibility(key)) {
        BuildVisibilityField(session, keys);
    } else if (texture(key)) {
        BuildTextureField(session, keys);
    } else {
        std::vector<u8> value = view->value;
        const u32 components = edit::CurveComponents(view->type);
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x,
                                         ImGui::GetFontSize() * (components > 1 ? 13.0f : 5.0f)));
        const bool changed = track_ui::ValueField("##keyvalue", row, value, euler_);
        if (ImGui::IsItemActivated())
            BeginField(session);
        if (changed && edit::WriteKeyValue(document, model, clip, key, value))
            session.MarkWritten();
        if (ImGui::IsItemDeactivated())
            EndField(session);
    }

    // TCB's three numbers.
    if (view->controller == edit::Controller::Tcb) {
        f32 tcb[3] = {view->tcb.x, view->tcb.y, view->tcb.z};
        const char* names[3] = {"key.tension", "key.continuity", "key.bias"};
        for (i32 i = 0; i < 3; ++i) {
            Flow(ImGui::GetFontSize() * 3.0f);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
            ImGui::PushID(i);
            const bool moved = ImGui::DragFloat("##tcb", &tcb[i], 0.01f, -1.0f, 1.0f, "%.2f");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T(names[i]));
            if (ImGui::IsItemActivated())
                BeginField(session);
            if (moved && edit::WriteKeyTcb(document, model, clip, key, Vector3f{tcb[0], tcb[1], tcb[2]}))
                session.MarkWritten();
            if (ImGui::IsItemDeactivated())
                EndField(session);
            ImGui::PopID();
        }
    }

    // The track's controller, and Key Properties.
    Flow(track_ui::ControllerComboWidth());
    ImGui::SetNextItemWidth(track_ui::ControllerComboWidth());
    track_ui::ControllerCombo("##keycontroller", session, row, noneConfirm_);
    Flow(ImGui::GetFrameHeight());
    if (track_ui::ToolButton("##curvekeyprops", ui::Icon::KeyProperties, false, T("curves.key_properties")))
        keyProperties_.Open(key);
    ImGui::EndDisabled();
}

void CurveWindow::BuildVisibilityField(edit::EditSession& session, std::span<const edit::KeyRef> keys) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const std::optional<edit::KeyView> first = edit::ReadKey(document, model, clip, keys.front());
    if (!first || first->value.size() != sizeof(f32))
        return;
    f32 value = 0.0f;
    std::memcpy(&value, first->value.data(), sizeof(value));
    // Each control is a field of its own: one entry per gesture.
    const auto field = [&](bool changed) {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("track.visibility"));
        if (ImGui::IsItemActivated())
            BeginField(session);
        if (changed) {
            const std::span<const u8> bytes(reinterpret_cast<const u8*>(&value), sizeof(value));
            bool wrote = false;
            for (const edit::KeyRef& key : keys)
                wrote = edit::WriteKeyValue(document, model, clip, key, bytes) || wrote;
            if (wrote)
                session.MarkWritten();
        }
        if (ImGui::IsItemDeactivated())
            EndField(session);
    };
    bool visible = value > 0.0f;
    const bool toggled = ImGui::Checkbox("##keyvisible", &visible);
    if (toggled)
        value = visible ? 1.0f : 0.0f;
    field(toggled);
    // The number, for a fade: the write holds it to [0, 1], as the field does.
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
    field(ImGui::DragFloat("##keyvalue", &value, 0.01f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp));
}

void CurveWindow::BuildTextureField(edit::EditSession& session, std::span<const edit::KeyRef> keys) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::AnimChannel* channel = document.models[model].animChannels.find(keys.front().channel);
    const std::optional<edit::KeyView> first = edit::ReadKey(document, model, clip, keys.front());
    if (!channel || !first)
        return;
    std::vector<u8> value = first->value;
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 14.0f));
    if (!track_ui::TextureField("##keytexture", session, edit::RowOfChannel(document, model, *channel), value))
        return;
    // A pick is the whole gesture: one entry, there and then.
    BeginField(session);
    bool wrote = false;
    for (const edit::KeyRef& key : keys)
        wrote = edit::WriteKeyValue(document, model, clip, key, value) || wrote;
    if (wrote)
        session.MarkWritten();
    EndField(session);
}

void CurveWindow::BuildEventBar(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const edit::EventRef event = eventSelection_.front();
    const std::optional<edit::TrackRow> row = edit::EventTrack(document, model, event.node);
    if (!row)
        return;
    if (tool_) {
        ImGui::TextUnformatted((track_ui::OwnerName(session, row->target) + " · " + track_ui::TrackName(*row)).c_str());
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(ctx_.app.Edit().TimelinePlaying() || gesture_ != Gesture::None);
    // The time, as a key's: the one thing an event has to edit.
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    f32 seconds = static_cast<f32>(event.ms) / 1000.0f;
    if (ImGui::InputFloat("##eventtime", &seconds, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 to = std::min(Snapped(session, seconds * 1000.0f, false), edit::ClipMs(document.clips[clip]));
        if (to != event.ms &&
            session.Commit(edit::MoveEvents(document, model, clip, std::span<const edit::EventRef>(&event, 1),
                                            static_cast<i32>(to) - static_cast<i32>(event.ms))))
            eventSelection_ = {{event.node, to}};
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("key.time"));
    ImGui::EndDisabled();
    // Its name, which is what the game reads: the event object's code.
    for (const wem::ClipEvent& e : document.clips[clip].events) {
        if (e.node != event.node || edit::Milliseconds(e.time) != event.ms)
            continue;
        ImGui::SameLine();
        ImGui::TextDisabled("%s", e.name.c_str());
        break;
    }
}

// ---- The context menu (§5.2) ---------------------------------------------------------------

void CurveWindow::BuildContextMenu(edit::EditSession& session) {
    if (openMenu_) {
        ImGui::OpenPopup("##curvemenu");
        openMenu_ = false;
    }
    if (!ImGui::BeginPopup("##curvemenu"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    const std::vector<edit::KeyRef> keys = edit::KeysOf(selection_);

    char label[128];
    const usize total = keys.size() + eventSelection_.size();
    std::snprintf(label, sizeof(label), "%s (%d)", T("curves.delete_keys"), static_cast<int>(total));
    if (ImGui::MenuItem(label, hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false, total > 0 && !playing))
        EraseSelected(session);
    if (ImGui::MenuItem(T("curves.key_properties"), nullptr, false, !keys.empty()))
        keyProperties_.Open(keys.front());
    ImGui::Separator();
    using hotkeys::Hotkey;
    if (ImGui::MenuItem(T("curves.smooth"), hotkeys::Label(Hotkey::CurveSmooth).c_str(), false,
                        !keys.empty() && !playing))
        RunTangents(session, Tangents::Smooth);
    if (ImGui::MenuItem(T("curves.flat"), hotkeys::Label(Hotkey::CurveFlat).c_str(), false, !keys.empty() && !playing))
        RunTangents(session, Tangents::Flat);
    if (ImGui::MenuItem(T("curves.linear"), hotkeys::Label(Hotkey::CurveLinear).c_str(), false,
                        !keys.empty() && !playing))
        RunTangents(session, Tangents::Linear);
    // The controller of each track the selection keys, or of the one track a
    // track window shows; a pick applies in every animation (§6).
    std::vector<edit::TrackRow> rows;
    for (const Shown& shown : shown_) {
        const bool selected = std::any_of(keys.begin(), keys.end(), [&](const edit::KeyRef& key) {
            return key.channel == shown.row.channel;
        });
        if (!shown.events && (selected || (!tool_ && shown_.size() == 1)))
            rows.push_back(shown.row);
    }
    if (ImGui::BeginMenu(T("timeline.controller"), !rows.empty() && !playing)) {
        ImGui::TextDisabled("%s", T("ctrl.applies_everywhere"));
        for (const edit::TrackRow& row : rows) {
            const bool many = rows.size() > 1;
            const std::string name =
                track_ui::OwnerName(session, row.target) + " · " + track_ui::TrackName(row) + "##ctl" +
                std::to_string(row.channel);
            if (many && !ImGui::BeginMenu(name.c_str()))
                continue;
            const wem::AnimChannel* found = edit::FindChannel(document.models[model], row.target);
            const edit::Controller current =
                found ? edit::ControllerOf(document, model, *found) : edit::Controller::None;
            for (const edit::Controller controller : kControllers) {
                const char* refused = track_ui::ControllerRefusalKey(controller, row.target, row.type,
                                                                     wem::GameOf(document.defaultProfile));
                if (ImGui::MenuItem(T(track_ui::ControllerNameKey(controller)), nullptr, controller == current,
                                    refused == nullptr) &&
                    controller != current) {
                    if (controller == edit::Controller::None && found) {
                        noneConfirm_.channel = found->id;
                        noneConfirm_.effect = edit::PreviewNone(document, model, found->id);
                        noneConfirm_.name = track_ui::TrackName(row);
                    } else if (current == edit::Controller::None) {
                        session.Commit(edit::AnimateTrack(document, model, clip, row.target, row.type, controller));
                    } else if (found) {
                        session.Commit(edit::SetController(document, model, found->id, controller));
                    }
                }
                if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", T(refused));
            }
            if (many)
                ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    // Set Default Value (§7.3) for the one track: several are the tree's.
    const std::string refused =
        rows.size() == 1 ? track_ui::DefaultRefusal(session, rows.front()) : std::string();
    if (ImGui::MenuItem(T("curves.default_value"), nullptr, false, rows.size() == 1 && refused.empty() && !playing))
        track_ui::OpenDefaultValue(session, defaultValue_, rows);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", refused.empty() ? T("curves.default_value.tip") : refused.c_str());
    // Delete All Keys (§5.6), of the one track as well: it asks where first.
    bool keyed = false;
    if (rows.size() == 1) {
        const wem::TrackTarget target[] = {rows.front().target};
        keyed = edit::PreviewClearTracks(document, model, edit::ListTimelineClips(document, model).all(), target)
                    .keys != 0;
    }
    if (ImGui::MenuItem(T("curves.delete_all_keys"), nullptr, false, keyed && !playing))
        track_ui::OpenClearKeys(clearKeys_, rows);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("curves.delete_all_keys.tip"));
    ImGui::Separator();
    if (ImGui::MenuItem(T("curves.frame"), hotkeys::Label(hotkeys::Hotkey::FrameWindow).c_str()))
        Frame(session);
    ImGui::EndPopup();
}

} // namespace whiteout::flakes
