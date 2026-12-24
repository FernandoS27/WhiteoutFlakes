// The field kit of the Nodes inspector's payload forms (node_fields.h): a field
// drawn, written over every node chosen, and keyed.

#include "ui/services/node_fields.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/facefx_edit.h"
#include "edit/force_values.h"
#include "edit/sc2_effect_fields.h"
#include "imgui_dp.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "number_fields.h"
#include "ui/force_channels.h"
#include "ui/form_kit.h"
#include "ui/mixed_fields.h"
#include "ui/pick_lists.h"
#include "ui/sc2_forces_form.h"
#include "ui/services/curve_editor.h"
#include "ui/services/effect_wave_popover.h"
#include "ui/services/node_overlay.h"
#include "ui/text_layout.h"
#include "ui/texture_view.h"
#include "ui/track_controls.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_internal.h> // the last item, kept past a field's curve button

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

using form_kit::T;

using GoTo = UiContext::GoToRequest::Kind;

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

constexpr const char* kCollisionShapeKeys[] = {
    "edit.shape.box",   "edit.shape.sphere",   "edit.shape.capsule",
    "edit.shape.plane", "edit.shape.cylinder", "edit.shape.hull",
};

constexpr const char* kWaveCurveKeys[] = {
    "edit.wave.none",   "edit.wave.sine",   "edit.wave.cosine", "edit.wave.sawtooth",
    "edit.wave.square", "edit.wave.random", "edit.wave.noise",
};

constexpr const char* kBillboardTypeKeys[] = {
    "edit.billboard.lock_world_x", "edit.billboard.lock_world_y", "edit.billboard.lock_world_z",
    "edit.billboard.lock_bone_x",  "edit.billboard.disabled",     "edit.billboard.lock_bone_y",
    "edit.billboard.full",
};

constexpr const char* kForceVolumeKeys[] = {"physics.volume.sphere", "physics.volume.cylinder", "physics.volume.box",
                                            "physics.volume.hemisphere", "physics.volume.cone"};

} // namespace

// ============================================================================
// Fields
// ============================================================================

bool NodeInspector::Fields::Begin(const char* key, bool open) {
    if (const std::string& shot = panel_.shotRollout_; !shot.empty()) {
        const std::string_view name = key;
        ImGui::SetNextItemOpen(name.size() > shot.size() && name.ends_with(shot) &&
                               name[name.size() - shot.size() - 1] == '.');
    } else if (panel_.revealSection_ && std::string_view(key) == panel_.revealSection_) {
        ImGui::SetNextItemOpen(true);
    }
    // What the Effects panel has open is its own: its aids show there what
    // some of these sections hold.
    const std::string own = panel_.embedded_ ? std::string("effects.form.") + key : std::string(key);
    if (!ui::Section(own.c_str(), ui::Icon::None, open, T(key)))
        return false;
    ImGui::PushID(key);
    return true;
}

void NodeInspector::Fields::TipOf(const char* key) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        return;
    for (const FieldTip& tip : tips_)
        if (std::string_view(tip.field) == key)
            ImGui::SetTooltip("%s", T(tip.tip));
}

void NodeInspector::Fields::FieldDrawn(const char* key) {
    TipOf(key);
    if (panel_.revealField_ && std::string_view(key) == panel_.revealField_) {
        ImGui::SetScrollHereY(0.5f);
        panel_.markedField_ = panel_.revealField_;
        panel_.markedAt_ = ImGui::GetTime();
        panel_.revealField_ = nullptr;
    }
    if (!panel_.markedField_ || std::string_view(key) != panel_.markedField_)
        return;
    constexpr f64 kFadeSeconds = 1.6;
    const f64 since = ImGui::GetTime() - panel_.markedAt_;
    if (since >= kFadeSeconds) {
        panel_.markedField_ = nullptr;
        return;
    }
    // The whole row, fading once.
    const f32 left = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
    const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(left, ImGui::GetItemRectMin().y), ImVec2(right, ImGui::GetItemRectMax().y),
        ImGui::GetColorU32(ImGuiCol_CheckMark, 0.35f * static_cast<f32>(1.0 - since / kFadeSeconds)),
        ImGui::GetStyle().FrameRounding);
}

void NodeInspector::Fields::Float(const char* key, f32& value, f32 speed, f32 lo, f32 hi,
           const char* format) {
    Live(key, value, [&](f32& v) {
        return ui::MixedDrag(T(key), &v, 1, speed, lo, hi, format, lo < hi ? ImGuiSliderFlags_AlwaysClamp : 0,
                             Marks());
    });
}

