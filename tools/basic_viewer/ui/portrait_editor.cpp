#include "ui/portrait_editor.h"

#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/portrait.h"
#include "edit/scene_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/hotkeys.h"
#include "ui/portrait_overlay.h"
#include "ui/ui_context.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <variant>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegrees = 3.14159265f / 180.0f;
/// A photographer's lenses, in 35 mm-equivalent millimetres.
constexpr i32 kLenses[] = {24, 35, 50, 85, 135};

const char* T(const char* key) {
    return i18n::tr(key);
}

void Tip(const char* key) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(key));
}

void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

/// The camera as the panel shows it: a field mid-drag's value, else the model's.
const wem::Node& Shown(const WorkshopState& ws, const wem::NodeTree& tree, u32 camera) {
    return ws.portraitLive ? *ws.portraitLive : tree.nodes[camera];
}

wem::CameraPayload LensOf(const wem::Node& node) {
    const auto* payload = std::get_if<wem::CameraPayload>(&node.payload);
    return payload ? *payload : wem::CameraPayload{};
}

wem::Node WithLens(wem::Node node, const wem::CameraPayload& lens) {
    if (auto* payload = std::get_if<wem::CameraPayload>(&node.payload))
        *payload = lens;
    return node;
}

/// A dragged field: shown live while held, journalled once on release.
void Live(ViewerApp& app, u32 camera, wem::Node value) {
    WorkshopState& ws = app.Edit().Workshop();
    if (ImGui::IsItemActive())
        ws.portraitLive = std::move(value);
    if (ImGui::IsItemDeactivated()) {
        if (ws.portraitLive)
            PortraitOverlay::CommitCamera(app, camera, std::move(*ws.portraitLive));
        ws.portraitLive.reset();
    }
}

} // namespace

PortraitEditor::PortraitEditor(UiContext& ctx) : ctx_(ctx) {}

void PortraitEditor::Build(edit::EditSession& session) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    Note("portrait.intro");
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const u32 camera = PortraitOverlay::CameraOf(tree, ws, session.DrawnProfile());
    // A field let go of on another camera, or one undone away.
    if (ws.portraitLive && (camera == wem::kInvalidNode || !ImGui::IsAnyItemActive()))
        ws.portraitLive.reset();
    BuildCamera(session, camera);
    if (camera != wem::kInvalidNode) {
        BuildLens(session, camera);
        BuildPlace(session, camera);
    }
    BuildPose();
    BuildStudio();
}

