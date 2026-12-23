#include "edit/key_clipboard.h"
#include "edit/select_combine.h"
#include "ui/hotkeys.h"
#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/animations/animation_timeline.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_channels.h"
#include "edit/anim_curve_keys.h"
#include "edit/anim_events.h"
#include "edit/anim_tween.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/timeline_state.h"
#include "edit/tvanim.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "imgui_timeline.h"
#include "localization.h"
#include "ui/color_theme.h"
#include "ui/services/animation_manager.h"
#include "ui/services/key_properties.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>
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

/// The nodes the bar's keys are of: the selection and its IK groups' goal and
/// pole (EDIT_MODE_LIMB_IK_DESIGN.md §3.2), so a hand under IK shows the keys
/// that move it.
std::vector<u32> BarNodes(const edit::EditSession& session) {
    std::vector<u32> nodes = session.Selection().Nodes();
    for (const u32 node : session.Selection().Nodes())
        for (const u32 control : edit::IkGroupNodes(session.Document(), session.ModelIndex(), node))
            if (std::find(nodes.begin(), nodes.end(), control) == nodes.end())
                nodes.push_back(control);
    return nodes;
}

/// As narrow as the animation's combo, the time field and the scale's combo get
/// before the controls row folds.
constexpr f32 kClipComboFloor = 120.0f;
constexpr f32 kTimeFieldFloor = 64.0f;
constexpr f32 kScaleComboFloor = 68.0f;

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

/// @p a on its way to @p b. Mixed to an opaque colour rather than washed over
/// what is under it, as the ribbon's grounds are: the hosts blend in linear
/// light, where a few percent of white over a dark ground comes out several
/// times that.
ImU32 Mixed(ImU32 a, ImU32 b, f32 t) {
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 to = ImGui::ColorConvertU32ToFloat4(b);
    t = std::clamp(t, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                                                 from.z + (to.z - from.z) * t, from.w + (to.w - from.w) * t));
}

/// The plate the transport stands on: the strip a shade towards the text, as a
/// ribbon group's card is.
ImU32 PlateColour() {
    return Mixed(ImGui::GetColorU32(ImGuiCol_WindowBg), ImGui::GetColorU32(ImGuiCol_Text), 0.06f);
}

/// How far the item just submitted is lit, 0-1: a hover fades in as the
/// ribbon's do, and is settled at once when the chrome does not ease.
f32 ItemLit() {
    const f32 target = ImGui::IsItemHovered() || ImGui::IsItemActive() ? 1.0f : 0.0f;
    f32* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID() + 1u, 0.0f);
    if (!ui::Motion()) {
        *v = target;
    } else {
        const f32 step = ImGui::GetIO().DeltaTime / 0.12f;
        *v = target > *v ? std::min(target, *v + step) : std::max(target, *v - step);
    }
    return *v * *v * (3.0f - 2.0f * *v);
}

/// A square button wearing a ribbon glyph, one frame high; its caller owes it
/// a tooltip. Bare at rest on @p ground, whatever it stands on.
bool IconButton(const char* id, ui::Icon icon, ImU32 ground, bool enabled = true, bool on = false) {
    const f32 h = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
    ImGui::EndDisabled();
    ui::ButtonFace(ground, on, true);
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    const ImU32 face = on ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : ground;
    const ImU32 ink = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), ui::IconSmall(),
                 enabled && !on ? ui::IconPaint::On(face, ink) : ui::IconPaint::InkOn(face, ink));
    return pressed && enabled;
}

/// The transport's hero, and the strip's one solid block of the accent: a disc
/// a little larger than its neighbours, wearing Play, or Stop while it plays.
bool PlayButton(const char* id, bool playing, bool enabled) {
    const f32 h = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h + 6.0f, h));
    const f32 lit = ItemLit();
    ImGui::EndDisabled();
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    const ImVec2 centre(std::floor((p0.x + p1.x) * 0.5f), std::floor((p0.y + p1.y) * 0.5f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const f32 radius = h * 0.5f + 2.0f;
    dl->AddCircleFilled(centre, radius, enabled ? Mixed(accent, IM_COL32_WHITE, lit * 0.16f) : PlateColour(), 32);
    if (lit > 0.0f)
        dl->AddCircle(centre, radius, Mixed(accent, IM_COL32_WHITE, lit * 0.6f), 32, 1.5f);
    ui::DrawIcon(dl, playing ? ui::Icon::Stop : ui::Icon::Play, centre, ui::IconSmall(),
                 ui::IconPaint::InkOn(enabled ? accent : PlateColour(),
                                      ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled)));
    return pressed && enabled;
}

/// The speeds the transport offers (EDIT_MODE_ANIMATION_NEXT_PLAN.md Q10), and
/// how its chip names each: "¼×", "½×", "1×", "2×".
constexpr f32 kSpeeds[] = {0.25f, 0.5f, 1.0f, 2.0f};
const char* SpeedLabel(f32 speed) {
    if (speed <= 0.25f)
        return "\xC2\xBC\xC3\x97";
    if (speed <= 0.5f)
        return "\xC2\xBD\xC3\x97";
    if (speed <= 1.0f)
        return "1\xC3\x97";
    return "2\xC3\x97";
}

/// The speed chip: as wide as its widest label, so the pod never shifts.
f32 SpeedChipWidth() {
    f32 widest = 0.0f;
    for (const f32 speed : kSpeeds)
        widest = std::max(widest, ImGui::CalcTextSize(SpeedLabel(speed)).x);
    return std::max(ImGui::GetFrameHeight(), std::floor(widest + ImGui::GetStyle().FramePadding.x * 1.5f));
}

/// What the transport's pod takes of the row: its seven buttons, the rule, the
/// Loop toggle, the speed chip, and the room a pill's round ends want.
constexpr f32 kPodPad = 8.0f;
constexpr f32 kPodGap = 2.0f;
constexpr f32 kPodRule = 9.0f;
f32 TransportWidth() {
    return kPodPad * 2.0f + ImGui::GetFrameHeight() * 8.0f + 6.0f + kPodGap * 7.0f + kPodRule + SpeedChipWidth();
}

/// The speed chip: the speed in words, bare on @p ground at 1×, and wearing the
/// accent at any other speed so a slowed play is never mistaken for a slow
/// model.
bool SpeedChip(const char* id, f32 speed, ImU32 ground) {
    const f32 h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(SpeedChipWidth(), h));
    ui::ButtonFace(ground, speed != 1.0f, true);
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    const char* label = SpeedLabel(speed);
    const ImVec2 size = ImGui::CalcTextSize(label);
    ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor((p0.x + p1.x - size.x) * 0.5f), std::floor((p0.y + p1.y - size.y) * 0.5f)),
                ImGui::GetColorU32(ImGuiCol_Text), label);
    return pressed;
}

/// Set Key: a key's diamond and the word. The strip's one command that writes,
/// so it is the one that looks like a command.
f32 KeyButtonWidth(const char* label) {
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    return pad * 2.5f + ui::IconSmall() + ImGui::CalcTextSize(label).x;
}
bool KeyButton(const char* id, const char* label, bool enabled) {
    const f32 h = ImGui::GetFrameHeight();
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    const f32 glyph = ui::IconSmall();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(KeyButtonWidth(label), h));
    const bool held = ImGui::IsItemActive();
    const f32 lit = ItemLit();
    ImGui::EndDisabled();
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 round = ImGui::GetStyle().FrameRounding;
    const ImU32 rest = ImGui::GetColorU32(ImGuiCol_Button);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonHovered);
    dl->AddRectFilled(p0, p1, Mixed(rest, accent, lit * (held ? 0.5f : 0.3f)), round);
    if (lit > 0.0f)
        dl->AddRect(p0, p1, Mixed(rest, accent, lit * 0.7f), round);
    const ImU32 ink = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    const f32 cy = std::floor((p0.y + p1.y) * 0.5f);
    ui::DrawIcon(dl, ui::Icon::KeyedOnly, ImVec2(p0.x + pad + glyph * 0.5f, cy), glyph,
                 ui::IconPaint::InkOn(rest, enabled ? ui::AccentInk(0.55f) : ink));
    dl->AddText(ImVec2(std::floor(p0.x + pad * 1.5f + glyph), std::floor(cy - ImGui::GetTextLineHeight() * 0.5f)), ink,
                label);
    return pressed && enabled;
}

/// One of the T, R and S toggles: its kind's colour while on. Off, it keeps a
/// breath of that colour and its letter in it, because the three are the
/// legend of the track bar's lanes either way.
bool KindToggle(const char* labelKey, const char* tipKey, const ui::Rgba& colour, bool on) {
    const f32 h = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(labelKey, ImVec2(h, h));
    const f32 lit = ItemLit();
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 round = ImGui::GetStyle().FrameRounding;
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 kind = Colour(colour);
    const ImU32 fill = Mixed(ground, kind, 0.80f);
    dl->AddRectFilled(p0, p1,
                      on ? Mixed(fill, IM_COL32_WHITE, lit * 0.18f) : Mixed(ground, kind, 0.14f + 0.16f * lit),
                      round);
    dl->AddRect(p0, p1, Mixed(ground, kind, on ? 1.0f : 0.40f + 0.35f * lit), round);
    const char* label = i18n::tr(labelKey);
    const ImVec2 size = ImGui::CalcTextSize(label);
    // A theme's colour may be a light one, where the text colour is lost: the
    // letter takes whichever ink reads on its ground.
    const ImVec4 lifted = ImGui::ColorConvertU32ToFloat4(fill);
    const bool dark = ui::ReadsDarkOn({lifted.x, lifted.y, lifted.z, 1.0f});
    dl->AddText(ImVec2(std::floor((p0.x + p1.x - size.x) * 0.5f), std::floor((p0.y + p1.y - size.y) * 0.5f)),
                !on    ? ui::ChromeInk(Mixed(kind, ImGui::GetColorU32(ImGuiCol_Text), 0.25f))
                : dark ? ui::DarkInk()
                       : ui::WellInk(),
                label);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr(tipKey));
    return pressed;
}

