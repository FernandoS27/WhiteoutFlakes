#include "ui/track_controls.h"
#include "ui/hotkeys.h"

#include "edit/anim_events.h"
#include "edit/edit_session.h"
#include "edit/edit_scope.h"
#include "edit/material_edits.h"
#include "edit/texture_sets.h"
#include "edit/timeline_state.h"
#include "localization.h"
#include "ui/form_kit.h"
#include "ui/texture_view.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace whiteout::flakes::track_ui {

namespace {

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

constexpr const char* kNoneConfirmId = "###tracknoneconfirm";
constexpr const char* kDefaultValueId = "###trackdefaultvalue";
constexpr const char* kClearKeysId = "###trackclearkeys";

using form_kit::T;

constexpr edit::Controller kControllers[] = {edit::Controller::None,   edit::Controller::Step,
                                             edit::Controller::Linear, edit::Controller::Hermite,
                                             edit::Controller::Tcb,    edit::Controller::Bezier};

bool SameRotation(const Quaternion& a, const Quaternion& b) {
    const f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-5f;
}

/// A layer by its slot where its form names one, else by its place.
std::string LayerLabel(const wem::Material* material, u32 ordinal) {
    if (const char* key = material ? edit::M3LayerKey(*material, ordinal) : nullptr)
        return T(key);
    char text[64];
    std::snprintf(text, sizeof(text), T(ordinal == 0 ? "track.layer_base" : "track.layer"), static_cast<int>(ordinal));
    return text;
}

} // namespace

std::string OwnerName(const edit::EditSession& session, const wem::TrackTarget& target) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return {};
    const wem::Model& source = document.models[model];
    switch (target.kind) {
    case wem::TrackTarget::Kind::Node: {
        if (target.node >= source.nodes.size())
            return {};
        const wem::Node& node = source.nodes.nodes[target.node];
        return node.name.empty() ? wem::ToString(node.kind) : node.name;
    }
    case wem::TrackTarget::Kind::MaterialLayer:
    case wem::TrackTarget::Kind::MaterialFeature: {
        const u32 slot = target.material.slot;
        std::string name = slot < source.materialSlots.size() ? source.materialSlots[slot] : std::to_string(slot);
        u32 ordinal = wem::NamesOrdinal(target) ? target.sub : ~0u;
        const wem::Material* material = wem::Resolve(source, slot, target.material.profile, target.material.look);
        if (target.kind == wem::TrackTarget::Kind::MaterialFeature) {
            ordinal = ~0u;
            if (material)
                for (const wem::MaterialFeature& feature : material->Common().features)
                    if (feature.id == target.sub)
                        ordinal = feature.layer;
        }
        if (ordinal != ~0u && ordinal != wem::kWholeMaterial)
            name += " · " + LayerLabel(material, ordinal);
        return name;
    }
    case wem::TrackTarget::Kind::Section: {
        if (target.mesh >= source.meshes.size())
            return {};
        const wem::Mesh& mesh = source.meshes[target.mesh];
        if (!mesh.sections.empty() && !mesh.sections.front().name.empty())
            return mesh.sections.front().name;
        return std::to_string(target.mesh);
    }
    // A rig by its name, a body by its bone, a cloth by its section.
    case wem::TrackTarget::Kind::Physics: {
        const wem::PhysicsSet& physics = source.physics;
        for (const wem::PhysicsRig& rig : physics.rigs)
            if (rig.id == target.sub)
                return rig.name;
        if (const wem::PhysicsBody* body = physics.body(target.sub)) {
            if (body->node >= source.nodes.size())
                return {};
            const wem::Node& node = source.nodes.nodes[body->node];
            return node.name.empty() ? wem::ToString(node.kind) : node.name;
        }
        for (const wem::Cloth& cloth : physics.cloths)
            if (cloth.id == target.sub && cloth.cage.mesh < source.meshes.size() &&
                cloth.cage.section < source.meshes[cloth.cage.mesh].sections.size())
                return source.meshes[cloth.cage.mesh].sections[cloth.cage.section].name;
        return std::to_string(target.sub);
    }
    default:
        return {};
    }
}

