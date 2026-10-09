#include "ui/animation_timeline.h"
#include "ui/hotkeys.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "imgui_ribbon.h"
#include "imgui_timeline.h"
#include "localization.h"
#include "ui/animation_manager.h"
#include "ui/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

/// The snap steps the combo offers (§6.2), in seconds, with their labels.
struct SnapChoice {
    f32 seconds;
    const char* label;
};
constexpr std::array<SnapChoice, 5> kSnapChoices = {{
    {0.001f, "0.001 s"},
    {0.01f, "0.01 s"},
    {1.0f / 30.0f, "1/30 s"},
    {0.05f, "0.05 s"},
    {0.1f, "0.1 s"},
}};

constexpr edit::TimeScale kScales[] = {edit::TimeScale::Milliseconds, edit::TimeScale::Fps30,
                                       edit::TimeScale::Fps50, edit::TimeScale::Fps60};

/// @p scale as the list names it, or @p brief as the closed combo does.
std::string ScaleName(edit::TimeScale scale, bool brief = false) {
    const u32 fps = edit::FramesPerSecond(scale);
    if (fps == 0)
        return i18n::tr(brief ? "timeline.scale.ms.short" : "timeline.scale.ms");
    char text[32];
    std::snprintf(text, sizeof(text), i18n::tr("timeline.scale.fps"), fps);
    return text;
}

/// @p ms as a frame at @p fps: whole when it is the millisecond that frame
/// lands on, as 33 is 1/30 s.
f64 FrameOf(u32 ms, u32 fps) {
    const f64 exact = static_cast<f64>(ms) * fps / 1000.0;
    const f64 whole = std::round(exact);
    return std::llround(whole * 1000.0 / fps) == static_cast<i64>(ms) ? whole : exact;
}

/// @p ms as the timeline shows it: seconds, or a frame in a frame scale.
std::string TimeText(u32 ms, u32 fps) {
    char text[32];
    if (fps == 0) {
        std::snprintf(text, sizeof(text), "%.3f", static_cast<double>(ms) / 1000.0);
    } else {
        const f64 frame = FrameOf(ms, fps);
        std::snprintf(text, sizeof(text), frame == std::round(frame) ? "%.0f" : "%.2f", frame);
    }
    return text;
}

ImU32 Colour(const ui::Rgba& c, f32 alpha = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a * alpha));
}

/// A square button wearing a ribbon glyph, the transport's shape: one frame
/// high, lit while @p active, and named by its tooltip.
bool IconButton(const char* id, ui::Icon icon, const char* tipKey, hotkeys::Hotkey hotkey, bool enabled = true,
                bool active = false) {
    const f32 h = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::EndDisabled();
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (enabled && (active || hovered || held))
        dl->AddRectFilled(p0, p1,
                          ImGui::GetColorU32(held || active ? ImGuiCol_ButtonActive
                                                            : ImGuiCol_ButtonHovered),
                          ImGui::GetStyle().FrameRounding);
    const ImU32 ink = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ui::DrawIcon(dl, icon, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), h * 0.95f, ink);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(i18n::tr(tipKey), hotkey).c_str());
    return pressed && enabled;
}

/// One of the T, R and S toggles: a small button in its kind's colour while on.
bool KindToggle(const char* labelKey, const char* tipKey, const ui::Rgba& colour, bool on) {
    ImGui::PushStyleColor(ImGuiCol_Button, on ? Colour(colour, 0.75f) : ImGui::GetColorU32(ImGuiCol_Button));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Colour(colour, on ? 0.9f : 0.45f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Colour(colour));
    char label[32];
    std::snprintf(label, sizeof(label), "%s##%s", i18n::tr(labelKey), labelKey);
    const bool pressed = ImGui::Button(label, ImVec2(ImGui::GetFrameHeight(), 0.0f));
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(tipKey));
    return pressed;
}

const char* ChannelKey(u8 kind) {
    switch (kind) {
    case edit::kTrsRotation:
        return "timeline.channel.rotation";
    case edit::kTrsScale:
        return "timeline.channel.scale";
    default:
        return "timeline.channel.translation";
    }
}

std::string NodeName(const wem::NodeTree* tree, u32 node) {
    if (!tree || node >= tree->size())
        return {};
    const wem::Node& self = tree->nodes[node];
    return self.name.empty() ? wem::ToString(self.kind) : self.name;
}

constexpr edit::Controller kControllers[] = {edit::Controller::None,    edit::Controller::Step,
                                             edit::Controller::Linear,  edit::Controller::Hermite,
                                             edit::Controller::Tcb,     edit::Controller::Bezier};