/// The tooltip of a button that wears no word: its name, and under it what it
/// does, in the quieter ink.
void NamedTip(const char* nameKey, const char* tipKey, std::optional<hotkeys::Hotkey> hotkey = std::nullopt) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(i18n::tr(nameKey));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ui::WrappedTooltipText(hotkey ? hotkeys::WithKeys(i18n::tr(tipKey), *hotkey).c_str()
                                  : i18n::tr(tipKey),
                           ImGui::GetFontSize() * 24.0f);
    ImGui::PopStyleColor();
    ImGui::EndTooltip();
}

/// A transport button's: what it does, and its keys.
void KeysTip(const char* tipKey, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(i18n::tr(tipKey), hotkey).c_str());
}

/// The room between two sections of the controls row, and the faint rule down
/// the middle of it when @p ruled.
void SectionGap(f32 gap, bool ruled) {
    ImGui::SameLine(0.0f, gap);
    if (!ruled)
        return;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 x = std::floor(at.x - gap * 0.5f) + 0.5f;
    const f32 h = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddLine(
        ImVec2(x, at.y + 2.0f), ImVec2(x, at.y + h - 2.0f),
        Mixed(ImGui::GetColorU32(ImGuiCol_WindowBg), ImGui::GetColorU32(ImGuiCol_Text), 0.14f));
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

/// The bar's lanes when its subject is a layer's texture animation
/// (EDIT_MODE_TVANIM_DESIGN.md §6.3); empty while it is the selected nodes.
std::vector<edit::TrackLane> LanesOf(const edit::EditSession& session) {
    return edit::TvLanesOf(session.Document(), session.ModelIndex(), session.Profile(), session.Timeline());
}

/// "Body · layer 1": that layer, as the bar's left end names it.
std::string SubjectName(const edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TvGame* game = edit::TvGameOf(session.Profile());
    if (!game)
        return {};
    const edit::TvSubject subject =
        edit::TvSubjectOf(document, model, *game, session.Profile(), session.Timeline());
    if (!subject.HasFeature())
        return {};
    const std::vector<std::string>& slots = document.models[model].materialSlots;
    char name[192];
    i18n::Format(name, sizeof(name), "timeline.subject.tvanim",
                 subject.slot < slots.size() ? slots[subject.slot].c_str() : "", subject.layer + 1);
    return name;
}

/// The stretch of its clip @p timeline shows, as the widget takes it.
tools::timeline::TimeView ViewOf(const edit::TimelineState& timeline) {
    return {timeline.viewFrom, timeline.viewTo};
}
void SetView(edit::TimelineState& timeline, const tools::timeline::TimeView& view) {
    timeline.viewFrom = view.fromMs;
    timeline.viewTo = view.toMs;
}

/// "T R": the kinds of @p mask, as a column's tooltip lists them.
std::string KindsText(u8 mask) {
    std::string kinds;
    for (const auto& [bit, key] : {std::pair{edit::kTrsTranslation, "timeline.filter.t"},
                                   std::pair{edit::kTrsRotation, "timeline.filter.r"},
                                   std::pair{edit::kTrsScale, "timeline.filter.s"}})
        if (mask & bit)
            kinds += std::string(kinds.empty() ? "" : " ") + i18n::tr(key);
    return kinds;
}

/// "Bone_Head · Rotation": one key of a column, as the menus name it. A key of
/// the layer in @p lanes is named by @p subject.
std::string KeyLabel(const wem::Document& document, u32 model, const wem::NodeTree* tree, const edit::KeyRef& key,
                     std::span<const edit::TrackLane> lanes, const std::string& subject) {
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key.channel);
    if (!channel)
        return {};
    for (const edit::TrackLane& lane : lanes)
        if (edit::SameTarget(lane.target, channel->target))
            return subject + " · " + i18n::tr(ChannelKey(lane.kind));
    return NodeName(tree, channel->target.node) + " · " + i18n::tr(ChannelKey(edit::TrsBit(*channel)));
}

} // namespace

AnimationTimeline::AnimationTimeline(UiContext& ctx, AnimationManager& manager, KeyProperties& keyProperties)
    : ctx_(ctx), manager_(manager), keyProperties_(keyProperties) {}

void AnimationTimeline::Build() {
    hovered_ = false;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations || !session) {
        // A move or a scale the workspace was left in the middle of never happened.
        if (keyMoving_ && session)
            EndKeyMove(*session, false);
        if (keyScaling_ && session)
            EndKeyScale(*session, false);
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
    // The strip packs its rows edge to edge. Begin reads the padding, so the
    // style goes straight back: a tooltip or a popup the strip opens is laid
    // out as any other is.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const bool open = ImGui::Begin("##animationtimeline", nullptr, kFlags);
    ImGui::PopStyleVar();
    if (open)
        BuildBody(*session, width);
    ImGui::End();
}

void AnimationTimeline::BuildBody(edit::EditSession& session, f32 width) {
    const ui::TimelineRows rows = ui::TimelineRowHeights();
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    // Each row is put where it goes: the style's spacing would part them.
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    // The dope sheet in the keys' place once the top edge is dragged up (T3).
    // The edge first, so it takes the pointer before the slider under it does.
    const ui::DopeStripRows dope = ui::DopeStripHeights(ctx_.app);
    const f32 band = dope.rows == 0 ? rows.ruler + rows.keys : rows.ruler + dope.row * static_cast<f32>(dope.rows);
    BuildResize(session, origin, width, rows.keys, dope.row);
    ImGui::SetCursorScreenPos(origin);
    const ImVec2 controlsAt(origin.x, origin.y + rows.slider + band);
    if (!edit::IsModelClip(document, model, timeline.clip)) {
        columns_.clear();
        BuildEmpty(width, rows.slider + band);
        ImGui::SetCursorScreenPos(controlsAt);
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
        i18n::Format(label, sizeof(label), "timeline.slider",
                     static_cast<double>(timeline.ms) / 1000.0,
                     static_cast<double>(duration) / 1000.0);
    // Kept to a clip an edit made shorter.
    const tools::timeline::TimeView view = tools::timeline::PanView(ViewOf(timeline), duration, 0.0f);
    SetView(timeline, view);
    const tools::TimeSliderResult slider = tools::TimeSlider("##timeslider", timeline.ms, duration, label,
                                                             ImVec2(width, rows.slider), ui::Motion(), view);
    hovered_ = slider.hovered;
    if (slider.step != 0)
        Step(slider.step);
    else if (slider.seek)
        editor.SeekTimeline(Snapped(session, slider.ms));
    // Zoomed in, the strip follows a playhead put outside what it shows: by a key,
    // the slider or a typed time. Not one that plays, which would have it turn
    // page after page under the user's eyes.
    if (timeline.ms != followedMs_ && !editor.TimelinePlaying() && (slider.seek || !tools::TrackBarIsDragging())) {
        followedMs_ = timeline.ms;
        SetView(timeline, tools::timeline::ShowInView(view, duration, static_cast<f32>(timeline.ms)));
    }

    // ---- The track bar ----
    FollowNodeSelection(session);
    if (keyMoving_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        tools::ResetTrackBar();
        EndKeyMove(session, false);
    }
    const wem::NodeTree* tree = session.Nodes();
    const std::vector<u32> nodes = BarNodes(session);
    // The bar's subject (TVANIM §6.3): the selected nodes, or the layer the
    // TVAnim Editor is on, whose three tracks are the bar's three lanes.
    const std::vector<edit::TrackLane> lanes = LanesOf(session);
    const bool onLayer = !lanes.empty();
    const std::string subjectName = onLayer ? SubjectName(session) : std::string();
    columns_ = onLayer ? edit::BuildLaneColumns(document, model, timeline.clip, lanes, timeline.filter)
                       : edit::BuildTrackColumns(document, model, timeline.clip, nodes, timeline.filter);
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
        onLayer ? edit::LaneLoopNotes(document, model, timeline.clip, lanes, timeline.filter)
                : edit::GlobalLoopNotes(document, model, timeline.clip, nodes, timeline.filter);
    if (!notes.empty()) {
        const edit::GlobalLoopNote& first = notes.front();
        const wem::Clip& loop = document.clips[first.loop];
        const std::string what =
            (onLayer ? subjectName : NodeName(tree, first.node)) + " " + i18n::tr(ChannelKey(first.kind));
        char line[256];
        i18n::Format(line, sizeof(line), "timeline.on_global", what.c_str(), loop.name.c_str(),
                     static_cast<double>(loop.duration));
        note = line;
        if (notes.size() > 1)
            note += " (+" + std::to_string(notes.size() - 1) + ")";
    }

    tools::TrackBarStyle style;
    const ui::ThemeColors& theme = ui::Colors();
    style.kinds[0] = Colour(theme.translation);
    style.kinds[1] = Colour(theme.rotation);
    style.kinds[2] = Colour(theme.scale);
    style.rulerHeight = rows.ruler;
    style.minLabelSpacing = ui::kTimelineLabelSpacing;
    style.fps = fps;
    style.emptyText = nodes.empty() && !onLayer ? i18n::tr("timeline.no_selection") : nullptr;
    style.note = note.empty() ? nullptr : note.c_str();
    style.editable = !editor.TimelinePlaying();
    // A lane for each kind the filter shows, and at the pointer the time a
    // press would seek to: snapped as `Snapped` snaps it.
    style.lanes = timeline.filter;
    style.hoverStepMs = edit::SnapOn(timeline) != ImGui::GetIO().KeyCtrl ? edit::SnapStepMs(timeline) : 0.0f;
    style.playing = editor.TimelinePlaying();
    style.motion = ui::Motion();
    style.ranged = edit::HasRange(timeline);
    style.rangeFromMs = timeline.rangeFrom;
    style.rangeToMs = timeline.rangeTo;
    style.view = ViewOf(timeline);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rows.slider));
    if (dope.rows > 0 && !onLayer) {
        // A layer's three tracks stay the bar's: the sheet's rows are nodes.
        BuildDope(session, ImVec2(origin.x, origin.y + rows.slider), ImVec2(width, band), dope.row, duration, style);
        BuildContextMenu(session);
        ImGui::SetCursorScreenPos(controlsAt);
        BuildControls(session);
        return;
    }
    // The bar draws no events, so none stays selected under it.
    if (!keyMoving_)
        dopeEvents_.clear();
    // The subject's name stands on the bar's left end and Fit on its right, and
    // each takes its own clicks.
    if (onLayer || !style.view.Whole())
        ImGui::SetNextItemAllowOverlap();
    const tools::TrackBarResult bar =
        tools::TrackBar("##trackbar", timeline.ms, duration, marks, style, ImVec2(width, band));
    barMin_ = ImGui::GetItemRectMin();
    barMax_ = ImGui::GetItemRectMax();
    barDurationMs_ = duration;
    ApplyRuler(session, bar, duration);
    HandleTrackBar(session, bar, duration);
    BuildFit(session, rows.ruler);
    BuildSaid(session, rows.ruler);
    if (onLayer) {
        // On a plate over the ruler, where no key is: a click hands the bar
        // back to the nodes.
        const std::string label = subjectName + "##tracksubject";
        const f32 textH = ImGui::GetTextLineHeight();
        const ImVec2 at(barMin_.x + 2.0f, barMin_.y + std::floor((rows.ruler - textH) * 0.5f));
        const ImVec2 size(ImGui::CalcTextSize(subjectName.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f,
                          textH);
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y),
                                                  ImGui::GetColorU32(ImGuiCol_WindowBg), 3.0f);
        ImGui::SetCursorScreenPos(at);
        const bool back = ImGui::SmallButton(label.c_str());
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("timeline.subject.tip"));
        if (back && !keyMoving_)
            edit::GiveTrackBarBack(timeline);
    }
    if (keyMoving_) {
        MoveTip(fps);
    } else if (bar.hoveredColumn >= 0 && !bar.marquee && !ImGui::IsPopupOpen("##keymenu")) {
        // What a column holds: each node's name, and which of T, R and S it
        // keys there (§6.3).
        const edit::TrackColumn& column = columns_[static_cast<usize>(bar.hoveredColumn)];
        ImGui::BeginTooltip();
        if (fps != 0)
            ImGui::Text(i18n::tr("timeline.frame_at"), TimeText(column.ms, fps).c_str());
        else
            ImGui::Text("%.3f s", static_cast<double>(column.ms) / 1000.0);
        if (onLayer)
            ImGui::Text("%s  %s", subjectName.c_str(), KindsText(column.kinds).c_str());
        for (const edit::ColumnHolder& holder : column.holders)
            ImGui::Text("%s  %s", NodeName(tree, holder.node).c_str(), KindsText(holder.kinds).c_str());
        ImGui::EndTooltip();
    }
    BuildContextMenu(session);

    ImGui::SetCursorScreenPos(controlsAt);
    BuildControls(session);
}