std::string TrackName(const edit::TrackRow& row) {
    if (!row.nameKey || !*row.nameKey)
        return edit::DescribeTarget(row.target);
    std::string name;
    if (!row.label.empty())
        name = row.label + " · ";
    if (row.ofKey && *row.ofKey)
        name += std::string(T(row.ofKey)) + " · ";
    return name + T(row.nameKey);
}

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

const char* ControllerRefusalKey(edit::Controller controller, const wem::TrackTarget& target,
                                 wem::geom::AttrType type) {
    if (edit::ControllerAllowed(controller, target, type))
        return nullptr;
    if (type == wem::geom::AttrType::U32)
        return "ctrl.integer.refused";
    if (controller == edit::Controller::None)
        return "ctrl.none.refused";
    if (controller == edit::Controller::Bezier && edit::ControllerAllowed(edit::Controller::Hermite, target, type))
        return "ctrl.bezier.refused";
    return "ctrl.smooth.refused";
}

const char* ControllerReachKey(const wem::Document& document) {
    return edit::ControllerPerAnimation(document) ? "ctrl.applies_here" : "ctrl.applies_everywhere";
}

void ControllerItemTip(edit::Controller controller, const char* refused, wem::Game game, const char* tip) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    const bool smooth = controller == edit::Controller::Hermite || controller == edit::Controller::Tcb ||
                        controller == edit::Controller::Bezier;
    const char* baked = smooth && game == wem::Game::StarCraft ? "ctrl.starcraft.baked" : nullptr;
    if (refused)
        ImGui::SetTooltip("%s", T(refused));
    else if (tip && baked)
        ImGui::SetTooltip("%s\n%s", T(tip), T(baked));
    else if (tip || baked)
        ImGui::SetTooltip("%s", T(tip ? tip : baked));
}

void AskNone(NoneConfirm& confirm, const wem::Document& document, u32 model, u32 channel, u32 clip,
             std::string name) {
    const bool one = edit::ControllerPerAnimation(document) && edit::IsModelClip(document, model, clip);
    confirm.channel = channel;
    confirm.clip = one ? clip : wem::kInvalidIndex;
    confirm.effect = edit::PreviewNone(document, model, channel, confirm.clip);
    confirm.name = std::move(name);
}

std::string KeyRefusal(const edit::EditSession& session, const edit::TrackRow& row) {
    return KeyRefusal(session, row, session.Timeline().clip);
}

std::string KeyRefusal(const edit::EditSession& session, const edit::TrackRow& row, u32 clip) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::TrackTarget& target = row.target;
    if (target.kind == wem::TrackTarget::Kind::Node && model < document.models.size() &&
        target.node < document.models[model].nodes.size() &&
        document.models[model].nodes.nodes[target.node].kind == wem::NodeKind::Camera &&
        (target.channel == wem::Channel::Rotation || target.channel == wem::Channel::Scale) &&
        edit::CameraConventionOf(session.DrawnProfile()).aimsAtTarget)
        return T("timeline.refused.camera");
    const edit::KeyGate gate = edit::IsEventsTarget(target) ? edit::CanKeyEvents(document, model, clip, target.node)
                                                            : edit::CanKeyTrack(document, model, clip, target);
    char line[320];
    switch (gate.refusal) {
    case edit::KeyRefusal::None:
        return {};
    case edit::KeyRefusal::NoAnimation:
        return T("timeline.refused.no_animation");
    case edit::KeyRefusal::Camera:
        return T("timeline.refused.camera");
    case edit::KeyRefusal::OnGlobalLoop:
        std::snprintf(line, sizeof(line), T("curves.refused.loop"),
                      gate.loop < document.clips.size() ? document.clips[gate.loop].name.c_str() : "");
        return line;
    case edit::KeyRefusal::OnAnimations:
        std::snprintf(line, sizeof(line), T("timeline.refused.sequence"), TrackName(row).c_str());
        return line;
    }
    return {};
}