/// "Bone_Head · Rotation": one key of a column, as the menus name it.
std::string KeyLabel(const wem::Document& document, u32 model, const wem::NodeTree* tree, const edit::KeyRef& key) {
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key.channel);
    if (!channel)
        return {};
    return NodeName(tree, channel->target.node) + " · " + i18n::tr(ChannelKey(edit::TrsBit(*channel)));
}

} // namespace

AnimationTimeline::AnimationTimeline(UiContext& ctx, AnimationManager& manager, KeyProperties& keyProperties)
    : ctx_(ctx), manager_(manager), keyProperties_(keyProperties) {}

void AnimationTimeline::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations || !session) {
        // A move the workspace was left in the middle of never happened.
        if (keyMoving_ && session)
            EndKeyMove(*session, false);
        columns_.clear();
        return;
    }

    // From the rail to the right panel, above the work area's bottom: the
    // rectangle `ViewportRect` leaves under the view (§6.1).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width = std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    // The strip packs its rows edge to edge; a popup it opens is laid out as
    // any other is.
    popupPadding_ = ImGui::GetStyle().WindowPadding;
    popupSpacing_ = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    if (ImGui::Begin("##animationtimeline", nullptr, kFlags))
        BuildBody(*session, width);
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void AnimationTimeline::BuildBody(edit::EditSession& session, f32 width) {
    const ui::TimelineRows rows = ui::TimelineRowHeights();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    if (!edit::IsModelClip(document, model, timeline.clip)) {
        columns_.clear();
        BuildEmpty(width, rows.slider + rows.ruler + rows.keys);
        BuildControls(session);
        return;
    }
    const wem::Clip& clip = document.clips[timeline.clip];
    const u32 duration = edit::ClipMs(clip);
    EditService& editor = ctx_.app.Edit();

    // ---- The time slider ----
    const u32 fps = edit::FramesPerSecond(timeline.scale);
    char label[64];
    if (fps != 0)
        std::snprintf(label, sizeof(label), "%s / %s", TimeText(timeline.ms, fps).c_str(),
                      TimeText(duration, fps).c_str());
    else
        std::snprintf(label, sizeof(label), i18n::tr("timeline.slider"),
                      static_cast<double>(timeline.ms) / 1000.0, static_cast<double>(duration) / 1000.0);
    const tools::TimeSliderResult slider =
        tools::TimeSlider("##timeslider", timeline.ms, duration, label, ImVec2(width, rows.slider));
    if (slider.step != 0)
        Step(slider.step);
    else if (slider.seek)
        editor.SeekTimeline(Snapped(session, slider.ms));

    // ---- The track bar ----
    FollowNodeSelection(session);
    if (keyMoving_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        tools::ResetTrackBar();
        EndKeyMove(session, false);
    }
    const wem::NodeTree* tree = session.Nodes();
    const std::vector<u32>& nodes = session.Selection().Nodes();
    columns_ = edit::BuildTrackColumns(document, model, timeline.clip, nodes, timeline.filter);
    // What reads as selected: the selection, or, while it moves, where it is.
    std::vector<u32> selectedMs;
    for (const edit::KeyRef& key : keyMoving_ ? keyMoveKeys_ : timeline.keys)
        selectedMs.push_back(keyMoving_ ? static_cast<u32>(std::max<i64>(0, static_cast<i64>(key.ms) + keyMoveOffset_))
                                        : key.ms);
    std::sort(selectedMs.begin(), selectedMs.end());
    std::vector<tools::TimelineColumn> marks;
    marks.reserve(columns_.size());
    for (const edit::TrackColumn& column : columns_)
        marks.push_back({column.ms, column.kinds,
                         std::binary_search(selectedMs.begin(), selectedMs.end(), column.ms),
                         keyMoving_ && std::binary_search(overwritten_.begin(), overwritten_.end(), column.ms)});

    std::string note;
    const std::vector<edit::GlobalLoopNote> notes =
        edit::GlobalLoopNotes(document, model, timeline.clip, nodes, timeline.filter);
    if (!notes.empty()) {
        const edit::GlobalLoopNote& first = notes.front();
        const wem::Clip& loop = document.clips[first.loop];
        const std::string what = NodeName(tree, first.node) + " " + i18n::tr(ChannelKey(first.kind));
        char line[256];
        std::snprintf(line, sizeof(line), i18n::tr("timeline.on_global"), what.c_str(),
                      loop.name.c_str(), static_cast<double>(loop.duration));
        note = line;
        if (notes.size() > 1)
            note += " (+" + std::to_string(notes.size() - 1) + ")";
    }

    tools::TrackBarStyle style;
    style.kinds[0] = Colour(ui::kKeyTranslation);
    style.kinds[1] = Colour(ui::kKeyRotation);
    style.kinds[2] = Colour(ui::kKeyScale);
    style.rulerHeight = rows.ruler;
    style.minLabelSpacing = ui::kTimelineLabelSpacing;
    style.fps = fps;
    style.emptyText = nodes.empty() ? i18n::tr("timeline.no_selection") : nullptr;
    style.note = note.empty() ? nullptr : note.c_str();
    style.editable = !editor.TimelinePlaying();
    const tools::TrackBarResult bar = tools::TrackBar(
        "##trackbar", timeline.ms, duration, marks, style, ImVec2(width, rows.ruler + rows.keys));
    barMin_ = ImGui::GetItemRectMin();
    barMax_ = ImGui::GetItemRectMax();
    barDurationMs_ = duration;
    if (bar.seek)
        editor.SeekTimeline(Snapped(session, bar.seekMs));
    HandleTrackBar(session, bar, duration);
    if (keyMoving_ && !overwritten_.empty() && bar.hovered)
        ImGui::SetTooltip("%s", i18n::tr("timeline.overwrite"));
    else if (bar.hoveredColumn >= 0 && !keyMoving_ && !ImGui::IsPopupOpen("##keymenu")) {
        // What a column holds: each node's name, and which of T, R and S it
        // keys there (§6.3).
        const edit::TrackColumn& column = columns_[static_cast<usize>(bar.hoveredColumn)];
        ImGui::BeginTooltip();
        if (fps != 0)
            ImGui::Text(i18n::tr("timeline.frame_at"), TimeText(column.ms, fps).c_str());
        else
            ImGui::Text("%.3f s", static_cast<double>(column.ms) / 1000.0);
        for (const edit::ColumnHolder& holder : column.holders) {
            std::string kinds;
            for (const auto& [bit, key] : {std::pair{edit::kTrsTranslation, "timeline.filter.t"},
                                           std::pair{edit::kTrsRotation, "timeline.filter.r"},
                                           std::pair{edit::kTrsScale, "timeline.filter.s"}})
                if (holder.kinds & bit)
                    kinds += std::string(kinds.empty() ? "" : " ") + i18n::tr(key);
            ImGui::Text("%s  %s", NodeName(tree, holder.node).c_str(), kinds.c_str());
        }
        ImGui::EndTooltip();
    }
    BuildContextMenu(session);

    BuildControls(session);
}