void NodeInspector::Fields::Angle(const char* key, f32& radians) {
    Live(key, radians, [&](f32& v) {
        f32 degrees = v * kRadToDeg;
        if (!ui::MixedDrag(T(key), &degrees, 1, 0.5f, 0.0f, 0.0f, "%.2f\xC2\xB0", 0, Marks()))
            return false;
        v = degrees * kDegToRad;
        return true;
    });
}

void NodeInspector::Fields::CosineAngle(const char* key, f32& cosine, const char* label) {
    Live(key, cosine, [&](f32& v) {
        f32 degrees = std::acos(std::clamp(v, -1.0f, 1.0f)) * kRadToDeg;
        if (!ui::MixedDrag(T(label ? label : key), &degrees, 1, 0.5f, 0.0f, 180.0f, "%.2f\xC2\xB0",
                           ImGuiSliderFlags_AlwaysClamp, Marks()))
            return false;
        v = std::cos(degrees * kDegToRad);
        return true;
    });
}

void NodeInspector::Fields::Vec2(const char* key, Vector2f& value, f32 speed) {
    Live(key, value, [&](Vector2f& v) {
        return ui::MixedDrag(T(key), v.data.data(), 2, speed, 0.0f, 0.0f, "%.3f", 0, marks_, &wrote_);
    });
}

void NodeInspector::Fields::Vec3(const char* key, Vector3f& value, f32 speed, const char* label) {
    Live(key, value, [&](Vector3f& v) {
        return ui::MixedDrag(T(label ? label : key), v.data.data(), 3, speed, 0.0f, 0.0f, "%.3f", 0, marks_, &wrote_);
    });
}

void NodeInspector::Fields::Offset(const char* key, Vector3f& point, f32 speed) {
    const Vector3f origin = tree_.worldBind(node_).translation;
    const u32 differ = spread_.MixedOffset(tree_, &point);
    Live(key, point, [&](Vector3f& v) {
        Vector3f offset = v - origin;
        if (!ui::MixedDrag(T(key), offset.data.data(), 3, speed, 0.0f, 0.0f, "%.3f", 0, differ, &wrote_))
            return false;
        for (u32 c = 0; c < 3; ++c)
            if ((wrote_ >> c & 1u) != 0)
                v.data[c] = origin.data[c] + offset.data[c];
        return true;
    });
}

bool NodeInspector::Fields::Colour(const char* key, f32* parts, i32 count) {
    // Under the same IDs mixed or not: the first change makes them agree.
    if (spread_.Several())
        return ui::MixedColor(T(key), parts, count, count == 4 ? ImGuiColorEditFlags_AlphaBar : 0, mixed_);
    return count == 4 ? ui::ColorEdit4(T(key), parts, ImGuiColorEditFlags_AlphaBar)
                      : ui::ColorEdit3(T(key), parts);
}

void NodeInspector::Fields::Color4(const char* key, Vector4f& rgba) {
    Live(key, rgba, [&](Vector4f& v) { return Colour(key, v.data.data(), 4); });
}

void NodeInspector::Fields::UInt(const char* key, u32& value, u32 lo, u32 hi, f32 speed) {
    Live(key, value, [&](u32& v) { return ui::MixedDragInt<u32>(T(key), &v, 1, speed, lo, hi, Marks()); });
}

void NodeInspector::Fields::U16(const char* key, u16& value) {
    Live(key, value, [&](u16& v) { return ui::MixedDragInt<u16>(T(key), &v, 1, 0.2f, 0, 0xFFFF, Marks()); });
}

void NodeInspector::Fields::U8(const char* key, u8& value) {
    Live(key, value, [&](u8& v) { return ui::MixedDragInt<u8>(T(key), &v, 1, 0.5f, 0, 255, Marks()); });
}

void NodeInspector::Fields::Mask16(const char* key, u16& value) {
    Live(key, value, [&](u16& v) {
        return ui::MixedInput(T(key), v, "%04X", ImGuiInputTextFlags_CharsHexadecimal, mixed_);
    });
}

void NodeInspector::Fields::Id(const char* key, u32& value) {
    Live(key, value, [&](u32& v) {
        i32 shown = static_cast<i32>(v);
        // Without its steppers over several: a mark has nothing to step from.
        if (!(spread_.Several() ? ui::MixedInput(T(key), shown, "%d", 0, mixed_) : ui::InputInt(T(key), &shown)))
            return false;
        v = static_cast<u32>(shown);
        return true;
    });
}

