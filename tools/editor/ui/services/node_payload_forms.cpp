// ============================================================================
// The inspector's per-kind payload forms (EDIT_MODE_DESIGN.md §11.4).
//
// Split from node_panel.cpp because five of the fourteen kinds are whole
// particle systems (WEM §10.9) and their forms are most of the panel's code.
// Every field writes straight into the node's payload — the one thing on a node
// that cannot move it, so there is no chain to carry and nothing to conform —
// and journals by §11.2's rule: a drag once per gesture, a click once per click.
// ============================================================================

#include "ui/services/node_fields.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/facefx_edit.h"
#include "edit/force_values.h"
#include "edit/node_create.h"
#include "edit/sc2_effect_fields.h"
#include "export/texture_io.h"
#include "features/face_files.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "ui/file_dialogs.h"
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
#include <optional>
#include <type_traits>
#include <span>
#include <string>
#include <utility>
#include <variant>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;
using GoTo = UiContext::GoToRequest::Kind;

namespace {

using form_kit::T;

constexpr f32 kPi = 3.14159265358979323846f;
constexpr f32 kDegToRad = kPi / 180.0f;
constexpr f32 kRadToDeg = 180.0f / kPi;

/// What a payload form's label gets. Wider than the transform's: a particle
/// system's fields are named in phrases, not single words.
constexpr f32 kFieldLabelWidth = 128.0f;

constexpr const char* kLightKeys[] = {
    "edit.light.omni",
    "edit.light.directional",
    "edit.light.spot",
    "edit.light.ambient",
};

constexpr const char* kCollisionShapeKeys[] = {
    "edit.shape.box",   "edit.shape.sphere",   "edit.shape.capsule",
    "edit.shape.plane", "edit.shape.cylinder", "edit.shape.hull",
};

// ---- The emitter systems' own vocabularies, in each enum's value order ----

constexpr const char* kFilterKeys[] = {
    "edit.filter.blend",      "edit.filter.additive",  "edit.filter.modulate",
    "edit.filter.modulate2x", "edit.filter.alpha_key",
};

constexpr const char* kHeadTailKeys[] = {
    "edit.headtail.head",
    "edit.headtail.tail",
    "edit.headtail.both",
};

constexpr const char* kEmitShapeKeys[] = {
    "edit.shape.point",    "edit.shape.plane", "edit.shape.sphere", "edit.shape.box",
    "edit.shape.cylinder", "edit.shape.disc",  "edit.shape.spline", "edit.shape.mesh",
};

constexpr const char* kInstanceKeys[] = {
    "edit.instance.billboard", "edit.instance.tail",        "edit.instance.travel",
    "edit.instance.world_dir", "edit.instance.single_axis", "edit.instance.terrain",
    "edit.instance.terrain_dir", "edit.instance.emitter",   "edit.instance.physics",
    "edit.instance.pinned",    "edit.instance.trail",
};

constexpr const char* kSmoothingKeys[] = {
    "edit.smoothing.linear",      "edit.smoothing.linear_smooth", "edit.smoothing.bezier",
    "edit.smoothing.linear_hold", "edit.smoothing.bezier_hold",
};

constexpr const char* kRibbonTypeKeys[] = {
    "edit.ribbon_type.billboard",
    "edit.ribbon_type.planar",
    "edit.ribbon_type.cylinder",
    "edit.ribbon_type.star",
};

constexpr const char* kWaveCurveKeys[] = {
    "edit.wave.none",   "edit.wave.sine",   "edit.wave.cosine", "edit.wave.sawtooth",
    "edit.wave.square", "edit.wave.random", "edit.wave.noise",
};

constexpr const char* kVelocityTypeKeys[] = {
    "edit.velocity.cone", "edit.velocity.radial", "edit.velocity.axis", "edit.velocity.random",
    "edit.velocity.mesh_normal",
};

constexpr const char* kRibbonEndKeys[] = {
    "edit.ribbon_end.time",
    "edit.ribbon_end.length",
};
/// The same word on a spline ribbon, in the Art Tools' words (§13.4).
constexpr const char* kSplineEndKeys[] = {
    "edit.ribbon_end.time_based",
    "edit.ribbon_end.infinite",
};

// ---- StarCraft II's setup records, in each enum's value order ----

constexpr const char* kBillboardTypeKeys[] = {
    "edit.billboard.lock_world_x", "edit.billboard.lock_world_y", "edit.billboard.lock_world_z",
    "edit.billboard.lock_bone_x",  "edit.billboard.disabled",     "edit.billboard.lock_bone_y",
    "edit.billboard.full",
};

constexpr const char* kHitTestRoleKeys[] = {
    "edit.hit_test.none",
    "edit.hit_test.tight",
    "edit.hit_test.fuzzy",
};

constexpr const char* kHitShapeKeys[] = {
    "edit.shape.box", "edit.shape.sphere", "edit.shape.capsule", "edit.shape.cylinder", "edit.shape.mesh",
};

constexpr const char* kProjectionKeys[] = {
    "edit.projection.orthographic",
    "edit.projection.perspective",
};

/// A splat's layer, 0-10 by the engine's names; the game draws 11 first and 12
/// last (`sub_10255E0A0`).
constexpr const char* kProjectorLayerKeys[] = {
    "edit.projector_layer.0",  "edit.projector_layer.1",  "edit.projector_layer.2",  "edit.projector_layer.3",
    "edit.projector_layer.4",  "edit.projector_layer.5",  "edit.projector_layer.6",  "edit.projector_layer.7",
    "edit.projector_layer.8",  "edit.projector_layer.9",  "edit.projector_layer.10", "edit.projector_layer.11",
    "edit.projector_layer.12",
};

constexpr BitName kParticleBits[] = {
    {0x1, "edit.bit.sort"},
    {0x2, "edit.bit.collide_terrain"},
    {0x4, "edit.bit.collide_objects"},
    {0x8, "edit.bit.collide_emit"},
    {0x10, "edit.bit.emit_cutout"},
    {0x20, "edit.bit.inherit_emit"},
    {0x40, "edit.bit.inherit_velocity"},
    {0x80, "edit.bit.sort_height"},
    {0x100, "edit.bit.sort_reverse"},
    {0x200, "edit.bit.old_rotation_smooth"},
    {0x400, "edit.bit.old_rotation_bezier"},
    {0x800, "edit.bit.old_size_smooth"},
    {0x1000, "edit.bit.old_size_bezier"},
    {0x2000, "edit.bit.old_colour_smooth"},
    {0x4000, "edit.bit.old_colour_bezier"},
    {0x8000, "edit.bit.lit"},
    {0x10000, "edit.bit.random_flipbook"},
    {0x20000, "edit.bit.gravity_mass"},
    {0x40000, "edit.bit.clamp_tail"},
    {0x80000, "edit.bit.spawn_trails"},
    {0x100000, "edit.bit.fix_tail"},
    {0x200000, "edit.bit.vertex_alpha"},
    {0x400000, "edit.bit.model_particles"},
    {0x800000, "edit.bit.swap_yz"},
    {0x1000000, "edit.bit.scale_time"},
    {0x2000000, "edit.bit.local_time"},
    {0x4000000, "edit.bit.simulate_init"},
    {0x8000000, "edit.bit.copy"},
};

constexpr BitName kRibbonBits[] = {
    {0x2, "edit.bit.collide_terrain"},
    {0x4, "edit.bit.collide_objects"},
    {0x8, "edit.bit.edge_falloff"},
    {0x10, "edit.bit.inherit_velocity"},
    {0x20, "edit.bit.smooth_size"},
    {0x40, "edit.bit.bezier_size"},
    {0x80, "edit.bit.vertex_alpha"},
    {0x100, "edit.bit.scale_time"},
    {0x200, "edit.bit.force_cpu"},
    {0x400, "edit.bit.local_time"},
    {0x800, "edit.bit.simulate_init"},
    {0x1000, "edit.bit.length_and_time"},
    {0x2000, "edit.bit.gpu_tangents"},
    {0x4000, "edit.bit.dual_collision"},
    {0x8000, "edit.bit.swap_yaw_pitch"},
};

/// `PAR_.additionalFlags` and `RIB_.flags2` name the same four bits.
constexpr BitName kExtraBits[] = {
    {0x1, "edit.bit.speed_random"},
    {0x2, "edit.bit.lifespan_random"},
    {0x4, "edit.bit.mass_random"},
    {0x8, "edit.bit.world_space"},
};

constexpr BitName kRotationBits[] = {
    {0x1, "edit.bit.random_uv_offset"},
    {0x2, "edit.bit.rotation_relative"},
    {0x4, "edit.bit.rotation_always"},
    {0x8, "edit.bit.flatten_velocity_xy"},
    {0x10, "edit.bit.scale_collision_child"},
    {0x20, "edit.bit.scale_trail_child"},
    {0x80, "edit.bit.random_spin_axis"},
};

/// `ForceKind` and `ForceVolume`, in their order; the Physics workspace's words.
constexpr const char* kForceKindKeys[] = {"physics.force.directional", "physics.force.radial", "physics.force.drag",
                                          "physics.force.vortex"};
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
    return count == 4 ? ImGui::ColorEdit4(T(key), parts, ImGuiColorEditFlags_AlphaBar)
                      : ImGui::ColorEdit3(T(key), parts);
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
        if (!(spread_.Several() ? ui::MixedInput(T(key), shown, "%d", 0, mixed_) : ImGui::InputInt(T(key), &shown)))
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
        ImGui::SetNextItemWidth(90.0f);
        ImGui::InputFloat("##factor", &panel_.trackFactor_, 0.0f, 0.0f, "%.3f");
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

// ============================================================================
// Browsing for a PopcornFX effect, a PREM's model, or a FaceFX actor
// ============================================================================

std::filesystem::path NodeInspector::DiskFolder() const {
    const std::filesystem::path& model = ctx_.app.Documents().ActiveState().modelPath;
    // A model read out of storage names an archive path, not a file on disk.
    if (model.empty() || !model.is_absolute() || !std::filesystem::is_directory(model.parent_path()))
        return {};
    return model.parent_path();
}

std::filesystem::path NodeInspector::FolderFor(Browse kind) const {
    // A face beside the model is found where Edit Mode saved it.
    return kind == Browse::FaceFx ? FaceFolderOf(ctx_.app.Documents().ActiveState()) : DiskFolder();
}

void NodeInspector::PickFromDisk(u32 node, Browse kind) {
    const std::filesystem::path folder = FolderFor(kind);
    if (folder.empty())
        return;
    pickNode_ = node;
    pickNotice_ = nullptr;
    const std::optional<std::filesystem::path> picked = kind == Browse::Model    ? PickModelFile(folder)
                                                        : kind == Browse::FaceFx ? PickFaceFxFile(folder)
                                                                                 : PickEffectFile(folder);
    if (!picked)
        return;
    // Relative to the model's folder, as a texture picked from disk is: a model
    // stores a path the game can find, never a drive path.
    const std::optional<std::string> relative = RelativeToModelFolder(*picked, folder);
    if (!relative) {
        pickNotice_ = "tex.pick.outside_folder";
        return;
    }
    picked_ = kind == Browse::FaceFx ? edit::StoredFaceFxPath(*relative) : *relative;
    pickArrived_ = true;
}

void NodeInspector::PickFromStorage(u32 node, Browse kind) {
    const edit::EditSession* session = ctx_.app.Edit().Session();
    if (!session)
        return;
    pickNode_ = node;
    using PickKind = StorageExplorerHost::PickKind;
    pickNotice_ = kind == Browse::Model    ? "edit.field.spawn_model.pick_storage"
                  : kind == Browse::FaceFx ? "edit.field.facefx.pick_storage"
                                           : "edit.field.effect.pick_storage";
    ctx_.app.Explorer().BeginPick(
        [this, kind](const std::string& path) {
            picked_ = kind == Browse::FaceFx ? edit::StoredFaceFxPath(path) : path;
            pickNotice_ = nullptr;
            pickArrived_ = true;
        },
        kind == Browse::Model ? PickKind::Model : kind == Browse::FaceFx ? PickKind::FaceFx : PickKind::Effect,
        session->Profile());
}

// ============================================================================
// The forms
// ============================================================================

namespace {

using Fields = NodeInspector::Fields;

void BoneForm(Fields& f, wem::BonePayload& bone) {
    f.Vec3("edit.panel.bounds_min", bone.bounds.minimum, 0.05f);
    f.Vec3("edit.panel.bounds_max", bone.bounds.maximum, 0.05f);
    f.Positive("edit.panel.radius", bone.sphere.radius, 0.05f);
}

void AttachmentForm(Fields& f, wem::AttachmentPayload& attach, const wem::Document& document) {
    f.Text("edit.panel.asset", attach.asset.path);
    // A `Document::models` index, not a node: what the attach point carries.
    std::string rider = T("edit.panel.none");
    if (attach.model < document.models.size()) {
        char buffer[160];
        std::snprintf(buffer, sizeof(buffer), "[%u] %s", attach.model,
                      document.models[attach.model].name.c_str());
        rider = buffer;
    }
    ImGui::LabelText(T("edit.panel.child_model"), "%s", rider.c_str());
}

void LightForm(Fields& f, wem::LightPayload& light, bool warcraft, bool starcraft) {
    if (starcraft) {
        // An `.m3` light is directional, omni or spot (lighttypes.fx): there
        // is no ambient one to write.
        static constexpr wem::LightKind kSc2Kinds[] = {wem::LightKind::Omni, wem::LightKind::Spot,
                                                       wem::LightKind::Directional};
        static constexpr const char* kSc2Keys[] = {"edit.light.omni", "edit.light.spot", "edit.light.directional"};
        f.EnumOf("edit.panel.light.kind", light.kind, std::span<const wem::LightKind>(kSc2Kinds), kSc2Keys);
    } else {
        f.Enum("edit.panel.light.kind", light.kind, kLightKeys);
    }
    f.Color3("edit.panel.color", light.color);
    f.Float("edit.panel.intensity", light.intensity, 0.01f);
    // A StarCraft II light reaches a fraction of a unit (the marine's 0.57).
    const f32 reach = starcraft ? 0.01f : 0.5f;
    f.Positive("edit.panel.atten_start", light.attenuationStart, reach);
    f.Positive("edit.panel.atten_end", light.attenuationEnd, reach);
    if (light.kind == wem::LightKind::Spot) {
        f.Angle("edit.panel.hotspot", light.hotSpot);
        f.Angle("edit.panel.falloff", light.falloff);
    }
    // Warcraft III 3.0's own terms: no other game reads them, so they are
    // offered only where a Warcraft III file can be written.
    if (warcraft && f.Begin("edit.section.shadow_falloff")) {
        f.Check("edit.panel.shadow_casting", light.shadowCasting);
        f.Positive("edit.panel.shadow_start", light.shadowCastingStart, 0.5f);
        f.Positive("edit.panel.shadow_end", light.shadowCastingEnd, 0.5f);
        // The game's defaults are 5e-4 and 1e-5, so the three read in
        // millionths rather than the form's thousandths.
        const std::pair<const char*, f32*> terms[] = {
            {"edit.panel.quadratic_falloff", &light.quadraticFalloff},
            {"edit.panel.linear_falloff", &light.linearFalloff},
            {"edit.panel.damping", &light.damping},
        };
        for (const auto& [key, value] : terms) {
            f.Float(key, *value, 0.00001f, 0.0f, FLT_MAX, "%.6f");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("edit.panel.falloff_terms.tip"));
        }
        f.End();
    }
}

void CameraForm(Fields& f, wem::CameraPayload& camera, bool warcraft, bool aimsAtTarget, bool starcraft) {
    // StarCraft II's angle in degrees, vertical or across the frame as its
    // record says, and its clips in the file's unit (SC2 4.8 `CModelCamera`).
    if (starcraft) {
        f.Angle("edit.panel.fov", camera.fov);
        if (camera.sc2) {
            f.CheckU32("edit.panel.vertical_fov", camera.sc2->useVerticalFOV);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("edit.panel.vertical_fov.tip"));
        }
        f.Positive("edit.panel.near_clip", camera.nearClip, 0.01f);
        f.Positive("edit.panel.far_clip", camera.farClip, 0.05f);
        return;
    }
    f.Float("edit.panel.fov", camera.fov, 0.5f);
    f.Positive("edit.panel.near_clip", camera.nearClip, 0.5f);
    f.Positive("edit.panel.far_clip", camera.farClip, 0.5f);
    // In model space, as MDX stores it: a camera is a root, and the point it
    // looks at does not move with it. A camera that looks down its own axis
    // has none.
    if (aimsAtTarget) {
        f.Vec3("edit.panel.target", camera.target, 0.5f);
        f.PickedPart();
    }
    // Warcraft III 3.0's depth of field, offered where such a file is written.
    if (warcraft && f.Begin("edit.section.depth_of_field")) {
        f.Positive("edit.panel.focus_distance", camera.focusDistance, 0.5f);
        f.Positive("edit.panel.focal_length", camera.focalLength, 0.5f);
        f.Positive("edit.panel.f_stop", camera.fStop, 0.05f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.panel.depth_of_field.tip"));
        f.End();
    }
}

void EventForm(Fields& f, wem::EventPayload& event, bool warcraft, bool starcraft) {
    // StarCraft II's and Heroes' fire one of the engine's events with an
    // option string, from a bone of their own.
    if (starcraft) {
        f.Sc2Event(event);
        return;
    }
    // Its category and code are Warcraft III's: a World of Warcraft event is
    // its id, and what that plays is the client's own table.
    if (!warcraft) {
        f.Id("edit.panel.event_id", event.id);
        return;
    }
    // No global sequence here: as any track's, it is the global loop the
    // event is keyed in (Animations).
    f.Event(event);
}

void FaceFxForm(Fields& f, wem::Wc3FaceFxPayload& face) {
    f.Browsed("edit.field.facefx", face.actor.path, NodeInspector::Browse::FaceFx);
    f.FaceStatus(face.actor.path);
}

void CollisionForm(Fields& f, wem::CollisionShapeDesc& shape) {
    f.CollisionKind("edit.panel.shape", shape);
    // A sphere's lone vertex is its centre in MODEL space, and need not be the
    // pivot (arthas2's chest sphere is 65 units off its node); every other
    // shape stores corners around the pivot, which is what the two below are.
    const bool round = shape.kind == wem::CollisionShapeKind::Sphere ||
                       shape.kind == wem::CollisionShapeKind::Capsule ||
                       shape.kind == wem::CollisionShapeKind::Cylinder;
    if (shape.kind == wem::CollisionShapeKind::Sphere) {
        f.Offset("edit.panel.centre", shape.sphere.center, 0.05f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.panel.centre.tip"));
    }
    if (round)
        f.Positive("edit.panel.radius", shape.sphere.radius, 0.05f);
    // A cylinder's two corners are the centres of its ends, which is what MDX
    // stores and all it has: its length is theirs, and `height` a capsule's.
    const bool cylinder = shape.kind == wem::CollisionShapeKind::Cylinder;
    if (shape.kind != wem::CollisionShapeKind::Sphere) {
        f.Vec3(cylinder ? "edit.panel.cylinder_base" : "edit.panel.bounds_min", shape.box.minimum,
               0.05f);
        f.Vec3(cylinder ? "edit.panel.cylinder_top" : "edit.panel.bounds_max", shape.box.maximum,
               0.05f);
    }
    if (shape.kind == wem::CollisionShapeKind::Capsule)
        f.Positive("edit.panel.height", shape.height, 0.05f);
}

// ---- StarCraft II's setup records (EDIT_MODE_SC2_PROFILE_PLAN.md S7.1) ----

/// A hit test (`SSGS`): its role and its shape as the game reads them — the
/// record, which is what the export writes; the shape around it is the view's.
void HitTestForm(Fields& f, wem::CollisionShapeDesc& shape) {
    f.Enum("edit.panel.hit_test_role", shape.hitTest, kHitTestRoleKeys);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.panel.hit_test_role.tip"));
    if (!shape.sc2)
        return;
    wem::native::M3HitTest& record = *shape.sc2;
    f.Enum("edit.panel.shape", record.shapeType, kHitShapeKeys);
    const bool round = record.shapeType == wem::native::M3HitTestShapeType::Sphere ||
                       record.shapeType == wem::native::M3HitTestShapeType::Capsule ||
                       record.shapeType == wem::native::M3HitTestShapeType::Cylinder;
    f.Positive(round ? "edit.panel.radius" : "edit.panel.size_x", record.sizeX, 0.01f);
    if (record.shapeType != wem::native::M3HitTestShapeType::Sphere)
        f.Positive(round ? "edit.panel.height" : "edit.panel.size_y", record.sizeY, 0.01f);
    if (record.shapeType == wem::native::M3HitTestShapeType::Box)
        f.Positive("edit.panel.size_z", record.sizeZ, 0.01f);
}

/// A projector (`PROJ`): a decal cast from its bone, through a material.
void ProjectorForm(Fields& f, wem::ProjectorPayload& projector) {
    wem::native::M3Projector& record = projector.record;
    const auto tip = [](const char* key) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T(key));
    };
    f.Advanced();
    // The file counts them from 1.
    f.Enum("edit.panel.projection", record.projectionType, kProjectionKeys, 1);
    f.Material("edit.field.material", projector.materialSlot, true);
    if (record.projectionType == wem::native::M3ProjectionType::Perspective) {
        f.RestAngle("edit.panel.fov", record.fieldOfView);
        f.Rest("edit.panel.aspect", record.aspectRatio);
        f.Rest("edit.panel.near_clip", record.near, 0.05f);
        f.Rest("edit.panel.far_clip", record.far, 0.05f);
    } else {
        f.Rest("edit.panel.box_left", record.boxOffsetXLeft, 0.05f);
        f.Rest("edit.panel.box_right", record.boxOffsetXRight, 0.05f);
        f.Rest("edit.panel.box_back", record.boxOffsetYBack, 0.05f);
        f.Rest("edit.panel.box_front", record.boxOffsetYFront, 0.05f);
        f.Rest("edit.panel.box_bottom", record.boxOffsetZBottom, 0.05f);
        f.Rest("edit.panel.box_top", record.boxOffsetZTop, 0.05f);
    }
    f.Float("edit.panel.projector_alpha_start", record.alphaInit, 0.01f, 0.0f, 1.0f);
    f.Float("edit.panel.projector_alpha_held", record.alphaMid, 0.01f, 0.0f, 1.0f);
    f.Float("edit.panel.projector_alpha_end", record.alphaEnd, 0.01f, 0.0f, 1.0f);
    f.Positive("edit.panel.projector_fade", record.attenuationDistance, 0.05f);
    tip("edit.panel.projector_fade.tip");
    f.Enum("edit.panel.projector_layer", record.layer, kProjectorLayerKeys);
    // 0x4 follows an STBM material, which the export sets; 0x8 is unknown.
    f.FlagBit("edit.panel.projector_static", record.flags, static_cast<u32>(wem::native::M3ProjectorFlag::Static));
    tip("edit.panel.projector_static.tip");
    f.CheckU32("edit.panel.projector_active", record.active.initValue);
    tip("edit.panel.projector_active.tip");
    if (f.Begin("edit.section.projector_aim", true)) {
        f.Vec3("edit.panel.offset", record.offset.initValue, 0.05f);
        f.RestAngle("edit.panel.pitch", record.pitch);
        f.RestAngle("edit.panel.yaw", record.yaw);
        f.RestAngle("edit.panel.roll", record.roll);
        f.End();
    }
    if (f.Begin("edit.section.lifetime")) {
        f.Positive("edit.panel.projector_attack", record.lifetimeAttack, 0.05f);
        f.Positive("edit.panel.projector_attack_random", record.lifetimeAttackTo, 0.05f);
        // Shipped holds are FLT_MAX, which only %g shows.
        f.Float("edit.panel.projector_hold", record.lifetimeHold, 0.05f, 0.0f, FLT_MAX, "%g");
        tip("edit.panel.projector_hold.tip");
        f.Positive("edit.panel.projector_hold_random", record.lifetimeHoldTo, 0.05f);
        f.Positive("edit.panel.projector_decay", record.lifetimeDecay, 0.05f);
        f.Positive("edit.panel.projector_decay_random", record.lifetimeDecayTo, 0.05f);
        f.End();
    }
    // Nothing is cut at the game's Ultra and Extreme settings.
    if (f.ShowingAdvanced()) {
        f.UInt("edit.field.lod_reduce", record.lodReduce);
        f.UInt("edit.field.lod_cut", record.lodCut);
    }
}