void AnimationTimeline::BuildFit(edit::EditSession& session, f32 rulerHeight) {
    if (ViewOf(session.Timeline()).Whole())
        return;
    const char* label = i18n::tr("timeline.fit");
    const f32 textH = ImGui::GetTextLineHeight();
    const ImVec2 size(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f, textH);
    const ImVec2 at(barMax_.x - size.x - 2.0f, barMin_.y + std::floor((rulerHeight - textH) * 0.5f));
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y),
                                              ImGui::GetColorU32(ImGuiCol_WindowBg), 3.0f);
    ImGui::SetCursorScreenPos(at);
    if (ImGui::SmallButton((std::string(label) + "##timelinefit").c_str()))
        ShowWhole();
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(hotkeys::Expand(i18n::tr("timeline.fit.tip")).c_str(), hotkeys::Hotkey::FrameAll)
                        .c_str());
}

void AnimationTimeline::Say(std::string text) {
    constexpr f64 kSeconds = 6.0;
    said_ = std::move(text);
    saidUntil_ = ImGui::GetTime() + kSeconds;
}

void AnimationTimeline::BuildSaid(edit::EditSession& session, f32 rulerHeight) {
    if (said_.empty() || ImGui::GetTime() > saidUntil_)
        return;
    // Left of the fit button while that is up.
    f32 right = barMax_.x - 2.0f;
    const f32 pad = ImGui::GetStyle().FramePadding.x;
    if (!ViewOf(session.Timeline()).Whole())
        right -= ImGui::CalcTextSize(i18n::tr("timeline.fit")).x + pad * 3.0f;
    const f32 textH = ImGui::GetTextLineHeight();
    const ImVec2 size(ImGui::CalcTextSize(said_.c_str()).x + pad * 2.0f, textH);
    const ImVec2 at(std::max(barMin_.x, right - size.x), barMin_.y + std::floor((rulerHeight - textH) * 0.5f));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetColorU32(ImGuiCol_WindowBg), 3.0f);
    dl->AddText(ImVec2(at.x + pad, at.y), ImGui::GetColorU32(ImGuiCol_Text), said_.c_str());
}

void AnimationTimeline::ShowWhole() {
    if (edit::EditSession* session = ctx_.app.Edit().Session())
        SetView(session->Timeline(), {});
}

