#include "ui/pose_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_edits.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "localization.h"
#include "ui/skin_overlay.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

const char* T(const char* key) {
    return i18n::tr(key);
}

} // namespace

void PoseStrip::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Skin || !session)
        return;

    // The timeline's own rectangle, which this workspace has instead of it
    // (EDIT_MODE_SKIN_DESIGN.md §11.1).
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 height = ui::ChromeBottom(app);
    const f32 left = vp->WorkPos.x + ui::RibbonMetrics().railW;
    const f32 width =
        std::max(1.0f, vp->WorkSize.x - ui::RibbonMetrics().railW - ui::InspectorWidth(app));
    ImGui::SetNextWindowPos(ImVec2(left, vp->WorkPos.y + vp->WorkSize.y - height));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##skinposestrip", nullptr, kFlags)) {
        edit::PoseStripState& pose = session->PoseStrip();
        const wem::Document& document = session->Document();
        const edit::TimelineClips clips =
            edit::ListTimelineClips(document, session->ModelIndex());

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(T("skin.pose.label"));
        ImGui::SameLine();

        // Rest is where the workspace opens. The tooltip says why the surface
        // does not move when a weight changes, because the question will come
        // (§11.1).
        if (ImGui::RadioButton(T("skin.pose.rest"), pose.rest) && !pose.rest) {
            pose.rest = true;
            pose.playing = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.pose.rest.tip"));
        ImGui::SameLine();

        const bool hasClips = !clips.animations.empty() || !clips.globalLoops.empty();
        ImGui::BeginDisabled(!hasClips);
        if (ImGui::RadioButton(T("skin.pose.animation"), !pose.rest) && pose.rest) {
            pose.rest = false;
            if (!edit::IsModelClip(document, session->ModelIndex(), pose.clip)) {
                pose.clip = !clips.animations.empty() ? clips.animations.front()
                                                      : clips.globalLoops.front();
                pose.ms = 0;
            }
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(pose.rest || !hasClips);
        const bool named = edit::IsModelClip(document, session->ModelIndex(), pose.clip);
        const char* preview = named ? document.clips[pose.clip].name.c_str() : "";
        ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 2.0f);
        if (ImGui::BeginCombo("##skin.pose.clip", preview)) {
            const auto row = [&](u32 clip) {
                if (clip >= document.clips.size())
                    return;
                if (ImGui::Selectable(document.clips[clip].name.c_str(), clip == pose.clip)) {
                    pose.clip = clip;
                    pose.ms = 0;
                }
            };
            for (const u32 clip : clips.animations)
                row(clip);
            for (const u32 clip : clips.globalLoops)
                row(clip);
            ImGui::EndCombo();
        }

        // The scrub, in seconds, as the Animations timeline reads them.
        const u32 duration = named ? edit::ClipMs(document.clips[pose.clip]) : 0;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        i32 ms = static_cast<i32>(pose.ms);
        char label[32];
        std::snprintf(label, sizeof(label), "%.3f s", static_cast<double>(ms) / 1000.0);
        if (ImGui::SliderInt("##skin.pose.ms", &ms, 0, static_cast<i32>(duration), label)) {
            pose.ms = static_cast<u32>(std::max(ms, 0));
            pose.playing = false;
        }
        ImGui::SameLine();
        // While it plays, nothing edits, as in Animations.
        if (ImGui::Button(pose.playing ? T("skin.pose.pause") : T("skin.pose.play")))
            pose.playing = !pose.playing;
        ImGui::EndDisabled();

        BuildFlex();
        BuildPoses();
    }
    ImGui::End();
}

// ---- Flex, the joint and the stress test (§9.3, §11.3) ----------------------

