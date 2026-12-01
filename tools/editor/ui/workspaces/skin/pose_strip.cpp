#include "ui/workspaces/skin/pose_strip.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_clip_read.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/skin_pose.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspaces/skin/skin_overlay.h"

#include "imgui_palette.h"
#include "imgui_ribbon.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

/// The strip's switch: the Pose glyph and its words, in the accent while on.
bool SwitchButton(const char* id, const char* label, bool on) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 h = ImGui::GetFrameHeight();
    const f32 pad = style.FramePadding.x;
    const f32 glyph = std::floor(h * 0.8f);
    const ImVec2 text = ImGui::CalcTextSize(label);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(pad * 3.0f + glyph + text.x, h));
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiCol fill = on ? ImGuiCol_ButtonActive : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button;
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(fill), style.FrameRounding);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const f32 cy = std::floor((p0.y + p1.y) * 0.5f);
    ui::DrawIcon(dl, ui::Icon::Pose, ImVec2(std::floor(p0.x + pad + glyph * 0.5f), cy), h, ink);
    dl->AddText(ImVec2(std::floor(p0.x + pad * 2.0f + glyph), std::floor(cy - text.y * 0.5f)), ink, label);
    return pressed;
}

/// A word on the view's plate that is a button: the plate is dark under either
/// interface, so it wears the well's ink until the pointer lights it.
bool PlateWord(const char* id, const char* label, bool enabled = true) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 text = ImGui::CalcTextSize(label);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(text.x + style.FramePadding.x * 2.0f, ImGui::GetFrameHeight()));
    const bool lit = enabled && ImGui::IsItemHovered();
    ImGui::EndDisabled();
    const ImVec2 p0 = ImGui::GetItemRectMin();
    const ImVec2 p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, lit ? ImGui::GetColorU32(ImGuiCol_ButtonHovered) : IM_COL32(255, 255, 255, 26),
                      style.FrameRounding);
    const ImU32 ink = lit ? ImGui::GetColorU32(ImGuiCol_Text) : enabled ? ui::WellInk() : ui::WellInkQuiet();
    dl->AddText(ImVec2(std::floor(p0.x + style.FramePadding.x), std::floor((p0.y + p1.y - text.y) * 0.5f)), ink, label);
    return pressed && enabled;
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

        // Test Pose is a mode with one way in and out on the strip: off, the
        // model is at rest and nothing else is offered; on, everything after
        // this poses it, and none of it is the model.
        if (SwitchButton("##skin.pose.test", T("skin.pose.test"), pose.testing))
            overlay_.SetTestPose(!pose.testing);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.pose.test.tip"));
        if (!pose.testing) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", T("skin.pose.test.off"));
            lastRight_ = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
            stripWidth_ = ImGui::GetWindowWidth();
            ImGui::End();
            return;
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("|");
        ImGui::SameLine();

        // The base. Rest's tooltip says why the surface does not move when a
        // weight changes, because the question will come (§11.1).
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
        ImGui::SetNextItemWidth(ui::RibbonMetrics().railW * 1.6f);
        if (ImGui::BeginCombo("##skin.pose.clip", preview)) {
            const auto row = [&](u32 clip) {
                if (clip >= document.clips.size())
                    return;
                ImGui::PushID(static_cast<int>(clip));
                if (ImGui::Selectable(document.clips[clip].name.c_str(), clip == pose.clip)) {
                    pose.clip = clip;
                    pose.ms = 0;
                }
                ImGui::PopID();
            };
            for (const u32 clip : clips.animations)
                row(clip);
            for (const u32 clip : clips.globalLoops)
                row(clip);
            ImGui::EndCombo();
        }

        // The scrub, in seconds, as the Animations timeline reads them. It takes
        // what the fixed tail leaves, measured first, so no control can be
        // pushed off the strip's edge again (EDIT_MODE_SKIN_UX_DESIGN.md §8).
        const u32 duration = named ? edit::ClipMs(document.clips[pose.clip]) : 0;
        ImGui::SameLine();
        const f32 scrub = std::max(ImGui::GetFontSize() * 5.0f,
                                   ImGui::GetContentRegionAvail().x - TailWidth() -
                                       ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(scrub);
        i32 ms = static_cast<i32>(pose.ms);
        char label[32];
        std::snprintf(label, sizeof(label), "%.3f s", static_cast<double>(ms) / 1000.0);
        if (ImGui::SliderInt("##skin.pose.ms", &ms, 0, static_cast<i32>(duration), label)) {
            pose.ms = static_cast<u32>(std::max(ms, 0));
            pose.playing = false;
        }
        ImGui::SameLine();
        // While it plays, nothing edits, as in Animations.
        if (ui::RibbonIconButton("##skin.pose.play", pose.playing ? ui::Icon::Pause : ui::Icon::Play,
                                 T(pose.playing ? "skin.pose.pause" : "skin.pose.play"), !pose.rest && hasClips) ==
            ui::RibbonPress::Main)
            pose.playing = !pose.playing;
        ImGui::EndDisabled();

        BuildFlex();
        BuildPoses();
        // Where the last control ended, for the harness (G-U6).
        lastRight_ = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        stripWidth_ = ImGui::GetWindowWidth();
    }
    ImGui::End();
    if (session->PoseStrip().testing)
        BuildPlate(*session);
}

