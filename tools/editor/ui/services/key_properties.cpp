#include "ui/services/key_properties.h"

#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "imgui_saved_sizes.h"
#include "imgui_window_chrome.h"
#include "ui/track_controls.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_timeline.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;

using form_kit::T;

/// A tangent of a vector channel, edited in place: one, three or four floats.
bool DragValue(const char* label, std::vector<u8>& bytes, wem::geom::AttrType type, f32 speed) {
    const i32 components = type == wem::geom::AttrType::F32     ? 1
                           : type == wem::geom::AttrType::F32x3 ? 3
                           : type == wem::geom::AttrType::F32x4 ? 4
                                                                 : 0;
    if (components == 0 || bytes.size() != static_cast<usize>(components) * sizeof(f32))
        return false;
    f32 values[4] = {};
    std::memcpy(values, bytes.data(), bytes.size());
    if (!ImGui::DragScalarN(label, ImGuiDataType_Float, values, components, speed, nullptr, nullptr, "%.3f"))
        return false;
    std::memcpy(bytes.data(), values, bytes.size());
    return true;
}

} // namespace

const char* ControllerNameKey(edit::Controller controller) {
    return track_ui::ControllerNameKey(controller);
}

const char* ControllerRefusalKey(edit::Controller controller, const wem::AnimChannel& channel) {
    return track_ui::ControllerRefusalKey(controller, channel.target, channel.valueType);
}

KeyProperties::KeyProperties(UiContext& ctx) : ctx_(ctx) {}

void KeyProperties::Open(const edit::KeyRef& key) {
    open_ = true;
    key_ = key;
    session_ = ctx_.app.Edit().Session();
    materials_ = ctx_.app.Documents().ActiveState().workspace == Workspace::Materials;
    gesture_ = false;
    eulerKey_ = {~0u, ~0u};
    noneConfirm_ = {};
}

void KeyProperties::Close() {
    open_ = false;
    gesture_ = false;
    session_ = nullptr;
}

bool KeyProperties::Resolve(const edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 clip = session.Timeline().clip;
    if (!edit::IsModelClip(document, session.ModelIndex(), clip))
        return false;
    if (edit::HasKey(document, clip, key_))
        return true;
    // An undo took it, or a move it did not see: the nearest of its channel.
    const std::vector<u32> times = edit::KeyTimes(document, clip, key_.channel);
    if (times.empty())
        return false;
    u32 best = times.front();
    for (const u32 ms : times)
        if (std::abs(static_cast<i64>(ms) - static_cast<i64>(key_.ms)) <
            std::abs(static_cast<i64>(best) - static_cast<i64>(key_.ms)))
            best = ms;
    key_.ms = best;
    return true;
}

void KeyProperties::Build() {
    if (!open_)
        return;
    ViewerApp& app = ctx_.app;
    edit::EditSession* session = app.Edit().Session();
    if (!session || session != session_) {
        Close();
        return;
    }
    const DocumentState& state = app.Documents().ActiveState();
    if (state.mode != ViewerMode::Edit ||
        !(state.workspace == Workspace::Animations || (materials_ && state.workspace == Workspace::Materials)))
        return;
    // A change can arrive with no widget left active to close its gesture.
    if (gesture_ && !ImGui::IsAnyItemActive())
        EndGesture(*session);
    if (!Resolve(*session)) {
        Close();
        return;
    }
    const std::optional<edit::KeyView> view =
        edit::ReadKey(session->Document(), session->ModelIndex(), session->Timeline().clip, key_);
    if (!view) {
        Close();
        return;
    }

    // Above the timeline, against the view's right edge, as wide as it was
    // left and as tall as what it holds.
    const ui::Rect viewRect = ui::ViewportRect(app);
    const f32 width =
        ui::SetNextWindowSavedSize("keyproperties", ImVec2(ImGui::GetFontSize() * 22.0f, 0.0f), ImGuiCond_Appearing).x;
    ImGui::SetNextWindowPos(ImVec2(viewRect.max.x - width - ImGui::GetStyle().ItemSpacing.x * 2.0f,
                                   viewRect.min.y + ImGui::GetStyle().ItemSpacing.y * 2.0f),
                            ImGuiCond_Appearing);
    bool open = true;
    char title[128];
    std::snprintf(title, sizeof(title), "%s###keyproperties", T("key.title"));
    if (ui::BeginToolWindow(title, &open, ImGuiWindowFlags_NoSavedSettings)) {
        ui::KeepWindowSize("keyproperties");
        BuildBody(*session, *view);
    }
    ImGui::End();
    if (!open)
        Close();
}

