#include "ui/pick_lists.h"
#include "ui/text_layout.h"
#include "ui/workspaces/workshop/portrait/portrait_editor.h"
#include "ui/workspaces/workshop/tool_foot.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "documents/workshop_state.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/node_edits.h"
#include "edit/portrait.h"
#include "edit/scene_edits.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "number_fields.h"
#include "ui/button_grid.h"
#include "ui/form_kit.h"
#include "ui/hotkeys.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"
#include "ui/workspaces/workshop/portrait/portrait_overlay.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

constexpr f32 kDegrees = 3.14159265f / 180.0f;
/// A photographer's lenses, in 35 mm-equivalent millimetres.
constexpr i32 kLenses[] = {24, 35, 50, 85, 135};

using form_kit::T;
using form_kit::Note;
using form_kit::Tip;

void KeyTip(const char* key, hotkeys::Hotkey hotkey) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ui::Tooltip(hotkeys::WithKeys(T(key), hotkey).c_str());
}

/// The camera as the panel shows it, which every edit here is made on: a field
/// mid-drag's value, the viewfinder's open move, else the model's. A copy,
/// since journalling an edit clears the first two.
wem::Node Shown(const WorkshopState& ws, const wem::NodeTree& tree, u32 camera) {
    return PortraitOverlay::ShownCamera(tree, ws, camera);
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

void PortraitEditor::Build(edit::EditSession& session, ToolFoot& foot) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    foot.message = &ws.portraitStatus;
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const u32 camera = PortraitOverlay::CameraOf(tree, ws, session.DrawnProfile());
    // A field let go of on another camera, or one undone away.
    if (ws.portraitLive && (camera == wem::kInvalidNode || !ImGui::IsAnyItemActive()))
        ws.portraitLive.reset();
    BuildCamera(session, camera);
    // Deleted, there is no node of that number to go on with.
    if (camera != PortraitOverlay::CameraOf(session.Document().models[session.ModelIndex()].nodes, ws,
                                            session.DrawnProfile()))
        return;
    if (camera != wem::kInvalidNode) {
        BuildLens(session, camera);
        BuildPlace(session, camera);
    }
    BuildPose(session.DrawnProfile());
}

