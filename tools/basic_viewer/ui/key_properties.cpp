#include "ui/key_properties.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "imgui_timeline.h"
#include "localization.h"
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

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

const char* T(const char* key) {
    return i18n::tr(key);
}

bool SameRotation(const Quaternion& a, const Quaternion& b) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-5f;
}

template <class V>
V Load(const std::vector<u8>& bytes) {
    V value{};
    if (bytes.size() == sizeof(V))
        std::memcpy(&value, bytes.data(), sizeof(V));
    return value;
}

template <class V>
std::vector<u8> Bytes(const V& value) {
    std::vector<u8> out(sizeof(V));
    std::memcpy(out.data(), &value, sizeof(V));
    return out;
}

/// A value of a vector channel, edited in place: one, three or four floats.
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

const char* ChannelKey(const wem::AnimChannel& channel) {
    switch (channel.target.channel) {
    case wem::Channel::Rotation:
        return "timeline.channel.rotation";
    case wem::Channel::Scale:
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

} // namespace

const char* ControllerNameKey(edit::Controller controller) {
    switch (controller) {
    case edit::Controller::None:
        return "ctrl.none";
    case edit::Controller::Step:
        return "ctrl.step";
    case edit::Controller::Linear:
        return "ctrl.linear";
    case edit::Controller::Hermite:
        return "ctrl.hermite";
    case edit::Controller::Tcb:
        return "ctrl.tcb";
    case edit::Controller::Bezier:
        return "ctrl.bezier";
    default:
        return "ctrl.mixed";
    }
}

const char* ControllerRefusalKey(edit::Controller controller, const wem::AnimChannel& channel) {
    if (edit::ControllerAllowed(controller, channel))
        return nullptr;
    return controller == edit::Controller::Bezier ? "ctrl.bezier.refused" : "ctrl.none.refused";
}

KeyProperties::KeyProperties(UiContext& ctx) : ctx_(ctx) {}

void KeyProperties::Open(const edit::KeyRef& key) {
    open_ = true;
    key_ = key;
    session_ = ctx_.app.Edit().Session();
    gesture_ = false;
    eulerKey_ = {~0u, ~0u};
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
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Animations)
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

    // Above the timeline, against the view's right edge, the first time.
    const ui::Rect viewRect = ui::ViewportRect(app);
    const f32 width = ImGui::GetFontSize() * 22.0f;
    ImGui::SetNextWindowPos(ImVec2(viewRect.max.x - width - ImGui::GetStyle().ItemSpacing.x * 2.0f,
                                   viewRect.min.y + ImGui::GetStyle().ItemSpacing.y * 2.0f),
                            ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Appearing);
    bool open = true;
    char title[128];
    std::snprintf(title, sizeof(title), "%s###keyproperties", T("key.title"));
    if (ImGui::Begin(title, &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings))
        BuildBody(*session, *view);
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

    // Whose key, and which of how many; ◂ and ▸ walk the channel (§6.7).
    const std::string what = NodeName(session.Nodes(), channel->target.node) + " · " + T(ChannelKey(*channel));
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
            tools::timeline::SnapMs(seconds * 1000.0f, timeline.snapStep * 1000.0f, timeline.snap), duration);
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
    std::vector<u8> value = view.value;
    bool changed = false;
    if (view.type == wem::geom::AttrType::Quat) {
        // Euler X Y Z in degrees, entered back as a normalised quaternion
        // (§6.7). Held while edited, so a drag through a pole does not flip.
        const Quaternion q = Load<Quaternion>(view.value);
        if (eulerKey_ != key_ ||
            (!ImGui::IsAnyItemActive() && !SameRotation(Quaternion::from_euler_angles(euler_ * kDegToRad), q))) {
            euler_ = q.to_euler_angles() * kRadToDeg;
            eulerKey_ = key_;
        }
        Vector3f degrees = euler_;
        changed = ImGui::DragFloat3(T("key.value"), degrees.data.data(), 0.5f, 0.0f, 0.0f, "%.2f");
        if (changed) {
            euler_ = degrees;
            value = Bytes(Quaternion::from_euler_angles(euler_ * kDegToRad).normalized());
        }
    } else {
        changed = DragValue(T("key.value"), value, view.type, 0.01f);
    }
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
    const wem::AnimChannel channel = *found;
    const edit::Controller current = edit::ControllerOf(document, model, channel);
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 7.0f);
    if (ImGui::BeginCombo(T("timeline.controller"), T(ControllerNameKey(current)))) {
        for (const edit::Controller controller : kControllers) {
            const char* refused = ControllerRefusalKey(controller, channel);
            ImGui::BeginDisabled(refused != nullptr);
            if (ImGui::Selectable(T(ControllerNameKey(controller)), controller == current) && controller != current)
                session.Commit(edit::SetController(document, model, channel.id, controller));
            ImGui::EndDisabled();
            if (refused && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(refused));
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("ctrl.applies_everywhere"));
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