void NodeInspector::Fields::Interval(const char* key, wem::Wc3ParticleInterval& value) {
    Live(key, value, [&](wem::Wc3ParticleInterval& v) {
        u32 cells[3] = {v.start, v.end, v.repeat};
        const u32 differ = (spread_.Mixed(&value.start, sizeof(value.start)) ? 1u : 0u) |
                           (spread_.Mixed(&value.end, sizeof(value.end)) ? 2u : 0u) |
                           (spread_.Mixed(&value.repeat, sizeof(value.repeat)) ? 4u : 0u);
        if (!ui::MixedDragInt<u32>(T(key), cells, 3, 0.1f, 0, 0xFFFFu, differ, &wrote_))
            return false;
        v = {cells[0], cells[1], cells[2]};
        return true;
    });
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.field.interval.tip"));
}

void NodeInspector::Fields::Rotation(const char* key, Quaternion& q) {
    Live(key, q, [&](Quaternion& v) {
        Vector3f degrees = edit::EulerOf(v) * kRadToDeg;
        // The three are one turn: it goes over whole.
        if (!ui::MixedDrag(T(key), degrees.data.data(), 3, 0.5f, 0.0f, 0.0f, "%.1f\xC2\xB0", 0, mixed_ ? 7u : 0u))
            return false;
        v = edit::QuatOfEuler(degrees * kDegToRad);
        return true;
    });
}

void NodeInspector::Fields::Billboards() {
    wem::Node& node = tree_.nodes[node_];
    if (!Begin("edit.section.billboard", !node.sc2Billboards.empty()))
        return;
    for (u32 i = 0; i < node.sc2Billboards.size(); ++i) {
        ImGui::PushID(static_cast<i32>(i));
        wem::Sc2Billboard& bb = node.sc2Billboards[i];
        i32 type = bb.type;
        if (ui::MixedKeyCombo(T("edit.panel.billboard_type"), type, kBillboardTypeKeys,
                              spread_.Mixed(&bb.type, sizeof(bb.type))))
            Commit("type", [&](wem::Node& n) {
                n.sc2Billboards[i].type = static_cast<u8>(type);
                spread_.Touch(&n.sc2Billboards[i].type, sizeof(u8));
                if (i == 0) {
                    constexpr u32 kBits = static_cast<u32>(wem::NodeFlags::Billboarded) |
                                          static_cast<u32>(wem::NodeFlags::BillboardLockX) |
                                          static_cast<u32>(wem::NodeFlags::BillboardLockY) |
                                          static_cast<u32>(wem::NodeFlags::BillboardLockZ);
                    n.flags = static_cast<wem::NodeFlags>((static_cast<u32>(n.flags) & ~kBits) |
                                                          static_cast<u32>(wem::Sc2BillboardFlags(n.sc2Billboards[0].type)));
                }
            });
        Check("edit.panel.camera_look_at", bb.cameraLookAt);
        Rotation("edit.panel.billboard_pre_axis", bb.up);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.panel.billboard_pre_axis.tip"));
        Rotation("edit.panel.billboard_pre_free", bb.forward);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.panel.billboard_pre_free.tip"));
        if (ImGui::Button(T("edit.panel.billboard_remove")))
            Commit("remove", [&](wem::Node& n) {
                n.sc2Billboards.erase(n.sc2Billboards.begin() + i);
                if (n.sc2Billboards.empty())
                    n.flags = static_cast<wem::NodeFlags>(
                        static_cast<u32>(n.flags) & ~(static_cast<u32>(wem::NodeFlags::Billboarded) |
                                                      static_cast<u32>(wem::NodeFlags::BillboardLockX) |
                                                      static_cast<u32>(wem::NodeFlags::BillboardLockY) |
                                                      static_cast<u32>(wem::NodeFlags::BillboardLockZ)));
            });
        ImGui::Separator();
        ImGui::PopID();
    }
    if (ImGui::Button(T("edit.panel.billboard_add")))
        Commit("add", [&](wem::Node& n) {
            n.sc2Billboards.emplace_back();
            if (n.sc2Billboards.size() == 1)
                n.flags = static_cast<wem::NodeFlags>(static_cast<u32>(n.flags) |
                                                      static_cast<u32>(wem::NodeFlags::Billboarded));
        });
    End();
}

void NodeInspector::Fields::ShadowBox() {
    wem::Node& node = tree_.nodes[node_];
    if (!Begin("edit.section.shadow_box", node.sc2ShadowBox.has_value()))
        return;
    if (node.sc2ShadowBox) {
        Rest("edit.panel.length", node.sc2ShadowBox->length, 0.05f);
        Rest("edit.panel.width", node.sc2ShadowBox->width, 0.05f);
        Rest("edit.panel.height", node.sc2ShadowBox->height, 0.05f);
        if (ImGui::Button(T("edit.panel.shadow_box_remove")))
            Commit("remove", [](wem::Node& n) { n.sc2ShadowBox.reset(); });
    } else if (ImGui::Button(T("edit.panel.shadow_box_add"))) {
        Commit("add", [](wem::Node& n) {
            wem::native::M3ShadowBox box;
            box.length.initValue = box.width.initValue = box.height.initValue = 1.0f;
            n.sc2ShadowBox = box;
        });
    }
    End();
}