void AnimationTimeline::BuildEmpty(f32 width, f32 height) {
    // The strip keeps its size, so nothing above it moves when the first
    // animation is made (§6.1).
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    const char* text = i18n::tr("timeline.no_animation");
    const ImVec2 size = ImGui::CalcTextSize(text);
    ImGui::GetWindowDrawList()->AddText(
        ImVec2(std::floor(p0.x + (width - size.x) * 0.5f), std::floor(p0.y + (height - size.y) * 0.5f)),
        ImGui::GetColorU32(ImGuiCol_TextDisabled), text);
}

void AnimationTimeline::BuildControls(edit::EditSession& session) {
    const ui::TimelineRows rows = ui::TimelineRowHeights();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    EditService& editor = ctx_.app.Edit();

    // Centred in the controls row, a little in from the rail.
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const f32 inset = ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorScreenPos(
        ImVec2(start.x + inset, start.y + std::floor((rows.controls - ImGui::GetFrameHeight()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemInnerSpacing.x, 0.0f));

    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (clips.empty()) {
        // The empty state's way out: Sequences, with New up (§6.1).
        if (ImGui::Button(i18n::tr("timeline.new_animation")))
            manager_.OpenNew();
        ImGui::PopStyleVar();
        return;
    }

    // The animation: animations first, then the global loops under their own
    // header (§6.1).
    const bool valid = edit::IsModelClip(document, model, timeline.clip);
    ImGui::SetNextItemWidth(ui::kTimelineClipComboWidth);
    if (ImGui::BeginCombo("##timelineclip", valid ? document.clips[timeline.clip].name.c_str() : "")) {
        const auto item = [&](u32 c) {
            char label[256];
            std::snprintf(label, sizeof(label), "%s##clip%u", document.clips[c].name.c_str(), c);
            if (ImGui::Selectable(label, c == timeline.clip))
                editor.SetTimelineClip(c);
            if (c == timeline.clip)
                ImGui::SetItemDefaultFocus();
        };
        for (const u32 c : clips.animations)
            item(c);
        if (!clips.globalLoops.empty()) {
            ImGui::SeparatorText(i18n::tr("timeline.global_loops"));
            for (const u32 c : clips.globalLoops)
                item(c);
        }
        ImGui::EndCombo();
    }
    if (!valid) {
        ImGui::PopStyleVar();
        return;
    }
    const u32 duration = edit::ClipMs(document.clips[timeline.clip]);

    ImGui::SameLine(0.0f, inset * 2.0f);
    BuildTransport(session, duration);

    // The time field: type a time, or a frame, press Enter (§6.1).
    ImGui::SameLine(0.0f, inset * 2.0f);
    const u32 fps = edit::FramesPerSecond(timeline.scale);
    f32 typed = fps != 0 ? static_cast<f32>(FrameOf(timeline.ms, fps)) : static_cast<f32>(timeline.ms) / 1000.0f;
    ImGui::SetNextItemWidth(ui::kTimelineTimeFieldWidth);
    if (ImGui::InputFloat("##timelinetime", &typed, 0.0f, 0.0f, fps != 0 ? "%g" : "%.3f",
                          ImGuiInputTextFlags_EnterReturnsTrue))
        editor.SeekTimeline(tools::timeline::SnapMs(typed * 1000.0f / (fps != 0 ? static_cast<f32>(fps) : 1.0f),
                                                    edit::SnapStepMs(timeline), edit::SnapOn(timeline)));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("timeline.time"));

    // Set Key keys the selected nodes where they are (§5.6).
    ImGui::SameLine(0.0f, inset * 2.0f);
    ImGui::BeginDisabled(!CanSetKey());
    if (ImGui::Button(i18n::tr("timeline.set_key")))
        SetKey();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(i18n::tr("timeline.set_key.tip"), hotkeys::Hotkey::SetKey).c_str());

    // The filter: which channels count, for display, selection, moving,
    // erasing and Set Key alike (§6.3).
    ImGui::SameLine(0.0f, inset * 2.0f);
    if (KindToggle("timeline.filter.t", "timeline.filter.t.tip", ui::kKeyTranslation,
                   timeline.filter & edit::kTrsTranslation))
        timeline.filter ^= edit::kTrsTranslation;
    ImGui::SameLine();
    if (KindToggle("timeline.filter.r", "timeline.filter.r.tip", ui::kKeyRotation,
                   timeline.filter & edit::kTrsRotation))
        timeline.filter ^= edit::kTrsRotation;
    ImGui::SameLine();
    if (KindToggle("timeline.filter.s", "timeline.filter.s.tip", ui::kKeyScale,
                   timeline.filter & edit::kTrsScale))
        timeline.filter ^= edit::kTrsScale;

    // The time scale: milliseconds, or frames that every time snaps to.
    ImGui::SameLine(0.0f, inset * 2.0f);
    ImGui::SetNextItemWidth(ui::kTimelineScaleComboWidth);
    if (ImGui::BeginCombo("##timelinescale", ScaleName(timeline.scale, true).c_str())) {
        for (const edit::TimeScale scale : kScales)
            if (ImGui::Selectable(ScaleName(scale).c_str(), scale == timeline.scale) && scale != timeline.scale) {
                timeline.scale = scale;
                // The playhead onto the new scale's nearest frame.
                if (edit::FramesPerSecond(scale) != 0)
                    editor.SeekTimeline(std::min(
                        tools::timeline::SnapMs(static_cast<f32>(timeline.ms), edit::SnapStepMs(timeline), true),
                        duration));
            }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("timeline.scale.tip"));

    if (fps == 0) {
        ImGui::SameLine(0.0f, inset * 2.0f);
        ImGui::Checkbox(i18n::tr("timeline.snap"), &timeline.snap);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", i18n::tr("timeline.snap.tip"));
        ImGui::SameLine();
        const char* step = kSnapChoices[1].label;
        for (const SnapChoice& choice : kSnapChoices)
            if (std::abs(choice.seconds - timeline.snapStep) < 1e-6f)
                step = choice.label;
        ImGui::SetNextItemWidth(ui::kTimelineSnapComboWidth);
        ImGui::BeginDisabled(!timeline.snap);
        if (ImGui::BeginCombo("##timelinesnap", step)) {
            for (const SnapChoice& choice : kSnapChoices)
                if (ImGui::Selectable(choice.label, std::abs(choice.seconds - timeline.snapStep) < 1e-6f))
                    timeline.snapStep = choice.seconds;
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }

    ImGui::SameLine(0.0f, inset * 2.0f);
    ImGui::Checkbox(i18n::tr("timeline.loop"), &timeline.loop);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("timeline.loop.tip"));
    ImGui::SameLine(0.0f, inset * 2.0f);
    bool gamePreview = timeline.gamePreview;
    if (ImGui::Checkbox(i18n::tr("timeline.game_preview"), &gamePreview))
        ctx_.app.Edit().SetGamePreview(gamePreview);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("timeline.game_preview.tip"));
    ImGui::PopStyleVar();
}