void AnimationTimeline::FrameKeys() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || !edit::IsModelClip(session->Document(), session->ModelIndex(), session->Timeline().clip))
        return;
    edit::TimelineState& timeline = session->Timeline();
    const u32 duration = edit::ClipMs(session->Document().clips[timeline.clip]);
    std::vector<u32> times;
    for (const edit::KeyRef& key : timeline.keys)
        times.push_back(key.ms);
    for (const edit::EventRef& event : dopeEvents_)
        times.push_back(event.ms);
    const auto fit = [&](u32 from, u32 to) {
        const tools::timeline::TimeView view =
            tools::timeline::FitView(static_cast<f32>(from), static_cast<f32>(to), duration);
        if (from >= to || view == ViewOf(timeline))
            return false;
        SetView(timeline, view);
        return true;
    };
    if (!times.empty()) {
        const auto [from, to] = std::minmax_element(times.begin(), times.end());
        if (fit(*from, *to))
            return;
    } else if (edit::HasRange(timeline) && fit(timeline.rangeFrom, timeline.rangeTo)) {
        return;
    }
    SetView(timeline, {});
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
    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    const f32 frame = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(start.x + inset, start.y + std::floor((rows.controls - frame) * 0.5f)));

    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);
    if (clips.empty()) {
        // The empty state's way out: Sequences, with New up (§6.1).
        if (ImGui::Button(i18n::tr("timeline.new_animation")))
            manager_.OpenNew();
        return;
    }
    const bool valid = edit::IsModelClip(document, model, timeline.clip);
    const u32 duration = valid ? edit::ClipMs(document.clips[timeline.clip]) : 0;
    const u32 fps = edit::FramesPerSecond(timeline.scale);
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const char* setKey = i18n::tr("timeline.set_key");

    // The row is laid out before it is drawn (§6.1). Short of room, the
    // animation's combo gives some up first, then the time field and the
    // scale's combo a little each; then the sections after Set Key fold, from
    // the right, into the More button, as a ribbon group does.
    enum Part : i32 { Layer, Filter, Scale, Snap, Game, Stepped, PartCount };
    const f32 gap = inset * 2.0f;
    // A clip kept as authored keys a new channel into the layer picked
    // (EDIT_MODE_SC2_PROFILE_PLAN.md S6.3); every other clip has one.
    const usize layers = valid ? document.clips[timeline.clip].containers.size() : 0;
    if (timeline.container >= layers)
        timeline.container = 0;
    // Snap is absent from a frame scale, which always snaps; where it shows it
    // sits against the scale it refines. Stepped sits by Game preview, the
    // other switch of how the animation is shown (T2).
    f32 partWidth[PartCount] = {layers > 1 ? ui::kTimelineScaleComboWidth : 0.0f, frame * 3.0f + inner * 2.0f,
                                ui::kTimelineScaleComboWidth,
                                fps == 0 ? frame + inner + ui::kTimelineSnapComboWidth : 0.0f, frame, frame};
    const f32 partGap[PartCount] = {gap, gap, gap, inset, gap, inner};
    const bool partRuled[PartCount] = {true, true, true, false, true, false};
    bool folded[PartCount] = {};
    f32 clipWidth = ui::kTimelineClipComboWidth;
    f32 timeWidth = ui::kTimelineTimeFieldWidth;
    f32 over = inset * 3.0f + clipWidth + gap * 2.0f + TransportWidth() + timeWidth + KeyButtonWidth(setKey) +
               (inner + frame) * 2.0f - ImGui::GetWindowWidth();
    for (i32 p = 0; p < PartCount; ++p)
        if (partWidth[p] > 0.0f)
            over += partGap[p] + partWidth[p];
    const auto give = [&over](f32& width, f32 floor) {
        const f32 given = std::clamp(over, 0.0f, width - floor);
        width -= given;
        over -= given;
    };
    give(clipWidth, kClipComboFloor);
    give(timeWidth, kTimeFieldFloor);
    give(partWidth[Scale], kScaleComboFloor);
    bool anyFolded = false;
    for (i32 p = PartCount - 1; p >= 0 && over > 0.0f; --p) {
        if (partWidth[p] <= 0.0f)
            continue;
        folded[p] = true;
        over -= partGap[p] + partWidth[p];
        // The first to fold makes room for the button that holds it.
        if (!anyFolded)
            over += gap + frame;
        anyFolded = true;
    }

    // The animation: animations first, then the global loops under their own
    // header (§6.1).
    ImGui::SetNextItemWidth(clipWidth);
    if (u32 clip = timeline.clip; ui::AnimationCombo(
            "##timelineclip", valid ? document.clips[timeline.clip].name.c_str() : "", document, clips, clip))
        editor.SetTimelineClip(clip);
    if (!valid)
        return;

    SectionGap(gap, false);
    BuildTransport(session, duration);

    // The time field: type a time, or a frame, press Enter (§6.1).
    SectionGap(gap, false);
    f32 typed = fps != 0 ? static_cast<f32>(FrameOf(timeline.ms, fps)) : static_cast<f32>(timeline.ms) / 1000.0f;
    ImGui::SetNextItemWidth(timeWidth);
    if (ImGui::InputFloat("##timelinetime", &typed, 0.0f, 0.0f, fps != 0 ? "%g" : "%.3f",
                          ImGuiInputTextFlags_EnterReturnsTrue))
        editor.SeekTimeline(tools::timeline::SnapMs(typed * 1000.0f / (fps != 0 ? static_cast<f32>(fps) : 1.0f),
                                                    edit::SnapStepMs(timeline), edit::SnapOn(timeline)));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", i18n::tr("timeline.time"));

    // Set Key keys the selected nodes where they are (§5.6).
    ImGui::SameLine(0.0f, inset);
    if (KeyButton("##timelinesetkey", setKey, CanSetKey()))
        SetKey();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(i18n::tr("timeline.set_key.tip"), hotkeys::Hotkey::SetKey).c_str());
    // Copy Key beside it: a key from another time or animation, to here (§10.7).
    ImGui::SameLine(0.0f, inner);
    if (IconButton("##timelinecopykey", ui::Icon::CopyKey, ground, !session.Selection().Empty()))
        ctx_.createKeyRequested = true;
    NamedTip("createkey.title", "timeline.create_key.tip", hotkeys::Hotkey::CopyKey);
    // And Multicopy Keys: the same key to any number of times and animations.
    ImGui::SameLine(0.0f, inner);
    if (IconButton("##timelinemulticopy", ui::Icon::MulticopyKeys, ground, !session.Selection().Empty()))
        ctx_.multicopyKeysRequested = true;
    NamedTip("multicopy.title", "timeline.multicopy.tip", hotkeys::Hotkey::MulticopyKeys);

    // One section, on the row or, folded, in the More button's list: there a
    // toggle that wears no word on the row is a checkbox that says its name.
    const auto part = [&](Part which, bool listed) {
        switch (which) {
        case Filter:
            // The filter: which channels count, for display, selection,
            // moving, erasing and Set Key alike (§6.3).
            if (KindToggle("timeline.filter.t", "timeline.filter.t.tip", ui::Colors().translation,
                           timeline.filter & edit::kTrsTranslation))
                timeline.filter ^= edit::kTrsTranslation;
            ImGui::SameLine(0.0f, inner);
            if (KindToggle("timeline.filter.r", "timeline.filter.r.tip", ui::Colors().rotation,
                           timeline.filter & edit::kTrsRotation))
                timeline.filter ^= edit::kTrsRotation;
            ImGui::SameLine(0.0f, inner);
            if (KindToggle("timeline.filter.s", "timeline.filter.s.tip", ui::Colors().scale,
                           timeline.filter & edit::kTrsScale))
                timeline.filter ^= edit::kTrsScale;
            break;
        case Layer: {
            const std::vector<wem::SubTrackContainer>& containers = document.clips[timeline.clip].containers;
            const auto label = [&](u32 c) {
                char text[160];
                std::snprintf(text, sizeof(text), containers[c].name.empty() ? "%u" : "%u  %s", c,
                              containers[c].name.c_str());
                return std::string(text);
            };
            ImGui::SetNextItemWidth(listed ? ui::kTimelineScaleComboWidth : partWidth[Layer]);
            if (ImGui::BeginCombo("##timelinelayer", label(timeline.container).c_str())) {
                for (u32 c = 0; c < containers.size(); ++c)
                    if (ImGui::Selectable(label(c).c_str(), c == timeline.container))
                        timeline.container = c;
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("timeline.layer.tip"));
            break;
        }
        case Scale:
            // The time scale: milliseconds, or frames that every time snaps to.
            ImGui::SetNextItemWidth(listed ? ui::kTimelineScaleComboWidth : partWidth[Scale]);
            if (ImGui::BeginCombo("##timelinescale", ScaleName(timeline.scale, true).c_str())) {
                for (const edit::TimeScale scale : kScales)
                    if (ImGui::Selectable(ScaleName(scale).c_str(), scale == timeline.scale) &&
                        scale != timeline.scale) {
                        timeline.scale = scale;
                        // The playhead onto the new scale's nearest frame.
                        if (edit::FramesPerSecond(scale) != 0)
                            editor.SeekTimeline(std::min(tools::timeline::SnapMs(static_cast<f32>(timeline.ms),
                                                                                 edit::SnapStepMs(timeline), true),
                                                         duration));
                    }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", i18n::tr("timeline.scale.tip"));
            break;
        case Snap: {
            if (listed) {
                ImGui::Checkbox(i18n::tr("timeline.snap"), &timeline.snap);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", i18n::tr("timeline.snap.tip"));
            } else {
                if (IconButton("##timelinesnapon", ui::Icon::Magnet, ground, true, timeline.snap))
                    timeline.snap = !timeline.snap;
                NamedTip("timeline.snap", "timeline.snap.tip");
            }
            ImGui::SameLine(0.0f, inner);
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
            break;
        }
        case Game: {
            bool gamePreview = timeline.gamePreview;
            if (listed) {
                if (ImGui::Checkbox(i18n::tr("timeline.game_preview"), &gamePreview))
                    editor.SetGamePreview(gamePreview);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", i18n::tr("timeline.game_preview.tip"));
            } else {
                if (IconButton("##timelinegame", ui::Icon::Gamepad, ground, true, gamePreview))
                    editor.SetGamePreview(!gamePreview);
                NamedTip("timeline.game_preview", "timeline.game_preview.tip");
            }
            break;
        }
        case Stepped: {
            // Pose to pose (T2): not under Game preview, whose runtime is the game's.
            const bool enabled = !timeline.gamePreview;
            if (listed) {
                ImGui::BeginDisabled(!enabled);
                ImGui::Checkbox(i18n::tr("timeline.stepped"), &timeline.stepped);
                ImGui::EndDisabled();
            } else if (IconButton("##timelinestepped", ui::Icon::Frames, ground, enabled, timeline.stepped)) {
                timeline.stepped = !timeline.stepped;
            }
            NamedTip("timeline.stepped", enabled ? "timeline.stepped.tip" : "timeline.stepped.game",
                     hotkeys::Hotkey::SteppedPreview);
            break;
        }
        default:
            break;
        }
    };
    for (i32 p = 0; p < PartCount; ++p)
        if (partWidth[p] > 0.0f && !folded[p]) {
            SectionGap(partGap[p], partRuled[p]);
            part(static_cast<Part>(p), false);
        }

    if (anyFolded) {
        SectionGap(gap, true);
        if (IconButton("##timelinemore", ui::Icon::More, ground) || shotHoldMore_)
            ImGui::OpenPopup("##timelinemore", ImGuiPopupFlags_NoReopen);
        // The strip is the window's last row, so its list opens upward.
        const ImVec2 corner(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y - inner);
        if (ImGui::IsItemHovered())
            ui::Tooltip(i18n::tr("timeline.more"));
        ImGui::SetNextWindowPos(corner, ImGuiCond_Always, ImVec2(1.0f, 1.0f));
        if (ImGui::BeginPopup("##timelinemore")) {
            for (i32 p = 0; p < PartCount; ++p)
                if (folded[p])
                    part(static_cast<Part>(p), true);
            ImGui::EndPopup();
        }
    }
}

void AnimationTimeline::BuildTransport(edit::EditSession& session, u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    const bool playing = ctx_.app.Edit().TimelinePlaying();
    using hotkeys::Hotkey;

    // The pod: one plate under the seven buttons and Loop, so the transport
    // reads as one thing. Drawn first, at the width they are about to take.
    const f32 frame = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImU32 plate = PlateColour();
    const ImU32 edge = Mixed(plate, ImGui::GetColorU32(ImGuiCol_Text), 0.12f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 lo(at.x, at.y - 3.0f);
    const ImVec2 hi(at.x + TransportWidth(), at.y + frame + 3.0f);
    dl->AddRectFilled(lo, hi, plate, (hi.y - lo.y) * 0.5f);
    dl->AddRect(lo, hi, edge, (hi.y - lo.y) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(at.x + kPodPad, at.y));

    if (IconButton("##tlstart", ui::Icon::GoStart, plate))
        GoToStart();
    KeysTip("timeline.start", Hotkey::GoToStart);
    ImGui::SameLine(0.0f, kPodGap);
    const u32 previous = AdjacentKey(timeline.ms, -1);
    if (IconButton("##tlprevkey", ui::Icon::PrevKey, plate, previous != timeline.ms))
        ctx_.app.Edit().SeekTimeline(previous);
    KeysTip("timeline.prev_key", Hotkey::PreviousKey);
    ImGui::SameLine(0.0f, kPodGap);
    if (IconButton("##tlstepback", ui::Icon::StepBack, plate))
        Step(-1);
    KeysTip("timeline.step_back", Hotkey::StepBack);
    ImGui::SameLine(0.0f, kPodGap);
    if (PlayButton("##tlplay", playing, durationMs > 0))
        TogglePlay();
    KeysTip(playing ? "timeline.stop" : "timeline.play", Hotkey::PlayPause);
    ImGui::SameLine(0.0f, kPodGap);
    if (IconButton("##tlstepforward", ui::Icon::StepForward, plate))
        Step(1);
    KeysTip("timeline.step_forward", Hotkey::StepForward);
    ImGui::SameLine(0.0f, kPodGap);
    const u32 next = AdjacentKey(timeline.ms, 1);
    if (IconButton("##tlnextkey", ui::Icon::NextKey, plate, next != timeline.ms))
        ctx_.app.Edit().SeekTimeline(next);
    KeysTip("timeline.next_key", Hotkey::NextKey);
    ImGui::SameLine(0.0f, kPodGap);
    if (IconButton("##tlend", ui::Icon::GoEnd, plate))
        GoToEnd();
    KeysTip("timeline.end", Hotkey::GoToEnd);

    // Loop is how it plays, so it rides with the transport, past a rule.
    ImGui::SameLine(0.0f, kPodRule);
    const f32 ruleX = std::floor(ImGui::GetCursorScreenPos().x - kPodRule * 0.5f) + 0.5f;
    dl->AddLine(ImVec2(ruleX, at.y + 2.0f), ImVec2(ruleX, at.y + frame - 2.0f), edge);
    if (IconButton("##tlloop", ui::Icon::Loop, plate, true, timeline.loop))
        timeline.loop = !timeline.loop;
    NamedTip("timeline.loop", "timeline.loop.tip");
    // And how fast it plays (EDIT_MODE_ANIMATION_NEXT_PLAN.md T1): the four
    // speeds in a list that opens upward, the strip being the window's last row.
    ImGui::SameLine(0.0f, kPodGap);
    if (SpeedChip("##tlspeed", timeline.speed, plate))
        ImGui::OpenPopup("##tlspeedlist");
    NamedTip("timeline.speed", "timeline.speed.tip");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y - 3.0f), ImGuiCond_Always,
                            ImVec2(0.0f, 1.0f));
    if (ImGui::BeginPopup("##tlspeedlist")) {
        for (const f32 speed : kSpeeds)
            if (ImGui::Selectable(SpeedLabel(speed), speed == timeline.speed))
                timeline.speed = speed;
        ImGui::EndPopup();
    }
    // On to the pod's own edge, which is where the row measures from.
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::Dummy(ImVec2(kPodPad, frame));
}