bool IconButton(const char* id, ui::Icon icon, bool enabled) {
    const f32 side = ImGui::GetFrameHeight();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(id, ImVec2(side, side));
    ImGui::EndDisabled();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const ImU32 col = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                 side * 0.8f, col);
    return pressed && enabled;
}

bool CurveButton(const char* id, bool keyed, const char* tip) {
    const bool clicked = IconButton(id, ui::Icon::Curve);
    if (keyed)
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                            ui::ChromeInk(IM_COL32(235, 90, 80, 255)),
                                            ImGui::GetStyle().FrameRounding, 0, 2.0f);
    ImGui::SetItemTooltip("%s", tip);
    return clicked;
}

bool ToolButton(const char* id, ui::Icon icon, bool on, const char* name, const char* tip, bool enabled) {
    const f32 side = ImGui::GetFrameHeight();
    if (on)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_ButtonActive));
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(id, ImVec2(side, side));
    ImGui::EndDisabled();
    if (on)
        ImGui::PopStyleColor();
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f),
                 side * 1.1f, ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(name);
        if (tip) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ui::TooltipText(tip);
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTooltip();
    }
    return pressed && enabled;
}

f32 ToolGap() {
    return std::floor(ImGui::GetStyle().ItemInnerSpacing.x * 0.5f);
}

bool ControllerCombo(const char* label, edit::EditSession& session, const edit::TrackRow& row,
                     NoneConfirm& confirm) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    if (model >= document.models.size())
        return false;
    const wem::AnimChannel* found = edit::FindChannel(document.models[model], row.target);
    const u32 clip = session.Timeline().clip;
    // A track nothing keys is at None, channel or no channel (CURVE §1.1).
    const edit::Controller current =
        found ? edit::ShownController(document, model, *found, clip) : edit::Controller::None;
    const wem::Game game = wem::GameOf(document.defaultProfile);
    bool changed = false;
    if (ImGui::BeginCombo(label, T(ControllerNameKey(current)))) {
        for (const edit::Controller controller : kControllers) {
            const char* refused = ControllerRefusalKey(controller, row.target, row.type);
            ImGui::BeginDisabled(refused != nullptr);
            if (ImGui::Selectable(T(ControllerNameKey(controller)), controller == current) && controller != current) {
                if (controller == edit::Controller::None) {
                    // None drops the keys: asked first (§6.2).
                    AskNone(confirm, document, model, found->id, clip, TrackName(row));
                } else if (current == edit::Controller::None) {
                    changed =
                        session.Commit(edit::AnimateTrack(document, model, clip, row.target, row.type, controller));
                } else if (found) {
                    changed = session.Commit(edit::PickController(document, model, found->id, clip, controller));
                }
            }
            ImGui::EndDisabled();
            const bool animates = current == edit::Controller::None && controller != edit::Controller::None;
            ControllerItemTip(controller, refused, game, animates ? "ctrl.animate.tip" : nullptr);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T(ControllerReachKey(document)));
    return changed;
}

f32 ControllerComboWidth() {
    f32 widest = ImGui::CalcTextSize(T(ControllerNameKey(edit::Controller::Mixed))).x;
    for (const edit::Controller controller : kControllers)
        widest = std::max(widest, ImGui::CalcTextSize(T(ControllerNameKey(controller))).x);
    return widest + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
}

bool BuildNoneConfirm(edit::EditSession& session, NoneConfirm& confirm) {
    // A curve window builds two of these, its own and its tree's, and they share the modal: only the one that
    // asked draws into it.
    if (confirm.channel == edit::kNoChannel)
        return false;
    char title[128];
    std::snprintf(title, sizeof(title), "%s%s", T("ctrl.none.remove"), kNoneConfirmId);
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    bool changed = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        char text[256];
        std::snprintf(text, sizeof(text), T("ctrl.none.confirm"), static_cast<int>(confirm.effect.keys),
                      confirm.name.c_str(), static_cast<int>(confirm.effect.clips));
        ImGui::TextUnformatted(text);
        if (ImGui::Button(T("ctrl.none.remove"))) {
            changed = session.Commit(edit::PickController(session.Document(), session.ModelIndex(), confirm.channel,
                                                          confirm.clip, edit::Controller::None));
            confirm = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel")) || hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            confirm = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!ImGui::IsPopupOpen(title)) {
        confirm = {};
    }
    return changed;
}