void PortraitEditor::BuildCamera(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::NodeTree& tree = model.nodes;
    const std::vector<u32> cameras = edit::CameraNodes(tree, session.DrawnProfile());

    ImGui::SeparatorText(T("portrait.camera"));
    if (cameras.empty()) {
        Note("portrait.camera.none");
        if (ImGui::Button(T("portrait.camera.new")))
            PortraitOverlay::NewCamera(app);
        Tip("portrait.camera.new.tip");
        return;
    }

    const auto label = [&](u32 node) {
        std::string text = tree.nodes[node].name;
        if (node == cameras.front())
            text += std::string("  ") + T("portrait.camera.first");
        return text;
    };
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (ImGui::BeginCombo("##camera", label(camera).c_str())) {
        for (const u32 node : cameras) {
            ImGui::PushID(static_cast<int>(node));
            if (ImGui::Selectable(label(node).c_str(), node == camera)) {
                ws.portraitCamera = node;
                ws.portraitLive.reset();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("portrait.camera.pick.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("portrait.camera.new")))
        PortraitOverlay::NewCamera(app);
    Tip("portrait.camera.new.tip");

    if (camera != cameras.front()) {
        Note("portrait.camera.not_first");
        if (ImGui::Button(T("portrait.camera.make_first"))) {
            wem::Document& document = session.Document();
            edit::SceneImageEdit step;
            step.before = std::make_shared<const wem::Document>(document);
            wem::Document after = document;
            if (edit::MakePortraitCamera(after, session.ModelIndex(), camera)) {
                step.after = std::make_shared<const wem::Document>(std::move(after));
                step.model = session.ModelIndex();
                step.renumbersNodes = true;
                document = *step.after;
                session.Commit(std::move(step));
                ws.portraitCamera = cameras.front();
                app.Edit().SyncIfStale();
                // The model was replaced whole: nothing read from it above holds.
                return;
            }
        }
        Tip("portrait.camera.make_first.tip");
    }

    // The name, typed: the game looks a portrait's camera up by place, not
    // name, so any name nothing else has will do.
    if (nameOf_ != camera || (!ImGui::IsAnyItemActive() && !nameRefused_)) {
        name_ = tree.nodes[camera].name;
        nameOf_ = camera;
    }
    if (nameRefused_)
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(120, 30, 30, 255));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputText(T("portrait.camera.name"), &name_);
    if (nameRefused_)
        ImGui::PopStyleColor();
    Tip("portrait.camera.name.tip");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const bool same = name_ == tree.nodes[camera].name;
        nameRefused_ = !same && (name_.empty() || name_.size() > edit::kMaxNodeNameBytes ||
                                 edit::NodeNameTaken(tree, name_));
        if (!same && !nameRefused_) {
            wem::Node value = tree.nodes[camera];
            value.name = name_;
            PortraitOverlay::CommitCamera(app, camera, std::move(value));
        }
    }
    if (!edit::PlaceableCamera(tree, camera))
        Note("portrait.camera.fixed");
}

void PortraitEditor::BuildLens(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const wem::Node& node = Shown(ws, tree, camera);
    wem::CameraPayload lens = LensOf(node);
    const bool placeable = edit::PlaceableCamera(tree, camera);

    ImGui::SeparatorText(T("portrait.lens"));
    ImGui::BeginDisabled(!placeable);
    f32 degrees = lens.fov / kDegrees;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (ImGui::SliderFloat(T("portrait.fov"), &degrees, 5.0f, 150.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
        lens.fov = degrees * kDegrees;
    Live(app, camera, WithLens(node, lens));
    Tip("portrait.fov.tip");

    char focal[96];
    std::snprintf(focal, sizeof(focal), T("portrait.focal"), edit::FocalLengthOf(lens.fov));
    ImGui::TextDisabled("%s", focal);
    for (const i32 mm : kLenses) {
        char text[16];
        std::snprintf(text, sizeof(text), "%d mm", mm);
        if (mm != kLenses[0])
            ImGui::SameLine();
        if (ImGui::SmallButton(text)) {
            wem::CameraPayload zoomed = lens;
            zoomed.fov = edit::FovOfFocalLength(static_cast<f32>(mm));
            PortraitOverlay::CommitCamera(app, camera, WithLens(tree.nodes[camera], zoomed));
        }
        Tip("portrait.lens.preset.tip");
    }

    f32 nearClip = lens.nearClip;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputFloat(T("portrait.near"), &nearClip, 0.0f, 0.0f, "%.6g");
    if (ImGui::IsItemDeactivatedAfterEdit() && nearClip > 0.0f && nearClip < lens.farClip) {
        lens.nearClip = nearClip;
        PortraitOverlay::CommitCamera(app, camera, WithLens(tree.nodes[camera], lens));
    }
    Tip("portrait.near.tip");
    f32 farClip = lens.farClip;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputFloat(T("portrait.far"), &farClip, 0.0f, 0.0f, "%.6g");
    if (ImGui::IsItemDeactivatedAfterEdit() && farClip > lens.nearClip) {
        lens.farClip = farClip;
        PortraitOverlay::CommitCamera(app, camera, WithLens(tree.nodes[camera], lens));
    }
    Tip("portrait.far.tip");
    ImGui::EndDisabled();
}

void PortraitEditor::BuildPlace(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const wem::NodeTree& tree = model.nodes;
    const wem::Node& node = Shown(ws, tree, camera);
    const edit::CameraAim aim = edit::AimOf(node);
    const bool placeable = edit::PlaceableCamera(tree, camera);

    ImGui::SeparatorText(T("portrait.place"));
    ImGui::BeginDisabled(!placeable);
    if (!eyeActive_) {
        eye_[0] = aim.eye.x;
        eye_[1] = aim.eye.y;
        eye_[2] = aim.eye.z;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputFloat3(T("portrait.eye"), eye_, "%.2f");
    eyeActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        edit::CameraAim moved = edit::AimOf(tree.nodes[camera]);
        moved.eye = Vector3f{eye_[0], eye_[1], eye_[2]};
        PortraitOverlay::CommitCamera(app, camera, edit::Aimed(tree.nodes[camera], moved));
    }
    Tip("portrait.eye.tip");
    if (!targetActive_) {
        target_[0] = aim.target.x;
        target_[1] = aim.target.y;
        target_[2] = aim.target.z;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::InputFloat3(T("portrait.target"), target_, "%.2f");
    targetActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        edit::CameraAim moved = edit::AimOf(tree.nodes[camera]);
        moved.target = Vector3f{target_[0], target_[1], target_[2]};
        PortraitOverlay::CommitCamera(app, camera, edit::Aimed(tree.nodes[camera], moved));
    }
    Tip("portrait.target.tip");

    const f32 distance = (aim.eye - aim.target).length();
    char text[96];
    std::snprintf(text, sizeof(text), T("portrait.distance"), distance);
    ImGui::TextDisabled("%s", text);

    // Straight ahead of the target, level with it, as far as it was.
    if (ImGui::Button(T("portrait.face_front"))) {
        edit::CameraAim front = edit::AimOf(tree.nodes[camera]);
        front.eye = front.target + edit::FrontOf(document.space) * (front.eye - front.target).length();
        PortraitOverlay::CommitCamera(app, camera, edit::Aimed(tree.nodes[camera], front));
    }
    Tip("portrait.face_front.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("portrait.level"))) {
        edit::CameraAim level = edit::AimOf(tree.nodes[camera]);
        Vector3f flat = level.eye - level.target;
        const f32 d = flat.length();
        flat.z = 0.0f;
        const f32 across = flat.length();
        flat = across > 1e-6f ? flat * (1.0f / across) : edit::FrontOf(document.space);
        level.eye = level.target + flat * d;
        PortraitOverlay::CommitCamera(app, camera, edit::Aimed(tree.nodes[camera], level));
    }
    Tip("portrait.level.tip");
    ImGui::SameLine();
    if (ImGui::Button(T("portrait.frame")))
        PortraitOverlay::FrameSubject(app);
    KeyTip("portrait.frame.tip", hotkeys::Hotkey::Frame);
    ImGui::EndDisabled();

    if (edit::CameraAnimated(model, camera))
        Note("portrait.animated");
    Note("portrait.navigate");
}

void PortraitEditor::BuildPose() {
    ViewerApp& app = ctx_.app;
    PlaybackController& playback = app.Playback();
    const std::vector<std::string>& names = playback.SequenceNames();
    ImGui::SeparatorText(T("portrait.pose"));
    if (names.empty()) {
        Note("portrait.pose.none");
        return;
    }
    const i32 active = std::clamp(playback.ActiveSequence(), 0, static_cast<i32>(names.size()) - 1);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (ImGui::BeginCombo(T("portrait.sequence"), names[static_cast<usize>(active)].c_str())) {
        for (i32 i = 0; i < static_cast<i32>(names.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(names[static_cast<usize>(i)].c_str(), i == active))
                playback.SelectSequence(i);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("portrait.sequence.tip");

    const i32 pick = edit::PortraitSequenceOf(names);
    ImGui::BeginDisabled(pick < 0 || pick == active);
    if (ImGui::Button(T("portrait.pose.game")))
        playback.SelectSequence(pick);
    ImGui::EndDisabled();
    Tip("portrait.pose.game.tip");
    ImGui::SameLine();
    const i32 talk = edit::PortraitTalkSequenceOf(names);
    ImGui::BeginDisabled(talk < 0 || talk == active);
    if (ImGui::Button(T("portrait.pose.talk")))
        playback.SelectSequence(talk);
    ImGui::EndDisabled();
    Tip("portrait.pose.talk.tip");
    ImGui::SameLine();
    const bool paused = playback.IsPaused();
    if (ImGui::Button(T(paused ? "portrait.pose.play" : "portrait.pose.pause"))) {
        app.Edit().SyncIfStale();
        playback.SetPaused(!paused);
    }
    KeyTip(paused ? "portrait.pose.play" : "portrait.pose.pause", hotkeys::Hotkey::PlayPause);
}

void PortraitEditor::BuildStudio() {
    WorkshopState& ws = ctx_.app.Edit().Workshop();
    ImGui::SeparatorText(T("portrait.studio"));
    ImGui::Checkbox(T("portrait.lighting"), &ws.portraitLighting);
    Tip("portrait.lighting.tip");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ImGui::SliderFloat(T("portrait.mask"), &ws.portraitMask, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    Tip("portrait.mask.tip");
    ImGui::Checkbox(T("portrait.thirds"), &ws.portraitThirds);
    Tip("portrait.thirds.tip");
    if (!ws.portraitStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", ws.portraitStatus.c_str());
        ImGui::PopStyleColor();
    }
}

} // namespace whiteout::flakes