namespace {

// The first column strictly past @p ms in @p direction, or @p ms when there is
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
    if (const std::vector<edit::TrackLane> lanes = LanesOf(session); !lanes.empty())
        return edit::BuildLaneColumns(session.Document(), session.ModelIndex(), timeline.clip, lanes,
                                       timeline.filter);
    return edit::BuildTrackColumns(session.Document(), session.ModelIndex(), timeline.clip, BarNodes(session),
                                   timeline.filter);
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
    return session && (!session->Selection().Empty() || !LanesOf(*session).empty()) &&
           !ctx_.app.Edit().TimelinePlaying() &&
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
    // The layer's three tracks, at the values they show (TVANIM §6.2).
    if (const edit::TvGame* game = edit::TvGameOf(session.Profile()); game && !LanesOf(session).empty()) {
        const edit::TvSubject subject = edit::TvSubjectOf(document, model, *game, session.Profile(), timeline);
        session.Commit(edit::SetTvKeys(document, model, *game, subject, timeline.clip, editor.PlayheadTime(),
                                       timeline.ms, timeline.filter));
        return;
    }
    // What each node shows now, read the way the renderer plays it (§4.2).
    const edit::NodePose pose = edit::PoseNodes(document, model, editor.PlayheadTime());
    session.Commit(edit::SetKeys(document, model, timeline.clip, session.Selection().Nodes(),
                                 timeline.filter, timeline.ms, pose));
}

// ---- The key selection and its edits (§6.4–6.7) ------------------------------

std::vector<edit::KeyRef> AnimationTimeline::KeysIn(const edit::EditSession& session,
                                                    std::span<const u32> ms) const {
    const edit::TimelineState& timeline = session.Timeline();
    if (const std::vector<edit::TrackLane> lanes = LanesOf(session); !lanes.empty())
        return edit::LaneKeysAt(session.Document(), session.ModelIndex(), timeline.clip, lanes, timeline.filter, ms);
    return edit::KeysAt(session.Document(), session.ModelIndex(), timeline.clip, BarNodes(session), timeline.filter,
                        ms);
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
        // The bar is the nodes' again, and the keys still on it stay picked:
        // with a node added, the ones picked on the others are.
        edit::GiveTrackBarBack(timeline);
        edit::PruneKeys(session.Document(), session.ModelIndex(), timeline.clip, BarNodes(session), timeline.filter,
                        timeline.keys);
        watchedNodes_ = nodes;
        hasAnchor_ = hasAnchor_ && !timeline.keys.empty();
    }
    // A layer whose texture animation went away hands the bar back too.
    const std::vector<edit::TrackLane> lanes = LanesOf(session);
    if (timeline.subject != edit::TimelineSubject::Nodes && lanes.empty()) {
        edit::GiveTrackBarBack(timeline);
        hasAnchor_ = false;
    }
    if (watchedFilter_ != timeline.filter) {
        if (lanes.empty())
            edit::PruneKeys(session.Document(), session.ModelIndex(), timeline.clip, BarNodes(session),
                            timeline.filter, timeline.keys);
        else
            edit::PruneLaneKeys(session.Document(), session.ModelIndex(), timeline.clip, lanes, timeline.filter,
                            timeline.keys);
        watchedFilter_ = timeline.filter;
    }
}

void AnimationTimeline::HandleTrackBar(edit::EditSession& session, const tools::TrackBarResult& bar,
                                       u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    const auto columnMs = [&](i32 column) { return columns_[static_cast<usize>(column)].ms; };
    const auto selected = [&](const edit::KeyRef& key) {
        return std::find(timeline.keys.begin(), timeline.keys.end(), key) != timeline.keys.end();
    };

    // One rule for a click and a box (select_combine.h); Shift+click adds every
    // column from the last click to this one (§6.4).
    if (bar.clickedColumn >= 0 && static_cast<usize>(bar.clickedColumn) < columns_.size()) {
        const u32 ms = columnMs(bar.clickedColumn);
        const edit::SelectCombine combine = edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Click);
        const bool run = combine == edit::SelectCombine::Add && hasAnchor_;
        std::vector<u32> times{ms};
        if (run) {
            times.clear();
            for (const edit::TrackColumn& column : columns_)
                if (column.ms >= std::min(anchorMs_, ms) && column.ms <= std::max(anchorMs_, ms))
                    times.push_back(column.ms);
        }
        edit::CombineKeys(timeline.keys, combine, KeysIn(session, times));
        if (!run) {
            anchorMs_ = ms;
            hasAnchor_ = true;
        }
    }
    if (bar.clickedEmpty && !bar.ctrl && !bar.shift) {
        timeline.keys.clear();
        hasAnchor_ = false;
    }
    // The marquee: every column in the dragged range.
    if (bar.marqueeEnded) {
        std::vector<u32> times;
        for (const edit::TrackColumn& column : columns_)
            times.push_back(column.ms);
        const tools::timeline::ColumnRange range =
            tools::timeline::ColumnsInRange(times, bar.marqueeFromMs, bar.marqueeToMs);
        const std::vector<u32> inside(times.begin() + static_cast<std::ptrdiff_t>(range.first),
                                      times.begin() + static_cast<std::ptrdiff_t>(range.end));
        edit::CombineKeys(timeline.keys, edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Drag),
                          KeysIn(session, inside));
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
        menuFromSheet_ = false;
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
    if (timeline.keys.empty() && dopeEvents_.empty())
        return;
    EditService& editor = ctx_.app.Edit();
    if (editor.TimelinePlaying())
        editor.StopTimeline();
    // Captured on the press and detached for the first edit (§1.5); each frame
    // writes over that base (§5.4). Events alone leave the clip attached.
    keyMove_ = edit::BeginKeyDrag(session.Document(), session.ModelIndex(), timeline.clip, !timeline.keys.empty());
    keyMoveKeys_ = timeline.keys;
    eventsCarried_ = dopeEvents_;
    eventsLanded_ = dopeEvents_;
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
    for (const edit::EventRef& event : eventsCarried_) {
        earliest = std::min(earliest, event.ms);
        latest = std::max(latest, event.ms);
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
    eventsLanded_ = edit::ShiftEvents(document, timeline.clip, eventsCarried_, offset, keyMoveCopy_);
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
        dopeEvents_ = eventsLanded_;
    } else {
        edit::CancelKeyDrag(document, model, keyMove_);
    }
    session.MarkWritten();
    keyMoving_ = false;
    keyMove_ = {};
    keyMoveKeys_.clear();
    keyMoveOffset_ = 0;
    overwritten_.clear();
    eventsCarried_.clear();
    eventsLanded_.clear();
}

void AnimationTimeline::MoveTip(u32 fps) const {
    const u32 at = static_cast<u32>(std::max<i64>(0, static_cast<i64>(keyMoveAnchor_) + keyMoveOffset_));
    ImGui::BeginTooltip();
    if (fps != 0) {
        ImGui::Text(i18n::tr("timeline.frame_at"), TimeText(at, fps).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%+g)", FrameOf(at, fps) - FrameOf(keyMoveAnchor_, fps));
    } else {
        ImGui::Text("%.3f s", static_cast<double>(at) / 1000.0);
        ImGui::SameLine();
        ImGui::TextDisabled("(%+.3f)", static_cast<double>(keyMoveOffset_) / 1000.0);
    }
    if (!overwritten_.empty())
        ImGui::TextColored(ui::ChromeInk(ImVec4(1.0f, 0.45f, 0.35f, 1.0f)), "%s", i18n::tr("timeline.overwrite"));
    ImGui::EndTooltip();
}

void AnimationTimeline::ApplyRuler(edit::EditSession& session, const tools::TrackBarResult& bar, u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    if (bar.seek)
        ctx_.app.Edit().SeekTimeline(Snapped(session, bar.seekMs));
    // The play range (EDIT_MODE_ANIMATION_NEXT_PLAN.md T1), snapped as a seek
    // is; let go with no length, it is none.
    if (bar.rangeChanged) {
        timeline.ranged = true;
        timeline.rangeFrom = std::min(Snapped(session, bar.rangeFromMs), durationMs);
        timeline.rangeTo = std::min(Snapped(session, bar.rangeToMs), durationMs);
        if (bar.rangeEnded && timeline.rangeFrom >= timeline.rangeTo)
            timeline.ranged = false;
    }
    if (bar.rangeCleared)
        timeline.ranged = false;
    if (bar.viewChanged)
        SetView(timeline, bar.view);
    hovered_ = hovered_ || bar.hovered;
}