void AnimationTimeline::BuildTransport(edit::EditSession& session, u32 durationMs) {
    const edit::TimelineState& timeline = session.Timeline();
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    using hotkeys::Hotkey;
    if (IconButton("##tlstart", ui::Icon::GoStart, "timeline.start", Hotkey::GoToStart))
        GoToStart();
    ImGui::SameLine();
    const u32 previous = AdjacentKey(timeline.ms, -1);
    if (IconButton("##tlprevkey", ui::Icon::PrevKey, "timeline.prev_key", Hotkey::PreviousKey, previous != timeline.ms))
        ctx_.app.Edit().SeekTimeline(previous);
    ImGui::SameLine();
    if (IconButton("##tlstepback", ui::Icon::StepBack, "timeline.step_back", Hotkey::StepBack))
        Step(-1);
    ImGui::SameLine();
    if (IconButton("##tlplay", playing ? ui::Icon::Stop : ui::Icon::Play,
                   playing ? "timeline.stop" : "timeline.play", Hotkey::PlayPause, durationMs > 0, playing))
        TogglePlay();
    ImGui::SameLine();
    if (IconButton("##tlstepforward", ui::Icon::StepForward, "timeline.step_forward", Hotkey::StepForward))
        Step(1);
    ImGui::SameLine();
    const u32 next = AdjacentKey(timeline.ms, 1);
    if (IconButton("##tlnextkey", ui::Icon::NextKey, "timeline.next_key", Hotkey::NextKey, next != timeline.ms))
        ctx_.app.Edit().SeekTimeline(next);
    ImGui::SameLine();
    if (IconButton("##tlend", ui::Icon::GoEnd, "timeline.end", Hotkey::GoToEnd))
        GoToEnd();
}