/// An attachment's volumes (`ATVL`): the shapes the game hits it with.
void AttachmentVolumes(Fields& f, wem::AttachmentPayload& attach) {
    if (!f.Begin("edit.section.attachment_volumes", !attach.sc2Volumes.empty()))
        return;
    for (u32 i = 0; i < attach.sc2Volumes.size(); ++i) {
        ImGui::PushID(static_cast<i32>(i));
        wem::native::M3AttachmentVolume& volume = attach.sc2Volumes[i];
        f.Enum("edit.panel.shape", volume.shapeType, kHitShapeKeys);
        f.Positive("edit.panel.size_x", volume.sizeX, 0.01f);
        f.Positive("edit.panel.size_y", volume.sizeY, 0.01f);
        f.Positive("edit.panel.size_z", volume.sizeZ, 0.01f);
        if (ImGui::Button(T("edit.panel.volume_remove")))
            f.Commit("remove", [&](wem::Node& n) {
                auto& volumes = std::get<wem::AttachmentPayload>(n.payload).sc2Volumes;
                volumes.erase(volumes.begin() + i);
            });
        ImGui::Separator();
        ImGui::PopID();
    }
    if (ImGui::Button(T("edit.panel.volume_add")))
        f.Commit("add", [](wem::Node& n) {
            wem::native::M3AttachmentVolume volume;
            volume.shapeType = wem::native::M3HitTestShapeType::Sphere;
            volume.transform = Matrix44f::identity();
            volume.sizeX = volume.sizeY = volume.sizeZ = 0.5f;
            std::get<wem::AttachmentPayload>(n.payload).sc2Volumes.push_back(volume);
        });
    f.End();
}