void PoseStrip::BuildPlate(edit::EditSession& session) {
    // Under the viewport bar, where the eye already is: a window of its own, as
    // the bar is, so a click on it is not a click in the view.
    const ui::Rect view = ui::ViewportRect(ctx_.app);
    ImGui::SetNextWindowPos(ImVec2(view.min.x + ui::kViewportLabelInset,
                                   view.min.y + ui::kViewportLabelInset * 2.0f + ImGui::GetFrameHeight()));
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavInputs;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ui::Rgba& plate = ui::kViewportLabelPlate;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(plate.r, plate.g, plate.b, plate.a));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style.FramePadding.x, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, style.FrameRounding);
    const bool shown = ImGui::Begin("##skintestposeplate", nullptr, kFlags);
    // The ground is drawn: what is on it asks the interface's own, which is
    // how the palette tells light from dark.
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    if (shown) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, ui::AccentInk(0.55f));
        ImGui::TextUnformatted(T("skin.pose.test"));
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, ui::WellInkQuiet());
        ImGui::TextUnformatted(T("skin.pose.test.note"));
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (PlateWord("##plate.reset", T("skin.pose.reset"), !session.PoseStrip().deltas.empty()))
            overlay_.ResetPose();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("skin.pose.reset.tip"));
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        if (PlateWord("##plate.exit", T("skin.pose.test.exit")))
            overlay_.SetTestPose(false);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", hotkeys::WithKeys(T("skin.pose.test.exit.tip"), hotkeys::Hotkey::SkinPoseTool).c_str());
    }
    ImGui::End();
}