// ---- The dope sheet (EDIT_MODE_ANIMATION_NEXT_PLAN.md T3) ----------------------

namespace {

/// The lane colour a track's keys take: its transform kind's, or none.
u8 KindOfChannel(const wem::Model& model, u32 channel) {
    const wem::AnimChannel* found = model.animChannels.find(channel);
    if (!found || found->target.kind != wem::TrackTarget::Kind::Node)
        return 0;
    switch (found->target.channel) {
    case wem::Channel::Translation:
        return edit::kTrsTranslation;
    case wem::Channel::Rotation:
        return edit::kTrsRotation;
    case wem::Channel::Scale:
        return edit::kTrsScale;
    default:
        return 0;
    }
}

} // namespace

void AnimationTimeline::BuildResize(edit::EditSession& session, ImVec2 at, f32 width, f32 keysHeight,
                                    f32 rowHeight) {
    edit::TimelineState& timeline = session.Timeline();
    ImGui::SetCursorScreenPos(at);
    ImGui::InvisibleButton("##dopeedge", ImVec2(width, 4.0f));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (hovered && !ImGui::IsItemActive())
        ui::Tooltip(i18n::tr("dope.edge.tip"));
    const f32 y = ImGui::GetIO().MousePos.y;
    const ui::DopeStripRows dope = ui::DopeStripHeights(ctx_.app);
    if (ImGui::IsItemActivated()) {
        resizing_ = true;
        resizeFromY_ = y;
        resizeFromHeight_ = dope.rows == 0 ? keysHeight : rowHeight * static_cast<f32>(dope.rows);
    }
    if (resizing_ && ImGui::IsItemActive() && rowHeight > 0.0f) {
        // Below two rows the sheet is the bar again.
        const i32 rows = static_cast<i32>(std::lround((resizeFromHeight_ + resizeFromY_ - y) / rowHeight));
        timeline.rows = rows < 2 ? 0u : static_cast<u32>(std::min<i32>(rows, static_cast<i32>(edit::kMaxDopeRows)));
    } else if (resizing_) {
        resizing_ = false;
        ctx_.MarkSettingsDirty();
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        timeline.rows = 0;
        ctx_.MarkSettingsDirty();
    }
}

void AnimationTimeline::RefreshDope(const edit::EditSession& session) {
    const edit::TimelineState& timeline = session.Timeline();
    // The rows' nodes: the selection, or what a name's click kept.
    const std::vector<u32>& selected = session.Selection().Nodes();
    if (!dopeHeldFor_.empty() && dopeHeldFor_ != selected) {
        dopeHeld_.clear();
        dopeHeldFor_.clear();
    }
    const std::vector<u32>& nodes = dopeHeldFor_.empty() ? selected : dopeHeld_;
    if (dopeSession_ == &session && dopeGeneration_ == session.Generation() && dopeClip_ == timeline.clip &&
        dopeNodes_ == nodes && dopeOpenBuilt_ == dopeOpen_ && dopeFilter_ == timeline.filter)
        return;
    if (dopeSession_ != &session)
        dopeOpen_.clear();
    // An undo or another clip can take a selected event away.
    if (dopeSession_ != &session || dopeClip_ != timeline.clip)
        dopeEvents_.clear();
    else if (!keyMoving_ && !keyScaling_)
        std::erase_if(dopeEvents_, [&](const edit::EventRef& event) {
            return !edit::HasEvent(session.Document(), timeline.clip, event);
        });
    dopeSession_ = &session;
    dopeGeneration_ = session.Generation();
    dopeClip_ = timeline.clip;
    dopeNodes_ = nodes;
    dopeOpenBuilt_ = dopeOpen_;
    dopeFilter_ = timeline.filter;
    dopeRows_ = edit::DopeRowsOf(session.Document(), session.ModelIndex(), timeline.clip, nodes, dopeOpen_,
                                 timeline.filter);
    dopeTimes_.clear();
    for (const edit::DopeRow& row : dopeRows_)
        dopeTimes_.push_back(edit::RowKeyTimes(session.Document(), timeline.clip, row));
}

void AnimationTimeline::BuildDope(edit::EditSession& session, ImVec2 at, ImVec2 size, f32 rowHeight, u32 durationMs,
                                  const tools::TrackBarStyle& barStyle) {
    edit::TimelineState& timeline = session.Timeline();
    const wem::Model& shape = session.Document().models[session.ModelIndex()];
    if (keyScaling_ && hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
        tools::ResetTrackBar();
        EndKeyScale(session, false);
    }
    RefreshDope(session);
    const f32 ruler = barStyle.rulerHeight;
    const f32 names = std::floor(std::min(ui::kDopeNamesWidth, size.x * 0.3f));
    const i32 count = static_cast<i32>(dopeRows_.size());
    const i32 shown = std::max(1, static_cast<i32>((size.y - ruler) / std::max(rowHeight, 1.0f)));
    dopeFirst_ = std::clamp(dopeFirst_, 0, std::max(0, count - shown));

    // The marks of the rows on screen: selected where any of the row's keys
    // there is, or, while a move is in flight, where they have gone.
    std::vector<edit::KeyRef> chosen;
    if (keyMoving_) {
        for (const edit::KeyRef& key : keyMoveKeys_)
            chosen.push_back({key.channel, static_cast<u32>(std::max<i64>(0, static_cast<i64>(key.ms) + keyMoveOffset_))});
    } else {
        chosen = timeline.keys;
    }
    std::sort(chosen.begin(), chosen.end());
    std::vector<edit::EventRef> chosenEvents = keyMoving_ || keyScaling_ ? eventsLanded_ : dopeEvents_;
    std::sort(chosenEvents.begin(), chosenEvents.end());
    std::vector<std::vector<tools::TimelineColumn>> marks(static_cast<usize>(count));
    std::vector<std::span<const tools::TimelineColumn>> spans(static_cast<usize>(count));
    for (i32 r = dopeFirst_; r < count && r < dopeFirst_ + shown + 1; ++r) {
        const edit::DopeRow& row = dopeRows_[static_cast<usize>(r)];
        const u8 kind = row.kind == edit::DopeRow::Kind::Track ? KindOfChannel(shape, row.channels.front()) : 0;
        std::vector<tools::TimelineColumn>& out = marks[static_cast<usize>(r)];
        for (const u32 ms : dopeTimes_[static_cast<usize>(r)]) {
            const bool selected = std::any_of(row.channels.begin(), row.channels.end(),
                                              [&](u32 channel) {
                                                  return std::binary_search(chosen.begin(), chosen.end(),
                                                                            edit::KeyRef{channel, ms});
                                              }) ||
                                  std::any_of(row.events.begin(), row.events.end(), [&](u32 node) {
                                      return std::binary_search(chosenEvents.begin(), chosenEvents.end(),
                                                                edit::EventRef{node, ms});
                                  });
            out.push_back({ms, kind, selected,
                           keyMoving_ && std::binary_search(overwritten_.begin(), overwritten_.end(), ms)});
        }
        spans[static_cast<usize>(r)] = out;
    }

    tools::KeyRowsStyle style;
    style.bar = barStyle;
    style.rowHeight = rowHeight;
    style.firstRow = dopeFirst_;
    u32 from = std::numeric_limits<u32>::max(), to = 0;
    for (const edit::KeyRef& key : keyScaling_ ? keyScaleKeys_ : timeline.keys) {
        from = std::min(from, key.ms);
        to = std::max(to, key.ms);
    }
    for (const edit::EventRef& event : keyScaling_ ? eventsCarried_ : dopeEvents_) {
        from = std::min(from, event.ms);
        to = std::max(to, event.ms);
    }
    style.scalable = !keyMoving_ && from < to;
    style.selectionFromMs = from;
    style.selectionToMs = to;

    BuildDopeNames(session, at, ImVec2(names, size.y), ruler, rowHeight);
    ImGui::SetCursorScreenPos(ImVec2(at.x + names, at.y));
    if (!style.bar.view.Whole())
        ImGui::SetNextItemAllowOverlap();
    const tools::KeyRowsResult sheet =
        tools::KeyRows("##dopesheet", timeline.ms, durationMs, spans, style, ImVec2(size.x - names, size.y));
    barMin_ = ImGui::GetItemRectMin();
    barMax_ = ImGui::GetItemRectMax();
    barDurationMs_ = durationMs;
    ApplyRuler(session, sheet.bar, durationMs);
    HandleDope(session, sheet, durationMs);
    BuildFit(session, ruler);
    BuildSaid(session, ruler);
    if (sheet.scrollRows != 0)
        dopeFirst_ = std::clamp(dopeFirst_ + sheet.scrollRows, 0, std::max(0, count - shown));

    const u32 fps = edit::FramesPerSecond(timeline.scale);
    if (keyMoving_) {
        MoveTip(fps);
    } else if (keyScaling_) {
        ImGui::SetTooltip("%s x%.2f", i18n::tr("dope.scale"), static_cast<double>(keyScaleFactor_));
    } else if (sheet.hoveredRow >= 0 && sheet.bar.hoveredColumn >= 0 && !sheet.bar.marquee &&
               !ImGui::IsPopupOpen("##keymenu") && static_cast<usize>(sheet.hoveredRow) < dopeRows_.size()) {
        const edit::DopeRow& row = dopeRows_[static_cast<usize>(sheet.hoveredRow)];
        const std::vector<u32>& times = dopeTimes_[static_cast<usize>(sheet.hoveredRow)];
        if (static_cast<usize>(sheet.bar.hoveredColumn) < times.size()) {
            const u32 ms = times[static_cast<usize>(sheet.bar.hoveredColumn)];
            ImGui::BeginTooltip();
            if (fps != 0)
                ImGui::Text(i18n::tr("timeline.frame_at"), TimeText(ms, fps).c_str());
            else
                ImGui::Text("%.3f s", static_cast<double>(ms) / 1000.0);
            char line[96];
            const std::span<const u32> at(&ms, 1);
            std::snprintf(line, sizeof(line), i18n::tr("dope.keys_here"),
                          static_cast<int>(edit::RowKeysAt(session.Document(), timeline.clip, row, at).size() +
                                           edit::RowEventsAt(session.Document(), timeline.clip, row, at).size()));
            ImGui::TextUnformatted(line);
            ImGui::EndTooltip();
        }
    }
}