/// A light's game fields (`LITE`) beside the ones every game shares.
void Sc2LightFields(Fields& f, wem::LightPayload& light) {
    if (!f.Begin("edit.section.game_light", light.sc2.has_value()))
        return;
    if (!light.sc2) {
        if (ImGui::Button(T("edit.panel.game_fields_add")))
            f.Commit("add", [](wem::Node& n) {
                // `LITE` v7 with every AnimRef's last word -1, as all shipped:
                // the writer states the chunk's version from its first record.
                wem::native::M3Light record;
                record.sourceVersion = 7;
                for (wem::native::M3AnimRef<f32>* ref :
                     {&record.intensityMultiplier, &record.specularMultiplier, &record.decay,
                      &record.attenuationStart, &record.hotSpot, &record.falloff})
                    ref->unused = -1;
                record.diffuseColor.unused = -1;
                record.specularColor.unused = -1;
                record.flags = wem::native::M3LightFlag::LightOpaque;
                std::get<wem::LightPayload>(n.payload).sc2 = record;
            });
        f.End();
        return;
    }
    wem::native::M3Light& record = *light.sc2;
    // Unbounded: a shipped light's shadow cut is often 0xFFFFFFFF.
    f.UInt("edit.panel.lod_cut", record.lodCut);
    f.UInt("edit.panel.shadow_lod_cut", record.shadowLodCut);
    f.RestColor("edit.panel.specular_color", record.specularColor);
    f.Rest("edit.panel.specular_multiplier", record.specularMultiplier);
    // The far attenuation again, as an AnimRef the record keeps beside the
    // plain number the shared row edits (the lib's `decay` is misnamed).
    f.Rest("edit.panel.atten_end_animated", record.decay, 0.05f);
    static constexpr BitName kLightBits[] = {{0x1, "edit.panel.shadow_casting"},
                                            {0x2, "edit.panel.light.specular"},
                                            {0x4, "edit.panel.light.ao"},
                                            {0x8, "edit.panel.light.opaque"},
                                            {0x10, "edit.panel.light.transparent"},
                                            {0x20, "edit.panel.light.team"}};
    f.Bits("edit.panel.flags", record.flags, kLightBits);
    f.End();
}