namespace {

/// The first column strictly past @p ms in @p direction, or @p ms when there is
/// none. Both callers scan the same way over different lists.
u32 AdjacentIn(std::span<const edit::TrackColumn> columns, u32 ms, i32 direction) {
    if (direction < 0) {
        for (auto it = columns.rbegin(); it != columns.rend(); ++it)
            if (it->ms < ms)
                return it->ms;
    } else {
        for (const edit::TrackColumn& column : columns)
            if (column.ms > ms)
                return column.ms;
    }
    return ms;
}

} // namespace

u32 AnimationTimeline::AdjacentKey(u32 ms, i32 direction) const {
    return AdjacentIn(columns_, ms, direction);
}

std::vector<edit::TrackColumn> AnimationTimeline::ColumnsNow(
    const edit::EditSession& session) const {
    const edit::TimelineState& timeline = session.Timeline();
    if (!edit::IsModelClip(session.Document(), session.ModelIndex(), timeline.clip))
        return {};
    return edit::BuildTrackColumns(session.Document(), session.ModelIndex(), timeline.clip,
                                   session.Selection().Nodes(), timeline.filter);
}

void AnimationTimeline::SeekAdjacentKey(i32 direction) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const std::vector<edit::TrackColumn> columns = ColumnsNow(*session);
    const u32 ms = session->Timeline().ms;
    const u32 want = AdjacentIn(columns, ms, direction);
    if (want != ms)
        ctx_.app.Edit().SeekTimeline(want);
}

u32 AnimationTimeline::Snapped(const edit::EditSession& session, f32 ms) const {
    const edit::TimelineState& timeline = session.Timeline();
    // Ctrl inverts snapping for one drag, as it does for the gizmo (§6.2).
    const bool snap = edit::SnapOn(timeline) != ImGui::GetIO().KeyCtrl;
    return tools::timeline::SnapMs(ms, edit::SnapStepMs(timeline), snap);
}

bool AnimationTimeline::CanSetKey() const {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    return session && !session->Selection().Empty() && !ctx_.app.Edit().TimelinePlaying() &&
           edit::IsModelClip(session->Document(), session->ModelIndex(), session->Timeline().clip);
}

void AnimationTimeline::SetKey() {
    if (!CanSetKey())
        return;
    EditService& editor = ctx_.app.Edit();
    edit::EditSession& session = *editor.Session();
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    // What each node shows now, read the way the renderer plays it (§4.2).
    const edit::NodePose pose = edit::PoseNodes(document, model, editor.PlayheadTime());
    session.Commit(edit::SetKeys(document, model, timeline.clip, session.Selection().Nodes(),
                                 timeline.filter, timeline.ms, pose));
}

// ---- The key selection and its edits (§6.4–6.7) ------------------------------

std::vector<edit::KeyRef> AnimationTimeline::KeysIn(const edit::EditSession& session,
                                                    std::span<const u32> ms) const {
    const edit::TimelineState& timeline = session.Timeline();
    return edit::KeysAt(session.Document(), session.ModelIndex(), timeline.clip, session.Selection().Nodes(),
                        timeline.filter, ms);
}

