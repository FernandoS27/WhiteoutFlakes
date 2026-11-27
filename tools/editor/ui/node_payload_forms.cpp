// ============================================================================
// The inspector's per-kind payload forms (EDIT_MODE_DESIGN.md §11.4).
//
// Split from node_panel.cpp because five of the fourteen kinds are whole
// particle systems (WEM §10.9) and their forms are most of the panel's code.
// Every field writes straight into the node's payload — the one thing on a node
// that cannot move it, so there is no chain to carry and nothing to conform —
// and journals by §11.2's rule: a drag once per gesture, a click once per click.
// ============================================================================

#include "ui/node_panel.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/anim_channels.h"
#include "edit/anim_curves.h"
#include "edit/anim_edits.h"
#include "edit/corn_guide.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/effect_edits.h"
#include "edit/effect_gizmo_math.h"
#include "edit/event_objects.h"
#include "edit/facefx_edit.h"
#include "edit/node_create.h"
#include "edit/node_shapes.h"
#include "edit/physics_forces.h"
#include "edit/sc2_effect_fields.h"
#include "edit/sc2_events.h"
#include "export/texture_io.h"
#include "imgui_palette.h"
#include "io/facefx_actor.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "io/progress.h"
#include "io/sc2/sc2_event_data.h"
#include "localization.h"
#include "session/storage_session.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"
#include "texture_thumbnail_cache.h"
#include "ui/curve_editor.h"
#include "ui/effect_wave_popover.h"
#include "ui/file_dialogs.h"
#include "ui/force_channels.h"
#include "ui/node_overlay.h"
#include "ui/sc2_forces_form.h"
#include "ui/texture_view.h"
#include "ui/ui_context.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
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

const char* T(const char* key) {
    return i18n::tr(key);
}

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

/// One named bit of a StarCraft II flag word. The words keep the file's own
/// bits (`m3::ParticleFlag` and friends), so these are those enums' values.
struct BitName {
    u32 bit;
    const char* key;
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

/// The lists of one install, by the key of the install and game they were
/// read for; held weakly by the read, which may land after the panel is gone.
struct NodeInspector::Sc2Lists {
    std::string key;
    bool reading = false;
    std::shared_ptr<const io::Sc2EventLists> lists;
};

// ============================================================================
// Fields
// ============================================================================

/// The helpers every payload form is written in.
///
/// Two shapes, by §11.2:
///
/// - **Live** — a drag, a typed number, a colour. The widget edits a copy; the
///   gesture opens the frame the widget takes the mouse (or, for a change that
///   arrives with no activation at all — a colour picker's popup — the frame of
///   the first change, still before the write), the value is written every
///   frame it changes, and the gesture closes when the widget lets go.
/// - **Discrete** — a checkbox, a combo. One change, one entry, now.
class NodeInspector::Fields {
public:
    Fields(NodeInspector& panel, edit::EditSession& session, wem::NodeTree& tree, u32 node)
        : panel_(panel), session_(session), tree_(tree), node_(node) {}

    // ---- Sections ----

    /// A collapsing section, with an ID scope of its own so a field that
    /// appears in two sections ("Middle time" in Size and in Colour) is two
    /// widgets and not one. Pair a true return with `End()`.
    bool Begin(const char* key, bool open = false) {
        if (const std::string& shot = panel_.shotRollout_; !shot.empty()) {
            const std::string_view name = key;
            ImGui::SetNextItemOpen(name.size() > shot.size() && name.ends_with(shot) &&
                                   name[name.size() - shot.size() - 1] == '.');
        }
        if (!ImGui::CollapsingHeader(T(key), open ? ImGuiTreeNodeFlags_DefaultOpen : 0))
            return false;
        ImGui::PushID(key);
        return true;
    }
    void End() {
        ImGui::PopID();
    }

    // ---- Live ----

    void Float(const char* key, f32& value, f32 speed, f32 lo = 0.0f, f32 hi = 0.0f,
               const char* format = "%.3f") {
        Live(key, value, [&](f32& v) {
            return ImGui::DragFloat(T(key), &v, speed, lo, hi, format,
                                    lo < hi ? ImGuiSliderFlags_AlwaysClamp : 0);
        });
    }
    /// A non-negative float: a rate, a size, a lifespan.
    void Positive(const char* key, f32& value, f32 speed) {
        Float(key, value, speed, 0.0f, FLT_MAX);
    }
    /// Radians in the payload, degrees on the screen.
    void Angle(const char* key, f32& radians) {
        Live(key, radians, [&](f32& v) {
            f32 degrees = v * kRadToDeg;
            if (!ImGui::DragFloat(T(key), &degrees, 0.5f, 0.0f, 0.0f, "%.2f\xC2\xB0"))
                return false;
            v = degrees * kDegToRad;
            return true;
        });
    }
    /// An angle the payload keeps as its cosine (a force cone's half angle):
    /// degrees on the screen, 0 to 180. @p label, where it is not @p key.
    void CosineAngle(const char* key, f32& cosine, const char* label = nullptr) {
        Live(key, cosine, [&](f32& v) {
            f32 degrees = std::acos(std::clamp(v, -1.0f, 1.0f)) * kRadToDeg;
            if (!ImGui::DragFloat(T(label ? label : key), &degrees, 0.5f, 0.0f, 180.0f, "%.2f\xC2\xB0",
                                  ImGuiSliderFlags_AlwaysClamp))
                return false;
            v = std::cos(degrees * kDegToRad);
            return true;
        });
    }
    void Vec2(const char* key, Vector2f& value, f32 speed) {
        Live(key, value, [&](Vector2f& v) {
            return ImGui::DragFloat2(T(key), v.data.data(), speed, 0.0f, 0.0f, "%.3f");
        });
    }
    void Vec3(const char* key, Vector3f& value, f32 speed) {
        Live(key, value, [&](Vector3f& v) {
            return ImGui::DragFloat3(T(key), v.data.data(), speed, 0.0f, 0.0f, "%.3f");
        });
    }
    /// A MODEL-space point, shown and typed as an offset from the node — the
    /// frame every other value on the form is in.
    void Offset(const char* key, Vector3f& point, f32 speed) {
        const Vector3f origin = tree_.worldBind(node_).translation;
        Live(key, point, [&](Vector3f& v) {
            Vector3f offset = v - origin;
            if (!ImGui::DragFloat3(T(key), offset.data.data(), speed, 0.0f, 0.0f, "%.3f"))
                return false;
            v = origin + offset;
            return true;
        });
    }
    void Color3(const char* key, Vector3f& rgb) {
        Live(key, rgb, [&](Vector3f& v) { return ImGui::ColorEdit3(T(key), v.data.data()); });
    }
    void Color4(const char* key, Vector4f& rgba) {
        Live(key, rgba, [&](Vector4f& v) {
            return ImGui::ColorEdit4(T(key), v.data.data(), ImGuiColorEditFlags_AlphaBar);
        });
    }
    void UInt(const char* key, u32& value, u32 lo = 0, u32 hi = 0xFFFFFFFFu, f32 speed = 0.2f) {
        Live(key, value, [&](u32& v) {
            return ImGui::DragScalar(T(key), ImGuiDataType_U32, &v, speed, &lo, &hi, "%u",
                                     ImGuiSliderFlags_AlwaysClamp);
        });
    }
    void U16(const char* key, u16& value) {
        const u16 lo = 0, hi = 0xFFFF;
        Live(key, value, [&](u16& v) {
            return ImGui::DragScalar(T(key), ImGuiDataType_U16, &v, 0.2f, &lo, &hi, "%u",
                                     ImGuiSliderFlags_AlwaysClamp);
        });
    }
    void U8(const char* key, u8& value) {
        const u8 lo = 0, hi = 255;
        Live(key, value, [&](u8& v) {
            return ImGui::DragScalar(T(key), ImGuiDataType_U8, &v, 0.5f, &lo, &hi, "%u",
                                     ImGuiSliderFlags_AlwaysClamp);
        });
    }
    void Int(const char* key, i32& value) {
        Live(key, value, [&](i32& v) { return ImGui::DragInt(T(key), &v, 0.2f); });
    }
    /// A force-channel mask: sixteen channels, so it reads as hex.
    void Mask16(const char* key, u16& value) {
        Live(key, value, [&](u16& v) {
            return ImGui::InputScalar(T(key), ImGuiDataType_U16, &v, nullptr, nullptr, "%04X",
                                      ImGuiInputTextFlags_CharsHexadecimal);
        });
    }
    /// A `u32` id the file keeps -1 in for "none", shown signed so it reads so.
    void Id(const char* key, u32& value) {
        Live(key, value, [&](u32& v) {
            i32 shown = static_cast<i32>(v);
            if (!ImGui::InputInt(T(key), &shown))
                return false;
            v = static_cast<u32>(shown);
            return true;
        });
    }
    void Text(const char* key, std::string& text) {
        Live(key, text, [&](std::string& v) { return ImGui::InputText(T(key), &v); });
    }
    /// A `PRE2` flipbook run — first cell, last cell, repeats — on one row.
    void Interval(const char* key, wem::Wc3ParticleInterval& value) {
        Live(key, value, [&](wem::Wc3ParticleInterval& v) {
            u32 cells[3] = {v.start, v.end, v.repeat};
            const u32 lo = 0, hi = 0xFFFFu;
            if (!ImGui::DragScalarN(T(key), ImGuiDataType_U32, cells, 3, 0.1f, &lo, &hi, "%u",
                                    ImGuiSliderFlags_AlwaysClamp))
                return false;
            v = {cells[0], cells[1], cells[2]};
            return true;
        });
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.interval.tip"));
    }

    // ---- StarCraft II's animatable properties: the rest value, `initValue` ----
    //
    // `nullValue` sits behind Advanced. It is live — the engine counts an
    // emitter whose rate and squirt rest at theirs as done emitting — but every
    // shipped emitter rests it at zero, and a second number beside every field
    // would double the form to show a value nobody sets.

    // ---- StarCraft II's setup records (EDIT_MODE_SC2_PROFILE_PLAN.md S7.1) ----