bool ValueField(const char* label, const edit::TrackRow& row, std::vector<u8>& value, EulerHold& euler) {
    const usize size = wem::geom::AttrTypeSize(row.type);
    if (value.size() != size)
        return false;
    switch (row.type) {
    case wem::geom::AttrType::Quat: {
        Quaternion q{};
        std::memcpy(&q, value.data(), sizeof(q));
        if (!euler.valid ||
            (!ImGui::IsAnyItemActive() && !SameRotation(edit::QuatOfEuler(euler.degrees * kDegToRad), q))) {
            euler.degrees = edit::EulerOf(q) * kRadToDeg;
            euler.valid = true;
        }
        Vector3f degrees = euler.degrees;
        if (!ImGui::DragFloat3(label, degrees.data.data(), 0.5f, 0.0f, 0.0f, "%.2f\xC2\xB0"))
            return false;
        euler.degrees = degrees;
        const Quaternion out = edit::QuatOfEuler(degrees * kDegToRad);
        std::memcpy(value.data(), &out, sizeof(out));
        return true;
    }
    case wem::geom::AttrType::U32: {
        u32 frame = 0;
        std::memcpy(&frame, value.data(), sizeof(frame));
        i32 whole = static_cast<i32>(frame);
        if (!ImGui::DragInt(label, &whole, 0.1f, 0, 0x7FFFFFFF))
            return false;
        frame = static_cast<u32>(std::max(whole, 0));
        std::memcpy(value.data(), &frame, sizeof(frame));
        return true;
    }
    case wem::geom::AttrType::F32x3:
        if (row.target.channel == wem::Channel::Color) {
            f32 rgb[3] = {};
            std::memcpy(rgb, value.data(), sizeof(rgb));
            if (!ImGui::ColorEdit3(label, rgb, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
                return false;
            std::memcpy(value.data(), rgb, sizeof(rgb));
            return true;
        }
        [[fallthrough]];
    default: {
        if (row.type == wem::geom::AttrType::F32 && row.target.channel == wem::Channel::Visibility) {
            f32 v = 0;
            std::memcpy(&v, value.data(), sizeof(v));
            bool visible = v > 0.0f;
            const bool changed = ImGui::Checkbox(label, &visible);
            // A fade another tool keyed is neither: shown as it is.
            if (v != 0.0f && v != 1.0f) {
                ImGui::SameLine();
                ImGui::TextDisabled("%.3f", static_cast<double>(v));
            }
            if (!changed)
                return false;
            v = visible ? 1.0f : 0.0f;
            std::memcpy(value.data(), &v, sizeof(v));
            return true;
        }
        // A camera's roll is keyed in radians and read in degrees, as a rotation is.
        if (row.type == wem::geom::AttrType::F32 && row.target.channel == wem::Channel::Roll) {
            f32 radians = 0;
            std::memcpy(&radians, value.data(), sizeof(radians));
            f32 degrees = radians * kRadToDeg;
            if (!ImGui::DragFloat(label, &degrees, 0.5f, 0.0f, 0.0f, "%.2f\xC2\xB0"))
                return false;
            radians = degrees * kDegToRad;
            std::memcpy(value.data(), &radians, sizeof(radians));
            return true;
        }
        const i32 components = static_cast<i32>(size / sizeof(f32));
        if (components < 1 || components > 4)
            return false;
        f32 values[4] = {};
        std::memcpy(values, value.data(), size);
        if (!ImGui::DragScalarN(label, ImGuiDataType_Float, values, components, 0.01f, nullptr, nullptr, "%.3f"))
            return false;
        std::memcpy(value.data(), values, size);
        return true;
    }
    }
}

bool TextureField(const char* label, const edit::EditSession& session, const edit::TrackRow& row,
                  std::vector<u8>& value) {
    if (value.size() != sizeof(u32))
        return false;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::MaterialChannelRef& material = row.target.material;
    u32 current = 0;
    std::memcpy(&current, value.data(), sizeof(current));
    const u32 map = wem::LayerTextureSlot(row.target.channel);
    const std::vector<u32> set = edit::SetTextures(
        edit::TextureSetOf(document, model, material.profile, material.slot, row.target.sub, map),
        session.TextureSets().Offered(document, model, material.profile, material.slot, row.target.sub, map));
    bool picked = false;
    if (ImGui::BeginCombo(label, ui::TextureLabel(document, current).c_str())) {
        const auto item = [&](u32 texture) {
            if (ImGui::Selectable(ui::TextureLabel(document, texture).c_str(), texture == current) &&
                texture != current) {
                current = texture;
                picked = true;
            }
            if (!document.textures[texture].path.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", document.textures[texture].path.c_str());
        };
        for (const u32 texture : set)
            if (texture < document.textures.size())
                item(texture);
        // Any other texture can be keyed too, which is what puts it in the set.
        bool ruled = false;
        for (u32 texture = 0; texture < document.textures.size(); ++texture) {
            if (std::find(set.begin(), set.end(), texture) != set.end())
                continue;
            if (!std::exchange(ruled, true))
                ImGui::SeparatorText(T("texset.other_textures"));
            item(texture);
        }
        ImGui::EndCombo();
    }
    if (picked)
        std::memcpy(value.data(), &current, sizeof(current));
    return picked;
}

std::string DefaultRefusal(const edit::EditSession& session, const edit::TrackRow& row) {
    // A track keys on one clock (ANIM §1.4), so what one animation refuses
    // they all do.
    const std::vector<u32> animations = edit::AnimationsNamed(session.Document(), session.ModelIndex(), {});
    return KeyRefusal(session, row, animations.empty() ? wem::kInvalidIndex : animations.front());
}

void OpenDefaultValue(const edit::EditSession& session, DefaultValue& state, std::vector<edit::TrackRow> rows) {
    if (rows.empty())
        return;
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const edit::TimelineState& timeline = session.Timeline();
    // A keyed track's values are its channel's type, whatever its row says.
    for (edit::TrackRow& row : rows)
        if (const wem::AnimChannel* channel = edit::FindChannel(document.models[model], row.target))
            row.type = channel->valueType;
    const edit::TrackRow& first = rows.front();
    const wem::AnimChannel* channel = edit::FindChannel(document.models[model], first.target);
    state.value = channel ? edit::SampleChannel(document, model, *channel,
                                                edit::PoseTime{timeline.clip, timeline.ms, static_cast<i32>(timeline.ms)})
                          : edit::RestValue(document, model, first);
    state.euler = {};
    state.replace = false;
    state.rows = std::move(rows);
}

bool BuildDefaultValue(edit::EditSession& session, DefaultValue& state) {
    if (state.rows.empty())
        return false;
    char title[128];
    std::snprintf(title, sizeof(title), "%s%s", T("defaultvalue.title"), kDefaultValueId);
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    bool changed = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        const edit::TrackRow& row = state.rows.front();
        char line[320];
        if (state.rows.size() == 1)
            std::snprintf(line, sizeof(line), "%s \xC2\xB7 %s", TrackName(row).c_str(),
                          OwnerName(session, row.target).c_str());
        else
            std::snprintf(line, sizeof(line), T("defaultvalue.tracks"), TrackName(row).c_str(),
                          static_cast<int>(state.rows.size()));
        ImGui::TextUnformatted(line);

        const f32 field = ui::kSettingsFieldWidth;
        ImGui::SetNextItemWidth(field);
        if (edit::IsTextureTrack(row.target, row.type))
            TextureField(T("defaultvalue.value"), session, row, state.value);
        else
            ValueField(T(row.target.channel == wem::Channel::Visibility ? "track.visibility" : "defaultvalue.value"),
                       row, state.value, state.euler);

        // Every animation, or those named alike: the field picks the second.
        if (ImGui::RadioButton(T("defaultvalue.all"), !state.named))
            state.named = false;
        if (ImGui::RadioButton(T("defaultvalue.named"), state.named))
            state.named = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputTextWithHint("##defaulttoken", T("defaultvalue.token.hint"), &state.token) ||
            ImGui::IsItemActivated())
            state.named = true;
        ImGui::Checkbox(T("defaultvalue.replace"), &state.replace);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("defaultvalue.replace.tip"));

        const std::vector<u32> clips =
            edit::AnimationsNamed(document, model, state.named ? std::string_view(state.token) : std::string_view());
        std::vector<wem::TrackTarget> targets;
        for (const edit::TrackRow& each : state.rows)
            targets.push_back(each.target);

        // Where it will go, said before it does: each animation by name, and
        // the ones that animate the track already, which Replace decides.
        // Wide enough for a long name beside its note, whatever the rows above came to.
        const ImVec2 list(std::max(ImGui::GetContentRegionAvail().x, field * 2.2f),
                          ImGui::GetTextLineHeightWithSpacing() * 8.0f + ImGui::GetStyle().WindowPadding.y * 2.0f);
        if (ImGui::BeginChild("##defaultclips", list, ImGuiChildFlags_Borders)) {
            const char* animated = T("defaultvalue.animated");
            const f32 edge =
                ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(animated).x;
            for (const u32 clip : clips) {
                const edit::DefaultEffect one =
                    edit::PreviewTrackDefault(document, model, std::span<const u32>(&clip, 1), targets, state.replace);
                ImGui::BeginDisabled(one.set == 0);
                ImGui::TextUnformatted(document.clips[clip].name.c_str());
                ImGui::EndDisabled();
                if (one.animated != 0) {
                    ImGui::SameLine(edge);
                    ImGui::TextDisabled("%s", animated);
                }
            }
        }
        ImGui::EndChild();

        const edit::DefaultEffect effect = edit::PreviewTrackDefault(document, model, clips, targets, state.replace);
        if (clips.empty()) {
            ui::Warn(ui::kWarnAmber, T("defaultvalue.no_match"));
        } else {
            std::snprintf(line, sizeof(line), T("defaultvalue.count"), static_cast<int>(effect.set));
            ImGui::TextUnformatted(line);
            if (effect.animated != 0 && state.replace) {
                std::snprintf(line, sizeof(line), T("defaultvalue.replaced"), static_cast<int>(effect.animated),
                              static_cast<int>(effect.keys));
                ui::Warn(ui::kWarnAmber, line);
            } else if (effect.animated != 0) {
                std::snprintf(line, sizeof(line), T("defaultvalue.kept"), static_cast<int>(effect.animated));
                ImGui::TextDisabled("%s", line);
            }
        }

        ImGui::BeginDisabled(effect.set == 0);
        if (ImGui::Button(T("defaultvalue.set"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
            changed = session.Commit(
                edit::SetTrackDefault(document, model, clips, targets, row.type, state.value, state.replace));
            state.rows.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
            hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            state.rows.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!ImGui::IsPopupOpen(title)) {
        state.rows.clear();
    }
    return changed;
}

void OpenClearKeys(ClearKeys& state, std::vector<edit::TrackRow> rows) {
    state.rows = std::move(rows);
}

bool BuildClearKeys(edit::EditSession& session, ClearKeys& state) {
    if (state.rows.empty())
        return false;
    char title[128];
    std::snprintf(title, sizeof(title), "%s%s", T("clearkeys.title"), kClearKeysId);
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    bool changed = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        wem::Document& document = session.Document();
        const u32 model = session.ModelIndex();
        const edit::TrackRow& row = state.rows.front();
        char line[320];
        if (state.rows.size() == 1)
            std::snprintf(line, sizeof(line), "%s \xC2\xB7 %s", TrackName(row).c_str(),
                          OwnerName(session, row.target).c_str());
        else
            std::snprintf(line, sizeof(line), T("defaultvalue.tracks"), TrackName(row).c_str(),
                          static_cast<int>(state.rows.size()));
        ImGui::TextUnformatted(line);

        // Everywhere, the animations named alike, or the timeline's clip alone.
        using Where = ClearKeys::Where;
        const u32 here = session.Timeline().clip;
        const bool hasHere = edit::IsModelClip(document, model, here);
        if (!hasHere && state.where == Where::Here)
            state.where = Where::Everywhere;
        const f32 field = ui::kSettingsFieldWidth;
        if (ImGui::RadioButton(T("clearkeys.everywhere"), state.where == Where::Everywhere))
            state.where = Where::Everywhere;
        if (ImGui::RadioButton(T("defaultvalue.named"), state.where == Where::Named))
            state.where = Where::Named;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputTextWithHint("##cleartoken", T("defaultvalue.token.hint"), &state.token) ||
            ImGui::IsItemActivated())
            state.where = Where::Named;
        if (hasHere) {
            std::snprintf(line, sizeof(line), T("clearkeys.here"), document.clips[here].name.c_str());
            if (ImGui::RadioButton(line, state.where == Where::Here))
                state.where = Where::Here;
        }

        std::vector<u32> clips;
        if (state.where == Where::Everywhere)
            clips = edit::ListTimelineClips(document, model).all();
        else if (state.where == Where::Named)
            clips = edit::AnimationsNamed(document, model, state.token);
        else
            clips = {here};
        std::vector<wem::TrackTarget> targets;
        for (const edit::TrackRow& each : state.rows)
            targets.push_back(each.target);

        // What goes, said before it does: each clip by name with its keys, and
        // one named that holds none dimmed, so a word's reach is checked too.
        const ImVec2 list(std::max(ImGui::GetContentRegionAvail().x, field * 2.2f),
                          ImGui::GetTextLineHeightWithSpacing() * 8.0f + ImGui::GetStyle().WindowPadding.y * 2.0f);
        if (ImGui::BeginChild("##clearclips", list, ImGuiChildFlags_Borders)) {
            const f32 edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            for (const u32 clip : clips) {
                const u32 keys = edit::PreviewClearTracks(document, model, std::span<const u32>(&clip, 1), targets).keys;
                if (keys == 0 && state.where == Where::Everywhere)
                    continue;
                ImGui::BeginDisabled(keys == 0);
                ImGui::TextUnformatted(document.clips[clip].name.c_str());
                ImGui::EndDisabled();
                if (keys != 0) {
                    char count[16];
                    std::snprintf(count, sizeof(count), "%u", keys);
                    ImGui::SameLine(edge - ImGui::CalcTextSize(count).x);
                    ImGui::TextDisabled("%s", count);
                }
            }
        }
        ImGui::EndChild();

        const edit::ClearEffect effect = edit::PreviewClearTracks(document, model, clips, targets);
        if (effect.keys == 0) {
            ui::Warn(ui::kWarnAmber,
                     T(state.where == Where::Named && clips.empty() ? "defaultvalue.no_match" : "clearkeys.none"));
        } else {
            std::snprintf(line, sizeof(line), T("clearkeys.count"), static_cast<int>(effect.keys),
                          static_cast<int>(effect.clips));
            ui::Warn(ui::kWarnAmber, line);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", T("clearkeys.note"));
            ImGui::PopStyleColor();
        }

        ImGui::BeginDisabled(effect.keys == 0);
        if (ImGui::Button(T("clearkeys.delete"), ImVec2(ui::kDialogButtonWidth, 0.0f))) {
            changed = session.Commit(edit::ClearTracks(document, model, clips, targets));
            state.rows.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f)) ||
            hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            state.rows.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else if (!ImGui::IsPopupOpen(title)) {
        state.rows.clear();
    }
    return changed;
}

} // namespace whiteout::flakes::track_ui