void NodeInspector::Fields::Advanced() {
    ImGui::Checkbox(T("edit.field.advanced"), &panel_.showNulls_);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.field.advanced.tip"));
}

void NodeInspector::Fields::WaveChip(const char* key, wem::Sc2Variation& wave, wem::Sc2Property<f32>* phase) {
    ImGui::SameLine();
    ImGui::PushID(key);
    ImGui::PushID("~wave");
    const bool lit = wave.type != wem::Sc2WaveCurve::None;
    if (lit)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
    if (ImGui::SmallButton("~"))
        ImGui::OpenPopup("wave");
    if (lit)
        ImGui::PopStyleColor();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.wave.tip"));
    if (ImGui::BeginPopup("wave")) {
        ImGui::SeparatorText(T(key));
        Enum("edit.field.variation_type", wave.type, kWaveCurveKeys);
        {
            // Each wave's amplitude and frequency are tracks of their own.
            const KeyedScope scope = ScopeWave(key);
            Prop("edit.field.amplitude", wave.amplitude);
            Prop("edit.field.frequency", wave.frequency);
        }
        if (const f32 period = ui::WavePeriod(wave); period > 0.0f) {
            char text[96];
            std::snprintf(text, sizeof(text), T("edit.wave.period"), static_cast<double>(period));
            ImGui::TextDisabled("%s", text);
        }
        // In Effects, the last four seconds up to the playhead, with each
        // moment a live element read the wave; in Nodes, from 0.
        constexpr f32 kSpan = 4.0f;
        const f32 shift = phase ? phase->initValue : 0.0f;
        f32 now = 0.0f;
        std::vector<f32> reads;
        if (panel_.waveClock_ && panel_.waveClock_(now, reads)) {
            const f32 start = now - kSpan;
            std::vector<f32> marks{kSpan};
            for (const f32 read : reads)
                marks.push_back(read - start);
            ui::DrawWavePlot(wave, shift + wave.frequency.initValue * start, kSpan, marks);
        } else {
            ui::DrawWavePlot(wave, shift, kSpan);
        }
        if (phase) {
            // The system's, whichever spline point's wave this is.
            const KeyedScope whole = ScopeElement(0);
            Prop("edit.field.phase_shift", *phase);
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::PopID();
}

void NodeInspector::Fields::PropFlag(const char* key, wem::Sc2Property<u32>& p) {
    CheckU32(key, p.initValue);
    ImGui::PushID(key);
    CurveButton(key, p.initValue);
    ImGui::PopID();
    Null(key, [&] { CheckU32("edit.field.null", p.nullValue); });
}

void NodeInspector::Fields::Prop(const char* key, wem::Sc2Property<Vector3f>& p, f32 speed) {
    Vec3(key, p.initValue, speed);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.field.curve.tip"));
    Null(key, [&] { Vec3("edit.field.null", p.nullValue, speed); });
}

void NodeInspector::Fields::Variation(const char* key, wem::Sc2Variation& v) {
    ImGui::PushID(key);
    if (ImGui::TreeNode(T(key))) {
        Enum("edit.field.variation_type", v.type, kWaveCurveKeys);
        const KeyedScope scope = ScopeWave(key);
        Prop("edit.field.amplitude", v.amplitude);
        Prop("edit.field.frequency", v.frequency);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

bool NodeInspector::Fields::Mid(const char* key, u32 lane, f32& midTime) {
    ImGui::PushID(static_cast<i32>(lane));
    Discrete(key, midTime, [&](f32& v) {
        bool on = !edit::MidIsOff(v);
        // Colour and alpha each have one, side by side.
        // On for one and off for another is what the box is about, not where
        // the two that have one stand.
        if (!ImGui::Checkbox(T(lane == 2 ? "edit.field.mid_alpha" : "edit.field.mid"), &on))
            return false;
        v = edit::ToggleMid(session_, node_, lane, v, on);
        return true;
    });
    ImGui::PopID();
    if (edit::MidIsOff(midTime))
        return false;
    Float(key, midTime, 0.005f, 0.0f, edit::kMidOffAbove);
    return true;
}

void NodeInspector::Fields::CheckU32(const char* key, u32& value) {
    Discrete(key, value, [&](u32& v) {
        bool on = v != 0;
        if (!ui::MixedCheckbox(T(key), on, mixed_))
            return false;
        v = on ? 1u : 0u;
        return true;
    });
}

void NodeInspector::Fields::CollisionKind(const char* key, wem::CollisionShapeDesc& shape) {
    Discrete(
        key, shape,
        [&](wem::CollisionShapeDesc& v) {
            i32 index = static_cast<i32>(v.kind);
            if (!ui::MixedKeyCombo(T(key), index, kCollisionShapeKeys, mixed_))
                return false;
            edit::SetCollisionKind(tree_, node_, v, static_cast<wem::CollisionShapeKind>(index));
            return true;
        },
        shape.kind);
}

void NodeInspector::Fields::NodeFlagInPlace(const char* key, wem::NodeFlags bit) {
    const wem::NodeFlags& word = tree_.nodes[node_].flags;
    bool on = wem::hasFlag(word, bit);
    ImGui::PushID(key);
    if (ui::MixedCheckbox(T(key), on, (spread_.MixedBits(&word, sizeof(word)) & static_cast<u32>(bit)) != 0)) {
        edit::NodeProps props = edit::CaptureNodeProps(tree_, node_);
        const u32 flags = static_cast<u32>(props.flags);
        props.flags = static_cast<wem::NodeFlags>(on ? flags | static_cast<u32>(bit)
                                                     : flags & ~static_cast<u32>(bit));
        edit::NodePropsEdit edit = edit::SetNodePropsInPlace(tree_, node_, std::move(props));
        spread_.Touch(&word, sizeof(word), static_cast<u32>(bit));
        panel_.CommitForm(session_, tree_, std::move(edit));
    }
    FieldDrawn(key);
    ImGui::PopID();
}

void NodeInspector::Fields::Material(const char* key, u32& slot, bool needed) {
    const std::vector<std::string>* slots = nullptr;
    const wem::Document& document = session_.Document();
    if (session_.ModelIndex() < document.models.size())
        slots = &document.models[session_.ModelIndex()].materialSlots;
    const auto label = [&](u32 i) {
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer), "[%u] %s", i,
                      slots && i < slots->size() ? (*slots)[i].c_str() : "");
        return std::string(buffer);
    };
    Index(key, slot, slots ? static_cast<u32>(slots->size()) : 0u, label, GoTo::Material);
    if (needed && slot == wem::kInvalidIndex) {
        ui::WrappedTextDisabled(T("edit.field.material_none_note"));
    }
}

void NodeInspector::Fields::Texture(const char* key, u32& texture) {
    const std::vector<wem::TextureRef>& textures = session_.Document().textures;
    const auto label = [&](u32 i) {
        char buffer[288];
        if (i < textures.size() && !textures[i].path.empty())
            std::snprintf(buffer, sizeof(buffer), "[%u] %s", i, textures[i].path.c_str());
        else if (i < textures.size())
            std::snprintf(buffer, sizeof(buffer), "[%u] %s %u", i,
                          T("edit.field.replaceable_id"), textures[i].replaceableId);
        else
            std::snprintf(buffer, sizeof(buffer), "[%u]", i);
        return std::string(buffer);
    };
    // Each row with its picture, as Materials draws it.
    Discrete(key, texture, [&](u32& v) {
        bool changed = false;
        const f32 thumb = ImGui::GetFrameHeight();
        const std::string preview = mixed_                ? std::string(ui::kMixed)
                                    : v < textures.size() ? label(v)
                                                          : std::string(T("edit.panel.none"));
        ImGui::SetNextItemWidth(ui::GoToFieldWidth());
        if (ui::SearchCombo combo("##value", preview.c_str(), textures.size(), ImGuiComboFlags_HeightLarge); combo) {
            if (combo.Row(T("edit.panel.none"), !mixed_ && v == wem::kInvalidIndex)) {
                v = wem::kInvalidIndex;
                changed = true;
            }
            for (u32 i = 0; i < textures.size(); ++i) {
                const std::string name = label(i);
                if (!combo.Shows(name.c_str()))
                    continue;
                ImGui::PushID(static_cast<i32>(i));
                const ImVec2 at = ImGui::GetCursorScreenPos();
                ui::DrawThumbnail(ImGui::GetWindowDrawList(), panel_.Thumbnails(), panel_.thumbnailsFrame_,
                                  session_.Document(), i, panel_.ctx_.app.Playback().FocusActor(), at,
                                  ImVec2(at.x + thumb, at.y + thumb));
                ImGui::SetCursorScreenPos(ImVec2(at.x + thumb + 6.0f, at.y));
                if (combo.Row(name.c_str(), !mixed_ && v == i, true, thumb)) {
                    v = i;
                    changed = true;
                }
                ImGui::PopID();
            }
        } else {
            TipOf(key);
        }
        ui::GoToThenLabel(panel_.ctx_, T(key), GoTo::Texture, v, v < textures.size() && !mixed_);
        return changed;
    });
}

void NodeInspector::Fields::NodeLink(const char* key, u32& target, wem::NodeKind kind) {
    Discrete(key, target, [&](u32& v) {
        bool changed = false;
        const std::string preview = mixed_             ? std::string(ui::kMixed)
                                    : v < tree_.size() ? NodeInspector::NodeLabel(tree_, v)
                                                       : std::string(T("edit.panel.none"));
        ImGui::SetNextItemWidth(ui::GoToFieldWidth());
        if (ui::SearchCombo combo("##value", preview.c_str(), tree_.size()); combo) {
            if (combo.Row(T("edit.panel.none"), !mixed_ && v == wem::kInvalidNode)) {
                v = wem::kInvalidNode;
                changed = true;
            }
            for (u32 i = 0; i < tree_.size(); ++i) {
                if (i == node_ || (kind != wem::NodeKind::Count && tree_.nodes[i].kind != kind) ||
                    std::find(spread_.Others().begin(), spread_.Others().end(), i) != spread_.Others().end())
                    continue;
                ImGui::PushID(static_cast<i32>(i));
                if (combo.Row(NodeInspector::NodeLabel(tree_, i).c_str(), !mixed_ && v == i)) {
                    v = i;
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ui::GoToThenLabel(panel_.ctx_, T(key), GoTo::Node, v, v < tree_.size() && !mixed_);
        return changed;
    });
}

void NodeInspector::Fields::Sc2Forces() {
    // `--ui-shot` only: the rollout at the top, under Effects' aids too.
    if (panel_.shotRollout_ == "forcefield")
        ImGui::SetScrollHereY(0.0f);
    u32 differ = 0;
    if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree_.nodes[node_].payload))
        differ = spread_.MixedBits(&p->localForces, sizeof(u16)) |
                 spread_.MixedBits(&p->worldForces, sizeof(u16)) << edit::kFirstWorldChannel;
    else if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&tree_.nodes[node_].payload))
        differ = spread_.MixedBits(&r->localForces, sizeof(u16)) |
                 spread_.MixedBits(&r->worldForces, sizeof(u16)) << edit::kFirstWorldChannel;
    const u32 field = ui::BuildSc2Forces(session_, node_, differ, [&](edit::NodePropsEdit edit, u32 bits) {
        // A channel turned on from its mark may be on here already.
        const auto touch = [&](const auto& payload) {
            spread_.Touch(&payload.localForces, sizeof(u16), bits & 0xFFFFu);
            spread_.Touch(&payload.worldForces, sizeof(u16), bits >> edit::kFirstWorldChannel);
        };
        if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree_.nodes[node_].payload))
            touch(*p);
        else if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&tree_.nodes[node_].payload))
            touch(*r);
        panel_.CommitForm(session_, tree_, std::move(edit));
    });
    if (field == ~0u)
        return;
    session_.Selection().Set(field);
    panel_.ctx_.app.Edit().SetWorkspace(Workspace::Physics);
}