f32 PoseStrip::TailWidth() const {
    // Every control after the scrub, as BuildFlex and BuildPoses draw them.
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 fh = ImGui::GetFrameHeight();
    const f32 gap = style.ItemSpacing.x;
    const f32 bar = ImGui::CalcTextSize("|").x;
    const auto button = [&](const char* key) { return ImGui::CalcTextSize(T(key)).x + style.FramePadding.x * 2.0f; };
    f32 w = fh;                                                             // Play
    w += gap + bar;                                                         // |
    w += gap + fh + style.ItemInnerSpacing.x + ImGui::CalcTextSize(T("skin.pose.flex")).x; // Flex
    w += gap + std::floor(fh * 1.5f);                                       // Flex ▾
    w += gap + fh;                                                          // Flex play
    w += gap + fh;                                                          // Stress
    w += gap + bar;                                                         // |
    w += gap + fh;                                                          // Reset
    w += gap + button("skin.pose.poses");                                   // Poses
    return w + gap;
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
    using Press = ui::RibbonPress;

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
    // Its motion, axis, limits, phase and the joint, behind one arrow: they
    // trailed across the strip, and at 1280 half of them were off its edge.
    ImGui::SameLine();
    if (ui::RibbonIconButton("##skin.flex.options", ui::Icon::Settings, T("skin.pose.flex.options"), true, false,
                             true) != Press::None)
        ImGui::OpenPopup("##skin.flex.menu");
    const ui::PopupAnchor anchor = ui::RibbonIconAnchor();
    // A popup under a strip at the bottom of the window opens upward: the
    // anchor's flip handles right, and the window's own clamp handles down.
    ui::SetNextPopupUnder(anchor);
    if (ImGui::BeginPopup("##skin.flex.menu")) {
        const f32 field = ImGui::GetFontSize() * 7.0f;
        const char* motions[] = {T("skin.pose.motion.bend"), T("skin.pose.motion.twist"),
                                 T("skin.pose.motion.spin"), T("skin.pose.motion.slide")};
        i32 motion = static_cast<i32>(flex.motion);
        ImGui::SetNextItemWidth(field);
        if (ImGui::Combo(T("skin.pose.motion"), &motion, motions, IM_ARRAYSIZE(motions)))
            flex.motion = static_cast<wem::JointMotion>(motion);
        const char* axes[] = {T("skin.pose.axis.x"), T("skin.pose.axis.y"), T("skin.pose.axis.z"),
                              T("skin.pose.axis.along"), T("skin.pose.axis.across")};
        i32 axis = static_cast<i32>(flex.axis);
        ImGui::SetNextItemWidth(field);
        if (ImGui::Combo(T("skin.pose.axis"), &axis, axes, IM_ARRAYSIZE(axes))) {
            flex.axis = static_cast<edit::FlexAxis>(axis);
            flex.stressAxis = {0, 0, 0};
        }
        // Spin reads neither limit, so they are not offered for it (§11.3).
        ImGui::BeginDisabled(flex.motion == wem::JointMotion::Spin);
        f32 range[2] = {flex.low, flex.high};
        ImGui::SetNextItemWidth(field);
        if (ImGui::DragFloat2(T("skin.pose.limits.label"), range, 1.0f, -360.0f, 360.0f, "%.0f")) {
            flex.low = std::min(range[0], range[1]);
            flex.high = std::max(range[0], range[1]);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("skin.pose.limits"));
        ImGui::EndDisabled();
        // The scrub, which is what holds a bone at one moment to look at.
        ImGui::SetNextItemWidth(field);
        ImGui::SliderFloat(T("skin.pose.phase"), &flex.phase, 0.0f, 1.0f, "%.2f");
        // The joint: what this bone's motion IS, saved on it (§9.3).
        ImGui::Separator();
        const u32 bone = session->PrimaryBone();
        const bool hasBone = bone < mdl.nodes.size() && mdl.nodes.nodes[bone].kind == wem::NodeKind::Bone;
        wem::Joint ignored;
        // Across depends on the view, so there is no joint that means it.
        const bool savable = hasBone && edit::JointOfFlex(flex, ignored);
        if (ImGui::MenuItem(T("skin.pose.joint.save"), nullptr, false, savable))
            overlay_.SaveJoint();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("skin.pose.joint.tip"));
        if (ImGui::MenuItem(T("skin.pose.joint.clear"), nullptr, false,
                            hasBone && mdl.nodes.nodes[bone].skin.joint.has_value()))
            overlay_.ClearJoint();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ui::RibbonIconButton("##skin.flex.play", flex.playing ? ui::Icon::Pause : ui::Icon::Play,
                             T(flex.playing ? "skin.pose.pause" : "skin.pose.play")) == Press::Main)
        flex.playing = !flex.playing;
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (ui::RibbonIconButton("##skin.stress", ui::Icon::Stress, T(running ? "skin.pose.stress.stop" : "skin.pose.stress.tip"),
                             true, running) == Press::Main) {
        if (running)
            overlay_.StopStress();
        else
            overlay_.StartStress();
    }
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
    if (ui::RibbonIconButton("##skin.pose.reset", ui::Icon::Restart, T("skin.pose.reset.tip"), !strip.deltas.empty()) ==
        ui::RibbonPress::Main)
        overlay_.ResetPose();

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
                std::snprintf(renameName_, sizeof(renameName_), "%s", mdl.testPoses[p].name.c_str());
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
        if ((ImGui::Button(T("skin.pose.poses.save")) || entered) && name_[0] != 0 && renaming_ == ~0u) {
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