    /// A record's animatable value at rest. Its keys, where the file has
    /// them, ride the record whole.
    void Rest(const char* key, wem::native::M3AnimRef<f32>& ref, f32 speed = 0.01f) {
        Float(key, ref.initValue, speed);
    }
    void RestAngle(const char* key, wem::native::M3AnimRef<f32>& ref) {
        Angle(key, ref.initValue);
    }
    void RestColor(const char* key, wem::native::M3AnimRef<Vector3f>& ref) {
        Color3(key, ref.initValue);
    }
    /// A pre-rotation, shown and typed as Euler angles.
    void Rotation(const char* key, Quaternion& q) {
        Live(key, q, [&](Quaternion& v) {
            Vector3f degrees = edit::EulerOf(v) * kRadToDeg;
            if (!ImGui::DragFloat3(T(key), degrees.data.data(), 0.5f, 0.0f, 0.0f, "%.1f\xC2\xB0"))
                return false;
            v = edit::QuatOfEuler(degrees * kDegToRad);
            return true;
        });
    }
    /// One whole-node change as one entry: a record added or removed, or the
    /// first billboard's type, which the node's flags follow.
    template <class Change>
    void Commit(const char* id, Change&& change) {
        ImGui::PushID(id);
        edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
        change(tree_.nodes[node_]);
        session_.Commit(edit::MakePropsEdit(tree_, node_, std::move(before)));
        ImGui::PopID();
    }
    /// The node's billboards (`BBSC`): type, aim, and the two pre-rotations.
    void Billboards() {
        wem::Node& node = tree_.nodes[node_];
        if (!Begin("edit.section.billboard", !node.sc2Billboards.empty()))
            return;
        for (u32 i = 0; i < node.sc2Billboards.size(); ++i) {
            ImGui::PushID(static_cast<i32>(i));
            wem::Sc2Billboard& bb = node.sc2Billboards[i];
            i32 type = bb.type;
            if (ui::KeyCombo(T("edit.panel.billboard_type"), type, kBillboardTypeKeys))
                Commit("type", [&](wem::Node& n) {
                    n.sc2Billboards[i].type = static_cast<u8>(type);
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
    /// A bone's shadow box (`SHBX`): the volume the unit's shadow is cast
    /// from, its three sizes at rest.
    void ShadowBox() {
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

    /// The Advanced switch, at the head of a StarCraft II form. View state:
    /// it journals nothing.
    void Advanced() {
        ImGui::Checkbox(T("edit.field.advanced"), &panel_.showNulls_);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.advanced.tip"));
    }

    bool ShowingAdvanced() const {
        return panel_.showNulls_;
    }

    void Prop(const char* key, wem::Sc2Property<f32>& p, f32 speed = 0.01f) {
        Float(key, p.initValue, speed);
        Null(key, [&] { Float("edit.field.null", p.nullValue, speed); });
    }
    /// Radians in the record, degrees on the screen: a spread.
    void PropDegrees(const char* key, wem::Sc2Property<f32>& p) {
        Angle(key, p.initValue);
        Null(key, [&] { Angle("edit.field.null", p.nullValue); });
    }
    /// The `~` chip of a wave-capable row (§9.2), lit when its curve is not
    /// None; a click opens the pop-over: the curve, its amplitude and
    /// frequency, the period that gives, the plot, and the system's phase.
    void WaveChip(const char* key, wem::Sc2Variation& wave, wem::Sc2Property<f32>* phase) {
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
            if (phase)
                Prop("edit.field.phase_shift", *phase);
            ImGui::EndPopup();
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    void Prop(const char* key, wem::Sc2Property<u32>& p) {
        UInt(key, p.initValue);
        Null(key, [&] { UInt("edit.field.null", p.nullValue); });
    }
    /// A flag the record keys as one, a ribbon's Active: a checkbox, with
    /// its keyed chip.
    void PropFlag(const char* key, wem::Sc2Property<u32>& p) {
        CheckU32(key, p.initValue);
        ImGui::PushID(key);
        KeyedChip(key, p.initValue);
        ImGui::PopID();
        Null(key, [&] { CheckU32("edit.field.null", p.nullValue); });
    }
    void Prop(const char* key, wem::Sc2Property<Vector2f>& p, f32 speed = 0.01f) {
        Vec2(key, p.initValue, speed);
        Null(key, [&] { Vec2("edit.field.null", p.nullValue, speed); });
    }
    void Prop(const char* key, wem::Sc2Property<Vector3f>& p, f32 speed = 0.01f) {
        Vec3(key, p.initValue, speed);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.curve.tip"));
        Null(key, [&] { Vec3("edit.field.null", p.nullValue, speed); });
    }
    void PropColor(const char* key, wem::Sc2Property<Vector4f>& p) {
        Color4(key, p.initValue);
        Null(key, [&] { Color4("edit.field.null", p.nullValue); });
    }
    /// One per-particle variation channel: its curve, amplitude and frequency.
    void Variation(const char* key, wem::Sc2Variation& v) {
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

    // ---- Discrete ----

    void Check(const char* key, bool& value) {
        Discrete(key, value, [&](bool& v) { return ImGui::Checkbox(T(key), &v); });
    }
    /// A `u32` the file uses as an on/off switch.
    /// A StarCraft II lane's mid (§8.2): a toggle, and its time while it is on,
    /// which a drag keeps short of reading as off. @p lane names it in the
    /// session's memory of what Off took away. True while it is on.
    bool Mid(const char* key, u32 lane, f32& midTime) {
        ImGui::PushID(static_cast<i32>(lane));
        Discrete(key, midTime, [&](f32& v) {
            bool on = !edit::MidIsOff(v);
            // Colour and alpha each have one, side by side.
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
    /// One bit of a flag word, as a checkbox.
    template <class E>
    void FlagBit(const char* key, E& word, u32 bit) {
        Discrete(key, word, [&](E& v) {
            bool on = (static_cast<u32>(v) & bit) != 0;
            if (!ImGui::Checkbox(T(key), &on))
                return false;
            v = static_cast<E>(on ? (static_cast<u32>(v) | bit) : (static_cast<u32>(v) & ~bit));
            return true;
        });
    }
    void CheckU32(const char* key, u32& value) {
        Discrete(key, value, [&](u32& v) {
            bool on = v != 0;
            if (!ImGui::Checkbox(T(key), &on))
                return false;
            v = on ? 1u : 0u;
            return true;
        });
    }
    template <class E>
    void Enum(const char* key, E& value, std::span<const char* const> keys, i32 first = 0) {
        Discrete(key, value, [&](E& v) {
            i32 index = static_cast<i32>(v) - first;
            if (!ui::KeyCombo(T(key), index, keys))
                return false;
            v = static_cast<E>(index + first);
            return true;
        });
    }
    /// One of @p values, each named by the key at its place in @p keys: the
    /// enum's values a game can write, where it cannot write them all.
    template <class E>
    void EnumOf(const char* key, E& value, std::span<const E> values, std::span<const char* const> keys) {
        Discrete(key, value, [&](E& v) {
            i32 index = static_cast<i32>(std::find(values.begin(), values.end(), v) - values.begin());
            if (!ui::KeyCombo(T(key), index, keys))
                return false;
            v = values[static_cast<usize>(index)];
            return true;
        });
    }
    /// A flag word: a checkbox per named bit, then the word itself in hex, so a
    /// bit nobody has named is still reachable and still round-trips.
    /// A flag word's bits. Those in @p unread the runtime never reads: they
    /// show under Advanced alone, dimmed; those in @p noted too, with @p note
    /// for why (a shape that reads no inner shape).
    /// @p locked: bits that cannot be turned on now, @p lockNote says why.
    void Bits(const char* key, u32& word, std::span<const BitName> names, u32 unread = 0, u32 noted = 0,
              const char* note = nullptr, u32 locked = 0, const char* lockNote = nullptr) {
        ImGui::PushID(key);
        ImGui::SeparatorText(T(key));
        for (const BitName& name : names) {
            const bool never = (name.bit & (unread | noted)) != 0;
            if (never && !ShowingAdvanced())
                continue;
            if (never)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            const bool barred = (name.bit & locked) != 0 && (word & name.bit) == 0;
            ImGui::BeginDisabled(barred);
            Discrete(name.key, word, [&](u32& v) {
                bool on = (v & name.bit) != 0;
                if (!ImGui::Checkbox(T(name.key), &on))
                    return false;
                v = on ? (v | name.bit) : (v & ~name.bit);
                return true;
            });
            ImGui::EndDisabled();
            if (barred && lockNote && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", T(lockNote));
            if (never) {
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s", T((name.bit & noted) && note ? note : "edit.field.never_read"));
            }
        }
        Live("edit.field.flag_word", word, [&](u32& v) {
            return ImGui::InputScalar(T("edit.field.flag_word"), ImGuiDataType_U32, &v, nullptr,
                                      nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
        });
        ImGui::PopID();
    }
    /// A collider's kind, through `SetCollisionKind`, so a switch to a sphere
    /// lands it on the node.
    void CollisionKind(const char* key, wem::CollisionShapeDesc& shape) {
        Discrete(key, shape, [&](wem::CollisionShapeDesc& v) {
            i32 index = static_cast<i32>(v.kind);
            if (!ui::KeyCombo(T(key), index, kCollisionShapeKeys))
                return false;
            edit::SetCollisionKind(tree_, node_, v, static_cast<wem::CollisionShapeKind>(index));
            return true;
        });
    }
    /// A node flag that must not move the node (`SetNodePropsInPlace`).
    void NodeFlagInPlace(const char* key, wem::NodeFlags bit) {
        bool on = wem::hasFlag(tree_.nodes[node_].flags, bit);
        ImGui::PushID(key);
        if (ImGui::Checkbox(T(key), &on)) {
            edit::NodeProps props = edit::CaptureNodeProps(tree_, node_);
            const u32 flags = static_cast<u32>(props.flags);
            props.flags = static_cast<wem::NodeFlags>(on ? flags | static_cast<u32>(bit)
                                                         : flags & ~static_cast<u32>(bit));
            session_.Commit(edit::SetNodePropsInPlace(tree_, node_, std::move(props)));
        }
        ImGui::PopID();
    }
    /// A `Model::materialSlots` index. @p needed: a StarCraft II record, which
    /// draws nothing without one and which the export then leaves out.
    void Material(const char* key, u32& slot, bool needed = false) {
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
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", T("edit.field.material_none_note"));
            ImGui::PopTextWrapPos();
        }
    }
    /// A `Document::textures` index.
    void Texture(const char* key, u32& texture) {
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
            const std::string preview = v < textures.size() ? label(v) : std::string(T("edit.panel.none"));
            ImGui::SetNextItemWidth(ui::GoToFieldWidth());
            const bool open = ImGui::BeginCombo("##value", preview.c_str());
            if (open) {
                if (ImGui::Selectable(T("edit.panel.none"), v == wem::kInvalidIndex)) {
                    v = wem::kInvalidIndex;
                    changed = true;
                }
                for (u32 i = 0; i < textures.size(); ++i) {
                    ImGui::PushID(static_cast<i32>(i));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    ui::DrawThumbnail(ImGui::GetWindowDrawList(), panel_.Thumbnails(), panel_.thumbnailsFrame_,
                                      session_.Document(), i, panel_.ctx_.app.Playback().FocusActor(), at,
                                      ImVec2(at.x + thumb, at.y + thumb));
                    ImGui::SetCursorScreenPos(ImVec2(at.x + thumb + 6.0f, at.y));
                    if (ImGui::Selectable(label(i).c_str(), v == i, 0, ImVec2(0.0f, thumb))) {
                        v = i;
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ui::GoToThenLabel(panel_.ctx_, T(key), GoTo::Texture, v, v < textures.size());
            return changed;
        });
    }
    /// A node index. @p kind limits it to the kind the link has to point at
    /// (`EmitterLink`'s rule); `Count` takes any node.
    void NodeLink(const char* key, u32& target, wem::NodeKind kind) {
        Discrete(key, target, [&](u32& v) {
            bool changed = false;
            const std::string preview = v < tree_.size() ? NodeInspector::NodeLabel(tree_, v)
                                                         : std::string(T("edit.panel.none"));
            ImGui::SetNextItemWidth(ui::GoToFieldWidth());
            if (ImGui::BeginCombo("##value", preview.c_str())) {
                if (ImGui::Selectable(T("edit.panel.none"), v == wem::kInvalidNode)) {
                    v = wem::kInvalidNode;
                    changed = true;
                }
                for (u32 i = 0; i < tree_.size(); ++i) {
                    if (i == node_ || (kind != wem::NodeKind::Count && tree_.nodes[i].kind != kind))
                        continue;
                    ImGui::PushID(static_cast<i32>(i));
                    if (ImGui::Selectable(NodeInspector::NodeLabel(tree_, i).c_str(), v == i)) {
                        v = i;
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ui::GoToThenLabel(panel_.ctx_, T(key), GoTo::Node, v, v < tree_.size());
            return changed;
        });
    }

    /// A StarCraft II system's channels and the fields that push it
    /// (`ui::BuildSc2Forces`); Show in Physics picks the field there.
    void Sc2Forces() {
        // `--ui-shot` only: the rollout at the top, under Effects' aids too.
        if (panel_.shotRollout_ == "forcefield")
            ImGui::SetScrollHereY(0.0f);
        const u32 field = ui::BuildSc2Forces(session_, node_);
        if (field == ~0u)
            return;
        session_.Selection().Set(field);
        panel_.ctx_.app.Edit().SetWorkspace(Workspace::Physics);
    }

    /// A `PAR_`'s copies, each a go-to, and a bone picker that adds one on the
    /// bone picked. StarCraft II's only until a Heroes file shows one is read.
    void EmissionPoints() {
        if (session_.DrawnProfile() != wem::ProfileId::Sc2)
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
        if (ImGui::BeginCombo(T("edit.field.add_emission_point"), T("edit.field.pick_bone"))) {
            for (u32 i = 0; i < tree_.size(); ++i) {
                const wem::NodeKind kind = tree_.nodes[i].kind;
                if (tree_.nodes[i].removed || (kind != wem::NodeKind::Bone && kind != wem::NodeKind::Helper))
                    continue;
                ImGui::PushID(static_cast<i32>(i));
                if (ImGui::Selectable(NodeInspector::NodeLabel(tree_, i).c_str())) {
                    edit::NodeAddEdit add = edit::AddEmissionPoint(tree_, node_, i);
                    if (!add.empty())
                        session_.Commit(std::move(add));
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.add_emission_point.tip"));
        End();
    }

    /// A spline ribbon end's speed, as the Art Tools' Speed: its tangent's
    /// length, which they export as 0.01 x the speed. The direction stays; a
    /// tangent with none takes the rest velocity's, straight up. @p id names
    /// the record's field, so a key on it is found.
    void TangentSpeed(const char* id, const char* label, Vector3f& tangent) {
        Live(id, tangent, [&](Vector3f& v) {
            const f32 was = v.length();
            f32 speed = was;
            if (!ImGui::DragFloat(T(label), &speed, 0.005f, 0.0f, FLT_MAX, "%.3f", ImGuiSliderFlags_AlwaysClamp))
                return false;
            v = was > 1e-6f ? v * (speed / was) : Vector3f{0.0f, 0.0f, speed};
            return true;
        });
    }

    /// A force field's shape (`FOR_`), through `edit::SetForceVolume`: a change
    /// to or from a cone carries its height across as Max's spinner does.
    void ForceShape(const char* key, wem::ForceFieldPayload& field) {
        Discrete(key, field, [&](wem::ForceFieldPayload& v) {
            i32 index = static_cast<i32>(v.volume);
            if (!ui::KeyCombo(T(key), index, kForceVolumeKeys))
                return false;
            edit::SetForceVolume(v, static_cast<wem::ForceVolume>(index));
            return true;
        });
    }
    /// A force field's size as Max's spinner shows it: @p shown times the
    /// record's (a height and a length whole, of which the record keeps half),
    /// greyed where the shape reads none. @p id names the property's track.
    void ForceSize(const char* id, const char* label, f32& value, f32 shown, bool used) {
        ImGui::BeginDisabled(!used);
        Live(id, value, [&](f32& v) {
            f32 whole = v * shown;
            if (!ImGui::DragFloat(T(label), &whole, 0.005f, 0.0f, FLT_MAX, "%.4g", ImGuiSliderFlags_AlwaysClamp))
                return false;
            v = whole / shown;
            return true;
        });
        ImGui::EndDisabled();
    }
    /// A field's channels as the Art Tools' Force Field Selection: Local 1-16,
    /// the World channels, and a World profile that sets those. The word
    /// itself under Advanced, so a bit past World 8 still round-trips.
    void ForceChannels(u32& channels) {
        ImGui::SeparatorText(T("physics.inspector.channels"));
        Discrete("physics.inspector.channels", channels, [&](u32& v) {
            ui::ChannelGridLook look;
            const f32 cell = ImGui::CalcTextSize("16").x + ImGui::GetStyle().FramePadding.x * 4.0f;
            const f32 spacing = ImGui::GetStyle().ItemSpacing.x;
            look.localColumns = ImGui::GetContentRegionAvail().x >= 8.0f * cell + 7.0f * spacing ? 8 : 4;
            look.localKey = "effects.forces.local";
            look.worldKey = "effects.forces.world";
            bool changed = false;
            if (const i32 bit = ui::ChannelGrid(v, look); bit >= 0) {
                v ^= 1u << static_cast<u32>(bit);
                changed = true;
            }
            return ui::WorldProfileCombo(v) || changed;
        });
        if (ShowingAdvanced())
            Live("edit.field.flag_word", channels, [&](u32& v) {
                return ImGui::InputScalar(T("edit.field.flag_word"), ImGuiDataType_U32, &v, nullptr, nullptr, "%08X",
                                          ImGuiInputTextFlags_CharsHexadecimal);
            });
    }

    /// The end of a spline ribbon (§13): the node it bends to and the velocity
    /// it arrives with, which the Art Tools keep on their end point object.
    /// Drawn after the Emission rollout, and on the end point's own form.
    void SplineEnd() {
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
            Live(id, value.initValue, [&](f32& v) { return ImGui::DragFloat(T(label), &v, 0.5f, 0.0f, 0.0f, "%.2f"); });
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

    /// A file's path: typed, or browsed for on disk or in storage. A PopcornFX
    /// effect's, the model a `PREM` emits, or a FaceFX actor's.
    void Browsed(const char* key, std::string& path, NodeInspector::Browse kind) {
        Text(key, path);
        const char* refusal = panel_.DiskFolder().empty() ? "tex.pick.no_folder" : nullptr;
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
        }
        if (panel_.pickNotice_ && panel_.pickNode_ == node_)
            ImGui::TextWrapped("%s", T(panel_.pickNotice_));
    }

    /// What the game will do with the actor at @p path: nothing where the file
    /// does not open or one of its bones is not a node here, by exact name
    /// (`ProcessFacialAnimation` binds all of them or none); a face off its
    /// bones where one hangs in another frame than the actor was fitted to.
    /// Then the button that fits the actor again, and what the file holds.
    void FaceStatus(std::string& path) {
        const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
        const auto warned = [&](const char* text) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        };
        // Only the first actor in the file is opened: say so on any other.
        for (u32 n = 0; n < node_; ++n) {
            if (tree_.nodes[n].kind != wem::NodeKind::Wc3FaceFx || tree_.nodes[n].removed)
                continue;
            char line[256];
            std::snprintf(line, sizeof(line), T("edit.facefx.not_first"),
                          NodeInspector::NodeLabel(tree_, n).c_str());
            warned(line);
            return;
        }
        if (path.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", T("edit.facefx.none"));
            ImGui::PopStyleColor();
            return;
        }
        NodeInspector::FaceActor& actor = panel_.ReadFaceActor(session_, path);
        if (!actor.bones) {
            warned(T("edit.facefx.unread"));
            return;
        }
        const io::FaceFxFit& fit = actor.fit;
        char line[512];
        if (fit.Fits()) {
            std::snprintf(line, sizeof(line), T("edit.facefx.binds"), static_cast<int>(fit.bones.size()));
            ImGui::TextWrapped("%s", line);
        } else {
            // A renamed bone is not found by its old name either.
            if (const u32 lost = fit.Missing() + fit.Renamed(); lost != 0) {
                std::snprintf(line, sizeof(line), T("edit.facefx.lacks"), static_cast<int>(lost),
                              static_cast<int>(fit.bones.size()));
                warned(line);
            }
            if (const u32 moved = fit.Reparented(); moved != 0) {
                std::snprintf(line, sizeof(line), T("edit.facefx.moved"), static_cast<int>(moved));
                warned(line);
            }
            if (const u32 rebound = fit.Rebound(); rebound != 0) {
                std::snprintf(line, sizeof(line), T("edit.facefx.rebound"), static_cast<int>(rebound));
                warned(line);
            }
            for (const io::FaceFxBoneFit& bone : fit.bones)
                FaceChange(bone);
            if (const u32 rough = fit.Inexact(); rough != 0) {
                std::snprintf(line, sizeof(line), T("edit.facefx.inexact"), static_cast<int>(rough));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", line);
                ImGui::PopStyleColor();
            }
        }
        // A shipped actor is left alone (Q3): what that means, said once.
        if (const u32 turning = fit.TurnsWithBones(); turning != 0) {
            std::snprintf(line, sizeof(line), T("edit.facefx.rebound_shipped"), static_cast<int>(turning));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", line);
            ImGui::PopStyleColor();
        }
        Regenerate(actor, path);
        Align(actor);
        FaceSummary(actor);
    }

    /// Orient the model's bones as an actor that is not its own rests on them
    /// (EDIT_MODE_BIND_ORIENTATION_PLAN.md P11): one undo step, and refused as
    /// a turn is (the user's Q4). An own actor is carried by its fit instead.
    void Align(NodeInspector::FaceActor& actor) {
        if (actor.own || !actor.archive)
            return;
        edit::FaceFxAlignment plan;
        edit::AlignToFaceFxActor(session_, *actor.archive, &plan, /*apply=*/false);
        const char* refusal = plan.refused ? plan.refused : plan.oriented == 0 ? "edit.facefx.align.none" : nullptr;
        ImGui::SameLine();
        ImGui::BeginDisabled(refusal != nullptr);
        const bool pressed = ImGui::Button(T("edit.facefx.align"));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T(refusal ? refusal : "edit.facefx.align.tip"));
        if (pressed && !refusal) {
            edit::FaceFxAlignment done;
            session_.Commit(edit::AlignToFaceFxActor(session_, *actor.archive, &done));
            char line[256];
            std::snprintf(line, sizeof(line), T("edit.facefx.align.done"), static_cast<int>(done.oriented),
                          static_cast<int>(done.skipped));
            actor.notice = line;
            actor.noticeFailed = false;
        }
    }

    /// One bone the fit changes, as a row: what the model did to it.
    void FaceChange(const io::FaceFxBoneFit& bone) {
        if (!bone.Changes())
            return;
        char line[512];
        if (bone.missing) {
            std::snprintf(line, sizeof(line), T("edit.facefx.row.missing"), bone.bone.c_str());
        } else if (bone.reparented) {
            const std::string from = bone.oldParent.empty() ? T("edit.facefx.root") : bone.oldParent;
            const std::string to = bone.newParent.empty() ? T("edit.facefx.root") : bone.newParent;
            std::snprintf(line, sizeof(line), T("edit.facefx.row.reparented"), bone.bone.c_str(), from.c_str(),
                          to.c_str());
        } else if (bone.rebound) {
            std::snprintf(line, sizeof(line), T("edit.facefx.row.rebound"), bone.bone.c_str());
        } else {
            std::snprintf(line, sizeof(line), T("edit.facefx.row.renamed"), bone.bone.c_str(),
                          bone.renamedTo.c_str());
        }
        const bool rough = (bone.reparented || bone.rebound) && !bone.exact;
        if (rough)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", line);
        if (rough) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s",
                                  T(bone.parentLost ? "edit.facefx.parent_lost.tip" : "edit.facefx.inexact.tip"));
        }
    }

    /// Fit the actor at @p path to the model as it stands, write it beside the
    /// model and name it here: one undo step for the name. The game's own file
    /// is never written over (`edit::RegeneratedActorPath`).
    void Regenerate(NodeInspector::FaceActor& actor, std::string& path) {
        const std::filesystem::path folder = panel_.DiskFolder();
        const char* refusal = actor.fit.Fits()    ? "edit.facefx.regenerate.fits"
                              : !actor.archive    ? "edit.facefx.regenerate.unread"
                              : folder.empty()    ? "edit.facefx.regenerate.no_folder"
                                                  : nullptr;
        const std::filesystem::path& model = panel_.ctx_.app.Documents().ActiveState().modelPath;
        const std::string stored =
            edit::RegeneratedActorPath(io::PathToUtf8(model.stem()), path, [&](const std::string& name) {
                std::error_code ec;
                return !folder.empty() && std::filesystem::exists(folder / io::FsPathFromUtf8(name), ec);
            });
        ImGui::BeginDisabled(refusal != nullptr);
        const bool pressed = ImGui::Button(T("edit.facefx.regenerate"));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
            char tip[768];
            if (refusal)
                std::snprintf(tip, sizeof(tip), "%s", T(refusal));
            else
                std::snprintf(tip, sizeof(tip), T("edit.facefx.regenerate.tip"), stored.c_str());
            ImGui::SetTooltip("%s", tip);
        }
        if (pressed && !refusal) {
            char line[512];
            const std::optional<edit::FaceFxRegenerated> made =
                edit::RegenerateFaceFxActor(session_, path, *actor.archive, actor.own);
            if (!made || !WriteFileCreatingDirs(folder / io::FsPathFromUtf8(stored), made->bytes)) {
                std::snprintf(line, sizeof(line), T("edit.facefx.regenerate.failed"), stored.c_str());
                actor.notice = line;
                actor.noticeFailed = true;
            } else {
                // The new file fits the model as it stands; the old one keeps
                // the rig it fitted, for an undo back to it.
                edit::NoteFaceFxRig(session_, stored);
                std::snprintf(line, sizeof(line), T("edit.facefx.regenerated"), stored.c_str(),
                              static_cast<int>(made->fit.Missing()), static_cast<int>(made->fit.Renamed()),
                              static_cast<int>(made->fit.Reparented()));
                std::string notice = line;
                // The repoint and the frames the new file fits at, one step:
                // an undo is the old actor at the frames it fitted.
                session_.BeginGroup(T("edit.facefx.regenerate"));
                Discrete("##regenerated", path, [&](std::string& v) {
                    v = stored;
                    return v != path;
                });
                session_.Commit(edit::ResetFaceFxFit(tree_));
                session_.EndGroup();
                ++panel_.faceActorSerial_;
                // Read again, and the notice kept across the re-read.
                NodeInspector::FaceActor& again = panel_.ReadFaceActor(session_, path);
                again.notice = std::move(notice);
                again.noticeFailed = false;
                return;
            }
        }
        if (!actor.notice.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  actor.noticeFailed ? ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram))
                                                     : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", actor.notice.c_str());
            ImGui::PopStyleColor();
        }
    }

    /// What the actor file holds: its name, the file that opened, its bones,
    /// face graph, animations and phoneme map.
    void FaceSummary(const NodeInspector::FaceActor& actor) {
        if (!Begin("edit.facefx.section", true))
            return;
        char value[512];
        ImGui::LabelText(T("edit.facefx.name"), "%s", actor.name.c_str());
        // The file's own name in the row; where it was found, and the SDK that
        // wrote it, on hover.
        const usize slash = actor.opened.find_last_of("/\\");
        const std::string leaf = slash == std::string::npos ? actor.opened : actor.opened.substr(slash + 1);
        ImGui::LabelText(T("edit.facefx.file"), "%s", leaf.c_str());
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            if (actor.archive)
                std::snprintf(value, sizeof(value), T("edit.facefx.file_value"), actor.opened.c_str(),
                              static_cast<int>(actor.archive->header.sdk),
                              static_cast<int>(actor.archive->header.format));
            else
                std::snprintf(value, sizeof(value), "%s", actor.opened.c_str());
            ImGui::SetTooltip("%s", value);
        }
        if (actor.archive) {
            const io::FaceFxArchive& a = *actor.archive;
            const auto poses = std::count_if(a.graph.nodes.begin(), a.graph.nodes.end(),
                                             [](const io::FaceFxGraphNode& n) { return n.type == 4; });
            std::snprintf(value, sizeof(value), T("edit.facefx.graph_value"), static_cast<int>(a.graph.nodes.size()),
                          static_cast<int>(poses));
            ImGui::LabelText(T("edit.facefx.graph"), "%s", value);
            std::string anims;
            const auto list = [&](const io::FaceFxAnimGroup& group) {
                for (const io::FaceFxAnim& anim : group.anims)
                    anims += (anims.empty() ? "" : ", ") + anim.name;
            };
            list(a.defaultGroup);
            for (const io::FaceFxAnimGroup& group : a.groups)
                list(group);
            if (anims.empty())
                anims = T("edit.panel.none");
            ImGui::LabelText(T("edit.facefx.anims"), "%s", anims.c_str());
            std::snprintf(value, sizeof(value), T("edit.facefx.phonemes_value"),
                          static_cast<int>(a.phonemes.map.size()), static_cast<int>(a.phonemes.targets.size()));
            ImGui::LabelText(T("edit.facefx.phonemes"), "%s", value);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            std::snprintf(value, sizeof(value), T("edit.facefx.partial"), actor.archiveError.c_str());
            ImGui::TextWrapped("%s", value);
            ImGui::PopStyleColor();
        }
        // Each bone and the model node the game moves with it.
        char header[128];
        std::snprintf(header, sizeof(header), T("edit.facefx.bone_list"), static_cast<int>(actor.bones->size()));
        if (ImGui::TreeNode("##facefx_bones", "%s", header)) {
            const ImVec4 warn = ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
            for (const io::FaceFxBoneFit& bone : actor.fit.bones) {
                const bool lost = bone.missing || bone.renamed;
                if (lost)
                    ImGui::PushStyleColor(ImGuiCol_Text, warn);
                if (bone.node != bone.bone)
                    ImGui::BulletText("%s \xE2\x86\x92 %s", bone.bone.c_str(), bone.node.c_str());
                else
                    ImGui::BulletText("%s", bone.bone.c_str());
                if (lost)
                    ImGui::PopStyleColor();
            }
            ImGui::TreePop();
        }
        End();
    }

    /// What a Warcraft III event object plays: a category, and which row of
    /// that category's game table — picked from the rows the mounted game holds,
    /// through a list that narrows as it is typed into, or typed outright for a
    /// code no table has. Each pick is one entry, name and payload together
    /// (`edit::WithEvent`).
    void Event(const wem::EventPayload& event) {
        ImGui::PushID("event");
        // By value: a pick replaces the payload these were read from.
        const wem::EventCategory category = event.category;
        const std::string code = event.code;
        const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
        const auto set = [&](wem::EventCategory to, std::string which) {
            panel_.CommitProps(session_, tree_, node_, edit::WithEvent(tree_, node_, to, std::move(which)));
        };

        static constexpr wem::EventCategory kOffered[] = {
            wem::EventCategory::Sound,      wem::EventCategory::Splat,     wem::EventCategory::Footprint,
            wem::EventCategory::UberSplat,  wem::EventCategory::SpawnModel, wem::EventCategory::MorphShow,
            wem::EventCategory::MorphHide,  wem::EventCategory::None,
        };
        if (ImGui::BeginCombo(T("edit.event.plays"), T(edit::EventCategoryKey(category)))) {
            for (const wem::EventCategory offered : kOffered) {
                const std::string tip = std::string(edit::EventCategoryKey(offered)) + ".tip";
                if (ImGui::Selectable(T(edit::EventCategoryKey(offered)), offered == category) && offered != category) {
                    // The code stays where the new category's table has it too:
                    // blood is a splat and a spawned model under one code.
                    const std::optional<io::EventTable> to = edit::EventTableOf(offered);
                    const bool kept = to ? edit::FindEventRow(edit::EventRows(*to), code) != nullptr
                                         : offered != wem::EventCategory::None &&
                                               !edit::EventTableOf(category).has_value();
                    set(offered, kept ? code : std::string());
                    panel_.eventPick_ = to.has_value() && !kept;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s", T(tip.c_str()));
            }
            ImGui::EndCombo();
        }

        const std::optional<io::EventTable> table = edit::EventTableOf(category);
        const std::vector<io::EventRow>* rows = table ? &edit::EventRows(*table) : nullptr;
        const io::EventRow* row = rows ? edit::FindEventRow(*rows, code) : nullptr;
        if (rows)
            EventPicker(PickerLook{}, *rows, row, category, code, set);

        if (category != wem::EventCategory::None) {
            // The code as it is written, for one no table lists.
            if (panel_.eventCodeNode_ != node_ || (!ImGui::IsAnyItemActive() && panel_.eventCode_ != code)) {
                panel_.eventCodeNode_ = node_;
                panel_.eventCode_ = code;
            }
            ImGui::InputText(T("edit.event.code"), &panel_.eventCode_);
            if (ImGui::IsItemDeactivatedAfterEdit() && panel_.eventCode_ != code)
                set(category, panel_.eventCode_);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T(table ? "edit.event.code.tip" : "edit.event.code.morph.tip"));
        }

        // What the pick comes to in the game.
        if (category == wem::EventCategory::None) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", T("edit.event.category.none.tip"));
            ImGui::PopStyleColor();
        } else if (rows && rows->empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", T("edit.event.no_tables"));
            ImGui::PopStyleColor();
        } else if (rows && !code.empty() && (!row || row->asset.empty())) {
            char line[256];
            std::snprintf(line, sizeof(line), T(row ? "edit.event.no_asset" : "edit.event.no_row"), code.c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
            ImGui::TextWrapped("%s", line);
            ImGui::PopStyleColor();
        } else if (row) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", row->asset.c_str());
            ImGui::PopStyleColor();
        }
        if (category != wem::EventCategory::None && !code.empty()) {
            char line[160];
            std::snprintf(line, sizeof(line), T("edit.event.written"),
                          wem::EventObjectName(tree_.nodes[node_]).c_str());
            ImGui::TextDisabled("%s", line);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("edit.event.written.tip"));
        }

        FiresIn();
        ImGui::PopID();
    }

    /// What a StarCraft II event object fires: one of the engine's events and
    /// the option string its keys pass with it, set as one entry
    /// (`edit::WithSc2Event`), as the Art Tools' `SC2Event` helper holds them.
    void Sc2Event(wem::EventPayload& event) {
        ImGui::PushID("sc2event");
        // By value: a pick replaces the payload these were read from.
        const std::string fired = event.sc2Event;
        const std::string option = event.sc2Option;
        const auto set = [&](std::string to, std::string withOption) {
            panel_.CommitProps(session_, tree_, node_,
                               edit::WithSc2Event(tree_, node_, std::move(to), std::move(withOption)));
        };
        const std::vector<std::string_view> offered = edit::Sc2OfferedEvents(session_.DrawnProfile());
        if (ImGui::BeginCombo(T("edit.sc2event.fires"), fired.empty() ? T("edit.sc2event.none") : fired.c_str(),
                              ImGuiComboFlags_HeightLarge)) {
            for (const std::string_view name : offered) {
                const std::string text(name);
                if (ImGui::Selectable(text.c_str(), text == fired) && text != fired) {
                    // An option says something to one kind of event alone: kept
                    // from a footprint to the other, a movie to a movie.
                    const char* was = edit::Sc2EventTipKey(fired);
                    const char* now = edit::Sc2EventTipKey(name);
                    const bool kept = was && now && std::strcmp(was, now) == 0;
                    set(text, kept ? option : std::string());
                    // What the game lists, offered straight away.
                    const edit::Sc2OptionKind kind = edit::Sc2OptionKindOf(name);
                    panel_.eventPick_ = !kept && (kind == edit::Sc2OptionKind::Sound ||
                                                  kind == edit::Sc2OptionKind::Light ||
                                                  kind == edit::Sc2OptionKind::Splat);
                }
                if (const char* tip = edit::Sc2EventTipKey(name); tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s", T(tip));
            }
            ImGui::EndCombo();
        }
        if (const char* tip = edit::Sc2EventTipKey(fired); tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T(tip));

        // The option as typed, over an example of how the game's files spell
        // it; while the fields below drag it, it follows them.
        const ImGuiID typing = ImGui::GetID(T("edit.sc2event.option"));
        if (panel_.eventCodeNode_ != node_ || (ImGui::GetActiveID() != typing && panel_.eventCode_ != option)) {
            panel_.eventCodeNode_ = node_;
            panel_.eventCode_ = option;
        }
        const std::string example(edit::Sc2EventOptionExample(fired));
        ImGui::InputTextWithHint(T("edit.sc2event.option"), example.c_str(), &panel_.eventCode_);
        if (ImGui::IsItemDeactivatedAfterEdit() && panel_.eventCode_ != option)
            set(fired, panel_.eventCode_);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.sc2event.option.tip"));
        Sc2Option(event, fired, option, set);

        const ImVec4 warn = ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram);
        const char* warning = nullptr;
        if (fired.empty() || std::find(offered.begin(), offered.end(), std::string_view(fired)) == offered.end())
            warning = fired.empty() ? "edit.sc2event.none.tip" : "edit.sc2event.unknown";
        else if (option.empty() && edit::Sc2OptionNeeded(fired))
            warning = fired == "Evt_Fade" ? "edit.sc2event.fade.empty" : "edit.sc2event.option.needed";
        if (warning) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(warn));
            ImGui::TextWrapped("%s", T(warning));
            ImGui::PopStyleColor();
        }
        // The bone the game finds it on.
        const std::string bone = wem::Sc2EventBoneName(tree_.nodes[node_].name, event);
        if (!fired.empty() && bone != tree_.nodes[node_].name) {
            char line[160];
            std::snprintf(line, sizeof(line), T("edit.event.written"), bone.c_str());
            ImGui::TextDisabled("%s", line);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("edit.sc2event.written.tip"));
        }
        FiresIn();
        ImGui::PopID();
    }

    /// What @p fired's option names, as fields of its own under the typed one:
    /// one of the game's sounds, lights or splats, a model of its storage, one
    /// of this model's cameras or videos, a fade or a fog spelled out. A pick is
    /// one entry (@p set); a drag is one gesture on the option (`Live`).
    template <class Set>
    void Sc2Option(wem::EventPayload& event, const std::string& fired, const std::string& option, Set&& set) {
        const auto pick = [&](std::string to) { set(fired, std::move(to)); };
        switch (edit::Sc2OptionKindOf(fired)) {
        case edit::Sc2OptionKind::Sound:
            Sc2ListPick(io::Sc2EventList::Sounds, "edit.sc2event.sound.pick", option, pick);
            break;
        case edit::Sc2OptionKind::Splat:
            Sc2ListPick(io::Sc2EventList::Splats, "edit.sc2event.splat.pick", option, pick);
            break;
        case edit::Sc2OptionKind::Light: {
            const edit::Sc2LightPick light = edit::ParseSc2Light(option);
            Sc2ListPick(io::Sc2EventList::Lights, "edit.sc2event.light.pick", light.id, [&](std::string id) {
                edit::Sc2LightPick next = light;
                next.id = std::move(id);
                pick(edit::FormatSc2Light(next));
            });
            if (light.id.empty())
                break;
            Live("blend", event.sc2Option, [&](std::string& v) {
                edit::Sc2LightPick now = edit::ParseSc2Light(v);
                i32 ms = static_cast<i32>(std::min<u32>(now.blendMs, 600000));
                if (!ImGui::DragInt(T("edit.sc2event.light.blend"), &ms, 10.0f, 0, 600000, "%d ms",
                                    ImGuiSliderFlags_AlwaysClamp))
                    return false;
                now.blendMs = static_cast<u32>(ms);
                v = edit::FormatSc2Light(now);
                return true;
            });
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", T("edit.sc2event.light.blend.tip"));
            break;
        }
        case edit::Sc2OptionKind::Model:
            if (ImGui::SmallButton(T("edit.field.effect.storage"))) {
                panel_.PickFromStorage(node_, NodeInspector::Browse::Model);
                panel_.pickNotice_ = "edit.sc2event.spawn.pick_storage";
            }
            if (panel_.pickArrived_ && panel_.pickNode_ == node_) {
                panel_.pickArrived_ = false;
                pick(edit::Sc2AssetPath(panel_.picked_));
            } else if (panel_.pickNotice_ && panel_.pickNode_ == node_) {
                ImGui::TextWrapped("%s", T(panel_.pickNotice_));
            }
            break;
        case edit::Sc2OptionKind::Camera:
            Sc2Rtt(event, option, pick);
            break;
        case edit::Sc2OptionKind::Video:
            Sc2Video(option, pick);
            break;
        case edit::Sc2OptionKind::Fade:
            Sc2Fade(event, option, pick);
            break;
        case edit::Sc2OptionKind::Fog:
            Sc2Fog(event, option, pick);
            break;
        case edit::Sc2OptionKind::Free:
            break;
        }
    }

    /// `Evt_RTT`: which of the model's cameras, and the channel it draws into.
    template <class Pick>
    void Sc2Rtt(wem::EventPayload& event, const std::string& option, Pick&& pick) {
        const edit::Sc2RttPick rtt = edit::ParseSc2Rtt(option);
        const std::vector<std::string> cameras = edit::Sc2ModelCameras(tree_);
        if (ImGui::BeginCombo(T("edit.sc2event.rtt.camera"),
                              rtt.camera.empty() ? T("edit.event.which.pick") : rtt.camera.c_str())) {
            for (const std::string& camera : cameras)
                if (ImGui::Selectable(camera.c_str(), camera == rtt.camera) && camera != rtt.camera) {
                    edit::Sc2RttPick next = rtt;
                    next.camera = camera;
                    pick(edit::FormatSc2Rtt(next));
                }
            ImGui::EndCombo();
        }
        if (!rtt.camera.empty())
            Live("channel", event.sc2Option, [&](std::string& v) {
                edit::Sc2RttPick now = edit::ParseSc2Rtt(v);
                i32 channel = static_cast<i32>(now.channel);
                if (!ImGui::SliderInt(T("edit.sc2event.rtt.channel"), &channel, 1,
                                      static_cast<i32>(edit::kSc2RttChannels), "%d", ImGuiSliderFlags_AlwaysClamp))
                    return false;
                now.channel = static_cast<u32>(channel);
                v = edit::FormatSc2Rtt(now);
                return true;
            });
        const char* note = cameras.empty() ? "edit.sc2event.rtt.none"
                           : !rtt.camera.empty() &&
                                   std::find(cameras.begin(), cameras.end(), rtt.camera) == cameras.end()
                               ? "edit.sc2event.rtt.missing"
                               : nullptr;
        if (note) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
            ImGui::TextWrapped("%s", T(note));
            ImGui::PopStyleColor();
        }
    }

    /// A movie event: one of the videos the model's layers play, or every one.
    template <class Pick>
    void Sc2Video(const std::string& option, Pick&& pick) {
        const std::vector<std::string> videos = edit::Sc2ModelVideos(session_.Document());
        if (ImGui::BeginCombo(T("edit.sc2event.movie.video"),
                              option.empty() ? T("edit.sc2event.movie.all") : option.c_str())) {
            if (ImGui::Selectable(T("edit.sc2event.movie.all"), option.empty()) && !option.empty())
                pick(std::string());
            for (const std::string& video : videos)
                if (ImGui::Selectable(video.c_str(), video == option) && video != option)
                    pick(video);
            ImGui::EndCombo();
        }
        const char* note = videos.empty() ? "edit.sc2event.movie.none"
                           : !option.empty() && std::find(videos.begin(), videos.end(), option) == videos.end()
                               ? "edit.sc2event.movie.missing"
                               : nullptr;
        if (note) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
            ImGui::TextWrapped("%s", T(note));
            ImGui::PopStyleColor();
        }
    }

    /// `Evt_Fade`, field by field: in or out, how long, to which colour, along
    /// which curve.
    template <class Pick>
    void Sc2Fade(wem::EventPayload& event, const std::string& option, Pick&& pick) {
        const edit::Sc2Fade fade = edit::ParseSc2Fade(option);
        for (const bool in : {true, false}) {
            if (!in)
                ImGui::SameLine();
            if (ImGui::RadioButton(T(in ? "edit.sc2event.fade.in" : "edit.sc2event.fade.out"), fade.in == in) &&
                (fade.in != in || option.empty())) {
                edit::Sc2Fade next = fade;
                next.in = in;
                pick(edit::FormatSc2Fade(next));
            }
        }
        Live("ms", event.sc2Option, [&](std::string& v) {
            edit::Sc2Fade now = edit::ParseSc2Fade(v);
            i32 ms = static_cast<i32>(std::min<u32>(now.ms, 600000));
            if (!ImGui::DragInt(T("edit.sc2event.fade.ms"), &ms, 10.0f, 0, 600000, "%d ms",
                                ImGuiSliderFlags_AlwaysClamp))
                return false;
            now.ms = static_cast<u32>(ms);
            v = edit::FormatSc2Fade(now);
            return true;
        });
        if (!fade.in)
            Live("colour", event.sc2Option, [&](std::string& v) {
                edit::Sc2Fade now = edit::ParseSc2Fade(v);
                f32 argb[4] = {static_cast<f32>((now.argb >> 16) & 0xFF) / 255.0f,
                               static_cast<f32>((now.argb >> 8) & 0xFF) / 255.0f,
                               static_cast<f32>(now.argb & 0xFF) / 255.0f,
                               static_cast<f32>(now.argb >> 24) / 255.0f};
                if (!ImGui::ColorEdit4(T("edit.sc2event.color"), argb, ImGuiColorEditFlags_AlphaBar))
                    return false;
                const auto byte = [](f32 c) { return static_cast<u32>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); };
                now.argb = byte(argb[3]) << 24 | byte(argb[0]) << 16 | byte(argb[1]) << 8 | byte(argb[2]);
                v = edit::FormatSc2Fade(now);
                return true;
            });
        static constexpr const char* kCurveKeys[] = {"edit.sc2event.curve.lin", "edit.sc2event.curve.exp",
                                                     "edit.sc2event.curve.sin", "edit.sc2event.curve.sqrt"};
        if (ImGui::BeginCombo(T("edit.sc2event.fade.curve"), T(kCurveKeys[fade.curve % std::size(kCurveKeys)]))) {
            for (u8 c = 0; c < std::size(kCurveKeys); ++c)
                if (ImGui::Selectable(T(kCurveKeys[c]), c == fade.curve) && c != fade.curve) {
                    edit::Sc2Fade next = fade;
                    next.curve = c;
                    pick(edit::FormatSc2Fade(next));
                }
            ImGui::EndCombo();
        }
    }

    /// `Evt_Fog`, field by field: on with its density, colour, falloff and
    /// starting height, or off.
    template <class Pick>
    void Sc2Fog(wem::EventPayload& event, const std::string& option, Pick&& pick) {
        const edit::Sc2Fog fog = edit::ParseSc2Fog(option);
        for (const bool in : {true, false}) {
            if (!in)
                ImGui::SameLine();
            if (ImGui::RadioButton(T(in ? "edit.sc2event.fog.in" : "edit.sc2event.fog.out"), fog.in == in) &&
                (fog.in != in || option.empty())) {
                edit::Sc2Fog next = fog;
                next.in = in;
                pick(edit::FormatSc2Fog(next));
            }
        }
        if (!fog.in)
            return;
        const auto percent = [&](const char* id, const char* key, f32 edit::Sc2Fog::*field) {
            Live(id, event.sc2Option, [&](std::string& v) {
                edit::Sc2Fog now = edit::ParseSc2Fog(v);
                if (!ImGui::DragFloat(T(key), &(now.*field), 0.1f, 0.0f, 1000.0f, "%.2f%%",
                                      ImGuiSliderFlags_AlwaysClamp))
                    return false;
                v = edit::FormatSc2Fog(now);
                return true;
            });
        };
        percent("density", "edit.sc2event.fog.density", &edit::Sc2Fog::density);
        Live("colour", event.sc2Option, [&](std::string& v) {
            edit::Sc2Fog now = edit::ParseSc2Fog(v);
            f32 rgb[3] = {static_cast<f32>((now.rgb >> 16) & 0xFF) / 255.0f,
                          static_cast<f32>((now.rgb >> 8) & 0xFF) / 255.0f, static_cast<f32>(now.rgb & 0xFF) / 255.0f};
            if (!ImGui::ColorEdit3(T("edit.sc2event.color"), rgb))
                return false;
            const auto byte = [](f32 c) { return static_cast<u32>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f)); };
            now.rgb = byte(rgb[0]) << 16 | byte(rgb[1]) << 8 | byte(rgb[2]);
            v = edit::FormatSc2Fog(now);
            return true;
        });
        percent("falloff", "edit.sc2event.fog.falloff", &edit::Sc2Fog::falloff);
        Live("height", event.sc2Option, [&](std::string& v) {
            edit::Sc2Fog now = edit::ParseSc2Fog(v);
            if (!ImGui::DragFloat(T("edit.sc2event.fog.height"), &now.height, 0.1f, 0.0f, 0.0f, "%.2f"))
                return false;
            v = edit::FormatSc2Fog(now);
            return true;
        });
    }