void KeyProperties::BuildBody(edit::EditSession& session, const edit::KeyView& view) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key_.channel);
    if (!channel)
        return;

    // Whose key, and which of how many; ◂ and ▸ walk the channel (§6.7). Any
    // track's, named from the table (CURVE §11.3).
    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
    const std::string what = track_ui::OwnerName(session, channel->target) + " · " + track_ui::TrackName(row);
    ImGui::TextUnformatted(what.c_str());
    const std::vector<u32> times = edit::KeyTimes(document, clip, key_.channel);
    ImGui::BeginDisabled(view.index == 0 || gesture_);
    if (ImGui::ArrowButton("##keyprev", ImGuiDir_Left) && view.index > 0)
        key_.ms = times[view.index - 1];
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("key.prev"));
    ImGui::SameLine();
    ImGui::Text("%u / %u", view.index + 1, view.count);
    ImGui::SameLine();
    ImGui::BeginDisabled(view.index + 1 >= view.count || gesture_);
    if (ImGui::ArrowButton("##keynext", ImGuiDir_Right) && view.index + 1 < times.size())
        key_.ms = times[view.index + 1];
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T("key.next"));
    if (!edit::HasKey(document, clip, key_))
        return; // walked this frame; the next one shows it

    ImGui::Separator();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);

    // The time: a move of this one key (§6.5), snapped as a typed time is.
    const edit::TimelineState& timeline = session.Timeline();
    f32 seconds = static_cast<f32>(key_.ms) / 1000.0f;
    if (ImGui::InputFloat(T("key.time"), &seconds, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
        const u32 duration = edit::ClipMs(document.clips[clip]);
        const u32 to = std::min(
            tools::timeline::SnapMs(seconds * 1000.0f, edit::SnapStepMs(timeline), edit::SnapOn(timeline)), duration);
        if (to != key_.ms) {
            const edit::KeyRef moving = key_;
            if (session.Commit(edit::MoveKeys(document, model, clip, std::span<const edit::KeyRef>(&moving, 1),
                                              static_cast<i32>(to) - static_cast<i32>(key_.ms), false)))
                key_.ms = to;
        }
    }

    BuildValue(session, view);
    BuildTangents(session, view);
    ImGui::PopItemWidth();
    ImGui::Separator();
    BuildController(session);
}

void KeyProperties::BuildValue(edit::EditSession& session, const edit::KeyView& view) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const wem::AnimChannel* channel = document.models[model].animChannels.find(key_.channel);
    if (!channel)
        return;
    // A field of the track's own kind: Euler degrees, a colour, a checkbox, a
    // whole number, or numbers (CURVE §11.3). A rotation's angles are held
    // per key, so a drag through a pole does not flip them.
    if (eulerKey_ != key_) {
        euler_ = {};
        eulerKey_ = key_;
    }
    std::vector<u8> value = view.value;
    const edit::TrackRow row = edit::RowOfChannel(document, model, *channel);
    // A layer's texture is picked by name, and a pick is a whole gesture.
    if (edit::IsTextureTrack(row.target, row.type)) {
        if (track_ui::TextureField(T("key.value"), session, row, value)) {
            BeginGesture(session);
            if (edit::WriteKeyValue(document, model, clip, key_, value))
                session.MarkWritten();
            EndGesture(session);
        }
        return;
    }
    const bool changed = track_ui::ValueField(T("key.value"), row, value, euler_);
    // The capture before the first write, the diff after the last.
    if (ImGui::IsItemActivated())
        BeginGesture(session);
    if (changed && edit::WriteKeyValue(document, model, clip, key_, value))
        session.MarkWritten();
    if (ImGui::IsItemDeactivated())
        EndGesture(session);
}