void AnimationTimeline::FollowNodeSelection(edit::EditSession& session) {
    edit::TimelineState& timeline = session.Timeline();
    const std::vector<u32>& nodes = session.Selection().Nodes();
    if (watchedSession_ != &session) {
        // Another document's tab: its selection is its own.
        watchedSession_ = &session;
        watchedNodes_ = nodes;
        watchedFilter_ = timeline.filter;
        hasAnchor_ = false;
        return;
    }
    if (keyMoving_)
        return;
    if (watchedNodes_ != nodes) {
        // The columns it named are no longer on the bar (§6.4).
        timeline.keys.clear();
        watchedNodes_ = nodes;
        hasAnchor_ = false;
    }
    if (watchedFilter_ != timeline.filter) {
        edit::PruneKeys(session.Document(), session.ModelIndex(), timeline.clip, nodes, timeline.filter,
                        timeline.keys);
        watchedFilter_ = timeline.filter;
    }
}

void AnimationTimeline::HandleTrackBar(edit::EditSession& session, const tools::TrackBarResult& bar,
                                       u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    const auto columnMs = [&](i32 column) { return columns_[static_cast<usize>(column)].ms; };
    const auto add = [&](const std::vector<edit::KeyRef>& keys) {
        timeline.keys.insert(timeline.keys.end(), keys.begin(), keys.end());
        std::sort(timeline.keys.begin(), timeline.keys.end());
        timeline.keys.erase(std::unique(timeline.keys.begin(), timeline.keys.end()), timeline.keys.end());
    };
    const auto selected = [&](const edit::KeyRef& key) {
        return std::find(timeline.keys.begin(), timeline.keys.end(), key) != timeline.keys.end();
    };

    // A click selects a column's keys; Ctrl toggles it; Shift adds every
    // column from the last click to this one (§6.4).
    if (bar.clickedColumn >= 0 && static_cast<usize>(bar.clickedColumn) < columns_.size()) {
        const u32 ms = columnMs(bar.clickedColumn);
        const std::vector<edit::KeyRef> keys = KeysIn(session, std::span<const u32>(&ms, 1));
        if (bar.ctrl) {
            if (!keys.empty() && std::all_of(keys.begin(), keys.end(), selected))
                std::erase_if(timeline.keys, [&](const edit::KeyRef& key) {
                    return std::find(keys.begin(), keys.end(), key) != keys.end();
                });
            else
                add(keys);
        } else if (bar.shift && hasAnchor_) {
            std::vector<u32> range;
            for (const edit::TrackColumn& column : columns_)
                if (column.ms >= std::min(anchorMs_, ms) && column.ms <= std::max(anchorMs_, ms))
                    range.push_back(column.ms);
            add(KeysIn(session, range));
        } else {
            timeline.keys = keys;
        }
        if (!bar.shift) {
            anchorMs_ = ms;
            hasAnchor_ = true;
        }
    }
    if (bar.clickedEmpty) {
        timeline.keys.clear();
        hasAnchor_ = false;
    }
    // The marquee: every column in the dragged range, added with Ctrl.
    if (bar.marqueeEnded) {
        std::vector<u32> times;
        for (const edit::TrackColumn& column : columns_)
            times.push_back(column.ms);
        const tools::timeline::ColumnRange range =
            tools::timeline::ColumnsInRange(times, bar.marqueeFromMs, bar.marqueeToMs);
        const std::vector<u32> inside(times.begin() + static_cast<std::ptrdiff_t>(range.first),
                                      times.begin() + static_cast<std::ptrdiff_t>(range.end));
        const std::vector<edit::KeyRef> keys = KeysIn(session, inside);
        if (bar.ctrl)
            add(keys);
        else
            timeline.keys = keys;
    }
    // Double-click: Key Properties on the column's first key.
    if (bar.doubleClickedColumn >= 0 && static_cast<usize>(bar.doubleClickedColumn) < columns_.size()) {
        const u32 ms = columnMs(bar.doubleClickedColumn);
        const std::vector<edit::KeyRef> keys = KeysIn(session, std::span<const u32>(&ms, 1));
        if (!keys.empty())
            keyProperties_.Open(keys.front());
    }
    // A right-click selects the column first, when it was not selected.
    if (bar.rightClicked) {
        menuOnColumn_ = bar.rightClickedColumn >= 0 && static_cast<usize>(bar.rightClickedColumn) < columns_.size();
        if (menuOnColumn_) {
            menuMs_ = columnMs(bar.rightClickedColumn);
            const std::vector<edit::KeyRef> keys = KeysIn(session, std::span<const u32>(&menuMs_, 1));
            if (std::none_of(keys.begin(), keys.end(), selected)) {
                timeline.keys = keys;
                anchorMs_ = menuMs_;
                hasAnchor_ = true;
            }
        }
        openMenu_ = true;
    }

    if (bar.moveBegan)
        BeginKeyMove(session, bar.copy,
                     bar.moveColumn >= 0 && static_cast<usize>(bar.moveColumn) < columns_.size()
                         ? columnMs(bar.moveColumn)
                         : 0);
    if (bar.moving && keyMoving_)
        UpdateKeyMove(session, bar, durationMs);
    if (bar.moveEnded)
        EndKeyMove(session, true);
}