void PortraitEditor::BuildCamera(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    WorkshopState& ws = app.Edit().Workshop();
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::NodeTree& tree = model.nodes;
    const std::vector<u32> cameras = edit::CameraNodes(tree, session.DrawnProfile());

    ImGui::SeparatorText(T("portrait.camera"));
    if (cameras.empty()) {
        Note("portrait.intro");
        Note("portrait.camera.none");
        if (ui::KeyButton("portrait.camera.new", ui::Icon::CameraAdd))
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
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##camera", label(camera).c_str())) {
        for (const u32 node : cameras) {
            ImGui::PushID(static_cast<int>(node));
            if (ImGui::Selectable(label(node).c_str(), node == camera) && node != camera) {
                PortraitOverlay::CommitPending(app);
                ws.portraitCameraName = tree.nodes[node].name;
                ws.portraitLive.reset();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Tip("portrait.camera.pick.tip");
    if (ui::KeyButton("portrait.camera.new", ui::Icon::CameraAdd))
        PortraitOverlay::NewCamera(app);
    Tip("portrait.camera.new.tip");
    if (ui::FlowButton("portrait.camera.delete", ui::Icon::Delete)) {
        ws.portraitPending.reset();
        ws.portraitLive.reset();
        char said[256];
        std::snprintf(said, sizeof(said), T("portrait.camera.deleted"), tree.nodes[camera].name.c_str());
        if (session.RemoveNodeSet({camera})) {
            // The view goes on through the first of the ones left.
            ws.portraitCameraName.clear();
            ws.portraitStatus.Done(said);
            app.Edit().SyncIfStale();
        }
        // Nothing read from the model above holds.
        return;
    }
    Tip("portrait.camera.delete.tip");

    if (camera != cameras.front()) {
        Note("portrait.camera.not_first");
        if (ui::KeyButton("portrait.camera.make_first", ui::Icon::GoStart)) {
            PortraitOverlay::CommitPending(app);
            wem::Document& document = session.Document();
            edit::SceneImageEdit step;
            step.before = std::make_shared<const wem::Document>(document);
            wem::Document after = document;
            const std::string name = tree.nodes[camera].name;
            if (edit::MakePortraitCamera(after, session.ModelIndex(), camera, session.DrawnProfile())) {
                step.after = std::make_shared<const wem::Document>(std::move(after));
                step.model = session.ModelIndex();
                step.renumbersNodes = true;
                document = *step.after;
                session.Commit(std::move(step));
                // Followed by name, which the swap keeps and its undo too.
                ws.portraitCameraName = name;
                app.Edit().SyncIfStale();
                // The model was replaced whole: nothing read from it above holds.
                return;
            }
        }
        Tip("portrait.camera.make_first.tip");
    }

    // The name, typed: the game looks a portrait's camera up by place, not
    // name, so any name nothing else has will do.
    if (nameOf_ != camera)
        nameWhy_ = nullptr;
    if (nameOf_ != camera || (!ImGui::IsAnyItemActive() && nameWhy_ == nullptr)) {
        name_ = tree.nodes[camera].name;
        nameOf_ = camera;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (std::exchange(focusName_, false))
        ImGui::SetKeyboardFocusHere();
    ImGui::InputText(T("portrait.camera.name"), &name_);
    Tip("portrait.camera.name.tip");
    if (ImGui::IsItemEdited())
        nameWhy_ = nullptr;
    const bool typed = ImGui::IsItemDeactivatedAfterEdit();
    ui::RefusedUnder(nameWhy_);
    if (typed) {
        const bool same = name_ == tree.nodes[camera].name;
        nameWhy_ = same                                       ? nullptr
                   : name_.empty()                            ? "field.name.empty"
                   : name_.size() > edit::kMaxNodeNameBytes   ? "field.name.long"
                   : edit::NodeNameTaken(tree, name_)         ? "field.name.taken"
                                                              : nullptr;
        if (!same && nameWhy_ == nullptr) {
            wem::Node value = Shown(ws, tree, camera);
            value.name = name_;
            PortraitOverlay::CommitCamera(app, camera, std::move(value));
        }
    }
    if (!edit::PlaceableCamera(tree, camera))
        Note("portrait.camera.fixed");

    // Beside a `_Portrait` model, the game shows that file in the portrait:
    // a camera set here is not the one it looks through.
    const std::filesystem::path& file = app.Documents().ActiveState().modelPath;
    if (file != siblingFor_) {
        siblingFor_ = file;
        sibling_ = edit::PortraitSiblingOf(file);
    }
    if (!sibling_.empty()) {
        char text[512];
        std::snprintf(text, sizeof(text), T("portrait.camera.sibling"), io::PathToUtf8(sibling_.filename()).c_str());
        ui::Warn(ui::kWarnAmber, text);
    }
}

void PortraitEditor::BuildLens(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    const wem::Node node = Shown(ws, tree, camera);
    wem::CameraPayload lens = LensOf(node);
    const bool placeable = edit::PlaceableCamera(tree, camera);
    const wem::ProfileId profile = session.DrawnProfile();
    const bool starcraft = wem::IsStarCraft(profile);

    ImGui::SeparatorText(T("portrait.lens"));
    ImGui::BeginDisabled(!placeable);
    f32 degrees = lens.fov / kDegrees;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    if (ui::SliderFloat(T("portrait.fov"), &degrees, 5.0f, 150.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
        lens.fov = degrees * kDegrees;
    Live(app, camera, WithLens(node, lens));
    Tip(starcraft ? "portrait.fov.tip_sc2" : "portrait.fov.tip");

    char focal[96];
    std::snprintf(focal, sizeof(focal), T("portrait.focal"), edit::FrameFocalLength(profile, lens, lens.fov));
    ImGui::TextDisabled("%s", focal);
    for (const i32 mm : kLenses) {
        char text[16];
        std::snprintf(text, sizeof(text), "%d mm", mm);
        if (mm != kLenses[0])
            ImGui::SameLine();
        if (ImGui::SmallButton(text)) {
            wem::CameraPayload zoomed = lens;
            zoomed.fov = edit::FrameFovOfFocalLength(profile, lens, static_cast<f32>(mm));
            PortraitOverlay::CommitCamera(app, camera, WithLens(node, zoomed));
        }
        Tip("portrait.lens.preset.tip");
    }

    if (lensOf_ != camera) {
        lensOf_ = camera;
        nearWhy_ = farWhy_ = nullptr;
    }
    f32 nearClip = lens.nearClip;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat(T("portrait.near"), &nearClip, 0.0f, 0.0f, "%.6g");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        nearWhy_ = nearClip > 0.0f && nearClip < lens.farClip ? nullptr : "portrait.near.refused";
        if (nearWhy_ == nullptr) {
            lens.nearClip = nearClip;
            PortraitOverlay::CommitCamera(app, camera, WithLens(node, lens));
        }
    }
    Tip("portrait.near.tip");
    ui::RefusedUnder(nearWhy_);
    f32 farClip = lens.farClip;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat(T("portrait.far"), &farClip, 0.0f, 0.0f, "%.6g");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        farWhy_ = farClip > lens.nearClip ? nullptr : "portrait.far.refused";
        if (farWhy_ == nullptr) {
            lens.farClip = farClip;
            PortraitOverlay::CommitCamera(app, camera, WithLens(node, lens));
        }
    }
    Tip("portrait.far.tip");
    ui::RefusedUnder(farWhy_);
    ImGui::EndDisabled();
}

void PortraitEditor::BuildPlace(edit::EditSession& session, u32 camera) {
    ViewerApp& app = ctx_.app;
    const WorkshopState& ws = app.Edit().Workshop();
    const wem::Document& document = session.Document();
    const wem::Model& model = document.models[session.ModelIndex()];
    const wem::NodeTree& tree = model.nodes;
    const wem::Node node = Shown(ws, tree, camera);
    const wem::ProfileId profile = session.DrawnProfile();
    const edit::CameraAim aim = edit::AimOf(edit::InModel(tree, camera, node), profile, edit::PortraitLookPoint(model));
    const bool placeable = edit::PlaceableCamera(tree, camera);
    // Each edit here aims the camera as its game does.
    const auto aimed = [&](const edit::CameraAim& moved) { return edit::Aimed(node, moved, profile); };

    ImGui::SeparatorText(T("portrait.place"));
    ImGui::BeginDisabled(!placeable);
    if (!eyeActive_) {
        eye_[0] = aim.eye.x;
        eye_[1] = aim.eye.y;
        eye_[2] = aim.eye.z;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat3(T("portrait.eye"), eye_, "%.2f");
    eyeActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        edit::CameraAim moved = aim;
        moved.eye = Vector3f{eye_[0], eye_[1], eye_[2]};
        PortraitOverlay::CommitCamera(app, camera, aimed(moved));
    }
    Tip("portrait.eye.tip");
    if (!targetActive_) {
        target_[0] = aim.target.x;
        target_[1] = aim.target.y;
        target_[2] = aim.target.z;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
    ui::InputFloat3(T("portrait.target"), target_, "%.2f");
    targetActive_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        edit::CameraAim moved = aim;
        moved.target = Vector3f{target_[0], target_[1], target_[2]};
        PortraitOverlay::CommitCamera(app, camera, aimed(moved));
    }
    Tip("portrait.target.tip");

    const f32 distance = (aim.eye - aim.target).length();
    char text[96];
    std::snprintf(text, sizeof(text), T("portrait.distance"), distance);
    ImGui::TextDisabled("%s", text);

    // Straight ahead of the target, level with it, as far as it was.
    if (ui::KeyButton("portrait.face_front", ui::Icon::Person)) {
        edit::CameraAim front = aim;
        front.eye = front.target + edit::FrontOf(document.space) * (front.eye - front.target).length();
        PortraitOverlay::CommitCamera(app, camera, aimed(front));
    }
    Tip("portrait.face_front.tip");
    if (ui::FlowButton("portrait.level", ui::Icon::Level)) {
        edit::CameraAim level = aim;
        Vector3f flat = level.eye - level.target;
        const f32 d = flat.length();
        flat.z = 0.0f;
        const f32 across = flat.length();
        flat = across > 1e-6f ? flat * (1.0f / across) : edit::FrontOf(document.space);
        level.eye = level.target + flat * d;
        PortraitOverlay::CommitCamera(app, camera, aimed(level));
    }
    Tip("portrait.level.tip");
    if (ui::FlowButton("portrait.frame", ui::Icon::FrameSelected))
        PortraitOverlay::FrameSubject(app);
    KeyTip("portrait.frame.tip", hotkeys::Hotkey::Frame);
    ImGui::EndDisabled();

    if (edit::CameraAnimated(model, camera))
        Note(wem::IsStarCraft(profile) ? "portrait.animated_sc2" : "portrait.animated");
}

void PortraitEditor::BuildPose(wem::ProfileId profile) {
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
    if (ui::SearchCombo combo(T("portrait.sequence"), names[static_cast<usize>(active)].c_str(), names.size()); combo)
        for (i32 i = 0; i < static_cast<i32>(names.size()); ++i) {
            ImGui::PushID(i);
            if (combo.Row(names[static_cast<usize>(i)].c_str(), i == active))
                playback.SelectSequence(i);
            ImGui::PopID();
        }
    Tip("portrait.sequence.tip");

    const bool starcraft = wem::IsStarCraft(profile);
    const i32 pick = edit::PortraitSequenceOf(names, profile);
    ImGui::BeginDisabled(pick < 0 || pick == active);
    if (ui::KeyButton("portrait.pose.game", ui::Icon::Gamepad))
        playback.SelectSequence(pick);
    ImGui::EndDisabled();
    // Greyed, it says why.
    Tip(pick < 0           ? "portrait.pose.game.none"
        : pick == active   ? "portrait.pose.playing"
        : starcraft        ? "portrait.pose.game.tip_sc2"
                           : "portrait.pose.game.tip");
    const i32 talk = edit::PortraitTalkSequenceOf(names, profile);
    ImGui::BeginDisabled(talk < 0 || talk == active);
    if (ui::FlowButton("portrait.pose.talk", ui::Icon::Voice))
        playback.SelectSequence(talk);
    ImGui::EndDisabled();
    Tip(talk < 0           ? "portrait.pose.talk.none"
        : talk == active   ? "portrait.pose.playing"
        : starcraft        ? "portrait.pose.talk.tip_sc2"
                           : "portrait.pose.talk.tip");
    const bool paused = playback.IsPaused();
    if (paused ? ui::FlowButton("portrait.pose.play", ui::Icon::Play)
               : ui::FlowButton("portrait.pose.pause", ui::Icon::Pause)) {
        app.Edit().SyncIfStale();
        playback.SetPaused(!paused);
    }
    KeyTip(paused ? "portrait.pose.play" : "portrait.pose.pause", hotkeys::Hotkey::PlayPause);
}

} // namespace whiteout::flakes