void KeyProperties::BuildTangents(edit::EditSession& session, const edit::KeyView& view) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const u32 clip = session.Timeline().clip;
    const bool rotation = view.type == wem::geom::AttrType::Quat;
    if (view.type == wem::geom::AttrType::U32)
        return; // Held from key to key: no tangents (CURVE §6.1).

    if (view.controller == edit::Controller::Tcb) {
        // Tension, continuity and bias, each from -1 to 1 (§6.7).
        f32 tcb[3] = {view.tcb.x, view.tcb.y, view.tcb.z};
        const char* keys[3] = {"key.tension", "key.continuity", "key.bias"};
        for (i32 i = 0; i < 3; ++i) {
            const bool changed = ImGui::SliderFloat(T(keys[i]), &tcb[i], -1.0f, 1.0f, "%.2f");
            if (ImGui::IsItemActivated())
                BeginGesture(session);
            if (changed && edit::WriteKeyTcb(document, model, clip, key_, Vector3f{tcb[0], tcb[1], tcb[2]}))
                session.MarkWritten();
            if (ImGui::IsItemDeactivated())
                EndGesture(session);
        }
        return;
    }
    if (view.controller != edit::Controller::Hermite && view.controller != edit::Controller::Bezier)
        return;
    if (rotation) {
        // A rotation's control points are always derived (§3.4).
        ImGui::TextDisabled("%s", T("key.derived"));
        return;
    }
    const bool bezier = view.controller == edit::Controller::Bezier;
    std::vector<u8> in = view.in;
    std::vector<u8> out = view.out;
    for (i32 side = 0; side < 2; ++side) {
        const char* label = side == 0 ? T(bezier ? "key.in_control" : "key.in_tangent")
                                      : T(bezier ? "key.out_control" : "key.out_tangent");
        const bool changed = DragValue(label, side == 0 ? in : out, view.type, 0.01f);
        if (ImGui::IsItemActivated())
            BeginGesture(session);
        if (changed && edit::WriteKeyTangents(document, model, clip, key_, in, out))
            session.MarkWritten();
        if (ImGui::IsItemDeactivated())
            EndGesture(session);
    }
    // Smooth: this key's tangents to the Catmull–Rom ones (§3.5).
    if (ImGui::Button(T("key.smooth"))) {
        const edit::KeyRef smoothing = key_;
        session.Commit(edit::SmoothKeys(document, model, clip, std::span<const edit::KeyRef>(&smoothing, 1)));
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("key.smooth.tip"));
}

void KeyProperties::BuildController(edit::EditSession& session) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::AnimChannel* found = document.models[model].animChannels.find(key_.channel);
    if (!found)
        return;
    // The combo every track row shares: None asks first, and every rule of
    // CURVE §6.1 greys what the track cannot take.
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 7.0f);
    track_ui::ControllerCombo(T("timeline.controller"), session, edit::RowOfChannel(document, model, *found),
                              noneConfirm_);
    track_ui::BuildNoneConfirm(session, noneConfirm_);
}

void KeyProperties::BeginGesture(edit::EditSession& session) {
    if (gesture_)
        return;
    gesture_ = true;
    capture_ = edit::CaptureClips(session.Document(), session.ModelIndex(), {session.Timeline().clip});
}

void KeyProperties::EndGesture(edit::EditSession& session) {
    if (!gesture_)
        return;
    gesture_ = false;
    session.Commit(edit::DiffClips(session.Document(), session.ModelIndex(), capture_));
    capture_ = {};
}

} // namespace whiteout::flakes