/// A camera's game fields (`CAM_`): its shadow clip and its depth of field,
/// at rest; the Animations workspace keys each of them.
void Sc2CameraFields(Fields& f, wem::CameraPayload& camera) {
    if (!f.Begin("edit.section.game_camera", camera.sc2.has_value()))
        return;
    if (!camera.sc2) {
        if (ImGui::Button(T("edit.panel.game_fields_add")))
            f.Commit("add", [](wem::Node& n) { std::get<wem::CameraPayload>(n.payload).sc2 = edit::Sc2CameraRecord(); });
        f.End();
        return;
    }
    wem::native::M3Camera& record = *camera.sc2;
    f.Rest("edit.panel.shadow_clip", record.shadowClipDistance, 0.05f);
    f.UInt("edit.panel.dof_type", record.dofType, 0, 3);
    f.Rest("edit.panel.focus_distance", record.focusDistance, 0.01f);
    f.Rest("edit.panel.falloff_start", record.farFocusRange, 0.01f);
    f.Rest("edit.panel.falloff_end", record.nearFocusRange, 0.01f);
    f.Rest("edit.panel.near_falloff_start", record.nearFalloffStart, 0.01f);
    f.Rest("edit.panel.near_falloff_end", record.nearFalloffEnd, 0.01f);
    f.Rest("edit.panel.dof_amount", record.dofAmount);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s", T("edit.panel.dof_amount.tip"));
    f.Rest("edit.panel.bokeh_f_stop", record.bokehFStop, 0.05f);
    f.Rest("edit.panel.bokeh_max_coc", record.bokehMaxCoCDiameter, 0.1f);
    f.End();
}

// ---- Warcraft III ----

constexpr FieldTip kParticle1Tips[] = {
    {"edit.field.emission_rate", "edit.field.emission_rate.tip"},
    {"edit.field.speed", "edit.field.speed.tip"},
    {"edit.field.gravity", "edit.field.gravity.tip"},
    {"edit.field.lifespan", "edit.field.lifespan.tip"},
};

constexpr FieldTip kParticle2Tips[] = {
    {"edit.field.emission_rate", "edit.field.emission_rate.tip"},
    {"edit.field.speed", "edit.field.speed.tip"},
    {"edit.field.variation", "edit.field.variation.tip"},
    {"edit.field.latitude", "edit.field.latitude.tip"},
    {"edit.field.gravity", "edit.field.gravity.tip"},
    {"edit.field.lifespan", "edit.field.lifespan.tip"},
    {"edit.field.width", "edit.field.width.tip"},
    {"edit.field.length", "edit.field.length.tip"},
    {"edit.field.squirt", "edit.field.squirt.tip"},
    {"edit.field.line_emitter", "edit.field.line_emitter.tip"},
    {"edit.panel.flag.model_space", "edit.panel.flag.model_space.tip"},
    {"edit.field.texture", "edit.field.texture.tip"},
    {"edit.field.replaceable_id", "tex.field.replaceable_id.tip"},
    {"edit.field.filter", "edit.field.filter.tip"},
    {"edit.field.priority_plane", "mat.field.priority_plane.tip"},
    {"edit.field.unshaded", "mat.bit.unshaded.tip"},
    {"edit.field.unfogged", "mat.bit.unfogged.tip"},
    {"edit.field.sort_far_z", "edit.field.sort_far_z.tip"},
    {"edit.field.xy_quad", "edit.field.xy_quad.tip"},
    {"edit.field.middle_time", "edit.field.middle_time.tip"},
    {"edit.field.head_or_tail", "edit.field.head_or_tail.tip"},
    {"edit.field.tail_length", "edit.field.tail_length.tip"},
    {"edit.field.rows", "edit.field.rows.tip"},
    {"edit.field.columns", "edit.field.columns.tip"},
};

constexpr FieldTip kRibbonTips[] = {
    {"edit.field.height_above", "edit.field.height_above.tip"},
    {"edit.field.height_below", "edit.field.height_below.tip"},
    {"edit.field.emission_rate", "edit.field.ribbon_rate.tip"},
    {"edit.field.lifespan", "edit.field.ribbon_lifespan.tip"},
    {"edit.field.gravity", "edit.field.ribbon_gravity.tip"},
    {"edit.field.material", "edit.field.ribbon_material.tip"},
    {"edit.field.rows", "edit.field.rows.tip"},
    {"edit.field.columns", "edit.field.columns.tip"},
    {"edit.field.texture_slot", "edit.field.texture_slot.tip"},
};

constexpr FieldTip kCornTips[] = {
    {"edit.field.effect", "edit.field.effect.tip"},
    {"edit.field.replaceable_id", "tex.field.replaceable_id.tip"},
    {"edit.field.unshaded", "mat.bit.unshaded.tip"},
    {"edit.field.unfogged", "mat.bit.unfogged.tip"},
    {"edit.field.sort_far_z", "edit.field.sort_far_z.tip"},
};

void Wc3Particle1Form(Fields& f, wem::Wc3ParticleEmitter1Payload& pe) {
    f.Tips(kParticle1Tips);
    if (f.Begin("edit.section.emission", true)) {
        f.Positive("edit.field.emission_rate", pe.emissionRate, 0.1f);
        f.Float("edit.field.speed", pe.speed, 0.5f);
        f.Float("edit.field.gravity", pe.gravity, 0.5f);
        // `PREM` stores its two angles in radians, unlike `PRE2`'s latitude.
        f.Angle("edit.field.longitude", pe.longitude);
        f.Angle("edit.field.latitude", pe.latitude);
        f.Positive("edit.field.lifespan", pe.lifespan, 0.01f);
        f.End();
    }
    if (f.Begin("edit.section.particle", true)) {
        f.Browsed("edit.field.spawn_model", pe.spawnModel.path, NodeInspector::Browse::Model);
        f.Check("edit.field.uses_mdl", pe.usesMdl);
        f.Check("edit.field.uses_tga", pe.usesTga);
        f.End();
    }
}