void AnimationTimeline::HandleDope(edit::EditSession& session, const tools::KeyRowsResult& sheet, u32 durationMs) {
    edit::TimelineState& timeline = session.Timeline();
    const wem::Document& document = session.Document();
    const tools::TrackBarResult& bar = sheet.bar;
    // What a row holds at a column: its keys, and its events.
    struct Picked {
        std::vector<edit::KeyRef> keys;
        std::vector<edit::EventRef> events;
        bool Empty() const { return keys.empty() && events.empty(); }
    };
    const auto pickedAt = [&](i32 row, i32 column) -> Picked {
        if (row < 0 || static_cast<usize>(row) >= dopeRows_.size() || column < 0 ||
            static_cast<usize>(column) >= dopeTimes_[static_cast<usize>(row)].size())
            return {};
        const u32 ms = dopeTimes_[static_cast<usize>(row)][static_cast<usize>(column)];
        const edit::DopeRow& at = dopeRows_[static_cast<usize>(row)];
        const std::span<const u32> times(&ms, 1);
        return {edit::RowKeysAt(document, timeline.clip, at, times),
                edit::RowEventsAt(document, timeline.clip, at, times)};
    };
    const auto boxed = [&](u32 first, u32 last, f32 fromMs, f32 toMs) -> Picked {
        return {edit::KeysInBox(document, timeline.clip, dopeRows_, first, last, fromMs, toMs),
                edit::EventsInBox(document, timeline.clip, dopeRows_, first, last, fromMs, toMs)};
    };
    const auto selected = [&](const edit::KeyRef& key) {
        return std::binary_search(timeline.keys.begin(), timeline.keys.end(), key);
    };
    const auto eventSelected = [&](const edit::EventRef& event) {
        return std::binary_search(dopeEvents_.begin(), dopeEvents_.end(), event);
    };
    // The keys and the events are one catch: a toggle takes them out only when
    // it holds all of both.
    const auto take = [&](edit::SelectCombine combine, const Picked& picked) {
        combine = edit::SettledCombine(combine, !picked.Empty() &&
                                                    std::all_of(picked.keys.begin(), picked.keys.end(), selected) &&
                                                    std::all_of(picked.events.begin(), picked.events.end(), eventSelected));
        edit::CombineKeys(timeline.keys, combine, picked.keys);
        edit::CombineKeys(dopeEvents_, combine, picked.events);
    };
    std::sort(timeline.keys.begin(), timeline.keys.end());
    std::sort(dopeEvents_.begin(), dopeEvents_.end());

    // A click takes a row's keys at a time; Shift adds the row's keys from the
    // last click's time to this one's.
    if (bar.clickedColumn >= 0 && sheet.clickedRow >= 0 && static_cast<usize>(sheet.clickedRow) < dopeTimes_.size() &&
        static_cast<usize>(bar.clickedColumn) < dopeTimes_[static_cast<usize>(sheet.clickedRow)].size()) {
        const u32 ms = dopeTimes_[static_cast<usize>(sheet.clickedRow)][static_cast<usize>(bar.clickedColumn)];
        const edit::SelectCombine combine = edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Click);
        const bool run = combine == edit::SelectCombine::Add && hasAnchor_;
        const u32 row = static_cast<u32>(sheet.clickedRow);
        take(combine, run ? boxed(row, row, static_cast<f32>(std::min(anchorMs_, ms)),
                                  static_cast<f32>(std::max(anchorMs_, ms)))
                          : pickedAt(sheet.clickedRow, bar.clickedColumn));
        if (!run) {
            anchorMs_ = ms;
            hasAnchor_ = true;
        }
    }
    if (bar.clickedEmpty && !bar.ctrl && !bar.shift) {
        take(edit::SelectCombine::Replace, {});
        hasAnchor_ = false;
    }
    // The marquee: the keys of every row it crosses, in its time.
    if (bar.marqueeEnded && sheet.marqueeRows.first <= sheet.marqueeRows.last) {
        take(edit::CombineOf(bar.ctrl, bar.shift, edit::SelectGesture::Drag),
             boxed(static_cast<u32>(sheet.marqueeRows.first), static_cast<u32>(sheet.marqueeRows.last),
                   bar.marqueeFromMs, bar.marqueeToMs));
    }
    if (bar.doubleClickedColumn >= 0)
        if (const Picked picked = pickedAt(sheet.doubleClickedRow, bar.doubleClickedColumn); !picked.keys.empty())
            keyProperties_.Open(picked.keys.front());
    // A right-click takes the row's keys there first, when none was selected,
    // and the menu acts on them.
    if (bar.rightClicked) {
        const Picked picked = pickedAt(sheet.rightClickedRow, bar.rightClickedColumn);
        menuKeys_ = picked.keys;
        menuEvents_ = picked.events;
        menuOnColumn_ = !picked.Empty();
        menuFromSheet_ = true;
        if (menuOnColumn_) {
            menuMs_ = !picked.keys.empty() ? picked.keys.front().ms : picked.events.front().ms;
            if (std::none_of(picked.keys.begin(), picked.keys.end(), selected) &&
                std::none_of(picked.events.begin(), picked.events.end(), eventSelected)) {
                take(edit::SelectCombine::Replace, picked);
                anchorMs_ = menuMs_;
                hasAnchor_ = true;
            }
        }
        openMenu_ = true;
    }

    // A move, as the bar's: the selection, whatever rows it is in.
    if (bar.moveBegan) {
        const std::vector<u32>* times = sheet.moveRow >= 0 && static_cast<usize>(sheet.moveRow) < dopeTimes_.size()
                                            ? &dopeTimes_[static_cast<usize>(sheet.moveRow)]
                                            : nullptr;
        BeginKeyMove(session, bar.copy,
                     times && bar.moveColumn >= 0 && static_cast<usize>(bar.moveColumn) < times->size()
                         ? (*times)[static_cast<usize>(bar.moveColumn)]
                         : 0);
    }
    if (bar.moving && keyMoving_)
        UpdateKeyMove(session, bar, durationMs);
    if (bar.moveEnded)
        EndKeyMove(session, true);

    // A scale (D5): the selection's times about the end not in hand, each
    // frame on the press's state, one entry on the release.
    if (sheet.scaleBegan && (!timeline.keys.empty() || !dopeEvents_.empty())) {
        EditService& editor = ctx_.app.Edit();
        if (editor.TimelinePlaying())
            editor.StopTimeline();
        keyScale_ = edit::BeginKeyDrag(session.Document(), session.ModelIndex(), timeline.clip, !timeline.keys.empty());
        keyScaleKeys_ = timeline.keys;
        keyScaleMoves_.clear();
        keyScaleFactor_ = 1.0f;
        eventsCarried_ = dopeEvents_;
        eventsLanded_ = dopeEvents_;
        keyScaling_ = true;
        session.MarkWritten();
    }
    if (sheet.scaling && keyScaling_ && sheet.scaleFactor != keyScaleFactor_) {
        keyScaleFactor_ = sheet.scaleFactor;
        edit::ResetKeyDrag(session.Document(), session.ModelIndex(), keyScale_);
        keyScaleMoves_ = edit::ScaleKeyTimes(session.Document(), session.ModelIndex(), timeline.clip, keyScaleKeys_,
                                             static_cast<i32>(sheet.scalePivotMs), keyScaleFactor_);
        eventsLanded_ = edit::ScaleEventTimes(session.Document(), timeline.clip, eventsCarried_,
                                              static_cast<i32>(sheet.scalePivotMs), keyScaleFactor_);
        session.MarkWritten();
    }
    if (sheet.scaleEnded)
        EndKeyScale(session, true);
}

void AnimationTimeline::EndKeyScale(edit::EditSession& session, bool keep) {
    if (!keyScaling_)
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (keep && keyScaleFactor_ != 1.0f) {
        edit::AnimEdit edit = edit::DiffClips(document, model, keyScale_.before);
        if (!edit.empty())
            edit.moved = keyScaleMoves_;
        session.Commit(std::move(edit));
        dopeEvents_ = eventsLanded_;
    } else {
        edit::CancelKeyDrag(document, model, keyScale_);
    }
    session.MarkWritten();
    keyScaling_ = false;
    keyScale_ = {};
    keyScaleKeys_.clear();
    keyScaleMoves_.clear();
    keyScaleFactor_ = 1.0f;
    eventsCarried_.clear();
    eventsLanded_.clear();
}

void AnimationTimeline::EraseSelectedKeys() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || keyMoving_)
        return;
    edit::TimelineState& timeline = session->Timeline();
    if (timeline.keys.empty() && dopeEvents_.empty())
        return;
    const std::vector<edit::KeyRef> keys = timeline.keys;
    const std::vector<edit::EventRef> events = dopeEvents_;
    // The sheet's events with the keys, as one entry.
    session->BeginGroup(i18n::tr("timeline.delete_keys"));
    if (!keys.empty())
        session->Commit(edit::EraseKeys(session->Document(), session->ModelIndex(), timeline.clip, keys));
    if (!events.empty())
        session->Commit(edit::EraseEvents(session->Document(), session->ModelIndex(), timeline.clip, events));
    session->EndGroup();
    dopeEvents_.clear();
}