    /// One of the game's lists behind a Which combo (`EventPicker`). Only a
    /// StarCraft II or Heroes storage holds one, so it waits for the session
    /// to read one, as it does for one of their models.
    template <class Pick>
    void Sc2ListPick(io::Sc2EventList list, const char* label, const std::string& picked, Pick&& pick) {
        bool reading = false;
        const io::Sc2EventLists* lists = Sc2Lists(reading);
        if (!lists) {
            panel_.eventPick_ = panel_.eventPick_ && reading;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", T(reading ? "edit.sc2event.list.reading" : "edit.sc2event.list.closed"));
            ImGui::PopStyleColor();
            return;
        }
        const std::vector<io::EventRow>& rows = lists->Of(list);
        PickerLook look;
        look.label = label;
        look.none = "edit.sc2event.list.empty";
        look.custom = "edit.sc2event.search.custom";
        look.codeWidth = "WWWWWWWWWWWWWWW";
        EventPicker(look, rows, edit::FindEventRow(rows, picked), wem::EventCategory::None, picked,
                    [&](wem::EventCategory, std::string code) { pick(std::move(code)); });
    }

    /// The lists of the install the session reads, read on a task the first
    /// time they are asked for: null while they are read (@p reading), and
    /// while the session reads another game.
    const io::Sc2EventLists* Sc2Lists(bool& reading) {
        io::FileContentProvider& provider = panel_.ctx_.app.Session().Provider();
        reading = false;
        if (provider.Game() != ProductId::Sc2)
            return nullptr;
        const bool heroes = session_.DrawnProfile() == wem::ProfileId::Heroes;
        const std::string key = provider.InstallPath() + "|" + provider.HotsInstallPath() + (heroes ? "|h" : "|s");
        if (!panel_.sc2Lists_)
            panel_.sc2Lists_ = std::make_shared<NodeInspector::Sc2Lists>();
        NodeInspector::Sc2Lists& slot = *panel_.sc2Lists_;
        reading = slot.reading;
        if (slot.reading || (slot.key == key && slot.lists))
            return slot.key == key ? slot.lists.get() : nullptr;
        slot.key = key;
        slot.lists.reset();
        slot.reading = reading = true;
        auto read = std::make_shared<io::Sc2EventLists>();
        io::IContentProvider* source = &provider;
        std::weak_ptr<NodeInspector::Sc2Lists> weak = panel_.sc2Lists_;
        panel_.ctx_.app.Tasks().Run(
            T("edit.sc2event.list.reading"),
            [read, source, heroes](io::ProgressMonitor& monitor) {
                *read = io::ReadSc2EventLists(*source, heroes, &monitor);
                return io::TaskResult::Ok();
            },
            [weak, read, key](const io::TaskOutcome& done) {
                const std::shared_ptr<NodeInspector::Sc2Lists> slot = weak.lock();
                if (!slot)
                    return;
                slot->reading = false;
                // Empty when it failed, which is not asked again.
                if (slot->key == key)
                    slot->lists = done.ok ? read : std::make_shared<io::Sc2EventLists>();
            },
            /*cancellable=*/true, /*modal=*/false);
        return nullptr;
    }