void Wc3Particle2Form(Fields& f, wem::Wc3ParticleEmitter2Payload& pe) {
    f.Tips(kParticle2Tips);
    if (f.Begin("edit.section.emission", true)) {
        f.Positive("edit.field.emission_rate", pe.emissionRate, 0.1f);
        f.Float("edit.field.speed", pe.speed, 0.5f);
        f.Positive("edit.field.variation", pe.variation, 0.01f);
        f.Float("edit.field.latitude", pe.latitude, 0.5f, 0.0f, 0.0f, "%.2f\xC2\xB0");
        f.Float("edit.field.gravity", pe.gravity, 0.5f);
        f.Positive("edit.field.lifespan", pe.lifespan, 0.01f);
        // The emission area the viewport draws (node_shapes.h): length along
        // the node's X, width along its Y.
        f.Positive("edit.field.width", pe.width, 0.5f);
        f.Positive("edit.field.length", pe.length, 0.5f);
        f.Check("edit.field.squirt", pe.squirt);
        f.Check("edit.field.line_emitter", pe.lineEmitter);
        // A node flag, but only PRE2 gives it a meaning — the particles' space —
        // so it is edited here and nowhere else, and in place: the game never
        // reads it to place the emitter (`SetNodePropsInPlace`).
        f.NodeFlagInPlace("edit.panel.flag.model_space", wem::NodeFlags::ModelSpace);
        f.End();
    }
    // The Effects panel's Texture shows most of it already.
    if (f.Begin("edit.section.appearance", !f.Embedded())) {
        f.Texture("edit.field.texture", pe.texture);
        f.UInt("edit.field.replaceable_id", pe.replaceableId);
        f.Enum("edit.field.filter", pe.filter, kFilterKeys);
        f.Int("edit.field.priority_plane", pe.priorityPlane);
        f.Check("edit.field.unshaded", pe.unshaded);
        f.Check("edit.field.unfogged", pe.unfogged);
        f.Check("edit.field.sort_far_z", pe.sortPrimsFarZ);
        f.Check("edit.field.xy_quad", pe.xyQuad);
        f.End();
    }
    if (f.Begin("edit.section.segments")) {
        f.Float("edit.field.middle_time", pe.time, 0.005f, 0.0f, 1.0f);
        const std::pair<const char*, wem::Wc3ParticleSegment*> stages[] = {
            {"edit.field.stage_start", &pe.start},
            {"edit.field.stage_middle", &pe.middle},
            {"edit.field.stage_end", &pe.end},
        };
        for (const auto& [key, segment] : stages) {
            ImGui::PushID(key);
            ImGui::SeparatorText(T(key));
            f.Color3("edit.panel.color", segment->color);
            f.U8("edit.field.alpha", segment->alpha);
            f.Positive("edit.field.size", segment->scaling, 0.5f);
            ImGui::PopID();
        }
        f.End();
    }
    if (f.Begin("edit.section.head_tail")) {
        f.Enum("edit.field.head_or_tail", pe.headOrTail, kHeadTailKeys);
        f.Positive("edit.field.tail_length", pe.tailLength, 0.05f);
        f.End();
    }
    if (f.Begin("edit.section.flipbook")) {
        f.UInt("edit.field.rows", pe.rows, 1, 256, 0.05f);
        f.UInt("edit.field.columns", pe.columns, 1, 256, 0.05f);
        f.Interval("edit.field.head_life", pe.headLife);
        f.Interval("edit.field.head_decay", pe.headDecay);
        f.Interval("edit.field.tail_life", pe.tailLife);
        f.Interval("edit.field.tail_decay", pe.tailDecay);
        f.End();
    }
}

void Wc3RibbonForm(Fields& f, wem::Wc3RibbonEmitterPayload& ribbon) {
    f.Tips(kRibbonTips);
    if (f.Begin("edit.section.emission", true)) {
        // The span the viewport draws (node_shapes.h).
        f.Positive("edit.field.height_above", ribbon.heightAbove, 0.5f);
        f.Positive("edit.field.height_below", ribbon.heightBelow, 0.5f);
        f.UInt("edit.field.emission_rate", ribbon.emissionRate);
        f.Positive("edit.field.lifespan", ribbon.lifespan, 0.01f);
        f.Float("edit.field.gravity", ribbon.gravity, 0.5f);
        f.End();
    }
    if (f.Begin("edit.section.appearance", !f.Embedded())) {
        f.Material("edit.field.material", ribbon.materialSlot);
        f.Color3("edit.panel.color", ribbon.color);
        f.Float("edit.field.alpha", ribbon.alpha, 0.005f, 0.0f, 1.0f);
        f.UInt("edit.field.rows", ribbon.rows, 1, 256, 0.05f);
        f.UInt("edit.field.columns", ribbon.columns, 1, 256, 0.05f);
        f.UInt("edit.field.texture_slot", ribbon.textureSlot, 0, 0xFFFFu, 0.05f);
        f.End();
    }
}

void Wc3CornForm(Fields& f, wem::Wc3CornEmitterPayload& corn) {
    f.Tips(kCornTips);
    if (f.Begin("edit.section.effect", true)) {
        // The `.pkb` the game loads, and a guide named inside it: both are the
        // effect's, which WEM holds by name only.
        f.Browsed("edit.field.effect", corn.effect.path, NodeInspector::Browse::Effect);
        f.UInt("edit.field.replaceable_id", corn.replaceableId);
        f.VisibilityGuide(corn.animVisibilityGuide);
        f.End();
    }
    if (f.Begin("edit.section.multipliers", true)) {
        ui::WrappedText(T("edit.panel.corn_note"));
        f.Positive("edit.field.emission_rate", corn.emissionRate, 0.01f);
        f.Positive("edit.field.lifespan", corn.lifespan, 0.01f);
        f.Float("edit.field.speed", corn.speed, 0.01f);
        f.Color3("edit.panel.color", corn.color);
        f.Float("edit.field.alpha", corn.alpha, 0.005f);
        f.End();
    }
    if (f.Begin("edit.section.appearance")) {
        f.Check("edit.field.unshaded", corn.unshaded);
        f.Check("edit.field.unfogged", corn.unfogged);
        f.Check("edit.field.sort_far_z", corn.sortPrimsFarZ);
        f.Check("edit.field.popcorn_scaling", corn.popcornScaling);
        f.End();
    }
}

// ---- StarCraft II ----
//
// Values stay in StarCraft II's basis (WEM §6.4 rebases the node, not the
// system's parameters), so a direction here is SC2's, not the viewport's.

/// The fields a `PAR_` and a `RIB_` both carry under the same names.
/// The node kind a StarCraft II row's link names.
wem::NodeKind Sc2LinkKind(std::string_view field) {
    return field == "node"             ? wem::NodeKind::Count
           : field == "splatProjector" ? wem::NodeKind::Projector
                                       : wem::NodeKind::Sc2ParticleEmitter;
}

/// The OR of the model's own force fields' channels: what the export derives a
/// system's local fallback over (L6).
u32 FieldChannels(const wem::Model& model) {
    u32 channels = 0;
    for (const wem::Node& node : model.nodes.nodes)
        if (const auto* field = std::get_if<wem::ForceFieldPayload>(&node.payload); field && !node.removed)
            channels |= field->channels;
    return channels;
}

/// One StarCraft II row by the type its field reflects as.
template <class Payload>
bool IsSplineRibbon(const Payload& p) {
    if constexpr (std::is_same_v<Payload, wem::Sc2RibbonEmitterPayload>)
        return !p.splinePoints.empty();
    else
        return false;
}