void PoseStrip::BuildFlex() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::PoseStripState& strip = session->PoseStrip();
    edit::FlexState& flex = strip.flex;
    const bool running = strip.stress.running;

    ImGui::SameLine();
    ImGui::TextUnformatted("|");
    ImGui::SameLine();
    ImGui::BeginDisabled(running);
    // Flex is a toggle, not a button: it writes a delta every frame while it is
    // on, and off leaves the hand moves alone (§11.3).
    if (ImGui::Checkbox(T("skin.pose.flex"), &flex.on) && !flex.on)
        edit::ReleaseFlex(strip.deltas, strip.flexHeld);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.pose.flex.tip"));

    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.4f);
    const char* motions[] = {T("skin.pose.motion.bend"), T("skin.pose.motion.twist"),
                             T("skin.pose.motion.spin"), T("skin.pose.motion.slide")};
    i32 motion = static_cast<i32>(flex.motion);
    if (ImGui::Combo("##skin.flex.motion", &motion, motions, IM_ARRAYSIZE(motions)))
        flex.motion = static_cast<wem::JointMotion>(motion);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.2f);
    const char* axes[] = {T("skin.pose.axis.x"), T("skin.pose.axis.y"), T("skin.pose.axis.z"),
                          T("skin.pose.axis.along"), T("skin.pose.axis.across")};
    i32 axis = static_cast<i32>(flex.axis);
    if (ImGui::Combo("##skin.flex.axis", &axis, axes, IM_ARRAYSIZE(axes))) {
        flex.axis = static_cast<edit::FlexAxis>(axis);
        flex.stressAxis = {0, 0, 0};
    }

    // Spin reads neither limit, so they are not offered for it (§11.3).
    ImGui::SameLine();
    ImGui::BeginDisabled(flex.motion == wem::JointMotion::Spin);
    f32 range[2] = {flex.low, flex.high};
    ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.8f);
    if (ImGui::DragFloat2("##skin.flex.range", range, 1.0f, -360.0f, 360.0f, "%.0f")) {
        flex.low = std::min(range[0], range[1]);
        flex.high = std::max(range[0], range[1]);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.pose.limits"));
    ImGui::EndDisabled();

    // The scrub, which is what holds a bone at one moment to look at.
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.5f);
    ImGui::SliderFloat("##skin.flex.phase", &flex.phase, 0.0f, 1.0f, "");
    ImGui::SameLine();
    if (ImGui::Button(flex.playing ? T("skin.pose.pause") : T("skin.pose.play")))
        flex.playing = !flex.playing;

    // The joint: what this bone's motion IS, saved on it (§9.3).
    const u32 bone = session->PrimaryBone();
    const bool hasBone = bone < mdl.nodes.size() &&
                         mdl.nodes.nodes[bone].kind == wem::NodeKind::Bone;
    ImGui::SameLine();
    if (ImGui::Button(T("skin.pose.joint")))
        ImGui::OpenPopup("##skin.joint");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.pose.joint.tip"));
    if (ImGui::BeginPopup("##skin.joint")) {
        wem::Joint ignored;
        // Across depends on the view, so there is no joint that means it.
        const bool savable = hasBone && edit::JointOfFlex(flex, ignored);
        ImGui::BeginDisabled(!savable);
        if (ImGui::MenuItem(T("skin.pose.joint.save")))
            overlay_.SaveJoint();
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!hasBone || !mdl.nodes.nodes[bone].skin.joint.has_value());
        if (ImGui::MenuItem(T("skin.pose.joint.clear")))
            overlay_.ClearJoint();
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (running) {
        if (ImGui::Button(T("skin.pose.stress.stop")))
            overlay_.StopStress();
    } else if (ImGui::Button(T("skin.pose.stress"))) {
        overlay_.StartStress();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("skin.pose.stress.tip"));
}

// ---- Reset and the saved poses (§11.1, §11.5) -----------------------------

void PoseStrip::BuildPoses() {
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session)
        return;
    wem::Model& mdl = session->Document().models[session->ModelIndex()];
    edit::PoseStripState& strip = session->PoseStrip();

    ImGui::SameLine();
    ImGui::TextUnformatted("|");
    ImGui::SameLine();
    ImGui::BeginDisabled(strip.deltas.empty());
    if (ImGui::Button(T("skin.pose.reset")))
        overlay_.ResetPose();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("skin.pose.reset.tip"));

    // Any bone moved by hand makes this a test pose. It is not a third radio
    // button, so it is said here instead (§11.1).
    if (!strip.deltas.empty()) {
        ImGui::SameLine();
        ImGui::TextUnformatted(T("skin.pose.test"));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.pose.test.tip"));
    }

    ImGui::SameLine();
    if (ImGui::Button(T("skin.pose.poses")))
        ImGui::OpenPopup("##skin.poses");
    if (ImGui::BeginPopup("##skin.poses")) {
        if (mdl.testPoses.empty())
            ImGui::TextDisabled("%s", T("skin.pose.poses.none"));
        for (u32 p = 0; p < mdl.testPoses.size(); ++p) {
            ImGui::PushID(static_cast<i32>(p));
            if (renaming_ == p) {
                ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 3.0f);
                if (ImGui::InputText("##rename", renameName_, sizeof(renameName_),
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
                    overlay_.RenamePose(p, renameName_);
                    renaming_ = ~0u;
                }
            } else if (ImGui::Selectable(mdl.testPoses[p].name.c_str())) {
                overlay_.RecallPose(p);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(T("skin.pose.poses.rename"))) {
                renaming_ = p;
                std::snprintf(renameName_, sizeof(renameName_), "%s",
                              mdl.testPoses[p].name.c_str());
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(T("skin.pose.poses.delete")))
                overlay_.DeletePose(p);
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 3.0f);
        const bool entered = renaming_ == ~0u &&
                             ImGui::InputText("##skin.pose.name", name_, sizeof(name_),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        // Not while a rename is open: Save would take the name being typed there.
        ImGui::BeginDisabled(name_[0] == 0 || renaming_ != ~0u);
        if ((ImGui::Button(T("skin.pose.poses.save")) || entered) && name_[0] != 0 &&
            renaming_ == ~0u) {
            overlay_.SavePose(name_);
            name_[0] = 0;
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    } else {
        renaming_ = ~0u;
    }
}

} // namespace whiteout::flakes