    /// Where the event fires: an event that no animation keys never does.
    void FiresIn() {
        const wem::Document& document = session_.Document();
        std::string firesIn;
        for (u32 c = 0; c < document.clips.size(); ++c) {
            const usize times = document.clips[c].model == session_.ModelIndex()
                                    ? edit::EventTimes(document, c, node_).size()
                                    : 0;
            if (times > 0)
                firesIn += (firesIn.empty() ? "" : ", ") + document.clips[c].name + " (" + std::to_string(times) + ")";
        }
        if (firesIn.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram)));
            ImGui::TextWrapped("%s", T("edit.event.fires_nowhere"));
            ImGui::PopStyleColor();
        } else {
            std::string line(T("animpanel.events.tip"));
            if (const usize at = line.find("%s"); at != std::string::npos)
                line.replace(at, 2, firesIn);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", line.c_str());
            ImGui::PopStyleColor();
        }
    }

    /// The animation-visibility guide as the Max exporter's rollout edits it: a
    /// default, and the animations that flip it (edit/corn_guide.h). Every
    /// change writes the whole string, once.
    void VisibilityGuide(std::string& guide) {
        ImGui::PushID("guide");
        ImGui::SeparatorText(T("edit.guide.title"));
        const edit::CornGuide decoded = edit::DecodeCornGuide(guide);
        const auto write = [&](const edit::CornGuide& next) {
            Discrete("##guide", guide, [&](std::string& v) {
                v = edit::EncodeCornGuide(next);
                return true;
            });
        };

        bool always = decoded.alwaysOn;
        if (ImGui::Checkbox(T("edit.guide.default"), &always)) {
            edit::CornGuide next = decoded;
            next.alwaysOn = always;
            write(next);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.guide.default.tip"));

        // The model's animations, which is what an exception is matched against.
        std::vector<std::string> animations;
        const wem::Document& document = session_.Document();
        for (u32 c = 0; c < document.clips.size(); ++c)
            if (edit::IsModelClip(document, session_.ModelIndex(), c) && !edit::IsGlobalLoop(document.clips[c]))
                animations.push_back(document.clips[c].name);

        ImGui::TextDisabled("%s", T(decoded.alwaysOn ? "edit.guide.hidden_in" : "edit.guide.shown_in"));
        if (decoded.exceptions.empty())
            ImGui::TextDisabled("  %s", T("edit.guide.none"));
        for (u32 i = 0; i < decoded.exceptions.size(); ++i) {
            const std::string& name = decoded.exceptions[i];
            ImGui::PushID(static_cast<i32>(i));
            if (ImGui::SmallButton("x")) {
                edit::CornGuide next = decoded;
                next.exceptions.erase(next.exceptions.begin() + i);
                write(next);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", T("edit.guide.remove"));
            ImGui::SameLine();
            // A name reaches every animation containing it, so say which.
            std::string matched;
            i32 count = 0;
            for (const std::string& animation : animations) {
                if (!edit::CornGuideMatches(name, animation))
                    continue;
                matched += (count++ != 0 ? "\n" : "") + animation;
            }
            char line[256];
            std::snprintf(line, sizeof(line), T("edit.guide.matches"), count);
            ImGui::Text("%s  (%s)", name.c_str(), line);
            if (!matched.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", matched.c_str());
            ImGui::PopID();
        }

        // Add: one of the model's animations, or any name or part of one.
        const auto listed = [&](const std::string& name) {
            for (const std::string& e : decoded.exceptions)
                if (e.size() == name.size() && edit::CornGuideMatches(e, name))
                    return true;
            return false;
        };
        if (ImGui::BeginCombo(T("edit.guide.add"), T("edit.guide.add.preview"))) {
            for (u32 i = 0; i < animations.size(); ++i) {
                if (listed(animations[i]))
                    continue;
                ImGui::PushID(static_cast<i32>(i));
                if (ImGui::Selectable(animations[i].c_str())) {
                    edit::CornGuide next = decoded;
                    next.exceptions.push_back(animations[i]);
                    write(next);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::InputTextWithHint("##name", T("edit.guide.name_hint"), &panel_.guideName_);
        // A comma or an equals sign would split the name when the game reads it.
        const bool typed = !panel_.guideName_.empty() &&
                           panel_.guideName_.find_first_of(",=") == std::string::npos && !listed(panel_.guideName_);
        ImGui::BeginDisabled(!typed);
        if (ImGui::Button(T("edit.guide.add_name"))) {
            edit::CornGuide next = decoded;
            next.exceptions.push_back(panel_.guideName_);
            panel_.guideName_.clear();
            write(next);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", T("edit.guide.add_name.tip"));

        // The string itself, as the file keeps it.
        if (ImGui::TreeNode(T("edit.guide.text"))) {
            Text("edit.field.visibility_guide", guide);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    wem::NodeTree& Tree() {
        return tree_;
    }
    u32 NodeIndex() const {
        return node_;
    }

    /// Which of a camera's two parts is picked, and so what a drag in the view
    /// moves (`edit::CameraPart`). View state, as hidden and frozen are: no
    /// journal. Not offered where the drawn profile aims a camera by its node.
    void PickedPart() {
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

private:
    /// @p row, a property's null, under its rest value while Advanced is on.
    template <class Row>
    void Null(const char* key, Row&& row) {
        if (!panel_.showNulls_)
            return;
        ImGui::PushID(key);
        ImGui::Indent();
        row();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", T("edit.field.null.tip"));
        ImGui::Unindent();
        ImGui::PopID();
    }

    template <class V, class Widget>
    void Live(const char* id, V& field, Widget&& widget) {
        ImGui::PushID(id);
        V value = field;
        const bool changed = widget(value);
        if (ImGui::IsItemActivated())
            panel_.BeginGesture(tree_, node_, Gesture::Payload);
        if (changed) {
            // A change with no activation first still gets its "before":
            // nothing has been written yet, and BeginGesture is a no-op for a
            // gesture that is already open.
            panel_.BeginGesture(tree_, node_, Gesture::Payload);
            field = std::move(value);
            session_.MarkWritten();
        }
        if (ImGui::IsItemDeactivated())
            panel_.EndGesture(session_, tree_);
        KeyedChip(id, field);
        ImGui::PopID();
    }

    /// A field's track with keys, by the form's key: `TrackRow::nameKey` names
    /// the same field (§7.4), within the wave (`ofKey`) and list element the
    /// form is drawing (`KeyedScope`).
    struct Keyed {
        const char* key;
        const char* of;
        u32 element;
        u32 channel;
        u32 animations;
    };
    const Keyed* KeyedOf(const char* key) {
        if (!keyedRead_) {
            keyedRead_ = true;
            const wem::Document& document = session_.Document();
            for (const edit::TrackRow& row : edit::NodeTracks(document, session_.ModelIndex(), node_)) {
                if (row.channel == edit::kNoChannel || !*row.nameKey)
                    continue;
                const edit::ChannelKeying keying = edit::ClipsKeying(document, session_.ModelIndex(), row.channel);
                const u32 element =
                    row.target.channel == wem::Channel::EmitterProperty ? wem::EmitterElementOf(row.target.sub) : 0u;
                if (keying.Keyed())
                    keyed_.push_back({row.nameKey, row.ofKey ? row.ofKey : "", element, row.channel,
                                      static_cast<u32>(keying.animations.size() + keying.loops.size())});
            }
        }
        for (const Keyed& keyed : keyed_)
            if (std::strcmp(keyed.key, key) == 0 && std::strcmp(keyed.of, keyedOf_) == 0 &&
                keyed.element == keyedElement_)
                return &keyed;
        return nullptr;
    }
public:
    /// The wave and list element whose fields the form draws until it ends.
    class KeyedScope {
    public:
        KeyedScope(Fields& f, const char* of, u32 element) : f_(f), of_(f.keyedOf_), element_(f.keyedElement_) {
            f.keyedOf_ = of;
            f.keyedElement_ = element;
        }
        ~KeyedScope() {
            f_.keyedOf_ = of_;
            f_.keyedElement_ = element_;
        }
        KeyedScope(const KeyedScope&) = delete;
        KeyedScope& operator=(const KeyedScope&) = delete;

    private:
        Fields& f_;
        const char* of_;
        u32 element_;
    };
    KeyedScope ScopeWave(const char* of) {
        return KeyedScope(*this, of, keyedElement_);
    }
    KeyedScope ScopeElement(u32 element) {
        return KeyedScope(*this, "", element);
    }

private:
    /// `keyed · n animations` after a field with a track: the field is the
    /// base value, and plays only where no animation keys it. Right-click
    /// scales the whole track (effect_edits), or opens it in the Curve Editor.
    template <class V>
    void KeyedChip(const char* key, V& field) {
        const Keyed* keyed = KeyedOf(key);
        if (!keyed)
            return;
        ImGui::Indent(ImGui::GetStyle().IndentSpacing * 0.5f);
        char chip[96];
        std::snprintf(chip, sizeof(chip), T("effects.keyed.chip"), keyed->animations);
        ImGui::TextDisabled("%s", chip);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("effects.keyed.tip"));
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            panel_.trackFactor_ = 1.0f;
            ImGui::OpenPopup("##keyed");
        }
        ImGui::Unindent(ImGui::GetStyle().IndentSpacing * 0.5f);
        if (!ImGui::BeginPopup("##keyed"))
            return;
        if constexpr (std::is_same_v<V, f32>) {
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputFloat("##factor", &panel_.trackFactor_, 0.0f, 0.0f, "%.3f");
            ImGui::SameLine();
            const f32 k = panel_.trackFactor_;
            ImGui::BeginDisabled(!std::isfinite(k) || k == 1.0f);
            if (ImGui::Button(T("effects.keyed.scale"))) {
                const u32 model = session_.ModelIndex();
                edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
                const edit::TrackCapture capture = edit::CaptureTrack(session_.Document(), model, keyed->channel);
                edit::ScaleChannelTrack(session_.Document(), model, k, capture);
                field = field * k;
                edit::EffectValueEdit scaled = edit::FinishTrackEdit(
                    session_.Document(), model, capture, edit::MakePropsEdit(tree_, node_, std::move(before)));
                if (!scaled.empty())
                    session_.Commit(std::move(scaled));
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
        }
        // Where the Curve Editor is up: Animations, and Effects.
        const Workspace workspace = panel_.ctx_.app.Documents().ActiveState().workspace;
        if (ImGui::MenuItem(T("effects.keyed.curves"), nullptr, false,
                            workspace == Workspace::Animations || workspace == Workspace::Effects))
            for (const edit::TrackRow& row : edit::NodeTracks(session_.Document(), session_.ModelIndex(), node_))
                if (row.channel == keyed->channel) {
                    panel_.curves_.OpenTool(std::span<const edit::TrackRow>(&row, 1));
                    break;
                }
        ImGui::EndPopup();
    }

    /// What a Which list is labelled and says: Warcraft III's four-letter
    /// codes, or a StarCraft II id as long as a sound's.
    struct PickerLook {
        const char* label = "edit.event.which";
        const char* none = "edit.event.no_tables";
        const char* custom = "edit.event.search.custom";
        const char* codeWidth = "WWWWWW";
    };

    /// "Which": @p rows behind a combo whose list narrows to what is typed
    /// (`edit::SearchEventRows`), Enter taking the first row found. What was
    /// typed is itself offered as the code where it finds no row.
    template <class Set>
    void EventPicker(const PickerLook& look, const std::vector<io::EventRow>& rows, const io::EventRow* row,
                     wem::EventCategory category, const std::string& code, Set&& set) {
        std::string preview = code.empty() ? std::string(T("edit.event.which.pick")) : code;
        if (row && !row->label.empty())
            preview += "  " + edit::EventRowTitle(*row);
        // Wide enough for a code, a name and a file whatever the panel is.
        const f32 em = ImGui::GetFontSize();
        ImGui::SetNextWindowSizeConstraints(ImVec2(em * 30.0f, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
        const bool open = ImGui::BeginCombo(T(look.label), preview.c_str(), ImGuiComboFlags_HeightLargest);
        if (panel_.eventPick_ && !open) {
            // The category just changed under the old code: ask straight away.
            // A combo's popup is named off its own id (`BeginCombo`).
            panel_.eventPick_ = false;
            ImGui::OpenPopup(ImHashStr("##ComboPopup", 0, ImGui::GetItemID()));
        }
        if (!open)
            return;
        if (ImGui::IsWindowAppearing()) {
            // Empty, but for a shot's.
            panel_.eventSearch_ = std::exchange(panel_.eventShotSearch_, {});
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool entered = ImGui::InputTextWithHint("##search", T("edit.event.search.hint"), &panel_.eventSearch_,
                                                      ImGuiInputTextFlags_EnterReturnsTrue);
        if (panel_.eventFoundRows_ != rows.data() || panel_.eventFoundCount_ != rows.size() ||
            panel_.eventFoundCategory_ != static_cast<u8>(category) || panel_.eventFoundQuery_ != panel_.eventSearch_) {
            panel_.eventFound_ = edit::SearchEventRows(rows, panel_.eventSearch_, category);
            panel_.eventFoundRows_ = rows.data();
            panel_.eventFoundCount_ = rows.size();
            panel_.eventFoundCategory_ = static_cast<u8>(category);
            panel_.eventFoundQuery_ = panel_.eventSearch_;
        }
        const std::vector<u32>& found = panel_.eventFound_;
        std::string typed = panel_.eventSearch_;
        while (!typed.empty() && typed.back() == ' ')
            typed.pop_back();
        // Offered only where nothing was found: a word that finds rows is a search.
        const bool custom = found.empty() && !typed.empty() && typed.find(' ') == std::string::npos;

        std::optional<std::string> picked;
        if (entered && !found.empty())
            picked = rows[found.front()].code;
        else if (entered && custom)
            picked = typed;

        char count[64];
        std::snprintf(count, sizeof(count), T("edit.event.search.count"), static_cast<int>(found.size()),
                      static_cast<int>(rows.size()));
        ImGui::TextDisabled("%s", count);
        const f32 line = ImGui::GetTextLineHeightWithSpacing();
        const f32 codeWidth = ImGui::CalcTextSize(look.codeWidth).x;
        if (ImGui::BeginChild("##rows", ImVec2(0.0f, line * 14.0f))) {
            if (custom) {
                char label[320];
                std::snprintf(label, sizeof(label), T(look.custom), typed.c_str());
                if (ImGui::Selectable(label))
                    picked = typed;
            }
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(found.size()), line);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const io::EventRow& item = rows[found[static_cast<usize>(i)]];
                    ImGui::PushID(i);
                    if (ImGui::Selectable("##row", &item == row, ImGuiSelectableFlags_SpanAllColumns))
                        picked = item.code;
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !item.asset.empty())
                        ImGui::SetTooltip("%s", item.asset.c_str());
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::TextUnformatted(item.code.c_str());
                    // A code past its column (a long sound id) pushes the rest on.
                    if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x > codeWidth)
                        ImGui::SameLine(0.0f, ImGui::GetFontSize());
                    else
                        ImGui::SameLine(codeWidth);
                    if (item.label.empty())
                        ImGui::TextDisabled("%s", item.asset.c_str());
                    else
                        ImGui::TextUnformatted(edit::EventRowTitle(item).c_str());
                    ImGui::PopID();
                }
            }
            if (rows.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", T(look.none));
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndChild();
        if (picked) {
            ImGui::CloseCurrentPopup();
            if (*picked != code)
                set(category, std::move(*picked));
        }
        ImGui::EndCombo();
    }

    template <class V, class Widget>
    void Discrete(const char* id, V& field, Widget&& widget) {
        ImGui::PushID(id);
        V value = field;
        if (widget(value)) {
            edit::NodeProps before = edit::CaptureNodeProps(tree_, node_);
            field = std::move(value);
            session_.Commit(edit::MakePropsEdit(tree_, node_, std::move(before)));
        }
        ImGui::PopID();
    }

    /// An index into a list of @p count; with @p go, an arrow beside it opens
    /// what it names in that object's workspace.
    template <class Label>
    void Index(const char* key, u32& index, u32 count, Label&& label, GoTo go = GoTo::None) {
        Discrete(key, index, [&](u32& v) {
            bool changed = false;
            const std::string preview = v < count ? label(v) : std::string(T("edit.panel.none"));
            if (go != GoTo::None)
                ImGui::SetNextItemWidth(ui::GoToFieldWidth());
            if (ImGui::BeginCombo(go != GoTo::None ? "##value" : T(key), preview.c_str())) {
                if (ImGui::Selectable(T("edit.panel.none"), v == wem::kInvalidIndex)) {
                    v = wem::kInvalidIndex;
                    changed = true;
                }
                for (u32 i = 0; i < count; ++i) {
                    ImGui::PushID(static_cast<i32>(i));
                    if (ImGui::Selectable(label(i).c_str(), v == i)) {
                        v = i;
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (go != GoTo::None)
                ui::GoToThenLabel(panel_.ctx_, T(key), go, v, v < count);
            return changed;
        });
    }

    NodeInspector& panel_;
    edit::EditSession& session_;
    wem::NodeTree& tree_;
    u32 node_;
    std::vector<Keyed> keyed_;
    bool keyedRead_ = false;
    const char* keyedOf_ = "";
    u32 keyedElement_ = 0;
};

// ============================================================================
// Browsing for a PopcornFX effect, a PREM's model, or a FaceFX actor
// ============================================================================

namespace {

/// What a model stores for the actor file picked at @p path: the `.facefx`
/// name, which the game finds either of an actor's two files by.
std::string StoredActorPath(const std::string& path) {
    return io::FaceFxActorPaths(path).front();
}

} // namespace

NodeInspector::FaceActor& NodeInspector::ReadFaceActor(edit::EditSession& session, const std::string& path) {
    const Document* doc = ctx_.app.Documents().Active();
    const void* provider = doc ? doc->provider.get() : nullptr;
    FaceActor& actor = faceActor_;
    if (!actor.read || actor.path != path || actor.provider != provider || actor.serial != faceActorSerial_) {
        actor = FaceActor{};
        actor.read = true;
        actor.path = path;
        actor.provider = provider;
        actor.serial = faceActorSerial_;
        // The first candidate that opens is the one the game takes, read or not.
        for (const std::string& candidate : io::FaceFxActorPaths(path)) {
            const std::optional<std::vector<u8>> bytes =
                doc && doc->provider ? doc->provider->ReadFile(candidate) : std::nullopt;
            if (!bytes)
                continue;
            actor.opened = candidate;
            actor.archive = io::ReadFaceFxArchive(*bytes, &actor.archiveError);
            if (actor.archive) {
                actor.name = actor.archive->name;
                actor.bones.emplace();
                for (const io::FaceFxBone& bone : actor.archive->bones)
                    actor.bones->push_back(bone.name);
            } else if (const std::optional<io::FaceFxActor> partial = io::ReadFaceFxActor(*bytes)) {
                actor.name = partial->name;
                actor.bones = partial->bones;
            }
            break;
        }
    }
    if (actor.bones && (actor.fitSession != session.Serial() || actor.fitGeneration != session.Generation() ||
                        actor.fitRevision != session.Revision() || actor.fitNumbering != session.Numbering())) {
        actor.fitSession = session.Serial();
        actor.fitGeneration = session.Generation();
        actor.fitRevision = session.Revision();
        actor.fitNumbering = session.Numbering();
        actor.own = edit::IsOwnFaceFxActor(io::PathToUtf8(ctx_.app.Documents().ActiveState().modelPath.stem()), path);
        actor.fit = edit::CheckFaceFxActor(session, path, *actor.bones, actor.own);
    }
    return actor;
}

std::filesystem::path NodeInspector::DiskFolder() const {
    const std::filesystem::path& model = ctx_.app.Documents().ActiveState().modelPath;
    // A model read out of storage names an archive path, not a file on disk.
    if (model.empty() || !model.is_absolute() || !std::filesystem::is_directory(model.parent_path()))
        return {};
    return model.parent_path();
}

void NodeInspector::PickFromDisk(u32 node, Browse kind) {
    const std::filesystem::path folder = DiskFolder();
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
    picked_ = kind == Browse::FaceFx ? StoredActorPath(*relative) : *relative;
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
            picked_ = kind == Browse::FaceFx ? StoredActorPath(path) : path;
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
    u32 flags = static_cast<u32>(record.flags);
    static constexpr BitName kLightBits[] = {{0x1, "edit.panel.shadow_casting"},
                                            {0x2, "edit.panel.light.specular"},
                                            {0x4, "edit.panel.light.ao"},
                                            {0x8, "edit.panel.light.opaque"},
                                            {0x10, "edit.panel.light.transparent"},
                                            {0x20, "edit.panel.light.team"}};
    f.Bits("edit.panel.flags", flags, kLightBits);
    record.flags = static_cast<wem::native::M3LightFlag>(flags);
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

void Wc3Particle1Form(Fields& f, wem::Wc3ParticleEmitter1Payload& pe) {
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
    if (f.Begin("edit.section.appearance", true)) {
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
    if (f.Begin("edit.section.emission", true)) {
        // The span the viewport draws (node_shapes.h).
        f.Positive("edit.field.height_above", ribbon.heightAbove, 0.5f);
        f.Positive("edit.field.height_below", ribbon.heightBelow, 0.5f);
        f.UInt("edit.field.emission_rate", ribbon.emissionRate);
        f.Positive("edit.field.lifespan", ribbon.lifespan, 0.01f);
        f.Float("edit.field.gravity", ribbon.gravity, 0.5f);
        f.End();
    }
    if (f.Begin("edit.section.appearance", true)) {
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
    if (f.Begin("edit.section.effect", true)) {
        // The `.pkb` the game loads, and a guide named inside it: both are the
        // effect's, which WEM holds by name only.
        f.Browsed("edit.field.effect", corn.effect.path, NodeInspector::Browse::Effect);
        f.UInt("edit.field.replaceable_id", corn.replaceableId);
        f.VisibilityGuide(corn.animVisibilityGuide);
        f.End();
    }
    if (f.Begin("edit.section.multipliers", true)) {
        ImGui::TextWrapped("%s", T("edit.panel.corn_note"));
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
            ImGui::TextWrapped("%s", T("edit.field.inner_beyond"));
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
                f.Vec3(index, p.splinePoints[i].initValue, 0.01f);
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
        ImGui::TextWrapped("%s", T("edit.panel.copy_note"));
        return;
    }
    f.Advanced();
    Sc2Rows(f, pe, edit::Sc2ParticleRows(), &pe.phaseShift, model, NoneUnread, &Fields::EmissionPoints);
}

void Sc2RibbonForm(Fields& f, wem::Sc2RibbonEmitterPayload& ribbon, const wem::Model& model) {
    f.Advanced();
    // A spline ribbon never reads its twist, drag or Active (§13.4); its end
    // follows Emission, as the Art Tools' end point object does the ribbon.
    const bool spline = !ribbon.splinePoints.empty();
    Sc2Rows(f, ribbon, edit::Sc2RibbonRows(), &ribbon.overlay, model, spline ? edit::Sc2SplineUnread : NoneUnread,
            spline ? &Fields::SplineEnd : nullptr);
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
        ImGui::TextWrapped("%s", T("edit.panel.payload_mismatch"));
        return;
    }

    Fields f(*this, session, tree, node);
    ImGui::PushItemWidth(-kFieldLabelWidth);
    // Warcraft III 3.0's own terms are offered only where such a file is written.
    const std::vector<wem::ProfileId>& carried = session.Document().profiles;
    const bool warcraft = std::any_of(carried.begin(), carried.end(), wem::IsWc3);
    const bool starcraft = wem::IsStarCraft(session.DrawnProfile());
    // The spline ribbons that end here: the Art Tools' end point object holds
    // the velocity a ribbon arrives with, so its form edits that ribbon's.
    std::vector<u32> endOf;
    for (u32 r = 0; starcraft && r < tree.size(); ++r) {
        const auto* ribbon = std::get_if<wem::Sc2RibbonEmitterPayload>(&tree.nodes[r].payload);
        if (r != node && !tree.nodes[r].removed && ribbon && !ribbon->splinePoints.empty() &&
            ribbon->splinePoints.front().node == node)
            endOf.push_back(r);
    }
    for (const u32 r : endOf) {
        ImGui::PushID(static_cast<i32>(r));
        char line[192];
        std::snprintf(line, sizeof(line), T("edit.panel.spline_end_of"), NodeLabel(tree, r).c_str());
        ImGui::TextWrapped("%s", line);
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
            ImGui::TextWrapped("%s", T("edit.panel.no_properties"));
        break;
    }
    // What StarCraft II hangs on any node, and on a bone its shadow box.
    if (starcraft) {
        f.Billboards();
        if (self.kind == wem::NodeKind::Bone || self.kind == wem::NodeKind::Helper)
            f.ShadowBox();
    }
    ImGui::PopItemWidth();
}

} // namespace whiteout::flakes