template <class Payload>
void Sc2FieldRow(Fields& f, Payload& p, const edit::Sc2FormRow<Payload>& row) {
    namespace e = edit;
    const char* key = row.key;
    const bool spline = IsSplineRibbon(p);
    // A spline never reads the ribbon's speed: its start leaves at its start
    // tangent's, which the Art Tools' Speed sets (§13).
    if constexpr (std::is_same_v<Payload, wem::Sc2RibbonEmitterPayload>)
        if (spline && std::string_view(row.field) == "initialSpeed") {
            const auto scope = f.ScopeElement(0);
            f.TangentSpeed("edit.field.emission_vector", key, p.splinePoints.front().emissionVector);
            return;
        }
    // Our spline sags by acceleration x age squared where the game adds it up
    // each frame (TickSplineSc2's DEVIATION): its Gravity says so.
    const bool sag = spline && std::string_view(row.field) == "gravity";
    if (sag)
        ImGui::BeginGroup();
    if (auto* v = e::Sc2Field<wem::Sc2Property<f32>>(p, row.field)) {
        if (row.unit == e::Sc2Unit::Degrees)
            f.PropDegrees(key, *v);
        else
            f.Prop(key, *v);
    } else if (auto* v3 = e::Sc2Field<wem::Sc2Property<Vector3f>>(p, row.field)) {
        f.Prop(key, *v3);
    } else if (auto* v2 = e::Sc2Field<wem::Sc2Property<Vector2f>>(p, row.field)) {
        f.Prop(key, *v2);
    } else if (auto* c = e::Sc2Field<wem::Sc2Property<Vector4f>>(p, row.field)) {
        f.PropColor(key, *c);
    } else if (auto* pu = e::Sc2Field<wem::Sc2Property<u32>>(p, row.field)) {
        if (std::string_view(row.field) == "active")
            f.PropFlag(key, *pu);
        else
            f.Prop(key, *pu);
    } else if (auto* x = e::Sc2Field<f32>(p, row.field)) {
        f.Float(key, *x, 0.005f);
    } else if (auto* u = e::Sc2Field<u32>(p, row.field)) {
        if (std::string_view(row.field).ends_with("Enable"))
            f.CheckU32(key, *u);
        else
            f.UInt(key, *u);
    } else if (auto* i = e::Sc2Field<i32>(p, row.field)) {
        f.Int(key, *i);
    } else if (auto* h = e::Sc2Field<u16>(p, row.field)) {
        f.U16(key, *h);
    } else if (auto* b = e::Sc2Field<u8>(p, row.field)) {
        f.U8(key, *b);
    } else if (auto* v3v = e::Sc2Field<Vector3f>(p, row.field)) {
        f.Vec3(key, *v3v, 0.01f);
    } else if (auto* shape = e::Sc2Field<wem::Sc2EmitterShape>(p, row.field)) {
        f.Enum(key, *shape, kEmitShapeKeys);
    } else if (auto* rule = e::Sc2Field<wem::Sc2VelocityType>(p, row.field)) {
        f.Enum(key, *rule, kVelocityTypeKeys);
    } else if (auto* instance = e::Sc2Field<wem::Sc2ParticleInstance>(p, row.field)) {
        f.Enum(key, *instance, kInstanceKeys);
    } else if (auto* smoothing = e::Sc2Field<wem::Sc2Smoothing>(p, row.field)) {
        f.Enum(key, *smoothing, kSmoothingKeys);
    } else if (auto* section = e::Sc2Field<wem::Sc2RibbonType>(p, row.field)) {
        f.Enum(key, *section, kRibbonTypeKeys);
    } else if (auto* end = e::Sc2Field<wem::Sc2RibbonCull>(p, row.field)) {
        f.Enum(key, *end, spline ? std::span<const char* const>(kSplineEndKeys) : kRibbonEndKeys);
    }
    if (sag) {
        ImGui::EndGroup();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.gravity.spline.tip"));
    }
    // An inner past the outer is legal, and the runtime samples it; the
    // handles stop at the outer surface, the form only says so (D§3.3).
    if constexpr (std::is_same_v<Payload, wem::Sc2ParticleEmitterPayload>) {
        const std::string_view field = row.field;
        // The runtime compares it with the squared distance (D§5.4).
        if (field == "killRadius" && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.kill_radius.tip"));
        const Vector3f in = p.shapeInner.initValue, out = p.shapeOuter.initValue;
        const bool beyond =
            (field == "innerRadius" && p.innerRadius.initValue > p.outerRadius.initValue) ||
            (field == "shapeInner" && (in.x > std::abs(out.x) || in.y > std::abs(out.y) || in.z > std::abs(out.z)));
        if (beyond) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
            ui::WrappedText(T("edit.field.inner_beyond"));
            ImGui::PopStyleColor();
        }
    }
}

template <class Payload>
void Sc2Rows(Fields& f, Payload& p, std::span<const edit::Sc2FormRow<Payload>> rows, wem::Sc2Property<f32>* phase,
             const wem::Model& model, bool (*unread)(std::string_view), void (Fields::*afterEmission)() = nullptr);