void NodeInspector::Fields::EmissionPoints() {
    // One system's own points: another's are its own.
    if (session_.DrawnProfile() != wem::ProfileId::Sc2 || spread_.Several())
        return;
    if (!Begin("edit.section.emission_points"))
        return;
    for (u32 i = 0; i < tree_.size(); ++i) {
        const auto* other = std::get_if<wem::Sc2ParticleEmitterPayload>(&tree_.nodes[i].payload);
        if (!other || other->copyOf != node_ || tree_.nodes[i].removed)
            continue;
        ImGui::PushID(static_cast<i32>(i));
        if (ImGui::Selectable(NodeInspector::NodeLabel(tree_, i).c_str()))
            session_.Selection().Set(i);
        ImGui::PopID();
    }
    if (ui::SearchCombo combo(T("edit.field.add_emission_point"), T("edit.field.pick_bone"), tree_.size()); combo) {
        for (u32 i = 0; i < tree_.size(); ++i) {
            const wem::NodeKind kind = tree_.nodes[i].kind;
            if (tree_.nodes[i].removed || (kind != wem::NodeKind::Bone && kind != wem::NodeKind::Helper))
                continue;
            ImGui::PushID(static_cast<i32>(i));
            if (combo.Row(NodeInspector::NodeLabel(tree_, i).c_str(), false))
                panel_.emissionPoint_ = i;
            ImGui::PopID();
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.field.add_emission_point.tip"));
    End();
}

void NodeInspector::Fields::TangentSpeed(const char* id, const char* label, Vector3f& tangent) {
    Live(id, tangent, [&](Vector3f& v) {
        const f32 was = v.length();
        f32 speed = was;
        if (!ui::MixedDrag(T(label), &speed, 1, 0.005f, 0.0f, FLT_MAX, "%.3f", ImGuiSliderFlags_AlwaysClamp, Marks()))
            return false;
        v = was > 1e-6f ? v * (speed / was) : Vector3f{0.0f, 0.0f, speed};
        return true;
    });
}

void NodeInspector::Fields::ForceShape(const char* key, wem::ForceFieldPayload& field) {
    Discrete(
        key, field,
        [&](wem::ForceFieldPayload& v) {
            i32 index = static_cast<i32>(v.volume);
            if (!ui::MixedKeyCombo(T(key), index, kForceVolumeKeys, mixed_))
                return false;
            edit::SetForceVolume(v, static_cast<wem::ForceVolume>(index));
            return true;
        },
        field.volume);
}

void NodeInspector::Fields::ForceSize(const char* id, const char* label, f32& value, f32 shown, bool used) {
    ImGui::BeginDisabled(!used);
    Live(id, value, [&](f32& v) {
        f32 whole = v * shown;
        if (!ui::MixedDrag(T(label), &whole, 1, 0.005f, 0.0f, FLT_MAX, "%.4g", ImGuiSliderFlags_AlwaysClamp, Marks()))
            return false;
        v = whole / shown;
        return true;
    });
    ImGui::EndDisabled();
}

void NodeInspector::Fields::ForceChannels(u32& channels) {
    ImGui::SeparatorText(T("physics.inspector.channels"));
    Discrete("physics.inspector.channels", channels, [&](u32& v) {
        ui::ChannelGridLook look;
        const f32 cell = ImGui::CalcTextSize("16").x + ImGui::GetStyle().FramePadding.x * 4.0f;
        const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
        look.localColumns = ImGui::GetContentRegionAvail().x >= 8.0f * cell + 7.0f * spacing ? 8 : 4;
        look.localKey = "effects.forces.local";
        look.worldKey = "effects.forces.world";
        look.mixed = spread_.MixedBits(&channels, sizeof(channels));
        if (const i32 bit = ui::ChannelGrid(v, look); bit >= 0) {
            // From a mark, on for all of them.
            bits_ = 1u << static_cast<u32>(bit);
            v = (look.mixed & bits_) != 0 ? v | bits_ : v ^ bits_;
            return true;
        }
        const u32 was = v;
        const bool picked = ui::WorldProfileCombo(v);
        bits_ = ~0u << edit::kFirstWorldChannel | (v ^ was);
        return picked;
    });
    if (ShowingAdvanced())
        Live("edit.field.flag_word", channels, [&](u32& v) {
            return ui::MixedInput(T("edit.field.flag_word"), v, "%08X", ImGuiInputTextFlags_CharsHexadecimal, mixed_);
        });
}

void NodeInspector::Fields::SplineEnd() {
    auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&tree_.nodes[node_].payload);
    if (!ribbon || ribbon->splinePoints.empty() || !Begin("edit.rollout.end_point", true))
        return;
    wem::Sc2RibbonSplinePoint& point = ribbon->splinePoints.front();
    const KeyedScope scope = ScopeElement(0);
    NodeLink("edit.field.end_point", point.node, wem::NodeKind::Count);
    ImGui::SeparatorText(T("edit.group.end_velocity"));
    // Each under the record's own key, which its keys and wave are named by.
    const auto angle = [&](const char* id, const char* label, wem::Sc2Property<f32>& value,
                           wem::Sc2Variation& wave, const char* waveKey) {
        // A spline's yaw or pitch wave replaces the value (§13.2).
        const bool replaced = wave.type != wem::Sc2WaveCurve::None;
        if (replaced)
            ImGui::BeginDisabled();
        Live(id, value.initValue, [&](f32& v) {
            return ui::MixedDrag(T(label), &v, 1, 0.5f, 0.0f, 0.0f, "%.2f", 0, Marks());
        });
        if (replaced) {
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("edit.wave.replaces"));
        }
        WaveChip(waveKey, wave, &ribbon->overlay);
        Null(id, [&] { Float("edit.field.null", value.nullValue, 0.5f); });
    };
    angle("edit.field.point_yaw", "edit.field.yaw", point.yaw, point.yawVariation, "edit.field.point_yaw");
    angle("edit.field.point_pitch", "edit.field.pitch", point.pitch, point.pitchVariation, "edit.field.point_pitch");
    TangentSpeed("edit.field.end_tangent", "edit.field.speed", point.endTangent);
    WaveChip("edit.field.velocity", point.velocityVariation, &ribbon->overlay);
    End();
}