void AnimationTimeline::CopyKeys() {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session || keyMoving_ || keyScaling_)
        return;
    const edit::TimelineState& timeline = session->Timeline();
    edit::KeyClipboard copied = edit::CopyKeysToClipboard(session->Document(), session->ModelIndex(), timeline.clip,
                                                          timeline.keys, dopeEvents_, session->Serial());
    if (copied.empty()) {
        Say(i18n::tr("timeline.copy.none"));
        return;
    }
    char text[128];
    std::snprintf(text, sizeof(text), i18n::tr("timeline.copied"), copied.Count());
    edit::SharedKeyClipboard() = std::move(copied);
    Say(text);
}

void AnimationTimeline::PasteKeys() {
    EditService& editor = ctx_.app.Edit();
    edit::EditSession* session = editor.Session();
    if (!session || keyMoving_ || keyScaling_ || editor.TimelinePlaying())
        return;
    edit::TimelineState& timeline = session->Timeline();
    const std::vector<edit::TrackLane> lanes = LanesOf(*session);
    const std::vector<u32> nodes = session->Selection().Nodes();
    edit::KeyPasteOutcome pasted =
        edit::PasteKeys(session->Document(), session->ModelIndex(), timeline.clip, timeline.ms,
                        edit::SharedKeyClipboard(), {session->Serial(), nodes, lanes, timeline.container});
    using enum edit::KeyPasteRefusal;
    switch (pasted.refusal) {
    case None:
        break;
    case Empty:
        Say(i18n::tr("timeline.paste.empty"));
        return;
    case NoClip:
        return;
    case Rig: {
        char text[512];
        std::snprintf(text, sizeof(text), i18n::tr("timeline.paste.rig"), i18n::tr("workshop.tool.anim_transfer"));
        Say(text);
        return;
    }
    case NoTrack:
        Say(i18n::tr("timeline.paste.no_track"));
        return;
    case Clock:
        Say(i18n::tr("timeline.paste.clock"));
        return;
    case Past:
        Say(i18n::tr("timeline.paste.all_past"));
        return;
    }
    session->Commit(std::move(pasted.edit));
    // On nodes the bar does not show, it shows them: keys nobody sees are not
    // left picked under Delete.
    const std::vector<u32> shown = BarNodes(*session);
    if (lanes.empty() && std::any_of(pasted.nodes.begin(), pasted.nodes.end(), [&](u32 node) {
            return std::find(shown.begin(), shown.end(), node) == shown.end();
        }))
        session->Selection().SetAll(pasted.nodes);
    timeline.keys = std::move(pasted.keys);
    if (lanes.empty())
        edit::PruneKeys(session->Document(), session->ModelIndex(), timeline.clip, BarNodes(*session), timeline.filter,
                        timeline.keys);
    else
        edit::PruneLaneKeys(session->Document(), session->ModelIndex(), timeline.clip, lanes, timeline.filter,
                            timeline.keys);
    dopeEvents_ = timeline.rows != 0 ? std::move(pasted.events) : std::vector<edit::EventRef>{};
    char text[256];
    if (pasted.past != 0)
        std::snprintf(text, sizeof(text), i18n::tr("timeline.paste.past"), pasted.past);
    else if (pasted.unplaced != 0)
        std::snprintf(text, sizeof(text), i18n::tr("timeline.paste.unplaced"), pasted.unplaced);
    else
        return said_.clear();
    Say(text);
}

void AnimationTimeline::BuildContextMenu(edit::EditSession& session) {
    track_ui::BuildNoneConfirm(session, noneConfirm_);
    if (openMenu_) {
        ImGui::OpenPopup("##keymenu");
        openMenu_ = false;
    }
    if (shotHoldMenu_) {
        // Every frame: a window appearing takes focus and closes popups. And
        // the harness has no pointer, so the menu stands over its column.
        ImGui::OpenPopup("##keymenu", ImGuiPopupFlags_NoReopen);
        const tools::timeline::TimeAxis axis{barMin_.x, barMax_.x, barDurationMs_, ViewOf(session.Timeline())};
        ImGui::SetNextWindowPos(ImVec2(tools::timeline::MsToX(axis, static_cast<f32>(menuMs_)), barMin_.y),
                                ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    }
    if (!ImGui::BeginPopup("##keymenu"))
        return;
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    edit::TimelineState& timeline = session.Timeline();
    const wem::NodeTree* tree = session.Nodes();
    const std::vector<edit::TrackLane> lanes = LanesOf(session);
    const std::string subjectName = lanes.empty() ? std::string() : SubjectName(session);

    if (ImGui::MenuItem(i18n::tr("timeline.delete_keys"), hotkeys::Label(hotkeys::Hotkey::Delete).c_str(), false,
                        !timeline.keys.empty() || !dopeEvents_.empty()))
        EraseSelectedKeys();
    if (ImGui::MenuItem(i18n::tr("timeline.copy_keys"), hotkeys::Label(hotkeys::Hotkey::KeysCopy).c_str(), false,
                        !timeline.keys.empty() || !dopeEvents_.empty()))
        CopyKeys();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(i18n::tr("timeline.copy_keys.tip"));
    if (ImGui::MenuItem(i18n::tr("timeline.paste_keys"), hotkeys::Label(hotkeys::Hotkey::KeysPaste).c_str(), false,
                        !edit::SharedKeyClipboard().empty() && !ctx_.app.Edit().TimelinePlaying()))
        PasteKeys();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(i18n::tr("timeline.paste_keys.tip"));
    ImGui::Separator();
    // §10.7: a pose from anywhere to here, from the strip it lands on.
    if (ImGui::MenuItem(i18n::tr("timeline.create_key"), hotkeys::Label(hotkeys::Hotkey::CopyKey).c_str(), false,
                        !session.Selection().Empty()))
        ctx_.createKeyRequested = true;
    if (ImGui::MenuItem(i18n::tr("timeline.multicopy"), hotkeys::Label(hotkeys::Hotkey::MulticopyKeys).c_str(), false,
                        !session.Selection().Empty()))
        ctx_.multicopyKeysRequested = true;
    // A breakdown at the playhead (P1); its key holds one and sets the share.
    if (ImGui::BeginMenu(i18n::tr("timeline.tween"), !session.Selection().Empty())) {
        for (const i32 percent : {25, 50, 75}) {
            char label[32];
            std::snprintf(label, sizeof(label), "%d %%", percent);
            if (ImGui::MenuItem(label))
                session.Commit(edit::TweenKeys(document, model, timeline.clip, session.Selection().Nodes(),
                                               timeline.filter, timeline.ms, static_cast<f32>(percent) / 100.0f));
        }
        ImGui::EndMenu();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(i18n::tr("timeline.tween.tip"), hotkeys::Hotkey::Tween).c_str());
    // The play range (T1): from the selected keys' first to their last, or none.
    u32 keysFrom = std::numeric_limits<u32>::max(), keysTo = 0;
    for (const edit::KeyRef& key : timeline.keys) {
        keysFrom = std::min(keysFrom, key.ms);
        keysTo = std::max(keysTo, key.ms);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(i18n::tr("timeline.range.from_keys"), nullptr, false, keysFrom < keysTo)) {
        timeline.ranged = true;
        timeline.rangeFrom = keysFrom;
        timeline.rangeTo = keysTo;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(i18n::tr("timeline.range.tip"));
    if (ImGui::MenuItem(i18n::tr("timeline.range.clear"), nullptr, false, timeline.ranged))
        timeline.ranged = false;
    // Hold in Place over the range, or the selected keys' span (K4).
    if (ImGui::MenuItem(i18n::tr("ik.hold.menu"), nullptr, false,
                        !session.Selection().Empty() && (edit::HasRange(timeline) || keysFrom < keysTo)))
        ctx_.holdRequested = true;
    if (menuOnColumn_) {
        // A sheet's row names its own keys there.
        const std::vector<edit::KeyRef> keys =
            menuFromSheet_ ? menuKeys_ : KeysIn(session, std::span<const u32>(&menuMs_, 1));
        // One entry per key in the column, each opening that key (§6.7).
        if (ImGui::BeginMenu(i18n::tr("timeline.key_properties"), !keys.empty())) {
            for (const edit::KeyRef& key : keys) {
                const std::string label =
                    KeyLabel(document, model, tree, key, lanes, subjectName) + "##kp" + std::to_string(key.channel);
                if (ImGui::MenuItem(label.c_str()))
                    keyProperties_.Open(key);
            }
            ImGui::EndMenu();
        }
        // One submenu per channel keyed in the column, listing the six; a pick
        // applies to the channel in every animation (§3.6), or under StarCraft
        // II in this one.
        if (ImGui::BeginMenu(i18n::tr("timeline.controller"), !keys.empty())) {
            ImGui::TextDisabled("%s", i18n::tr(track_ui::ControllerReachKey(document)));
            for (const edit::KeyRef& key : keys) {
                const wem::AnimChannel* found = document.models[model].animChannels.find(key.channel);
                if (!found)
                    continue;
                const wem::AnimChannel channel = *found;
                const std::string label =
                    KeyLabel(document, model, tree, key, lanes, subjectName) + "##ctl" + std::to_string(key.channel);
                if (!ImGui::BeginMenu(label.c_str()))
                    continue;
                const edit::Controller current = edit::ShownController(document, model, channel, timeline.clip);
                for (const edit::Controller controller : kControllers) {
                    const char* refused = ControllerRefusalKey(controller, channel);
                    if (ImGui::MenuItem(i18n::tr(ControllerNameKey(controller)), nullptr, controller == current,
                                        refused == nullptr) &&
                        controller != current) {
                        if (controller == edit::Controller::None)
                            track_ui::AskNone(noneConfirm_, document, model, channel.id, timeline.clip,
                                              KeyLabel(document, model, tree, key, lanes, subjectName));
                        else
                            session.Commit(edit::PickController(document, model, channel.id, timeline.clip, controller));
                    }
                    track_ui::ControllerItemTip(controller, refused, wem::GameOf(document.defaultProfile));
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