/// A list row: mesh sources, spline points, models.
template <class Payload>
void Sc2ListRow(Fields& f, Payload& p, const edit::Sc2FormRow<Payload>& row, const wem::Model& model) {
    if constexpr (std::is_same_v<Payload, wem::Sc2ParticleEmitterPayload>) {
        const std::string_view field = row.field;
        if (field == "shapeSections") {
            // By the mesh's name, and the section where it has several.
            std::string list;
            for (const u32 entry : p.shapeSections) {
                const u32 mesh = wem::Sc2ShapeSectionMesh(entry);
                const u32 section = wem::Sc2ShapeSectionIndex(entry);
                std::string item = mesh < model.meshes.size() ? model.meshes[mesh].name : std::to_string(mesh);
                if (mesh >= model.meshes.size() || model.meshes[mesh].sections.size() != 1)
                    item += " #" + std::to_string(section);
                list += (list.empty() ? "" : ", ") + item;
            }
            ImGui::LabelText(T(row.key), "%s", list.empty() ? T("edit.panel.none") : list.c_str());
        } else if (field == "splinePoints" && ImGui::TreeNode(T(row.key))) {
            for (usize i = 0; i < p.splinePoints.size(); ++i) {
                char index[16];
                std::snprintf(index, sizeof(index), "%zu", i + 1);
                ImGui::PushID(static_cast<i32>(i));
                // Each point its own track, named by the list's key.
                const auto scope = f.ScopeElement(static_cast<u32>(i));
                f.Vec3(row.key, p.splinePoints[i].initValue, 0.01f, index);
                ImGui::PopID();
            }
            ImGui::TreePop();
        } else if (field == "models" && ImGui::TreeNode(T(row.key))) {
            for (usize i = 0; i < p.models.size(); ++i) {
                char index[16];
                std::snprintf(index, sizeof(index), "%zu", i + 1);
                ImGui::PushID(static_cast<i32>(i));
                f.Text(index, p.models[i].path);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    } else if constexpr (std::is_same_v<Payload, wem::Sc2RibbonEmitterPayload>) {
        for (usize i = 0; i < p.splinePoints.size(); ++i) {
            char title[32];
            std::snprintf(title, sizeof(title), "%zu", i + 1);
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::TreeNode(title)) {
                const auto scope = f.ScopeElement(static_cast<u32>(i));
                Sc2Rows(f, p.splinePoints[i], edit::Sc2SplinePointRows(), &p.overlay, model, nullptr);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }
}

/// One row of a StarCraft II form, with its wave chip when a wave drives it.
template <class Payload>
void Sc2Row(Fields& f, Payload& p, std::span<const edit::Sc2FormRow<Payload>> rows,
            const edit::Sc2FormRow<Payload>& row, wem::Sc2Property<f32>* phase, const wem::Model& model,
            bool neverRead) {
    namespace e = edit;
    using K = e::Sc2RowKind;
    const wem::Sc2Variation* replacing = nullptr;
    switch (row.kind) {
    case K::Retired:
        return;
    case K::Wave:
        // Drawn beside the row it drives; the colour wave stands alone.
        if (!row.drives)
            if (auto* wave = e::Sc2Field<wem::Sc2Variation>(p, row.field))
                f.Variation(row.key, *wave);
        break;
    case K::Material:
        if (auto* slot = e::Sc2Field<u32>(p, row.field))
            f.Material(row.key, *slot, true);
        break;
    case K::Mid:
        if (auto* t = e::Sc2Field<f32>(p, row.field))
            f.Mid(row.key, row.lane, *t);
        break;
    case K::Hold: {
        const f32* mid = row.drives ? e::Sc2Field<f32>(p, row.drives) : nullptr;
        auto* hold = e::Sc2Field<f32>(p, row.field);
        if (hold && !(mid && e::MidIsOff(*mid)))
            f.Float(row.key, *hold, 0.005f, 0.0f, 1.0f);
        break;
    }
    case K::Bits:
        if (auto* mask = e::Sc2Field<u16>(p, row.field)) {
            f.Mask16(row.key, *mask);
        } else if (auto* word = e::Sc2Field<u32>(p, row.field)) {
            // What the runtime never reads (§17): a system's CollideEmit,
            // InheritEmitParams and UseVertexAlpha; a spline ribbon's World
            // Space and Pre-pump.
            bool spline = false;
            if constexpr (std::is_same_v<Payload, wem::Sc2RibbonEmitterPayload>)
                spline = !p.splinePoints.empty();
            const std::string_view field = row.field;
            if (field == "additionalFlags")
                f.Bits(row.key, *word, kExtraBits, spline ? 0x8u : 0u);
            else if (field == "rotationFlags")
                f.Bits(row.key, *word, kRotationBits);
            else if constexpr (std::is_same_v<Payload, wem::Sc2RibbonEmitterPayload>)
                f.Bits(row.key, *word, kRibbonBits, spline ? 0x800u : 0u);
            else if constexpr (std::is_same_v<Payload, wem::Sc2ParticleEmitterPayload>)
                // A point, plane or mesh reads no inner shape: its cutout bit
                // is a dead shell (D§3.3).
                // Use Model with no model divides by zero in the game (D§7.2).
                f.Bits(row.key, *word, kParticleBits, 0x8u | 0x20u | 0x200000u,
                       edit::Sc2ShapeReadsInner(p.emitterShape) ? 0u : edit::kSc2ShapeCutout, "edit.field.dead_shell",
                       p.models.empty() ? edit::kSc2ModelParticles : 0u, "effects.models.none");
        }
        break;
    case K::Link:
        if (auto* link = e::Sc2Field<u32>(p, row.field))
            f.NodeLink(row.key, *link, Sc2LinkKind(row.field));
        break;
    case K::List:
        Sc2ListRow(f, p, row, model);
        break;
    case K::Forces:
        // Both words in one grid, drawn at the Local one's row.
        if constexpr (!std::is_same_v<Payload, wem::Sc2RibbonSplinePoint>)
            if (std::string_view(row.field) == "localForces")
                f.Sc2Forces();
        break;
    case K::Derived:
        // The export derives them (L6, and a spline's norms from its tangents):
        // shown, never edited, with what the export will write where the
        // document holds another.
        if constexpr (std::is_same_v<Payload, wem::Sc2RibbonSplinePoint>) {
            if (const f32* stored = e::Sc2Field<f32>(p, row.field)) {
                const wem::Sc2SplineNorms norms = wem::Sc2SplineNormFactors(p);
                const f32 written =
                    std::string_view(row.field) == "emissionVectorNormFactor" ? norms.emissionVector : norms.velocity;
                ImGui::LabelText(T(row.key), "%.4g", static_cast<double>(*stored));
                if (std::abs(*stored - written) > written * 1e-3f) {
                    char text[128];
                    std::snprintf(text, sizeof(text), T("edit.field.derived_differs.value"),
                                  static_cast<double>(written));
                    ImGui::TextDisabled("%s", text);
                }
            }
        } else if (const u16* stored = e::Sc2Field<u16>(p, row.field)) {
            const u16 written = std::string_view(row.field) == "localForcesFallback"
                                    ? static_cast<u16>(p.localForces & FieldChannels(model))
                                    : p.worldForces;
            ImGui::LabelText(T(row.key), "%04X", *stored);
            if (written != *stored) {
                char text[128];
                std::snprintf(text, sizeof(text), T("edit.field.derived_differs"), written);
                ImGui::TextDisabled("%s", text);
            }
        }
        break;
    case K::Field:
        // A spline point's yaw or pitch greys while its wave replaces it.
        if constexpr (std::is_same_v<Payload, wem::Sc2RibbonSplinePoint>) {
            for (const auto& wave : rows)
                if (wave.kind == K::Wave && wave.drives && std::string_view(wave.drives) == row.field &&
                    (std::string_view(row.field) == "yaw" || std::string_view(row.field) == "pitch"))
                    if (const auto* w = e::Sc2Field<wem::Sc2Variation>(p, wave.field);
                        w && w->type != wem::Sc2WaveCurve::None)
                        replacing = w;
        }
        if (replacing)
            ImGui::BeginDisabled();
        Sc2FieldRow(f, p, row);
        if (replacing) {
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("edit.wave.replaces"));
        }
        for (const auto& wave : rows)
            if (wave.kind == K::Wave && wave.drives && std::string_view(wave.drives) == row.field)
                if (auto* w = e::Sc2Field<wem::Sc2Variation>(p, wave.field))
                    f.WaveChip(wave.key, *w, phase);
        break;
    }
    if (neverRead)
        ImGui::TextDisabled("%s", T("edit.field.never_read"));
}

/// A StarCraft II payload drawn from its rows (`edit::Sc2*Rows`, §17): the
/// rollouts in the Art Tools' order, each row where the payload's choices make
/// it mean something, a group's heading over its rows, and what the runtime
/// never reads -- by the table, or by @p unread for this payload -- under
/// *Advanced* alone. @p afterEmission draws what follows the Emission rollout.
template <class Payload>
void Sc2Rows(Fields& f, Payload& p, std::span<const edit::Sc2FormRow<Payload>> rows, wem::Sc2Property<f32>* phase,
             const wem::Model& model, bool (*unread)(std::string_view), void (Fields::*afterEmission)()) {
    namespace e = edit;
    const auto rolloutOf = [&](const e::Sc2FormRow<Payload>& row) {
        const bool never = row.neverRead || (unread && unread(row.field));
        return never ? e::Sc2Rollout::Advanced : row.rollout;
    };
    for (u32 r = 0; r < static_cast<u32>(e::Sc2Rollout::Count); ++r) {
        const auto rollout = static_cast<e::Sc2Rollout>(r);
        if (rollout == e::Sc2Rollout::Advanced && !f.ShowingAdvanced())
            continue;
        std::vector<const e::Sc2FormRow<Payload>*> shown;
        for (const auto& row : rows)
            if (rolloutOf(row) == rollout && row.kind != e::Sc2RowKind::Retired &&
                !(row.kind == e::Sc2RowKind::Wave && row.drives) && e::Sc2RowShown(row, p))
                shown.push_back(&row);
        if (rollout == e::Sc2Rollout::PerElement && afterEmission)
            (f.*afterEmission)();
        if (shown.empty())
            continue;
        const bool header = rollout == e::Sc2Rollout::Header;
        if (!header && !f.Begin(e::Sc2RolloutKey(rollout), rollout == e::Sc2Rollout::Emission))
            continue;
        // Each group an ID scope of its own: Size, Colour and Rotation each
        // have a Smoothing and a Randomise row.
        const char* group = nullptr;
        for (const auto* row : shown) {
            if (row->group && (!group || std::string_view(group) != row->group)) {
                if (group)
                    ImGui::PopID();
                ImGui::SeparatorText(T(row->group));
                group = row->group;
                ImGui::PushID(group);
            }
            Sc2Row(f, p, rows, *row, phase, model, row->neverRead || (unread && unread(row->field)));
        }
        if (group)
            ImGui::PopID();
        if (!header)
            f.End();
    }
}

bool NoneUnread(std::string_view) {
    return false;
}

/// A StarCraft II form's label column: its name, the curve button, and the
/// `~` chip of a wave beside many of its rows.
void PushSc2LabelWidth() {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushItemWidth(-(kFieldLabelWidth + ImGui::CalcTextSize("~").x + style.FramePadding.x * 2.0f +
                           style.ItemSpacing.x));
}

void Sc2ParticleForm(Fields& f, wem::Sc2ParticleEmitterPayload& pe, const wem::Model& model) {
    if (pe.isCopy()) {
        // A `PARC`: another emission point of the source system. It reads its
        // own rate and squirt and nothing else, so nothing else is offered.
        const wem::NodeTree& tree = f.Tree();
        ImGui::LabelText(T("edit.field.copy_of"), "%s",
                         pe.copyOf < tree.size() ? NodeInspector::NodeLabel(tree, pe.copyOf).c_str()
                                                 : T("edit.panel.none"));
        f.Prop("edit.field.emission_rate", pe.emissionRate, 0.1f);
        f.Prop("edit.field.squirt_amount", pe.squirtAmount);
        ui::WrappedText(T("edit.panel.copy_note"));
        return;
    }
    f.Advanced();
    PushSc2LabelWidth();
    Sc2Rows(f, pe, edit::Sc2ParticleRows(), &pe.phaseShift, model, NoneUnread, &Fields::EmissionPoints);
    ImGui::PopItemWidth();
}

void Sc2RibbonForm(Fields& f, wem::Sc2RibbonEmitterPayload& ribbon, const wem::Model& model) {
    f.Advanced();
    // A spline ribbon never reads its twist, drag or Active (§13.4); its end
    // follows Emission, as the Art Tools' end point object does the ribbon.
    const bool spline = !ribbon.splinePoints.empty();
    PushSc2LabelWidth();
    Sc2Rows(f, ribbon, edit::Sc2RibbonRows(), &ribbon.overlay, model, spline ? edit::Sc2SplineUnread : NoneUnread,
            spline ? &Fields::SplineEnd : nullptr);
    ImGui::PopItemWidth();
}

/// `FOR_` laid out as the Art Tools' SC2Force (Node_SC2Force.html): its type,
/// shape and sizes, its push, its channels. Each number is the game's, Max's
/// x 0.01; a height and a length show whole, as Max's spinners do, though the
/// record keeps half of each (`ExportForceField`). Rows a shape reads none of
/// are greyed, as Max's are.
void ForceFieldForm(Fields& f, wem::ForceFieldPayload& field) {
    using V = wem::ForceVolume;
    f.Enum("physics.menu.force_kind", field.kind, kForceKindKeys);
    f.ForceShape("physics.force.volume", field);
    const bool box = field.volume == V::Box;
    {
        // A size's keys are Simulate's strip's (`NodeTracks`).
        const auto keyed = f.ScopeWave("physics.list.forces");
        f.ForceSize("physics.force.width", box ? "physics.force.width" : "physics.force.radius", field.width, 1.0f,
                    true);
        // A cone keeps its half angle's cosine where the others keep a height.
        if (field.volume == V::Cone)
            f.CosineAngle("physics.force.height", field.height, "physics.force.angle");
        else
            f.ForceSize("physics.force.height", "physics.force.height", field.height, 2.0f,
                        box || field.volume == V::Cylinder);
        f.ForceSize("physics.force.length", "physics.force.length", field.length, 2.0f, box);
    }
    f.Check("physics.force.unbounded", field.unbounded);
    ImGui::SeparatorText(T("physics.force.group"));
    {
        const auto keyed = f.ScopeWave("physics.list.forces");
        f.Float("physics.force.strength", field.strength, 0.01f, 0.0f, 0.0f, "%.4g");
    }
    f.Check("physics.force.falloff", field.falloff);
    f.Check("physics.force.height_gradient", field.heightGradient);
    f.Check("physics.force.affects_particles", field.affectsParticles);
    f.Check("physics.force.affects_bodies", field.affectsBodies);
    f.ForceChannels(field.channels);
}

/// `WRP_`: a twirl, the one kind the game draws.
void VertexWarpForm(Fields& f, wem::VertexWarpPayload& warp) {
    f.Float("physics.force.radius", warp.radius, 0.01f, 0.0f, 1.0e9f, "%.4g");
    f.Float("physics.force.height", warp.height, 0.01f, 0.0f, 1.0e9f, "%.4g");
    f.Float("physics.force.strength", warp.strength, 0.01f, 0.0f, 0.0f, "%.4g");
    f.Float("edit.field.warp_angular", warp.angular, 0.005f, 0.0f, 1.0f);
    f.Float("edit.field.warp_axial", warp.axial, 0.005f, 0.0f, 1.0f);
    f.Float("edit.field.warp_radial", warp.radial, 0.005f, 0.0f, 1.0f);
}

} // namespace

// ============================================================================
// The dispatch
// ============================================================================

void NodeInspector::BuildPayload(edit::EditSession& session, wem::NodeTree& tree, u32 node) {
    wem::Node& self = tree.nodes[node];

    // `kind` and the payload alternative are redundant by design and a file is
    // allowed to disagree about them — it is a validation rule, not a parse
    // error. Reading the wrong alternative out of the variant is not.
    if (!self.payloadMatchesKind()) {
        ui::WrappedText(T("edit.panel.payload_mismatch"));
        return;
    }

    spread_.Open(tree, node, edit::NodesLike(session, node));
    Fields f(*this, session, tree, node);
    ImGui::PushItemWidth(-kFieldLabelWidth);
    // Warcraft III 3.0's own terms are offered only where such a file is written.
    const std::vector<wem::ProfileId>& carried = session.Document().profiles;
    const bool warcraft = std::any_of(carried.begin(), carried.end(), wem::IsWc3);
    const bool starcraft = wem::IsStarCraft(session.DrawnProfile());
    // The spline ribbons that end here: the Art Tools' end point object holds
    // the velocity a ribbon arrives with, so its form edits that ribbon's.
    std::vector<u32> endOf;
    for (u32 r = 0; starcraft && !spread_.Several() && r < tree.size(); ++r) {
        const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&tree.nodes[r].payload);
        if (r != node && !tree.nodes[r].removed && ribbon && !ribbon->splinePoints.empty() &&
            ribbon->splinePoints.front().node == node)
            endOf.push_back(r);
    }
    for (const u32 r : endOf) {
        ImGui::PushID(static_cast<i32>(r));
        char line[192];
        std::snprintf(line, sizeof(line), T("edit.panel.spline_end_of"), NodeLabel(tree, r).c_str());
        ui::WrappedText(line);
        Fields(*this, session, tree, r).SplineEnd();
        ImGui::PopID();
    }
    switch (self.kind) {
    case wem::NodeKind::Bone:
        BoneForm(f, std::get<wem::BonePayload>(self.payload));
        break;
    case wem::NodeKind::Attachment:
        AttachmentForm(f, std::get<wem::AttachmentPayload>(self.payload), session.Document());
        if (starcraft)
            AttachmentVolumes(f, std::get<wem::AttachmentPayload>(self.payload));
        break;
    case wem::NodeKind::Light:
        LightForm(f, std::get<wem::LightPayload>(self.payload), warcraft, starcraft);
        if (starcraft)
            Sc2LightFields(f, std::get<wem::LightPayload>(self.payload));
        break;
    case wem::NodeKind::Camera:
        CameraForm(f, std::get<wem::CameraPayload>(self.payload), warcraft,
                   edit::CameraConventionOf(session.DrawnProfile()).aimsAtTarget, starcraft);
        if (starcraft)
            Sc2CameraFields(f, std::get<wem::CameraPayload>(self.payload));
        break;
    case wem::NodeKind::Projector:
        ProjectorForm(f, std::get<wem::ProjectorPayload>(self.payload));
        break;
    case wem::NodeKind::ParticleEmitter:
        f.Text("edit.panel.system", std::get<wem::ParticlePayload>(self.payload).system.path);
        break;
    case wem::NodeKind::RibbonEmitter:
        f.Text("edit.panel.system", std::get<wem::RibbonPayload>(self.payload).system.path);
        break;
    case wem::NodeKind::Event:
        EventForm(f, std::get<wem::EventPayload>(self.payload), warcraft, starcraft);
        break;
    case wem::NodeKind::CollisionShape:
        if (std::get<wem::CollisionPayload>(self.payload).shape.hitTest != wem::Sc2HitTest::None)
            HitTestForm(f, std::get<wem::CollisionPayload>(self.payload).shape);
        else
            CollisionForm(f, std::get<wem::CollisionPayload>(self.payload).shape);
        break;
    case wem::NodeKind::Wc3ParticleEmitter1:
        Wc3Particle1Form(f, std::get<wem::Wc3ParticleEmitter1Payload>(self.payload));
        break;
    case wem::NodeKind::Wc3ParticleEmitter2:
        Wc3Particle2Form(f, std::get<wem::Wc3ParticleEmitter2Payload>(self.payload));
        break;
    case wem::NodeKind::Wc3RibbonEmitter:
        Wc3RibbonForm(f, std::get<wem::Wc3RibbonEmitterPayload>(self.payload));
        break;
    case wem::NodeKind::Wc3CornEmitter:
        Wc3CornForm(f, std::get<wem::Wc3CornEmitterPayload>(self.payload));
        break;
    case wem::NodeKind::Sc2ParticleEmitter:
        Sc2ParticleForm(f, std::get<wem::Sc2ParticleEmitterPayload>(self.payload),
                        session.Document().models[session.ModelIndex()]);
        break;
    case wem::NodeKind::Sc2RibbonEmitter:
        Sc2RibbonForm(f, std::get<wem::Sc2RibbonEmitterPayload>(self.payload),
                      session.Document().models[session.ModelIndex()]);
        break;
    case wem::NodeKind::Wc3FaceFx:
        FaceFxForm(f, std::get<wem::Wc3FaceFxPayload>(self.payload));
        break;
    case wem::NodeKind::ForceField:
        ForceFieldForm(f, std::get<wem::ForceFieldPayload>(self.payload));
        break;
    case wem::NodeKind::VertexWarp:
        VertexWarpForm(f, std::get<wem::VertexWarpPayload>(self.payload));
        break;
    default:
        if (endOf.empty())
            ui::WrappedText(T("edit.panel.no_properties"));
        break;
    }
    // What StarCraft II hangs on any node, and on a bone its shadow box.
    if (starcraft) {
        f.Billboards();
        if (self.kind == wem::NodeKind::Bone || self.kind == wem::NodeKind::Helper)
            f.ShadowBox();
    }
    ImGui::PopItemWidth();
    if (const u32 bone = std::exchange(emissionPoint_, wem::kInvalidNode); bone < tree.size())
        if (edit::NodeAddEdit add = edit::AddEmissionPoint(tree, node, bone); !add.empty())
            session.Commit(std::move(add));
}

} // namespace whiteout::flakes
