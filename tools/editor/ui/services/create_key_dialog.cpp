#include "ui/services/create_key_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_clip_read.h"
#include "edit/anim_pose.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "edit/timeline_state.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/services/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
// The mixed state of a column's checkbox over the rows shown:
// ImGuiItemFlags_MixedValue lives here.
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

const char* NameOf(const wem::NodeTree& tree, u32 node) {
    const wem::Node& here = tree.nodes[node];
    return here.name.empty() ? wem::ToString(here.kind) : here.name.c_str();
}

/// Where the last copy in a document was taken from (`EditSession::State`): one
/// key goes to playhead after playhead without being named again. The clip by
/// its name, which an animation added or removed since does not move.
struct CopyKeySource {
    std::string clip;
    i32 ms = 0;
};

/// The places Multicopy Keys last had ticked in a document, kept as the source
/// is: each clip's by its name.
struct MulticopyPicks {
    struct Times {
        bool start = false;
        bool end = false;
        bool at = false;
        /// The time of its own, or -1 until one is given: the playhead's.
        i32 atMs = -1;
    };
    std::map<std::string, Times> clips;
};

bool Contains(std::string_view text, std::string_view needle) {
    if (needle.empty())
        return true;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

/// @p ms as the timeline's scale holds it within a clip @p endMs long: itself,
/// or the millisecond its nearest whole frame lands on.
i32 OnScale(i32 ms, i32 endMs, u32 fps) {
    if (fps == 0)
        return std::clamp(ms, 0, endMs);
    const i32 lastFrame = static_cast<i32>(static_cast<i64>(endMs) * fps / 1000);
    const i32 frame = std::clamp(static_cast<i32>(std::llround(static_cast<f64>(ms) * fps / 1000.0)), 0, lastFrame);
    return static_cast<i32>(std::llround(static_cast<f64>(frame) * 1000.0 / fps));
}

/// A time's field in the timeline's scale: milliseconds, or whole frames of
/// it. @p steps gives it its two buttons.
bool TimeInput(const char* label, i32& ms, i32 endMs, u32 fps, bool steps = true) {
    if (fps == 0) {
        const bool changed = ImGui::InputInt(label, &ms, steps ? 1 : 0, steps ? 33 : 0);
        ms = std::clamp(ms, 0, endMs);
        return changed;
    }
    const i32 lastFrame = static_cast<i32>(static_cast<i64>(endMs) * fps / 1000);
    i32 frame = std::clamp(static_cast<i32>(std::llround(static_cast<f64>(ms) * fps / 1000.0)), 0, lastFrame);
    const bool changed = ImGui::InputInt(label, &frame, steps ? 1 : 0, steps ? 10 : 0);
    frame = std::clamp(frame, 0, lastFrame);
    ms = static_cast<i32>(std::llround(static_cast<f64>(frame) * 1000.0 / fps));
    return changed;
}

/// Multicopy Keys' destinations: each of @p rows with its start, its end and a
/// time of its own to tick, under a row that ticks a column for every clip
/// @p filter shows. Returns the places ticked, shown or not, each once.
std::vector<edit::KeyPlace> BuildPlaces(edit::EditSession& session, std::span<const u32> rows, char* filter,
                                        usize filterSize) {
    const wem::Document& document = session.Document();
    const u32 fps = edit::FramesPerSecond(session.Timeline().scale);
    const i32 playhead = static_cast<i32>(session.Timeline().ms);
    MulticopyPicks& picks = session.State<MulticopyPicks>();
    using Times = MulticopyPicks::Times;
    const auto endOf = [&](u32 clip) { return static_cast<i32>(edit::ClipMs(document.clips[clip])); };
    const auto timesOf = [&](u32 clip) {
        const auto found = picks.clips.find(document.clips[clip].name);
        return found != picks.clips.end() ? found->second : Times{};
    };
    const auto atOf = [&](u32 clip, const Times& times) {
        return OnScale(times.atMs < 0 ? playhead : times.atMs, endOf(clip), fps);
    };

    ImGui::SeparatorText(i18n::tr("multicopy.destinations"));
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    ImGui::InputTextWithHint("##multicopyfilter", i18n::tr("multicopy.filter"), filter, filterSize);
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("multicopy.clear")))
        picks.clips.clear();
    std::vector<u32> shown;
    for (const u32 clip : rows)
        if (Contains(document.clips[clip].name, filter))
            shown.push_back(clip);

    const f32 inner = ImGui::GetStyle().ItemInnerSpacing.x;
    const ImVec2 size(ui::kMulticopyListWidth, ImGui::GetFrameHeightWithSpacing() * (ui::kMulticopyListRows + 2.0f));
    if (ImGui::BeginTable("##multicopyplaces", 4,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter, size)) {
        ImGui::TableSetupScrollFreeze(0, 2);
        ImGui::TableSetupColumn(i18n::tr("multicopy.animation"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(i18n::tr("multicopy.start"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(i18n::tr("multicopy.end"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(i18n::tr(fps == 0 ? "multicopy.at" : "multicopy.at.frames"),
                                ImGuiTableColumnFlags_WidthFixed,
                                ImGui::GetFrameHeight() + inner + ui::kMulticopyTimeWidth);
        ImGui::TableHeadersRow();

        // The row over them: a column of every clip shown, at one press.
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", i18n::tr("multicopy.all_shown"));
        ImGui::BeginDisabled(shown.empty());
        const auto every = [&](const char* id, bool Times::* field) {
            ImGui::TableNextColumn();
            usize on = 0;
            for (const u32 clip : shown)
                on += timesOf(clip).*field ? 1 : 0;
            bool all = !shown.empty() && on == shown.size();
            ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, on != 0 && !all);
            if (ImGui::Checkbox(id, &all))
                for (const u32 clip : shown)
                    picks.clips[document.clips[clip].name].*field = all;
            ImGui::PopItemFlag();
        };
        every("##allstart", &Times::start);
        every("##allend", &Times::end);
        every("##allat", &Times::at);
        // And one time for them all, each clip keeping it within its length.
        i32 allMs = shown.empty() ? 0 : atOf(shown.front(), timesOf(shown.front()));
        i32 longest = 0;
        for (const u32 clip : shown)
            longest = std::max(longest, endOf(clip));
        ImGui::SameLine(0.0f, inner);
        ImGui::SetNextItemWidth(ui::kMulticopyTimeWidth);
        if (TimeInput("##allatms", allMs, longest, fps, false))
            for (const u32 clip : shown) {
                Times& times = picks.clips[document.clips[clip].name];
                times.at = true;
                times.atMs = allMs;
            }
        ImGui::EndDisabled();

        for (const u32 clip : shown) {
            Times times = timesOf(clip);
            bool changed = false;
            ImGui::PushID(static_cast<int>(clip));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(document.clips[clip].name.c_str());
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("##start", &times.start);
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("##end", &times.end);
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox("##at", &times.at);
            ImGui::SameLine(0.0f, inner);
            ImGui::SetNextItemWidth(ui::kMulticopyTimeWidth);
            // A time typed is a time wanted: it ticks its box.
            i32 ms = atOf(clip, times);
            if (TimeInput("##atms", ms, endOf(clip), fps, false)) {
                times.at = true;
                times.atMs = ms;
                changed = true;
            }
            if (changed)
                picks.clips[document.clips[clip].name] = times;
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    std::vector<edit::KeyPlace> places;
    std::vector<u32> keyed;
    for (const u32 clip : rows) {
        const Times times = timesOf(clip);
        if (times.start)
            places.push_back({clip, 0});
        if (times.end)
            places.push_back({clip, static_cast<u32>(endOf(clip))});
        if (times.at)
            places.push_back({clip, static_cast<u32>(atOf(clip, times))});
        if (times.start || times.end || times.at)
            keyed.push_back(clip);
    }
    std::sort(places.begin(), places.end());
    places.erase(std::unique(places.begin(), places.end()), places.end());
    if (places.empty()) {
        ui::Warn(ui::kWarnAmber, i18n::tr("multicopy.none"));
    } else {
        char line[160];
        std::snprintf(line, sizeof(line), i18n::tr("multicopy.summary"), static_cast<int>(places.size()),
                      static_cast<int>(keyed.size()));
        ImGui::TextDisabled("%s", line);
    }
    return places;
}

} // namespace

CreateKeyDialog::CreateKeyDialog(UiContext& ctx, NodeOverlay& overlay)
    : ctx_(ctx), overlay_(overlay) {}

void CreateKeyDialog::Open(bool many) {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    TakeSource(*session);
    destinationMs_ = static_cast<i32>(session->Timeline().ms);
    many_ = many;
    open_ = true;
}

void CreateKeyDialog::OpenManyForShot() {
    Open(true);
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    const wem::Document& document = session->Document();
    MulticopyPicks& picks = session->State<MulticopyPicks>();
    for (const u32 clip : edit::ListTimelineClips(document, session->ModelIndex()).animations) {
        MulticopyPicks::Times& times = picks.clips[document.clips[clip].name];
        times.start = true;
        times.end = clip == session->Timeline().clip;
    }
}

void CreateKeyDialog::TakeSource(edit::EditSession& session) {
    const CopyKeySource& kept = session.State<CopyKeySource>();
    sourceOf_ = session.Serial();
    sourceName_ = kept.clip;
    sourceMs_ = kept.ms;
    // A document's first: its timeline's clip. Any other is found by its name.
    source_ = kept.clip.empty() ? session.Timeline().clip : wem::kInvalidIndex;
}

void CreateKeyDialog::Build() {
    // The Animations panel's pose rows set both again while one is hovered.
    ctx_.createKeySource = nullptr;
    ctx_.createKeyNodes = nullptr;
    if (!open_)
        return;
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (!session || state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations ||
        !session->Nodes()) {
        open_ = false;
        return;
    }
    wem::Document& document = session->Document();
    const u32 model = session->ModelIndex();
    const wem::NodeTree& tree = *session->Nodes();
    const edit::TimelineState& timeline = session->Timeline();
    const std::vector<u32>& selected = session->Selection().Nodes();
    const edit::TimelineClips clips = edit::ListTimelineClips(document, model);

    // Another tab's document has a source of its own.
    if (session->Serial() != sourceOf_)
        TakeSource(*session);
    // The source is kept across openings, and an animation added or removed
    // since renumbers the clips: it is the one of its name, wherever that is now.
    if (!sourceName_.empty() &&
        (!edit::IsModelClip(document, model, source_) || document.clips[source_].name != sourceName_)) {
        source_ = wem::kInvalidIndex;
        for (const std::vector<u32>* list : {&clips.animations, &clips.globalLoops})
            for (const u32 clip : *list)
                if (source_ == wem::kInvalidIndex && document.clips[clip].name == sourceName_)
                    source_ = clip;
    }
    // Any clip of the model: an animation poses the channels the animations
    // key, a global loop the ones it runs. A source that stopped being one (a
    // delete, an undo) falls back to the first there is.
    if (!edit::IsModelClip(document, model, source_))
        source_ = !clips.animations.empty()    ? clips.animations.front()
                  : !clips.globalLoops.empty() ? clips.globalLoops.front()
                                               : wem::kInvalidIndex;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    // Two windows to the layout, each where it was left: one is far the taller.
    char title[128];
    std::snprintf(title, sizeof(title), "%s###%s", i18n::tr(many_ ? "multicopy.title" : "createkey.title"),
                  many_ ? "multicopykeys" : "createkey");
    if (!ui::BeginToolWindow(title, &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }

    if (source_ == wem::kInvalidIndex) {
        ImGui::TextUnformatted(i18n::tr("createkey.no_source"));
        if (ImGui::Button(i18n::tr("app.close"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
            open_ = false;
        ImGui::End();
        return;
    }

    // ---- Where the pose comes from, and where it goes ----
    ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
    if (ImGui::BeginCombo(i18n::tr("createkey.source"), document.clips[source_].name.c_str())) {
        const auto item = [&](u32 clip) {
            ImGui::PushID(static_cast<int>(clip));
            if (ImGui::Selectable(document.clips[clip].name.c_str(), clip == source_))
                source_ = clip;
            ImGui::PopID();
        };
        // The timeline's own list: the global loops under their header.
        for (const u32 clip : clips.animations)
            item(clip);
        if (!clips.globalLoops.empty()) {
            ImGui::SeparatorText(i18n::tr("timeline.global_loops"));
            for (const u32 clip : clips.globalLoops)
                item(clip);
        }
        ImGui::EndCombo();
    }
    sourceName_ = document.clips[source_].name;
    // A time in the timeline's scale: milliseconds, or whole frames of it,
    // held as the millisecond each frame lands on.
    const u32 fps = edit::FramesPerSecond(timeline.scale);
    const auto timeField = [&](const char* msKey, const char* framesKey, i32& ms, i32 endMs) {
        ImGui::SetNextItemWidth(ui::kSettingsFieldWidth);
        TimeInput(i18n::tr(fps == 0 ? msKey : framesKey), ms, endMs, fps);
    };
    timeField("createkey.source_time", "createkey.source_time.frames", sourceMs_,
              static_cast<i32>(edit::ClipMs(document.clips[source_])));
    session->State<CopyKeySource>() = {sourceName_, sourceMs_};
    // The source's own clock at that time; the other stays at the playhead.
    const edit::PoseTime sourceTime = edit::SourceTime(document, model, source_, static_cast<u32>(sourceMs_),
                                                       app.Edit().PlayheadTime());

    bool destinationOk = edit::IsModelClip(document, model, timeline.clip);
    // The clip the refusals below are asked of. Multicopy Keys lists the clips
    // on the source's clock, the only ones that can take its keys: every
    // animation, or the global loop itself. Each refuses what the first does.
    u32 asked = timeline.clip;
    std::vector<edit::KeyPlace> places;
    if (many_) {
        const std::vector<u32> rows =
            wem::IsGlobalLoop(document.clips[source_]) ? std::vector<u32>{source_} : clips.animations;
        places = BuildPlaces(*session, rows, filter_, sizeof(filter_));
        asked = rows.front();
        destinationOk = !places.empty();
    } else {
        const i32 destinationEnd =
            destinationOk ? static_cast<i32>(edit::ClipMs(document.clips[timeline.clip])) : 0;
        timeField("createkey.destination", "createkey.destination.frames", destinationMs_, destinationEnd);
        ImGui::SameLine();
        if (ImGui::SmallButton(i18n::tr("createkey.playhead")))
            destinationMs_ = static_cast<i32>(timeline.ms);
    }

    // ---- What is written ----
    ImGui::Checkbox(i18n::tr("timeline.channel.translation"), &translation_);
    ImGui::SameLine();
    ImGui::Checkbox(i18n::tr("timeline.channel.rotation"), &rotation_);
    ImGui::SameLine();
    ImGui::Checkbox(i18n::tr("timeline.channel.scale"), &scale_);
    const u8 filter = static_cast<u8>((translation_ ? edit::kTrsTranslation : 0) |
                                      (rotation_ ? edit::kTrsRotation : 0) |
                                      (scale_ ? edit::kTrsScale : 0));

    // The mirror is the model's own — the axis the Skin workspace mirrors a
    // Warcraft III character across — and the pairs are shown before they are
    // used, because the pairing is a heuristic.
    const auto axis = static_cast<edit::MirrorAxis>(session->SkinTools().mirrorAxis);
    ImGui::Checkbox(i18n::tr("createkey.mirror"), &mirror_);
    // Each key's two ends: the node its pose is read from, and where it LANDS,
    // its pair under Mirror and itself otherwise. What the destination refuses
    // below is asked of the landing, not of the selection — a pair's channel
    // can be on a global loop when its source's is not.
    std::vector<std::pair<u32, u32>> writes;
    for (const u32 node : selected)
        writes.push_back({node, node});
    if (mirror_) {
        const edit::MirrorPlan plan = edit::PlanMirror(tree, selected, axis);
        writes = plan.pairs;
        char heading[128];
        std::snprintf(heading, sizeof(heading), i18n::tr("createkey.pairs"),
                      static_cast<int>(plan.pairs.size()), static_cast<int>(plan.unmatched.size()));
        ImGui::SameLine();
        if (ImGui::TreeNode("##createkeypairs", "%s", heading)) {
            for (const auto& [from, onto] : plan.pairs)
                ImGui::Text("%s \xE2\x86\x92 %s", NameOf(tree, from), NameOf(tree, onto));
            for (const u32 node : plan.unmatched)
                ui::Warn(ui::kWarnAmber, (std::string(NameOf(tree, node)) + ": " +
                                          i18n::tr("createkey.no_mirror"))
                                             .c_str());
            ImGui::TreePop();
        }
    }

    // ---- What it will refuse, said before OK ----
    bool posed = false;
    bool anything = false;
    if (selected.empty()) {
        ui::Warn(ui::kWarnAmber, i18n::tr("createkey.select"));
    } else {
        for (const auto& [from, onto] : writes) {
            for (const u8 kind : {edit::kTrsTranslation, edit::kTrsRotation, edit::kTrsScale}) {
                // A channel on the other clock is not the source's to give,
                // so the destination is not asked about it.
                if (!(filter & kind) || !edit::PosesChannel(document, model, source_, from, kind))
                    continue;
                posed = true;
                const std::string why = overlay_.KeyRefusalFor(*session, asked, onto, kind);
                if (why.empty()) {
                    anything = true;
                    continue;
                }
                ui::Warn(ui::kWarnAmber, (std::string(NameOf(tree, onto)) + ": " + why).c_str());
            }
        }
        if (!posed && filter != 0 && !writes.empty()) {
            char line[320];
            std::snprintf(line, sizeof(line), i18n::tr("createkey.not_posed"), document.clips[source_].name.c_str());
            ui::Warn(ui::kWarnAmber, line);
        }
    }

    ImGui::Separator();
    ImGui::BeginDisabled(!anything || filter == 0 || !destinationOk);
    if (ImGui::Button(i18n::tr("createkey.ok"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
        const u32 at = static_cast<u32>(destinationMs_);
        const edit::NodePose source = edit::PoseNodes(document, model, sourceTime);
        const std::optional<edit::MirrorAxis> mirrored =
            mirror_ ? std::optional<edit::MirrorAxis>(axis) : std::nullopt;
        if (many_) {
            session->Commit(edit::CopyKeysTo(document, model, places, selected, filter, source, mirrored, source_));
        } else {
            const edit::NodePose now =
                edit::PoseNodes(document, model, edit::PoseTime{timeline.clip, at, static_cast<i32>(at)});
            session->Commit(
                edit::CreateKeys(document, model, timeline.clip, selected, filter, at, source, now, mirrored, source_));
        }
        open_ = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)))
        open_ = false;
    ImGui::End();

    // The pose about to be pasted, standing beside the pose there now (§10.7):
    // the overlay draws it next frame as a ghost of the selection's subtree.
    if (open_) {
        sourcePose_ = edit::PoseNodes(document, model, sourceTime);
        ctx_.createKeySource = &sourcePose_;
    }
}

} // namespace whiteout::flakes