void NodeInspector::Fields::Browsed(const char* key, std::string& path, NodeInspector::Browse kind) {
    Text(key, path);
    const char* refusal = panel_.FolderFor(kind).empty() ? "tex.pick.no_folder" : nullptr;
    ImGui::BeginDisabled(refusal != nullptr);
    if (ImGui::SmallButton(T("edit.field.effect.disk")))
        panel_.PickFromDisk(node_, kind);
    ImGui::EndDisabled();
    if (refusal && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T(refusal));
    ImGui::SameLine();
    if (ImGui::SmallButton(T("edit.field.effect.storage")))
        panel_.PickFromStorage(node_, kind);
    if (panel_.pickArrived_ && panel_.pickNode_ == node_) {
        panel_.pickArrived_ = false;
        Discrete("##pick", path, [&](std::string& v) {
            v = panel_.picked_;
            return true;
        });
        if (kind == NodeInspector::Browse::FaceFx)
            panel_.faceAskWfd_ = true;
    }
    if (panel_.pickNotice_ && panel_.pickNode_ == node_)
        ui::WrappedText(T(panel_.pickNotice_));
}

void NodeInspector::Fields::PickedPart() {
    if (!edit::CameraConventionOf(session_.DrawnProfile()).aimsAtTarget)
        return;
    static constexpr const char* kPartKeys[] = {"edit.create.tool.camera", "edit.panel.target",
                                                "edit.camera.part.both"};
    i32 index = static_cast<i32>(session_.View().cameraPart);
    if (ui::KeyCombo(T("edit.camera.part"), index, kPartKeys))
        panel_.overlay_.PickCameraPart(session_, static_cast<edit::CameraPart>(index));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.camera.part.tip"));
}