void AnimationTimeline::BeginKeyMove(edit::EditSession& session, bool copy, u32 anchorMs) {
    edit::TimelineState& timeline = session.Timeline();
    if (timeline.keys.empty())
        return;
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    // Captured on the press and detached for the first edit (§1.5); each frame
    // writes over that base (§5.4).
    keyMove_ = edit::BeginKeyDrag(session.Document(), session.ModelIndex(), timeline.clip);
    keyMoveKeys_ = timeline.keys;
    keyMoveOffset_ = 0;
    keyMoveAnchor_ = anchorMs;
    keyMoveCopy_ = copy;
    overwritten_.clear();
    keyMoving_ = true;
    session.MarkWritten();
}

void AnimationTimeline::UpdateKeyMove(edit::EditSession& session, const tools::TrackBarResult& bar,
                                      u32 durationMs) {
    const edit::TimelineState& timeline = session.Timeline();
    u32 earliest = ~0u;
    u32 latest = 0;
    for (const edit::KeyRef& key : keyMoveKeys_) {
        earliest = std::min(earliest, key.ms);
        latest = std::max(latest, key.ms);
    }
    // Snapped so the grabbed key lands on a step, rounded to the millisecond
    // and clamped so that no key leaves the animation; Ctrl held now inverts
    // the snap (§6.2, §6.5).
    const bool snap = edit::SnapOn(timeline) != bar.invertSnap;
    const i32 offset = tools::timeline::MoveOffsetMs(bar.moveMs, edit::SnapStepMs(timeline), snap, earliest,
                                                     latest, durationMs, keyMoveAnchor_);
    if (offset == keyMoveOffset_)
        return;
    keyMoveOffset_ = offset;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::ResetKeyDrag(document, model, keyMove_);
    overwritten_ = edit::OverwrittenMs(document, timeline.clip, keyMoveKeys_, offset, keyMoveCopy_);
    edit::ShiftKeys(document, model, timeline.clip, keyMoveKeys_, offset, keyMoveCopy_);
    session.MarkWritten();
}

void AnimationTimeline::EndKeyMove(edit::EditSession& session, bool keep) {
    if (!keyMoving_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (keep && keyMoveOffset_ != 0) {
        // One entry, carrying the moves the selection follows there and back.
        edit::AnimEdit edit = edit::DiffClips(document, model, keyMove_.before);
        if (!edit.empty())
            edit.moved = edit::MovesOf(keyMoveKeys_, keyMoveOffset_);
        session.Commit(std::move(edit));
    } else {
        edit::CancelKeyDrag(document, model, keyMove_);
    }
    session.MarkWritten();
    keyMoving_ = false;
    keyMove_ = {};
    keyMoveKeys_.clear();
    keyMoveOffset_ = 0;
    overwritten_.clear();
}

void AnimationTimeline::EraseSelectedKeys() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || keyMoving_)
        return;
    edit::TimelineState& timeline = session->Timeline();
    if (timeline.keys.empty())
        return;
    const std::vector<edit::KeyRef> keys = timeline.keys;
    session->Commit(edit::EraseKeys(session->Document(), session->ModelIndex(), timeline.clip, keys));
}

