#include "ui/create_key_dialog.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/anim_pose.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_state.h"
#include "edit/timeline_state.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "ui/node_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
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

} // namespace

CreateKeyDialog::CreateKeyDialog(UiContext& ctx, NodeOverlay& overlay)
    : ctx_(ctx), overlay_(overlay) {}

void CreateKeyDialog::Open() {
    edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    TakeSource(*session);
    destinationMs_ = static_cast<i32>(session->Timeline().ms);
    open_ = true;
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
    ctx_.createKeySource = nullptr;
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
    char title[128];
    std::snprintf(title, sizeof(title), "%s###createkey", i18n::tr("createkey.title"));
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
        if (fps == 0) {
            ImGui::InputInt(i18n::tr(msKey), &ms, 1, 33);
            ms = std::clamp(ms, 0, endMs);
            return;
        }
        const i32 lastFrame = static_cast<i32>(static_cast<i64>(endMs) * fps / 1000);
        i32 frame = std::clamp(static_cast<i32>(std::llround(static_cast<f64>(ms) * fps / 1000.0)), 0, lastFrame);
        ImGui::InputInt(i18n::tr(framesKey), &frame, 1, 10);
        frame = std::clamp(frame, 0, lastFrame);
        ms = static_cast<i32>(std::llround(static_cast<f64>(frame) * 1000.0 / fps));
    };
    timeField("createkey.source_time", "createkey.source_time.frames", sourceMs_,
              static_cast<i32>(edit::ClipMs(document.clips[source_])));
    session->State<CopyKeySource>() = {sourceName_, sourceMs_};
    // The source's own clock at that time; the other stays at the playhead.
    const edit::PoseTime sourceTime = edit::SourceTime(document, model, source_, static_cast<u32>(sourceMs_),
                                                       app.Edit().PlayheadTime());

    const bool destinationOk = edit::IsModelClip(document, model, timeline.clip);
    const i32 destinationEnd =
        destinationOk ? static_cast<i32>(edit::ClipMs(document.clips[timeline.clip])) : 0;
    timeField("createkey.destination", "createkey.destination.frames", destinationMs_, destinationEnd);
    ImGui::SameLine();
    if (ImGui::SmallButton(i18n::tr("createkey.playhead")))
        destinationMs_ = static_cast<i32>(timeline.ms);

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
                const std::string why = overlay_.KeyRefusalFor(*session, onto, kind);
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
        const edit::NodePose now =
            edit::PoseNodes(document, model, edit::PoseTime{timeline.clip, at, static_cast<i32>(at)});
        session->Commit(edit::CreateKeys(document, model, timeline.clip, selected, filter, at,
                                         source, now,
                                         mirror_ ? std::optional<edit::MirrorAxis>(axis)
                                                 : std::nullopt,
                                         source_));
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