const NodeInspector::Fields::Track* NodeInspector::Fields::TrackOf(const char* key) {
    if (!tracksRead_) {
        tracksRead_ = true;
        const wem::Document& document = session_.Document();
        const u32 model = session_.ModelIndex();
        for (edit::TrackRow& row : edit::NodeTracks(document, model, node_)) {
            if (!*row.nameKey)
                continue;
            u32 animations = 0;
            if (row.channel != edit::kNoChannel) {
                const edit::ChannelKeying keying = edit::ClipsKeying(document, model, row.channel);
                animations = static_cast<u32>(keying.animations.size() + keying.loops.size());
            }
            const u32 element =
                row.target.channel == wem::Channel::EmitterProperty ? wem::EmitterElementOf(row.target.sub) : 0u;
            const char* name = row.nameKey;
            const char* of = row.ofKey ? row.ofKey : "";
            tracks_.push_back({name, of, element, std::move(row), animations});
        }
    }
    for (const Track& track : tracks_)
        if (std::strcmp(track.key, key) == 0 && std::strcmp(track.of, keyedOf_) == 0 &&
            track.element == keyedElement_)
            return &track;
    return nullptr;
}

void NodeInspector::Fields::TrackButton(const char* key, f32* scaled) {
    const Track* track = TrackOf(key);
    if (!track)
        return;
    const ImGuiLastItemData field = ImGui::GetCurrentContext()->LastItemData;
    const bool keyed = track->animations > 0;
    std::string tip = T("effects.keyed.curves");
    if (keyed) {
        char line[256];
        std::snprintf(line, sizeof(line), T("effects.keyed.tip"), track->animations);
        tip.append("\n").append(line);
        if (scaled)
            tip.append("\n").append(T("effects.keyed.scale.tip"));
    }
    ImGui::SameLine();
    if (track_ui::CurveButton("##curves", keyed, tip.c_str()))
        panel_.curves_.OpenTrack(track->row);
    if (keyed && scaled && ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        panel_.trackFactor_ = 1.0f;
        ImGui::OpenPopup("##keyed");
    }
    if (ImGui::BeginPopup("##keyed")) {
        ImGui::SetNextItemWidth(ui::Dp(90.0f));
        ui::InputFloat("##factor", &panel_.trackFactor_, 0.0f, 0.0f, "%.3f");
        ImGui::SameLine();
        const f32 k = panel_.trackFactor_;
        ImGui::BeginDisabled(!scaled || !std::isfinite(k) || k == 1.0f);
        if (ImGui::Button(T("effects.keyed.scale"))) {
            const u32 model = session_.ModelIndex();
            edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
            const edit::TrackCapture capture = edit::CaptureTrack(session_.Document(), model, track->row.channel);
            edit::ScaleChannelTrack(session_.Document(), model, k, capture);
            *scaled = *scaled * k;
            edit::EffectValueEdit entry = edit::FinishTrackEdit(session_.Document(), model, capture,
                                                               edit::MakePropsEdit(tree_, node_, std::move(before)));
            if (!entry.empty())
                session_.Commit(std::move(entry));
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    ImGui::GetCurrentContext()->LastItemData = field;
}

} // namespace whiteout::flakes