void AnimationTimeline::BuildContextMenu(edit::EditSession& session) {
    if (openMenu_) {
        ImGui::OpenPopup("##keymenu");
        openMenu_ = false;
    }
    if (shotHoldMenu_) {
        // Every frame: a window appearing takes focus and closes popups. And
        // the harness has no pointer, so the menu stands over its column.
        ImGui::OpenPopup("##keymenu", ImGuiPopupFlags_NoReopen);
        const tools::timeline::TimeAxis axis{barMin_.x, barMax_.x, barDurationMs_};
        ImGui::SetNextWindowPos(ImVec2(tools::timeline::MsToX(axis, static_cast<f32>(menuMs_)), barMin_.y),
                                ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, popupPadding_);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, popupSpacing_);
    if (!ImGui::BeginPopup("##keymenu")) {
        ImGui::PopStyleVar(2);
        return;
    }
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    const wem::NodeTree* tree = session.Nodes();

    if (ImGui::MenuItem(i18n::tr("timeline.delete_keys"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false, !timeline.keys.empty()))
        EraseSelectedKeys();
    // §10.7: a pose from anywhere to here, from the strip it lands on.
    if (ImGui::MenuItem(i18n::tr("timeline.create_key"), nullptr, false,
                        !session.Selection().Empty()))
        ctx_.createKeyRequested = true;
    if (menuOnColumn_) {
        const std::vector<edit::KeyRef> keys = KeysIn(session, std::span<const u32>(&menuMs_, 1));
        // One entry per key in the column, each opening that key (§6.7).
        if (ImGui::BeginMenu(i18n::tr("timeline.key_properties"), !keys.empty())) {
            for (const edit::KeyRef& key : keys) {
                const std::string label = KeyLabel(document, model, tree, key) + "##kp" + std::to_string(key.channel);
                if (ImGui::MenuItem(label.c_str()))
                    keyProperties_.Open(key);
            }
            ImGui::EndMenu();
        }
        // One submenu per channel keyed in the column, listing the six; a pick
        // applies to the channel in every animation (§3.6).
        if (ImGui::BeginMenu(i18n::tr("timeline.controller"), !keys.empty())) {
            ImGui::TextDisabled("%s", i18n::tr("ctrl.applies_everywhere"));
            for (const edit::KeyRef& key : keys) {
                const wem::AnimChannel* found = document.models[model].animChannels.find(key.channel);
                if (!found)
                    continue;
                const wem::AnimChannel channel = *found;
                const std::string label = KeyLabel(document, model, tree, key) + "##ctl" + std::to_string(key.channel);
                if (!ImGui::BeginMenu(label.c_str()))
                    continue;
                const edit::Controller current = edit::ControllerOf(document, model, channel);
                for (const edit::Controller controller : kControllers) {
                    const char* refused = ControllerRefusalKey(controller, channel);
                    if (ImGui::MenuItem(i18n::tr(ControllerNameKey(controller)), nullptr, controller == current,
                                        refused == nullptr) &&
                        controller != current)
                        session.Commit(edit::SetController(document, model, channel.id, controller));
                    if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s", i18n::tr(refused));
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
    }
    if (ImGui::BeginMenu(i18n::tr("timeline.filter"))) {
        for (const auto& [bit, key] : {std::pair{edit::kTrsTranslation, "timeline.filter.t.tip"},
                                       std::pair{edit::kTrsRotation, "timeline.filter.r.tip"},
                                       std::pair{edit::kTrsScale, "timeline.filter.s.tip"}})
            if (ImGui::MenuItem(i18n::tr(key), nullptr, (timeline.filter & bit) != 0))
                timeline.filter ^= bit;
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
}

void AnimationTimeline::OpenKeysForShot() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    edit::TimelineState& timeline = session->Timeline();
    const std::vector<u32>& nodes = session->Selection().Nodes();
    const std::vector<edit::TrackColumn> columns = ColumnsNow(*session);
    if (columns.empty())
        return;
    std::vector<u32> firstHalf;
    for (usize c = 0; c < std::max<usize>(1, columns.size() / 2); ++c)
        firstHalf.push_back(columns[c].ms);
    timeline.keys = KeysIn(*session, firstHalf);
    // Chosen on this node selection: the first frame must not clear it.
    watchedSession_ = session;
    watchedNodes_ = nodes;
    watchedFilter_ = timeline.filter;
    menuOnColumn_ = true;
    menuMs_ = firstHalf.front();
    openMenu_ = true;
    shotHoldMenu_ = true;
}

void AnimationTimeline::TogglePlay() {
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    else
        editor.PlayTimeline();
}

void AnimationTimeline::GoToStart() {
    ctx_.app.Edit().SeekTimeline(0);
}

void AnimationTimeline::GoToEnd() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::TimelineState& timeline = session->Timeline();
    if (edit::IsModelClip(session->Document(), session->ModelIndex(), timeline.clip))
        ctx_.app.Edit().SeekTimeline(edit::ClipMs(session->Document().clips[timeline.clip]));
}

void AnimationTimeline::Step(i32 direction) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const edit::TimelineState& timeline = session->Timeline();
    if (!edit::IsModelClip(session->Document(), session->ModelIndex(), timeline.clip))
        return;
    const u32 duration = edit::ClipMs(session->Document().clips[timeline.clip]);
    ctx_.app.Edit().SeekTimeline(tools::timeline::StepMs(timeline.ms, direction, edit::SnapStepMs(timeline),
                                                         edit::SnapOn(timeline), duration));
}

} // namespace whiteout::flakes
