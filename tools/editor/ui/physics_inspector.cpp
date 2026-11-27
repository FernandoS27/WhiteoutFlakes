#include "ui/physics_inspector.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/anim_curves.h"
#include "edit/bake_status.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/physics_create.h"
#include "edit/physics_death.h"
#include "edit/node_edits.h"
#include "edit/physics_cloth.h"
#include "edit/physics_edits.h"
#include "edit/physics_forces.h"
#include "edit/physics_game_line.h"
#include "edit/anim_edits.h"
#include "edit/physics_list.h"
#include "edit/physics_simulate.h"
#include "edit/physics_wheel_commands.h"
#include "edit/pose_stage_edits.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "ui/force_channels.h"
#include "ui/hotkeys.h"
#include "ui/physics_create_tool.h"
#include "ui/physics_list_window.h"
#include "ui/physics_overlay.h"
#include "ui/physics_panel.h"
#include "ui/physics_ribbon.h"
#include "ui/physics_widgets.h"
#include "ui/select_glyphs.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"
#include "ui/workspace_layout.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;
namespace fit = edit::fit;

using physics_ui::T;
using physics_ui::Id;
using physics_ui::Note;
using physics_ui::StartKey;
using physics_ui::NodeName;
using physics_ui::Contains;
using physics_ui::CageKindKey;
using physics_ui::BakeIntoKey;
using physics_ui::BoneChecklist;
using physics_ui::LitButton;
using physics_ui::GlyphButton;
using physics_ui::TipOrRefusal;
using physics_ui::EnumCombo;
using physics_ui::kLabelWidth;
using physics_ui::kRangeKeys;
using physics_ui::kPivotKeys;
using physics_ui::RangeKey;
using physics_ui::PivotKey;

constexpr f32 kDegrees = 180.0f / 3.14159265f;

const char* MotionKey(wem::BodyMotion motion) {
    switch (motion) {
    case wem::BodyMotion::Dynamic:
        return "physics.motion.dynamic";
    case wem::BodyMotion::Static:
        return "physics.motion.static";
    default:
        return "physics.motion.kinematic";
    }
}

const char* JointKey(wem::JointKind kind) {
    switch (kind) {
    case wem::JointKind::Spherical:
        return "physics.joint.spherical";
    case wem::JointKind::Revolute:
        return "physics.joint.revolute";
    case wem::JointKind::ConeTwist:
        return "physics.joint.cone_twist";
    case wem::JointKind::Weld:
        return "physics.joint.weld";
    case wem::JointKind::Prismatic:
        return "physics.joint.prismatic";
    default:
        return "physics.joint.distance";
    }
}

const char* FrictionKey(wem::JointFriction friction) {
    switch (friction) {
    case wem::JointFriction::Torque:
        return "physics.friction.torque";
    case wem::JointFriction::GravityHold:
        return "physics.friction.gravity_hold";
    default:
        return "physics.friction.none";
    }
}

const char* MotorKey(wem::JointMotorMode mode) {
    switch (mode) {
    case wem::JointMotorMode::Position:
        return "physics.motor.position";
    case wem::JointMotorMode::Velocity:
        return "physics.motor.velocity";
    default:
        return "physics.motor.off";
    }
}

const char* ColliderKey(wem::ClothColliderKind kind) {
    return kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule";
}

std::string SectionName(u32 mesh, u32 section) {
    char text[96];
    std::snprintf(text, sizeof text, T("physics.section_name"), static_cast<int>(mesh), static_cast<int>(section));
    return text;
}

/// A cloth's fields, a few rows each, for the pick's fields and Cloth's steps
/// alike: an edit commits @p cloth, a field held marks @p editing. Each
/// tooltip is Blizzard's sentence for the field (D§8).
struct ClothFields {
    edit::EditSession& session;
    wem::Cloth& cloth;
    bool& editing;

    void Commit() const {
        session.Commit(edit::SetCloth(session.Document(), session.ModelIndex(), cloth));
    }
    bool Settled() const {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    }
    static void Tip(const char* key) {
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    }
    void Amount(const char* key, f32& value, f32 high) const {
        ImGui::DragFloat(Id(key).c_str(), &value, 0.01f, 0.0f, high, "%.3f");
        Tip(key);
        if (Settled())
            Commit();
    }
    const wem::Model& Owner() const {
        return session.Document().models[session.ModelIndex()];
    }

    void Bones() const {
        if (BoneChecklist("physics.cloth.bones.edit", Owner().nodes, cloth.recipe->bones, "physics.cloth.bones.none"))
            Commit();
    }
    void Threshold() const {
        ImGui::SliderFloat(Id("physics.cloth.threshold").c_str(), &cloth.recipe->threshold, 0.01f, 1.0f, "%.2f");
        Tip("physics.cloth.threshold");
        if (Settled())
            Commit();
    }
    void Cage() const {
        if (EnumCombo(Id("physics.cloth.cage").c_str(), cloth.recipe->cage, static_cast<u32>(wem::ClothCageKind::Count),
                      &CageKindKey))
            Commit();
        Tip("physics.cloth.cage");
    }
    void Particles() const {
        int budget = static_cast<int>(cloth.recipe->particles);
        if (ImGui::SliderInt(Id("physics.cloth.particles").c_str(), &budget, 12, 256))
            cloth.recipe->particles = static_cast<u32>(budget);
        Tip("physics.cloth.particles");
        if (Settled())
            Commit();
    }
    void Reach() const {
        f32 reach = cloth.recipe->reach * 100.0f;
        if (ImGui::SliderFloat(Id("physics.cloth.reach").c_str(), &reach, 0.5f, 50.0f, "%.1f%%"))
            cloth.recipe->reach = reach / 100.0f;
        Tip("physics.cloth.reach");
        if (Settled())
            Commit();
    }
    void BakeInto() const {
        if (EnumCombo(Id("physics.cloth.bake_into").c_str(), cloth.recipe->bakeInto,
                      static_cast<u32>(wem::ClothBakeInto::Count), &BakeIntoKey))
            Commit();
        Tip("physics.cloth.bake_into");
    }
    /// The preset its values are, or Custom: worked out, never stored (R§11.2).
    void Preset() const {
        const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
        const std::optional<u32> preset = wem::MatchClothPreset(cloth);
        const std::string presetName = preset ? T(("physics.cloth.preset." + std::string(presets[*preset].name)).c_str())
                                              : T("physics.cloth.preset.custom");
        if (ImGui::BeginCombo(Id("physics.cloth.preset").c_str(), presetName.c_str())) {
            for (u32 i = 0; i < presets.size(); ++i) {
                const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
                if (ImGui::Selectable(T(key.c_str()), preset == i)) {
                    wem::ApplyClothPreset(cloth, presets[i]);
                    Commit();
                }
                if (ImGui::IsItemHovered())
                    ui::Tooltip(T((key + ".tip").c_str()));
            }
            ImGui::EndCombo();
        }
    }
    /// The presets as chips, the one its values are lit (§6.3's Feel).
    void PresetChips() const {
        const std::span<const wem::ClothPreset> presets = wem::Sc2ClothPresets();
        const std::optional<u32> preset = wem::MatchClothPreset(cloth);
        const f32 width = (ImGui::GetContentRegionAvail().x -
                           ImGui::GetStyle().ItemSpacing.x * static_cast<f32>(presets.size() - 1)) /
                          static_cast<f32>(presets.size());
        for (u32 i = 0; i < presets.size(); ++i) {
            const std::string key = "physics.cloth.preset." + std::string(presets[i].name);
            if (i > 0)
                ImGui::SameLine();
            if (LitButton(Id(key.c_str()).c_str(), preset == i, ImVec2(width, 0.0f)) && preset != i) {
                wem::ApplyClothPreset(cloth, presets[i]);
                Commit();
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T((key + ".tip").c_str()));
        }
        if (!preset)
            Note("physics.cloth.preset.custom_note");
    }
    void Active() const {
        if (ImGui::Checkbox(Id("physics.cloth.active").c_str(), &cloth.active))
            Commit();
        Tip("physics.cloth.active");
    }
    void Tuning() const {
        Amount("physics.cloth.density", cloth.density, 1000.0f);
        Amount("physics.cloth.damping", cloth.damping, 100.0f);
        Amount("physics.cloth.friction", cloth.friction, 10.0f);
        Amount("physics.cloth.stretch", cloth.stretchStiffness, 1.0f);
        Amount("physics.cloth.bend", cloth.bendStiffness, 1.0f);
        ImGui::DragFloat(Id("physics.body.gravity_scale").c_str(), &cloth.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f");
        Tip("physics.cloth.gravity");
        if (Settled())
            Commit();
        ImGui::DragFloat3(Id("physics.cloth.wind").c_str(), &cloth.wind.x, 0.1f);
        Tip("physics.cloth.wind");
        if (Settled())
            Commit();
    }
    /// StarCraft II's eight.
    void Sc2() const {
        wem::Sc2ClothParams& sc2 = *cloth.sc2;
        Amount("physics.cloth.tracking", sc2.tracking, 1.0f);
        Amount("physics.cloth.horizontal", sc2.horizontalStiffness, 1.0f);
        Amount("physics.cloth.shear", sc2.shearStiffness, 1.0f);
        Amount("physics.cloth.explosion", sc2.explosionScale, 10.0f);
        Amount("physics.cloth.wind_scale", sc2.windScale, 10.0f);
        Amount("physics.cloth.drag", sc2.dragFactor, 10.0f);
        Amount("physics.cloth.lift", sc2.liftFactor, 10.0f);
        Amount("physics.cloth.sphere", sc2.sphereStiffness, 1.0f);
    }
    /// A checkbox per collider of the model: whether this cloth uses it.
    void Colliders() const {
        const wem::Model& owner = Owner();
        for (const wem::ClothCollider& collider : owner.physics.colliders) {
            bool uses = Contains(cloth.colliders, collider.id);
            ImGui::PushID(static_cast<int>(collider.id));
            if (ImGui::Checkbox(NodeName(owner.nodes, collider.node).c_str(), &uses)) {
                if (uses)
                    cloth.colliders.push_back(collider.id);
                else
                    std::erase(cloth.colliders, collider.id);
                Commit();
            }
            ImGui::PopID();
        }
    }
};

using Kind = edit::PhysicsPick::Kind;

/// The force channels of @p mask as toggles (R§25.2); a channel in @p mixed,
/// which the picks disagree on, is marked and unlit. The bit clicked, or -1.
i32 ChannelGridOf(u32 mask, u32 mixed) {
    ui::ChannelGridLook look;
    look.mixed = mixed;
    return ui::ChannelGrid(mask, look);
}

/// What a Problem's Fix runs, said in its tooltip.
const char* FixKey(edit::ProblemFix fix) {
    switch (fix) {
    case edit::ProblemFix::Snap:
        return "physics.inspector.snap_holder";
    case edit::ProblemFix::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::ProblemFix::Balance:
        return "physics.wheel.balance.tip";
    case edit::ProblemFix::ClearOverlaps:
        return "physics.wheel.clear_overlaps.tip";
    case edit::ProblemFix::Join:
        return "physics.create.join.tip";
    case edit::ProblemFix::LimitsFromAnimation:
        return "physics.inspector.from_animation.tip";
    case edit::ProblemFix::Fit:
        return "physics.fit.tip";
    case edit::ProblemFix::RangeNormal:
        return "physics.range.normal";
    case edit::ProblemFix::Bake:
        return "physics.bake.bake.tip";
    case edit::ProblemFix::Rebake:
        return "physics.bake.rebake.tip";
    case edit::ProblemFix::ClearClipKeys:
        return "physics.sim.menu.clear";
    case edit::ProblemFix::PreheatUp:
        return "physics.problems.fix_preheat";
    case edit::ProblemFix::PinTopRow:
        return "physics.problems.fix_pin_top";
    case edit::ProblemFix::RaiseReach:
        return "physics.problems.fix_reach";
    case edit::ProblemFix::RemakeAt256:
        return "physics.problems.fix_256";
    case edit::ProblemFix::RemakeFewer:
        return "physics.problems.fix_fewer";
    case edit::ProblemFix::FullDetail:
        return "physics.problems.fix_full_detail";
    case edit::ProblemFix::SoftRemake:
        return "soft.remake.tip";
    case edit::ProblemFix::SoftDetail:
        return "physics.problems.fix_soft_detail";
    case edit::ProblemFix::SoftRadius:
        return "physics.problems.fix_soft_radius";
    case edit::ProblemFix::SoftCopyAll:
        return "physics.problems.fix_soft_copy_all";
    case edit::ProblemFix::SoftLink:
        return "soft.fix.link.tip";
    case edit::ProblemFix::SoftSplit:
        return "soft.fix.split.tip";
    case edit::ProblemFix::RemoveClothBone:
        return "physics.problems.fix_remove_bone";
    default:
        return "physics.problems.fix_material";
    }
}

/// What each State means (§11.2).
/// @p id's name: its preset's, or "Material {id}" for an id no preset has,
/// which shipped bodies carry (the client's default for an upgraded body, 24).
std::string MaterialName(u32 id) {
    for (const wem::PhysicsMaterialPreset& preset : wem::Sc2PhysicsMaterials())
        if (preset.id == id)
            return T(edit::MaterialKey(id).c_str());
    char text[128];
    std::snprintf(text, sizeof text, T("physics.material.other"), id);
    return text;
}

const char* StateTip(edit::BodyState state) {
    switch (state) {
    case edit::BodyState::Dynamic:
        return "physics.state.dynamic.tip";
    case edit::BodyState::Follows:
        return "physics.state.follows.tip";
    case edit::BodyState::Static:
        return "physics.state.static.tip";
    default:
        return "physics.state.inherit.tip";
    }
}

/// What each Pivot & axes operation is called, as the wheel's rows name it.
const char* ReframeKey(edit::JointFrameOp op) {
    switch (op) {
    case edit::JointFrameOp::PivotOnChild:
        return "physics.pivot.child";
    case edit::JointFrameOp::PivotOnParent:
        return "physics.pivot.parent";
    case edit::JointFrameOp::PivotAtContact:
        return "physics.pivot.contact";
    case edit::JointFrameOp::AxisAlongBone:
        return "physics.axis.along";
    case edit::JointFrameOp::AxisAcrossBend:
        return "physics.axis.across";
    case edit::JointFrameOp::AxisOfHolder:
        return "physics.axis.holder";
    case edit::JointFrameOp::AxisOfHeld:
        return "physics.axis.held";
    case edit::JointFrameOp::TurnAboutBone:
        return "physics.axis.turn_bone";
    case edit::JointFrameOp::TurnAboutUp:
        return "physics.axis.turn_up";
    case edit::JointFrameOp::Flip:
        return "physics.axis.flip";
    default:
        return "physics.axis.reset";
    }
}

/// What each Pivot & axes button does (§13.6).
const char* ReframeTip(edit::JointFrameOp op) {
    switch (op) {
    case edit::JointFrameOp::PivotOnChild:
        return "physics.pivot.child.tip";
    case edit::JointFrameOp::PivotOnParent:
        return "physics.pivot.parent.tip";
    case edit::JointFrameOp::PivotAtContact:
        return "physics.pivot.contact.tip";
    case edit::JointFrameOp::AxisAlongBone:
        return "physics.axis.along.tip";
    case edit::JointFrameOp::AxisAcrossBend:
        return "physics.axis.across.tip";
    case edit::JointFrameOp::AxisOfHolder:
        return "physics.axis.holder.tip";
    case edit::JointFrameOp::AxisOfHeld:
        return "physics.axis.held.tip";
    case edit::JointFrameOp::TurnAboutBone:
        return "physics.axis.turn_bone.tip";
    case edit::JointFrameOp::TurnAboutUp:
        return "physics.axis.turn_up.tip";
    case edit::JointFrameOp::Flip:
        return "physics.axis.flip.tip";
    default:
        return "physics.axis.reset.tip";
    }
}

} // namespace

PhysicsInspector::PhysicsInspector(UiContext& ctx, PhysicsListWindow& list, PhysicsRibbon& ribbon, PhysicsPanel& panel)
    : ctx_(ctx), list_(list), ribbon_(ribbon), panel_(panel) {}

void PhysicsInspector::BuildInspector(edit::EditSession& session) {
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    const edit::PhysicsPick* primary = session.PhysicsPicks().Primary();
    ImGui::Spacing();
    if (primary == nullptr) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (primary->kind == Kind::Force) {
        BuildForce(session, primary->id);
        draftEditing_ = false;
        return;
    }
    forceEditing_ = false;
    // A bone shows its first body; one with none, what can be made on it
    // (§11.5).
    u32 id = primary->kind != Kind::Bone ? primary->id : 0;
    if (primary->kind == Kind::Bone) {
        const wem::PhysicsBody* body = physics.firstBodyOn(primary->id);
        if (body == nullptr) {
            BuildBone(session, primary->id);
            draftEditing_ = false;
            return;
        }
        id = body->id;
    }
    if (!physics.hasId(id)) {
        Note("physics.inspector.none");
        draftEditing_ = false;
        return;
    }
    if (draftId_ != id || !draftEditing_) {
        if (const wem::PhysicsBody* body = physics.body(id))
            body_ = *body;
        if (const wem::PhysicsJoint* joint = physics.joint(id))
            joint_ = *joint;
        if (const wem::ClothCollider* collider = physics.collider(id))
            collider_ = *collider;
        if (const wem::Cloth* cloth = physics.cloth(id))
            cloth_ = *cloth;
        if (const wem::PhysicsRig* rig = physics.rig(id))
            rig_ = *rig;
    }
    draftId_ = id;
    bool editing = false;
    ImGui::PushID("physics.inspector");
    BuildHeader(session, id);
    ImGui::PushItemWidth(-kLabelWidth);
    if (physics.body(id))
        BuildBody(session, editing);
    else if (physics.joint(id))
        BuildJoint(session, editing);
    else if (physics.collider(id))
        BuildCollider(session, editing);
    else if (physics.cloth(id))
        BuildCloth(session, editing);
    else if (physics.rig(id))
        BuildRig(session, editing);
    ImGui::PopItemWidth();
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.delete").c_str())) {
        const std::vector<u32> ids{id};
        if (session.Commit(edit::RemoveRecords(session.Document(), session.ModelIndex(), ids)))
            session.PhysicsPicks().Clear();
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

void PhysicsInspector::BuildHeader(edit::EditSession& session, u32 id) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsSet& physics = model.physics;
    edit::PhysicsSelection& picks = session.PhysicsPicks();
    // Each name a link that picks what it names (§11.1).
    const auto link = [&](const std::string& name, const edit::PhysicsPick& pick, int which) {
        ImGui::PushID(which);
        if (ImGui::SmallButton(name.c_str()))
            picks.Set(pick);
        ImGui::PopID();
        ImGui::SameLine();
    };
    const auto bodyName = [&](u32 body) {
        const wem::PhysicsBody* found = physics.body(body);
        return NodeName(model.nodes, found ? found->node : wem::kInvalidNode);
    };
    const char* kind = "physics.inspector.body";
    if (const wem::PhysicsBody* body = physics.body(id)) {
        link(NodeName(model.nodes, body->node), {Kind::Bone, body->node}, 0);
        // And the bone itself, where the rig is edited.
        ui::GoToButton(ctx_, "##gotobone", UiContext::GoToRequest::Kind::Node, body->node,
                       body->node < model.nodes.size());
        ImGui::SameLine();
    } else if (const wem::PhysicsJoint* joint = physics.joint(id)) {
        // The held body first, then what holds it, as Blizzard names a joint.
        link(bodyName(joint->bodyB), {Kind::Body, joint->bodyB}, 1);
        ImGui::TextUnformatted(T("physics.inspector.held_by"));
        ImGui::SameLine();
        link(bodyName(joint->bodyA), {Kind::Body, joint->bodyA}, 2);
        kind = "physics.inspector.joint";
    } else if (const wem::PhysicsRig* rig = physics.rig(id)) {
        ImGui::TextUnformatted(rig->name.c_str());
        ImGui::SameLine();
        kind = "physics.inspector.ragdoll";
    } else {
        kind = physics.cloth(id) ? "physics.inspector.cloth" : "physics.inspector.collider";
    }
    // How many of that kind the edits reach (§11.6).
    const std::vector<u32> records = edit::Resolve(model, picks, edit::PhysicsNeed::Records).ids;
    const u32 same = static_cast<u32>(std::count_if(records.begin(), records.end(), [&](u32 record) {
        return (physics.body(id) != nullptr) == (physics.body(record) != nullptr) &&
               (physics.joint(id) != nullptr) == (physics.joint(record) != nullptr);
    }));
    std::string label = std::string("\xC2\xB7 ") + T(kind);
    if (same > 1) {
        char count[64];
        std::snprintf(count, sizeof count, T("physics.inspector.of_many"), static_cast<int>(same));
        label += count;
    }
    ImGui::TextUnformatted(label.c_str());
    // The lock, for a body or a joint: every one picked locked, else none.
    if (physics.body(id) == nullptr && physics.joint(id) == nullptr)
        return;
    const bool locked = edit::AllLocked(physics, records);
    const f32 side = ImGui::GetFrameHeight();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - side);
    if (GlyphButton("##lock", ui::Icon::Padlock, locked, ImVec2(side, side)))
        session.Commit(edit::SetLocked(session.Document(), session.ModelIndex(), records, !locked));
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T(locked ? "physics.list.unlock.tip" : "physics.list.lock.tip"),
                                      hotkeys::Hotkey::PhysicsLock)
                        .c_str());
}

void PhysicsInspector::BuildBody(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsBody& body = body_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Whether the picked bodies disagree on what @p get reads: shown as —.
    const auto differ = [&](auto get) {
        return std::any_of(ids.begin(), ids.end(), [&](u32 other) {
            const wem::PhysicsBody* found = physics.body(other);
            return found != nullptr && get(*found) != get(body);
        });
    };
    // @p change on every picked body, one entry (§11.6).
    const auto changeAll = [&](auto change) {
        std::vector<wem::PhysicsBody> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other)) {
                changed.push_back(*found);
                change(changed.back());
            }
        session.Commit(edit::SetRecords(document, m, changed, {}));
    };
    const auto number = [&](const char* key, f32& value, f32 speed, f32 low, f32 high, const char* format, auto get,
                            auto set) {
        ImGui::DragFloat(Id(key).c_str(), &value, speed, low, high,
                         differ(get) && !draftEditing_ ? "\xE2\x80\x94" : format);
        if (settled()) {
            const f32 now = value;
            changeAll([&](wem::PhysicsBody& each) { set(each, now); });
        }
    };

    // State (§11.2): one control, the four fields together.
    if (ImGui::CollapsingHeader(Id("physics.inspector.state").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const wem::Game game = wem::GameOf(document.defaultProfile);
        const edit::BodyState state = edit::BodyStateOf(physics, body, game);
        const bool mixed = differ([&](const wem::PhysicsBody& b) { return edit::BodyStateOf(physics, b, game); });
        const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const edit::BodyState states[] = {edit::BodyState::Dynamic, edit::BodyState::Follows, edit::BodyState::Static,
                                          edit::BodyState::Inherit};
        for (u32 s = 0; s < std::size(states); ++s) {
            if (s % 2 != 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(s));
            if (LitButton(Id(edit::BodyStateKey(states[s])).c_str(), !mixed && state == states[s], ImVec2(half, 0.0f)))
                session.Commit(edit::SetBodiesState(document, m, ids, states[s]));
            if (ImGui::IsItemHovered())
                ui::Tooltip(T(StateTip(states[s])));
            ImGui::PopID();
        }
        if (!mixed && state == edit::BodyState::Custom)
            Note("physics.state.custom.note");
        if (edit::SwitchesItself(physics, body, game)) {
            Note("physics.state.own_switch.note");
            // What goes over where it starts (EDIT_MODE_PHYSICS_MODES_REDESIGN.md
            // §5.6): the animations that key it, an Evt_Simulate key, a death
            // model.
            const edit::DeathSimulate death = edit::DeathSimulateOf(document, m);
            char text[512];
            if (death.deathModel) {
                Note("physics.state.over.death_model");
            } else {
                std::string names;
                for (const u32 clip : edit::ClipsKeyingBody(document, m, body.id))
                    names += (names.empty() ? "" : ", ") + document.clips[clip].name;
                if (!names.empty()) {
                    std::snprintf(text, sizeof text, T("physics.state.over.keyed"), names.c_str());
                    ImGui::TextDisabled("%s", text);
                }
                if (death.at >= 0.0f) {
                    std::snprintf(text, sizeof text, T("physics.state.over.simulate"), static_cast<double>(death.at));
                    ImGui::TextDisabled("%s", text);
                }
            }
        }
        bool exempt = body.exemptFromRagdoll;
        if (ImGui::Checkbox(Id("physics.body.exempt").c_str(), &exempt))
            changeAll([exempt](wem::PhysicsBody& each) { each.exemptFromRagdoll = exempt; });
        // Under StarCraft II it is Evt_Simulate's drop it stays out of (§5.7).
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(game == wem::Game::StarCraft ? "physics.body.exempt.tip.sc2" : "physics.body.exempt.tip"));
    }

    if (session.PhysicsView().mode == edit::PhysicsMode::Rig)
        BuildHeldBy(session, body);

    // Material: a preset, its values, and the mass against the holder's.
    if (ImGui::CollapsingHeader(Id("physics.inspector.material").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool mixedShapes = std::any_of(body.shapes.begin(), body.shapes.end(), [&](const wem::PhysicsShape& s) {
            return wem::ReflectBytes(s.material) != wem::ReflectBytes(body.shapes.front().material);
        });
        const std::optional<u32> preset = wem::MatchSc2Preset(body);
        std::string current;
        if (mixedShapes)
            current = T("physics.material.mixed");
        else if (preset)
            current = T(edit::MaterialKey(*preset).c_str());
        else if (body.sc2)
            current = MaterialName(body.sc2->physicsMaterial) + T("physics.material.customised");
        else
            current = T("physics.material.custom");
        if (ImGui::BeginCombo(Id("physics.create.material").c_str(), current.c_str())) {
            for (const wem::PhysicsMaterialPreset& each : wem::Sc2PhysicsMaterials())
                if (ImGui::Selectable(Id(edit::MaterialKey(each.id).c_str()).c_str(), preset == each.id))
                    session.Commit(edit::SetBodiesMaterial(document, m, ids, each.id));
            ImGui::EndCombo();
        }
        ImGui::Checkbox(Id("physics.material.custom_values").c_str(), &customMaterial_);
        ImGui::BeginDisabled(!customMaterial_ && !mixedShapes && preset.has_value());
        if (!body.shapes.empty() && !mixedShapes) {
            wem::PhysicsMaterial& material = body.shapes.front().material;
            const auto shaped = [](auto field) {
                return [field](const wem::PhysicsBody& b) { return b.shapes.empty() ? 0.0f : b.shapes.front().material.*field; };
            };
            const auto setShapes = [](auto field) {
                return [field](wem::PhysicsBody& b, f32 v) {
                    for (wem::PhysicsShape& shape : b.shapes)
                        shape.material.*field = v;
                };
            };
            number("physics.shape.density", material.density, 1.0f, 0.0f, 1.0e6f, "%.2f",
                   shaped(&wem::PhysicsMaterial::density), setShapes(&wem::PhysicsMaterial::density));
            number("physics.shape.friction", material.friction, 0.01f, 0.0f, 10.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::friction), setShapes(&wem::PhysicsMaterial::friction));
            number("physics.shape.restitution", material.restitution, 0.01f, 0.0f, 1.0f, "%.2f",
                   shaped(&wem::PhysicsMaterial::restitution), setShapes(&wem::PhysicsMaterial::restitution));
        }
        number("physics.body.linear_damping", body.linearDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.linearDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.linearDamping = v; });
        number("physics.body.angular_damping", body.angularDamping, 0.01f, 0.0f, 100.0f, "%.3f",
               [](const wem::PhysicsBody& b) { return b.angularDamping; },
               [](wem::PhysicsBody& b, f32 v) { b.angularDamping = v; });
        ImGui::EndDisabled();
        // The mass, and against what holds it: red past 10 : 1, or heavier
        // than its holder (§11.2, §15).
        const f32 mass = edit::fit::MassOf(model.nodes, body);
        char text[192];
        std::snprintf(text, sizeof text, T("physics.inspector.mass"), edit::MassWords(mass).c_str());
        std::string line = text;
        bool warn = false;
        const std::vector<u32> above = edit::JointsAbove(physics, body.id);
        if (!above.empty())
            if (const wem::PhysicsBody* holder = physics.body(physics.joint(above.front())->bodyA)) {
                const f32 held = edit::fit::MassOf(model.nodes, *holder);
                std::snprintf(text, sizeof text, T("physics.inspector.holder_mass"),
                              NodeName(model.nodes, holder->node).c_str(), edit::MassWords(held).c_str(),
                              static_cast<double>(mass > 0.0f ? held / mass : 0.0f));
                line += "   ";
                line += text;
                warn = mass > held || (mass > 0.0f && held / mass > 10.0f);
            }
        if (warn)
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
        ImGui::TextWrapped("%s", line.c_str());
        if (warn)
            ImGui::PopStyleColor();
        // Under StarCraft II the material's id ships, and the game picks the
        // impact sound by it (§5.7).
        if (wem::IsStarCraft(document.defaultProfile))
            Note("physics.material.sc2_line");
    }

    // Shapes: one tab each, and +.
    if (ImGui::CollapsingHeader(Id("physics.inspector.shapes").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        BuildShape(session, editing);

    if (ImGui::CollapsingHeader(Id("physics.inspector.more").c_str())) {
        number("physics.body.gravity_scale", body.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.gravityScale; },
               [](wem::PhysicsBody& b, f32 v) { b.gravityScale = v; });
        number("physics.body.inertia_scale", body.inertiaScale, 0.01f, 0.01f, 100.0f, "%.2f",
               [](const wem::PhysicsBody& b) { return b.inertiaScale; },
               [](wem::PhysicsBody& b, f32 v) { b.inertiaScale = v; });
        // The four raw fields, for a body none of the States names.
        wem::BodyMotion motion = body.motion;
        if (EnumCombo(Id("physics.body.motion").c_str(), motion, static_cast<u32>(wem::BodyMotion::Count), &MotionKey))
            changeAll([motion](wem::PhysicsBody& each) { each.motion = motion; });
        bool simulates = body.simulates, inherit = body.inheritDynamic;
        if (ImGui::Checkbox(Id("physics.body.simulates").c_str(), &simulates))
            changeAll([simulates](wem::PhysicsBody& each) { each.simulates = simulates; });
        if (ImGui::Checkbox(Id("physics.body.inherit").c_str(), &inherit))
            changeAll([inherit](wem::PhysicsBody& each) { each.inheritDynamic = inherit; });
    }

    // The channels the model's fields and the world's push it on (R§25.2),
    // `localForces | worldForces << 16` in StarCraft II and read by every game's
    // Test and bake.
    if (ImGui::CollapsingHeader(Id("physics.inspector.forces").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        u32 mixed = 0;
        for (const u32 other : ids)
            if (const wem::PhysicsBody* found = physics.body(other))
                mixed |= found->forceChannels ^ body.forceChannels;
        if (const i32 bit = ChannelGridOf(body.forceChannels, mixed); bit >= 0) {
            const bool on = (body.forceChannels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
            changeAll([bit, on](wem::PhysicsBody& each) {
                each.forceChannels = on ? each.forceChannels | (1u << bit) : each.forceChannels & ~(1u << bit);
            });
        }
        std::string names;
        for (const u32 field : edit::FieldsPushing(model, body))
            names += (names.empty() ? "" : ", ") + NodeName(model.nodes, field);
        if (names.empty()) {
            Note("physics.forces.pushed_by_none");
        } else {
            char text[512];
            std::snprintf(text, sizeof text, T("physics.forces.pushed_by"), names.c_str());
            ImGui::TextWrapped("%s", text);
        }
    }

    // StarCraft II's own: the collision filter and the bone bit.
    // Open under StarCraft II, where these fields ship (§5.7).
    if (ImGui::CollapsingHeader(Id("physics.inspector.sc2").c_str(), wem::IsStarCraft(document.defaultProfile)
                                                                        ? ImGuiTreeNodeFlags_DefaultOpen
                                                                        : ImGuiTreeNodeFlags_None)) {
        const wem::Sc2BodyExtension sc2 = body.sc2.value_or(wem::Sc2BodyExtension{});
        const auto flag = [&](const char* key, bool value, auto field) {
            bool on = value;
            if (ImGui::Checkbox(Id(key).c_str(), &on))
                changeAll([&](wem::PhysicsBody& each) {
                    if (!each.sc2)
                        each.sc2 = wem::Sc2BodyExtension{};
                    (*each.sc2).*field = on;
                });
        };
        flag("physics.sc2.collidable", sc2.collidable, &wem::Sc2BodyExtension::collidable);
        flag("physics.sc2.stackable", sc2.stackable, &wem::Sc2BodyExtension::stackable);
        flag("physics.sc2.walkable", sc2.walkable, &wem::Sc2BodyExtension::walkable);
        flag("physics.sc2.bone_driven", sc2.keepsBoneDriven, &wem::Sc2BodyExtension::keepsBoneDriven);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.sc2.bone_driven.tip"));
    }
}

void PhysicsInspector::BuildHeldBy(edit::EditSession& session, const wem::PhysicsBody& body) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const std::vector<u32> above = edit::JointsAbove(model.physics, body.id);
    const wem::PhysicsJoint* joint = above.empty() ? nullptr : model.physics.joint(above.front());
    const wem::PhysicsBody* holder =
        joint != nullptr ? model.physics.body(joint->bodyA == body.id ? joint->bodyB : joint->bodyA) : nullptr;
    char title[192];
    if (holder != nullptr)
        std::snprintf(title, sizeof title, T("physics.held_by.title"), NodeName(model.nodes, holder->node).c_str());
    else
        std::snprintf(title, sizeof title, "%s", T("physics.held_by.nothing"));
    if (!ImGui::CollapsingHeader((std::string(title) + "###physics.held_by").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    if (joint == nullptr) {
        // What holds it is named by the next click, as the Join pick's.
        if (ImGui::Button(Id("physics.held_by.join_to").c_str()))
            panel_.Overlay().Create().ArmJoinFrom(view.jointKind, view, {Kind::Body, body.id});
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.held_by.join_to.tip"));
        // The anchor, where it simulates all the time with nothing above it.
        const u32 parent = edit::NeedsAnchor(document, m, body.id);
        if (parent != wem::kInvalidNode) {
            ImGui::SameLine();
            char anchor[160];
            std::snprintf(anchor, sizeof anchor, T("physics.held_by.anchor"), NodeName(model.nodes, parent).c_str());
            if (ImGui::Button((std::string(anchor) + "###physics.held_by.anchor").c_str()))
                AnchorPicked(session);
            if (ImGui::IsItemHovered())
                ui::Tooltip(hotkeys::WithKeys(T("physics.held_by.anchor.tip"), hotkeys::Hotkey::PhysicsAnchor).c_str());
        }
        return;
    }
    const std::vector<u32> ids{joint->id};
    ImGui::PushID("physics.held_by");
    // Its kind, from the profile's; a link to the joint itself.
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::BeginCombo("##kind", T(JointKey(joint->kind)))) {
        for (const wem::JointKind kind : edit::kCreateJointKinds)
            if (offers.Joint(kind) && ImGui::Selectable(Id(JointKey(kind)).c_str(), joint->kind == kind) &&
                joint->kind != kind)
                session.Commit(edit::RetypeJoints(document, m, ids, kind));
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(Id("physics.held_by.pick").c_str()))
        session.PhysicsPicks().Set({Kind::Joint, joint->id});
    // The range as chips, the angles under them.
    const f32 fifth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 4.0f) / 5.0f;
    for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
        if (r > 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<int>(r));
        if (ImGui::Button(Id(kRangeKeys[r]).c_str(), ImVec2(fifth, 0.0f)))
            session.Commit(edit::ApplyRangeTo(document, m, ids, static_cast<edit::RangePreset>(r)));
        ImGui::PopID();
    }
    if (joint->limitEnabled) {
        char range[96];
        std::snprintf(range, sizeof range, "%.0f\xC2\xB0 .. %.0f\xC2\xB0", static_cast<double>(joint->lower * kDegrees),
                      static_cast<double>(joint->upper * kDegrees));
        ImGui::TextDisabled("%s", range);
        ImGui::SameLine();
    }
    // Pivot & axes, and whether the two touch.
    if (ImGui::SmallButton((std::string(T("physics.inspector.pivot_axes")) + "\xE2\x80\xA6###pivot").c_str()))
        ImGui::OpenPopup("##pivot");
    if (ImGui::BeginPopup("##pivot")) {
        for (u32 op = 0; op < static_cast<u32>(edit::JointFrameOp::Count); ++op) {
            const auto which = static_cast<edit::JointFrameOp>(op);
            const char* refusal = edit::CanReframe(model, *joint, which);
            if (ImGui::MenuItem(T(ReframeKey(which)), nullptr, false, refusal == nullptr))
                session.Commit(edit::ReframeJoints(document, m, ids, which));
            TipOrRefusal(ReframeTip(which), refusal);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    bool collide = joint->collideConnected;
    if (ImGui::Checkbox(Id("physics.create.collide").c_str(), &collide))
        session.Commit(edit::SetCollide(document, m, ids, collide));
    ImGui::PopID();
}

void PhysicsInspector::AnchorPicked(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const std::vector<u32> bodies = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Bodies).ids;
    if (!bodies.empty())
        session.Commit(edit::AnchorBody(session.Document(), session.ModelIndex(), bodies.front(),
                                        edit::PhysicsCreateForm{}, nullptr));
}

void PhysicsInspector::BuildForce(edit::EditSession& session, u32 node) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::ForceFieldPayload* current = edit::ForceFieldOf(model, node);
    if (current == nullptr) {
        Note("physics.inspector.none");
        forceEditing_ = false;
        return;
    }
    if (forceNode_ != node || !forceEditing_)
        force_ = *current;
    forceNode_ = node;
    wem::ForceFieldPayload& field = force_;
    bool editing = false;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // Every picked field takes a change, as one entry (§11.6).
    std::vector<u32> nodes{node};
    for (const edit::PhysicsPick& pick : session.PhysicsPicks().items)
        if (pick.kind == Kind::Force && pick.id != node && edit::ForceFieldOf(model, pick.id) != nullptr)
            nodes.push_back(pick.id);
    const auto changeAll = [&](auto change) {
        std::vector<edit::ForceState> changed;
        for (const u32 n : nodes) {
            edit::ForceState state{n, *edit::ForceFieldOf(model, n)};
            change(state.field);
            changed.push_back(state);
        }
        session.Commit(edit::SetForceFields(document, m, changed));
    };
    const f32 g = edit::OneG(document);

    ImGui::PushID("physics.force");
    // Its name, and the bone it hangs from, a link.
    const wem::Node& self = model.nodes.nodes[node];
    ImGui::TextUnformatted(self.name.c_str());
    if (self.parent < model.nodes.size()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T("physics.force.on"));
        ImGui::SameLine();
        if (ImGui::SmallButton(NodeName(model.nodes, self.parent).c_str()))
            session.PhysicsPicks().Set({Kind::Bone, self.parent});
        // On a bone it rides the bone's animation; unlinked, it stays put.
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("edit.unlink").c_str()))
            session.Commit(edit::LinkNodes(document, m, nodes, wem::kInvalidNode));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("edit.unlink.tip"));
    }
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateForceKinds.size(); ++i) {
        const wem::ForceKind kind = edit::kCreateForceKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ForceKindKey(kind)).c_str(), edit::ForceKindIcon(kind), field.kind == kind,
                        ImVec2(half, 0.0f)) &&
            field.kind != kind)
            changeAll([kind](wem::ForceFieldPayload& each) { each.kind = kind; });
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(edit::ForceKindKey(kind)) + ".tip").c_str()));
        ImGui::PopID();
    }
    if (!edit::PushesBodies(field.kind, field.volume))
        Note("physics.force.particles_only");
    ImGui::PushItemWidth(-kLabelWidth);
    wem::ForceVolume volume = field.volume;
    if (EnumCombo(Id("physics.force.volume").c_str(), volume, static_cast<u32>(wem::ForceVolume::Count),
                  &edit::ForceVolumeKey))
        changeAll([volume](wem::ForceFieldPayload& each) {
            // A cone's height is an angle's cosine; anything else's a length.
            if ((volume == wem::ForceVolume::Cone) != (each.volume == wem::ForceVolume::Cone)) {
                if (volume == wem::ForceVolume::Cone)
                    edit::SetConeAngle(each, 3.14159265f / 6.0f);
                else
                    each.height = each.width;
            }
            each.volume = volume;
        });
    ImGui::DragFloat(Id("physics.force.strength").c_str(), &field.strength, std::max(g * 0.01f, 0.01f), -1.0e9f,
                     1.0e9f, "%.4g");
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.force.strength.tip"));
    if (settled()) {
        const f32 now = field.strength;
        changeAll([now](wem::ForceFieldPayload& each) { each.strength = now; });
    }
    if (g > 0.0f) {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.in_g"), static_cast<double>(field.strength / g));
        ImGui::TextDisabled("%s", text);
    }
    // A height and a length whole, as the Art Tools' spinners show them: the
    // record keeps half of each.
    const auto size = [&](const char* key, f32 wem::ForceFieldPayload::* member, f32 shown = 1.0f) {
        f32 whole = field.*member * shown;
        if (ImGui::DragFloat(Id(key).c_str(), &whole, std::max(whole * 0.01f, 0.01f), 0.0f, 1.0e9f, "%.4g"))
            field.*member = whole / shown;
        if (settled()) {
            const f32 now = field.*member;
            changeAll([member, now](wem::ForceFieldPayload& each) { each.*member = now; });
        }
    };
    switch (field.volume) {
    case wem::ForceVolume::Box:
        size("physics.force.width", &wem::ForceFieldPayload::width);
        size("physics.force.length", &wem::ForceFieldPayload::length, 2.0f);
        size("physics.force.height", &wem::ForceFieldPayload::height, 2.0f);
        break;
    case wem::ForceVolume::Cylinder:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        size("physics.force.height", &wem::ForceFieldPayload::height, 2.0f);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.force.cylinder_height.tip"));
        break;
    case wem::ForceVolume::Cone: {
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        f32 degrees = edit::ConeAngle(field) * kDegrees;
        if (ImGui::DragFloat(Id("physics.force.angle").c_str(), &degrees, 0.5f, 1.0f, 179.0f, "%.0f\xC2\xB0"))
            edit::SetConeAngle(field, degrees / kDegrees);
        if (settled()) {
            const f32 now = degrees / kDegrees;
            changeAll([now](wem::ForceFieldPayload& each) { edit::SetConeAngle(each, now); });
        }
        break;
    }
    default:
        size("physics.force.radius", &wem::ForceFieldPayload::width);
        break;
    }
    const auto flag = [&](const char* key, bool wem::ForceFieldPayload::* member) {
        bool on = field.*member;
        if (ImGui::Checkbox(Id(key).c_str(), &on))
            changeAll([member, on](wem::ForceFieldPayload& each) { each.*member = on; });
        if (ImGui::IsItemHovered())
            ui::Tooltip(T((std::string(key) + ".tip").c_str()));
    };
    flag("physics.force.falloff", &wem::ForceFieldPayload::falloff);
    flag("physics.force.height_gradient", &wem::ForceFieldPayload::heightGradient);
    flag("physics.force.unbounded", &wem::ForceFieldPayload::unbounded);
    flag("physics.force.affects_bodies", &wem::ForceFieldPayload::affectsBodies);
    flag("physics.force.affects_particles", &wem::ForceFieldPayload::affectsParticles);
    ImGui::PopItemWidth();

    ImGui::SeparatorText(T("physics.inspector.channels"));
    u32 mixed = 0;
    for (const u32 other : nodes)
        mixed |= edit::ForceFieldOf(model, other)->channels ^ field.channels;
    if (const i32 bit = ChannelGridOf(field.channels, mixed); bit >= 0) {
        const bool on = (field.channels >> bit & 1u) == 0 || (mixed >> bit & 1u) != 0;
        changeAll([bit, on](wem::ForceFieldPayload& each) {
            each.channels = on ? each.channels | (1u << bit) : each.channels & ~(1u << bit);
        });
    }
    ImGui::PushItemWidth(-kLabelWidth);
    if (u32 channels = field.channels; ui::WorldProfileCombo(channels)) {
        const u32 world = channels & 0xFFFF0000u;
        changeAll([world](wem::ForceFieldPayload& each) { each.channels = (each.channels & 0xFFFFu) | world; });
    }
    ImGui::PopItemWidth();
    // What it reaches, and a way to pick them.
    const std::vector<u32> bodies = edit::BodiesPushedBy(model, field);
    if (bodies.empty()) {
        Note("physics.force.pushes_none");
    } else {
        char text[96];
        std::snprintf(text, sizeof text, T("physics.force.pushes"), static_cast<int>(bodies.size()));
        ImGui::TextUnformatted(text);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.force.select_pushed").c_str())) {
            std::vector<edit::PhysicsPick> picks;
            for (const u32 id : bodies)
                picks.push_back({Kind::Body, id});
            session.PhysicsPicks().SetAll(picks);
        }
    }
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.delete").c_str())) {
        if (session.Commit(edit::RemoveNodes(document, m, nodes)))
            session.PhysicsPicks().Clear();
    }
    ImGui::PopID();
    forceEditing_ = editing;
}

void PhysicsInspector::BuildShape(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    wem::PhysicsBody& body = body_;
    u32& active = session.PhysicsPicks().shape;
    if (active >= body.shapes.size())
        active = 0;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // A typed shape is a hand edit: it locks the body (§8.7).
    const auto commit = [&] {
        body.locked = true;
        session.Commit(edit::SetBody(document, m, body));
    };
    if (ImGui::BeginTabBar("##shapes", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (u32 s = 0; s < body.shapes.size(); ++s) {
            const std::string tab =
                std::to_string(s + 1) + " " + T(edit::ShapeKindKey(body.shapes[s].kind)) + "##shape" + std::to_string(s);
            const ImGuiTabItemFlags flags = s == active && ImGui::IsWindowAppearing() ? ImGuiTabItemFlags_SetSelected
                                                                                     : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(tab.c_str(), nullptr, flags)) {
                active = s;
                ImGui::EndTabItem();
            }
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
            ImGui::OpenPopup("##addshape");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.add_shape.tip"));
        ImGui::EndTabBar();
    }
    if (ImGui::BeginPopup("##addshape")) {
        for (const wem::PhysicsShapeKind kind : edit::kCreateBodyKinds)
            if (ImGui::MenuItem(Id(edit::ShapeKindKey(kind)).c_str()))
                session.Commit(edit::AddShape(document, m, body.id, kind, hullPoints_));
        ImGui::EndPopup();
    }
    if (active >= body.shapes.size())
        return;
    wem::PhysicsShape& shape = body.shapes[active];
    ImGui::PushID(static_cast<i32>(active));
    wem::PhysicsShapeKind kind = shape.kind;
    if (ImGui::BeginCombo(Id("physics.inspector.kind").c_str(), T(edit::ShapeKindKey(kind)))) {
        for (const wem::PhysicsShapeKind option : edit::kCreateBodyKinds)
            if (ImGui::Selectable(Id(edit::ShapeKindKey(option)).c_str(), option == kind) && option != kind)
                session.Commit(edit::ChangeShape(document, m, body.id, active, option, hullPoints_));
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.kind.tip"));
    const f32 speed = std::max(shape.radius * 0.01f, 0.01f);
    const auto amount = [&](const char* key, f32& value, f32 scale = 1.0f) {
        f32 shown = value * scale;
        if (ImGui::DragFloat(Id(key).c_str(), &shown, speed, 0.0f, 1.0e6f, "%.3f"))
            value = shown / scale;
        if (settled())
            commit();
    };
    const bool ends = shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2;
    switch (shape.kind) {
    case wem::PhysicsShapeKind::Capsule:
        amount("physics.shape.radius", shape.radius);
        if (ends) {
            ImGui::DragFloat3(Id("physics.shape.end_a").c_str(), &shape.points[0].x, speed);
            if (settled())
                commit();
            ImGui::DragFloat3(Id("physics.shape.end_b").c_str(), &shape.points[1].x, speed);
            if (settled())
                commit();
        } else {
            amount("physics.shape.length", shape.length);
        }
        break;
    case wem::PhysicsShapeKind::Sphere:
        amount("physics.shape.radius", shape.radius);
        break;
    case wem::PhysicsShapeKind::Box:
        amount("physics.shape.width", shape.halfExtents.x, 2.0f);
        amount("physics.shape.box_length", shape.halfExtents.y, 2.0f);
        amount("physics.shape.height", shape.halfExtents.z, 2.0f);
        break;
    case wem::PhysicsShapeKind::Cylinder:
        amount("physics.shape.radius", shape.radius);
        amount("physics.shape.height", shape.length);
        break;
    case wem::PhysicsShapeKind::ConvexHull:
    case wem::PhysicsShapeKind::TriangleMesh: {
        char count[96];
        const bool hull = shape.kind == wem::PhysicsShapeKind::ConvexHull;
        std::snprintf(count, sizeof count, T(hull ? "physics.inspector.points" : "physics.inspector.triangles"),
                      static_cast<int>(hull ? shape.points.size() : shape.triangles.size() / 3));
        ImGui::TextUnformatted(count);
        if (hull) {
            Note("physics.inspector.hull_handles");
            i32 points = static_cast<i32>(hullPoints_);
            if (ImGui::SliderInt(Id("physics.create.hull_points").c_str(), &points, 4, 64))
                hullPoints_ = static_cast<u32>(points);
        }
        const std::vector<Vector3f> picked = MeshPickPoints(session);
        ImGui::BeginDisabled(picked.empty());
        if (ImGui::Button(Id("physics.create.add_mesh").c_str()))
            session.Commit(edit::AddMeshPoints(document, m, body.id, active, picked, hullPoints_));
        ImGui::EndDisabled();
        TipOrRefusal("physics.create.add_mesh.tip", picked.empty() ? "physics.refused.no_mesh_picks" : nullptr);
        break;
    }
    default:
        break;
    }
    // Where it stands on its bone, unless its two ends say so already.
    if (!ends) {
        const wem::Transform place = wem::FromMatrix(shape.transform);
        Vector3f at = place.translation;
        ImGui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, speed);
        if (ImGui::IsItemEdited()) {
            shape.transform.data[3][0] = at.x;
            shape.transform.data[3][1] = at.y;
            shape.transform.data[3][2] = at.z;
        }
        if (settled())
            commit();
        if (!draftEditing_)
            rotation_ = edit::EulerOf(place.rotation) * (180.0f / 3.14159265f);
        if (ImGui::DragFloat3(Id("physics.shape.rotation").c_str(), &rotation_.x, 0.5f, -360.0f, 360.0f,
                              "%.1f\xC2\xB0")) {
            wem::Transform turned = place;
            turned.rotation = edit::QuatOfEuler(rotation_ * (3.14159265f / 180.0f));
            shape.transform = wem::ToMatrix(turned);
        }
        if (settled())
            commit();
        // StarCraft II squashes a shape by its own rows, each kind as the game
        // reads them (`RoundShapeScale`); a hull's are not read but its longest.
        if (wem::GameOf(session.Profile()) == wem::Game::StarCraft && shape.kind != wem::PhysicsShapeKind::ConvexHull &&
            shape.kind != wem::PhysicsShapeKind::TriangleMesh) {
            Vector3f scale = place.scale;
            if (ImGui::DragFloat3(Id("edit.panel.scale").c_str(), &scale.x, 0.01f, 0.0f, 0.0f, "%.3f")) {
                // A row of no length would lose the shape's turn with it.
                const auto kept = [](f32 typed, f32 was) { return std::abs(typed) > 1e-3f ? typed : was; };
                wem::Transform sized = wem::FromMatrix(shape.transform);
                sized.scale = Vector3f{kept(scale.x, sized.scale.x), kept(scale.y, sized.scale.y),
                                       kept(scale.z, sized.scale.z)};
                shape.transform = wem::ToMatrix(sized);
            }
            if (settled())
                commit();
        }
    }
    // Blizzard's colliders are bodies' capsules marked so (§7).
    if (wem::CollidesCloth(shape)) {
        bool drapes = wem::ShapeCollider(document.models[m].physics, body.id, active) != nullptr;
        if (ImGui::Checkbox(Id("physics.shape.cloth_collider").c_str(), &drapes))
            session.Commit(edit::SetShapeCollider(document, m, body.id, active, drapes));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.shape.cloth_collider.tip"));
    }
    if (ImGui::Button(Id("physics.fit").c_str()))
        session.Commit(edit::RefitShape(document, m, body.id, active, hullPoints_));
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.inspector.fit_shape.tip"));
    ImGui::SameLine();
    ImGui::BeginDisabled(body.shapes.size() < 2);
    if (ImGui::Button(Id("physics.inspector.remove_shape").c_str()))
        session.Commit(edit::RemoveShape(document, m, body.id, active));
    ImGui::EndDisabled();
    if (ImGui::Button(Id("physics.fit.grow").c_str()))
        ribbon_.Scale(true);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.grow.tip"), hotkeys::Hotkey::PhysicsGrow).c_str());
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.fit.shrink").c_str()))
        ribbon_.Scale(false);
    if (ImGui::IsItemHovered())
        ui::Tooltip(hotkeys::WithKeys(T("physics.fit.shrink.tip"), hotkeys::Hotkey::PhysicsShrink).c_str());
    ImGui::PopID();
}

void PhysicsInspector::BuildJoint(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 m = session.ModelIndex();
    const wem::Model& model = document.models[m];
    const wem::PhysicsSet& physics = model.physics;
    wem::PhysicsJoint& joint = joint_;
    const std::vector<u32> ids = edit::Resolve(model, session.PhysicsPicks(), edit::PhysicsNeed::Joints).ids;
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    // @p change on every picked joint of this one's kind, one entry; a range
    // typed by hand locks each (§8.7, §11.6).
    const auto changeAll = [&](auto change, bool lock) {
        std::vector<wem::PhysicsJoint> changed;
        for (const u32 other : ids)
            if (const wem::PhysicsJoint* found = physics.joint(other); found != nullptr && found->kind == joint.kind) {
                changed.push_back(*found);
                change(changed.back());
                changed.back().locked = changed.back().locked || lock;
            }
        session.Commit(edit::SetRecords(document, m, {}, changed));
    };
    const auto degrees = [&](const char* key, f32& radians, f32 low, f32 high, auto set) {
        f32 value = radians * kDegrees;
        if (ImGui::DragFloat(Id(key).c_str(), &value, 0.5f, low, high, "%.1f\xC2\xB0"))
            radians = value / kDegrees;
        if (settled()) {
            const f32 now = radians;
            changeAll([&](wem::PhysicsJoint& each) { set(each, now); }, true);
        }
    };

    // Kind: the four StarCraft II keeps, and More for World of Warcraft's two,
    // of what the profile carries (K7).
    const edit::PhysicsOffers offers = edit::OffersFor(session.Profile());
    const wem::JointKind main[] = {wem::JointKind::ConeTwist, wem::JointKind::Revolute, wem::JointKind::Spherical,
                                   wem::JointKind::Weld};
    const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
    u32 drawn = 0;
    for (u32 k = 0; k < std::size(main); ++k) {
        if (!offers.Joint(main[k]))
            continue;
        if (drawn++ % 3 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(k));
        if (LitButton(Id(JointKey(main[k])).c_str(), joint.kind == main[k], ImVec2(third, 0.0f)) &&
            joint.kind != main[k])
            session.Commit(edit::RetypeJoints(document, m, ids, main[k]));
        ImGui::PopID();
    }
    const bool more = joint.kind == wem::JointKind::Prismatic || joint.kind == wem::JointKind::Distance;
    if (offers.Joint(wem::JointKind::Prismatic) || offers.Joint(wem::JointKind::Distance)) {
        if (drawn % 3 != 0)
            ImGui::SameLine();
        if (LitButton(Id("physics.inspector.more_kinds").c_str(), more, ImVec2(third, 0.0f)))
            ImGui::OpenPopup("##morekinds");
    }
    if (ImGui::BeginPopup("##morekinds")) {
        for (const wem::JointKind kind : {wem::JointKind::Prismatic, wem::JointKind::Distance})
            if (offers.Joint(kind) && ImGui::MenuItem(Id(JointKey(kind)).c_str(), nullptr, joint.kind == kind) &&
                joint.kind != kind)
                session.Commit(edit::RetypeJoints(document, m, ids, kind));
        ImGui::EndPopup();
    }

    // Range: the presets, then the kind's own fields.
    if (ImGui::CollapsingHeader(Id("physics.inspector.range").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (u32 r = 0; r < static_cast<u32>(edit::RangePreset::Count); ++r) {
            if (r > 0)
                ImGui::SameLine();
            ImGui::PushID(static_cast<i32>(r));
            if (ImGui::SmallButton(Id(kRangeKeys[r]).c_str()))
                session.Commit(edit::ApplyRangeTo(document, m, ids, static_cast<edit::RangePreset>(r)));
            ImGui::PopID();
        }
        // From animation (§13.10): the clips to sample, and the margin.
        if (ImGui::SmallButton(Id("physics.wheel.from_animation").c_str()))
            ImGui::OpenPopup("##fromanimation");
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.inspector.from_animation.tip"));
        if (ImGui::BeginPopup("##fromanimation")) {
            clipChecks_.resize(document.clips.size(), 1);
            for (u32 c = 0; c < document.clips.size(); ++c) {
                if (document.clips[c].model != m)
                    continue;
                bool on = clipChecks_[c] != 0;
                ImGui::PushID(static_cast<i32>(c));
                if (ImGui::Checkbox(document.clips[c].name.c_str(), &on))
                    clipChecks_[c] = on ? 1 : 0;
                ImGui::PopID();
            }
            ImGui::DragFloat(Id("physics.inspector.margin").c_str(), &marginDegrees_, 0.5f, 0.0f, 45.0f,
                             "%.1f\xC2\xB0");
            if (ImGui::Button(Id("physics.ragdoll.apply").c_str())) {
                std::vector<u32> clips;
                for (u32 c = 0; c < clipChecks_.size(); ++c)
                    if (clipChecks_[c] != 0 && document.clips[c].model == m)
                        clips.push_back(c);
                // None checked samples the rest pose alone, not every clip.
                if (!clips.empty())
                    ribbon_.LimitsFromAnimation(clips, marginDegrees_ / kDegrees);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        const auto limits = [&] {
            bool on = joint.limitEnabled;
            if (ImGui::Checkbox(Id("physics.joint.limits").c_str(), &on))
                changeAll([on](wem::PhysicsJoint& each) { each.limitEnabled = on; }, true);
        };
        switch (joint.kind) {
        case wem::JointKind::ConeTwist:
            degrees("physics.joint.cone", joint.cone, edit::kMinCone * kDegrees, edit::kMaxCone * kDegrees,
                    [](wem::PhysicsJoint& j, f32 v) { j.cone = v; });
            limits();
            if (joint.limitEnabled) {
                ImGui::Checkbox(Id("physics.inspector.symmetric").c_str(), &symmetric_);
                degrees("physics.joint.twist_lower", joint.lower, -180.0f, 0.0f,
                        [this](wem::PhysicsJoint& j, f32 v) {
                            j.lower = v;
                            if (symmetric_)
                                j.upper = -v;
                        });
                degrees("physics.joint.twist_upper", joint.upper, 0.0f, 180.0f,
                        [this](wem::PhysicsJoint& j, f32 v) {
                            j.upper = v;
                            if (symmetric_)
                                j.lower = -v;
                        });
            }
            break;
        case wem::JointKind::Revolute: {
            limits();
            if (joint.limitEnabled) {
                degrees("physics.inspector.opens_to", joint.lower, -180.0f, joint.upper * kDegrees,
                        [](wem::PhysicsJoint& j, f32 v) { j.lower = v; });
                degrees("physics.inspector.closes_to", joint.upper, joint.lower * kDegrees, 180.0f,
                        [](wem::PhysicsJoint& j, f32 v) { j.upper = v; });
            }
            // The presets count from straight; the stored range from rest.
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            if (a != nullptr && b != nullptr) {
                const edit::fit::Figure figure(model);
                const f32 bend = edit::fit::RestBend(figure, a->node, b->node, edit::fit::BoneOut(figure, *a, *b));
                if (std::abs(bend) * kDegrees > 1.0f) {
                    char text[128];
                    std::snprintf(text, sizeof text, T("physics.inspector.rest_bent"),
                                  static_cast<double>(std::abs(bend) * kDegrees));
                    ImGui::TextDisabled("%s", text);
                }
            }
            break;
        }
        case wem::JointKind::Spherical:
            Note("physics.inspector.ball_note");
            break;
        case wem::JointKind::Weld:
        case wem::JointKind::Distance: {
            const bool weld = joint.kind == wem::JointKind::Weld;
            wem::JointSpring& spring = weld ? joint.angularSpring : joint.linearSpring;
            if (!weld) {
                ImGui::DragFloat(Id("physics.inspector.rest_length").c_str(), &joint.restLength, 0.1f, 0.0f, 1.0e6f,
                                 "%.2f");
                if (settled()) {
                    const f32 now = joint.restLength;
                    changeAll([now](wem::PhysicsJoint& j) { j.restLength = now; }, true);
                }
            }
            ImGui::DragFloat(Id("physics.inspector.frequency").c_str(), &spring.hz, 0.05f, 0.0f, 1000.0f, "%.2f");
            if (settled()) {
                const f32 now = spring.hz;
                changeAll([weld, now](wem::PhysicsJoint& j) { (weld ? j.angularSpring : j.linearSpring).hz = now; },
                          true);
            }
            ImGui::DragFloat(Id("physics.inspector.damping_ratio").c_str(), &spring.damping, 0.01f, 0.0f, 10.0f,
                             "%.2f");
            if (settled()) {
                const f32 now = spring.damping;
                changeAll([weld, now](wem::PhysicsJoint& j) { (weld ? j.angularSpring : j.linearSpring).damping = now; },
                          true);
            }
            break;
        }
        case wem::JointKind::Prismatic:
            limits();
            if (joint.limitEnabled) {
                ImGui::DragFloat(Id("physics.joint.lower_distance").c_str(), &joint.lower, 0.1f);
                if (settled()) {
                    const f32 now = joint.lower;
                    changeAll([now](wem::PhysicsJoint& j) { j.lower = now; }, true);
                }
                ImGui::DragFloat(Id("physics.joint.upper_distance").c_str(), &joint.upper, 0.1f);
                if (settled()) {
                    const f32 now = joint.upper;
                    changeAll([now](wem::PhysicsJoint& j) { j.upper = now; }, true);
                }
            }
            break;
        default:
            break;
        }
    }

    // Pivot & axes (§13.6): each writes both frames from one.
    if (ImGui::CollapsingHeader(Id("physics.inspector.pivot_axes").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto row = [&](const char* key, std::initializer_list<std::pair<edit::JointFrameOp, const char*>> ops) {
            ImGui::TextUnformatted(T(key));
            const ImGuiStyle& style = ImGui::GetStyle();
            const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            for (const auto& [op, label] : ops) {
                const f32 wide = ImGui::CalcTextSize(T(label)).x + style.FramePadding.x * 2.0f;
                if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + wide <= right)
                    ImGui::SameLine();
                const char* refusal = edit::CanReframe(model, joint, op);
                ImGui::BeginDisabled(refusal != nullptr);
                if (ImGui::SmallButton(Id(label).c_str()))
                    session.Commit(edit::ReframeJoints(document, m, ids, op));
                ImGui::EndDisabled();
                TipOrRefusal(ReframeTip(op), refusal);
            }
        };
        using Op = edit::JointFrameOp;
        row("physics.inspector.pivot", {{Op::PivotOnChild, "physics.pivot.child"},
                                        {Op::PivotOnParent, "physics.pivot.parent"},
                                        {Op::PivotAtContact, "physics.pivot.contact"}});
        row("physics.inspector.axis", {{Op::AxisAlongBone, "physics.axis.along"},
                                       {Op::AxisAcrossBend, "physics.axis.across"},
                                       {Op::AxisOfHolder, "physics.axis.holder"},
                                       {Op::AxisOfHeld, "physics.axis.held"}});
        row("physics.inspector.turn", {{Op::TurnAboutBone, "physics.axis.turn_bone"},
                                       {Op::TurnAboutUp, "physics.axis.turn_up"},
                                       {Op::Flip, "physics.axis.flip"}});
        if (ImGui::Button(Id("physics.axis.reset").c_str()))
            session.Commit(edit::ReframeJoints(document, m, ids, Op::ResetToRig));
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(ReframeTip(Op::ResetToRig)));
        // Numbers: the pivot and its axes in the holding bone's frame, the
        // held frame restated to meet it (§11.3).
        if (const wem::PhysicsBody* holder = physics.body(joint.bodyA)) {
            char title[160];
            std::snprintf(title, sizeof title, T("physics.inspector.numbers"), NodeName(model.nodes, holder->node).c_str());
            ImGui::TextDisabled("%s", title);
            const wem::Transform place = wem::FromMatrix(joint.frameA);
            Vector3f at = place.translation;
            if (ImGui::DragFloat3(Id("physics.shape.position").c_str(), &at.x, 0.05f, 0.0f, 0.0f, "%.3f")) {
                joint.frameA.data[3][0] = at.x;
                joint.frameA.data[3][1] = at.y;
                joint.frameA.data[3][2] = at.z;
            }
            if (settled())
                session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
            if (!draftEditing_)
                jointRotation_ = edit::EulerOf(place.rotation) * kDegrees;
            if (ImGui::DragFloat3(Id("physics.shape.rotation").c_str(), &jointRotation_.x, 0.5f, -360.0f, 360.0f,
                                  "%.1f\xC2\xB0")) {
                wem::Transform turned = place;
                turned.rotation = edit::QuatOfEuler(jointRotation_ * (1.0f / kDegrees));
                joint.frameA = wem::ToMatrix(turned);
            }
            if (settled())
                session.Commit(edit::SetJointFrame(document, m, joint.id, joint.frameA));
        }
        // When an imported joint's two frames disagree at rest (§11.3).
        const auto [angle, gap] = edit::FramesDisagree(model, joint);
        if (angle > 0.1f || gap > 1e-3f) {
            char text[160];
            std::snprintf(text, sizeof text, T("physics.inspector.frames_disagree"), static_cast<double>(angle),
                          static_cast<double>(gap));
            ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(IM_COL32(235, 90, 80, 255)));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
            for (const bool holder : {true, false}) {
                if (!holder)
                    ImGui::SameLine();
                const char* snap = holder ? "physics.inspector.snap_holder" : "physics.inspector.snap_held";
                if (ImGui::SmallButton(Id(snap).c_str())) {
                    wem::PhysicsJoint snapped = *physics.joint(joint.id);
                    edit::SnapFrames(model, snapped, holder);
                    snapped.locked = true;
                    session.Commit(edit::SetJoint(document, m, snapped));
                }
            }
        }
    }

    // How it holds: collision, friction, and for a joint that moves one way,
    // a motor.
    if (ImGui::CollapsingHeader(Id("physics.inspector.behaviour").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        bool collide = joint.collideConnected;
        if (ImGui::Checkbox(Id("physics.joint.collide").c_str(), &collide))
            session.Commit(edit::SetCollide(document, m, ids, collide));
        if (EnumCombo(Id("physics.joint.friction").c_str(), joint.friction, static_cast<u32>(wem::JointFriction::Count),
                      &FrictionKey)) {
            const wem::JointFriction now = joint.friction;
            changeAll([now](wem::PhysicsJoint& j) { j.friction = now; }, false);
        }
        if (joint.friction != wem::JointFriction::None) {
            ImGui::DragFloat(Id("physics.joint.friction_amount").c_str(), &joint.frictionAmount,
                             std::max(joint.frictionAmount * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g");
            if (settled()) {
                const f32 now = joint.frictionAmount;
                changeAll([now](wem::PhysicsJoint& j) { j.frictionAmount = now; }, false);
            }
        }
        const bool turns = joint.kind == wem::JointKind::ConeTwist || joint.kind == wem::JointKind::Revolute;
        if (offers.motors && (turns || joint.kind == wem::JointKind::Prismatic)) {
            if (EnumCombo(Id("physics.joint.motor").c_str(), joint.motor, static_cast<u32>(wem::JointMotorMode::Count),
                          &MotorKey)) {
                const wem::JointMotorMode now = joint.motor;
                changeAll([now](wem::PhysicsJoint& j) { j.motor = now; }, false);
            }
            if (ImGui::IsItemHovered())
                ui::Tooltip(T("physics.joint.motor.tip"));
            if (joint.motor != wem::JointMotorMode::Off) {
                ImGui::DragFloat(Id("physics.joint.strength").c_str(), &joint.maxMotorForce,
                                 std::max(joint.maxMotorForce * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g");
                if (settled()) {
                    const f32 now = joint.maxMotorForce;
                    changeAll([now](wem::PhysicsJoint& j) { j.maxMotorForce = now; }, false);
                }
            }
            if (joint.motor == wem::JointMotorMode::Velocity) {
                f32 speed = joint.kind == wem::JointKind::Prismatic ? joint.motorSpeed : joint.motorSpeed * kDegrees;
                if (ImGui::DragFloat(Id("physics.joint.speed").c_str(), &speed, 1.0f))
                    joint.motorSpeed = joint.kind == wem::JointKind::Prismatic ? speed : speed / kDegrees;
                if (settled()) {
                    const f32 now = joint.motorSpeed;
                    changeAll([now](wem::PhysicsJoint& j) { j.motorSpeed = now; }, false);
                }
            }
        }
    }
    if (offers.jointBreaking && ImGui::CollapsingHeader(Id("physics.inspector.more").c_str())) {
        ImGui::DragFloat(Id("physics.joint.break_force").c_str(), &joint.breakForce, 1.0f, 0.0f, 1.0e12f, "%.1f");
        if (settled()) {
            const f32 now = joint.breakForce;
            changeAll([now](wem::PhysicsJoint& j) { j.breakForce = now; }, false);
        }
        ImGui::DragFloat(Id("physics.inspector.break_torque").c_str(), &joint.breakTorque, 1.0f, 0.0f, 1.0e12f, "%.1f");
        if (settled()) {
            const f32 now = joint.breakTorque;
            changeAll([now](wem::PhysicsJoint& j) { j.breakTorque = now; }, false);
        }
        Note("physics.joint.break_note");
    }
}

void PhysicsInspector::BuildBone(edit::EditSession& session, u32 bone) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::TextUnformatted(NodeName(model.nodes, bone).c_str());
    Note("physics.inspector.no_body");
    // A body of each kind, fitted, straight from here (§11.5).
    const f32 half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    for (u32 i = 0; i < edit::kCreateBodyKinds.size(); ++i) {
        const wem::PhysicsShapeKind kind = edit::kCreateBodyKinds[i];
        if (i % 2 != 0)
            ImGui::SameLine();
        ImGui::PushID(static_cast<i32>(i));
        if (GlyphButton(Id(edit::ShapeKindKey(kind)).c_str(), edit::ShapeKindIcon(kind), false, ImVec2(half, 0.0f))) {
            view.bodyKind = kind;
            ribbon_.AddBodies();
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (ImGui::Button(Id("physics.create.join").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.Connect();
    const bool ragdoll = edit::ChosenRagdoll(model.physics, view.ragdoll) != 0;
    ImGui::BeginDisabled(!ragdoll);
    if (ImGui::Button(Id("physics.wheel.add_to").c_str(), ImVec2(-FLT_MIN, 0.0f)))
        ribbon_.RunRagdoll(edit::RagdollCommand::Add);
    ImGui::EndDisabled();
    TipOrRefusal("physics.wheel.add_to", ragdoll ? nullptr : "physics.refused.no_ragdoll");
}

void PhysicsInspector::BuildCollider(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::ClothCollider& collider = collider_;
    const auto commit = [&] { session.Commit(edit::SetCollider(document, model, collider)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::TextUnformatted(NodeName(document.models[model].nodes, collider.node).c_str());
    // A shape's own follows the shape: it is edited there.
    const bool follows = collider.body != 0;
    if (follows)
        Note("physics.collider.follows_note");
    ImGui::BeginDisabled(follows);
    // The profile's kinds alone: a plane only where the game has one.
    const bool planes = edit::OffersFor(session.Profile()).planeColliders || collider.kind == wem::ClothColliderKind::Plane;
    if (EnumCombo(Id("physics.collider.kind").c_str(), collider.kind,
                  planes ? static_cast<u32>(wem::ClothColliderKind::Count) : static_cast<u32>(wem::ClothColliderKind::Plane),
                  &ColliderKey))
        commit();
    const f32 speed = std::max(collider.radius * 0.01f, 0.01f);
    ImGui::DragFloat(Id("physics.shape.radius").c_str(), &collider.radius, speed, 0.0f, 1.0e6f, "%.3f");
    if (settled())
        commit();
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        ImGui::DragFloat(Id("physics.shape.length").c_str(), &collider.length, speed, 0.0f, 1.0e6f, "%.3f");
        if (settled())
            commit();
    }
    ImGui::EndDisabled();
    if (collider.kind == wem::ClothColliderKind::Plane)
        Note("physics.collider.plane_note");
}

void PhysicsInspector::BuildCloth(edit::EditSession& session, bool& editing) {
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    wem::Cloth& cloth = cloth_;
    const ClothFields fields{session, cloth, editing};
    ImGui::TextUnformatted(cloth.recipe ? cloth.recipe->name.c_str()
                                        : SectionName(cloth.cage.mesh, cloth.cage.section).c_str());
    // How many particles hold on, of how many.
    const edit::ClothCounts counts = edit::ClothCountsOf(owner, cloth);
    char line[128];
    std::snprintf(line, sizeof line, T("physics.cloth.pins"), static_cast<int>(counts.pinned),
                  static_cast<int>(counts.particles));
    ImGui::TextUnformatted(line);

    // How it was made, and the commands that make it again (D§6.2).
    if (cloth.recipe) {
        ImGui::SeparatorText(T("physics.cloth.recipe"));
        fields.Bones();
        fields.Threshold();
        fields.Cage();
        fields.Particles();
        fields.Reach();
        fields.BakeInto();
        const f32 third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        if (ImGui::Button(Id("physics.cloth.remake").c_str(), ImVec2(third, 0.0f)))
            ribbon_.RemakeCloth();
        ClothFields::Tip("physics.cloth.remake");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.faces").c_str(), ImVec2(third, 0.0f)))
            ribbon_.ClothFaces();
        ClothFields::Tip("physics.cloth.faces");
        ImGui::SameLine();
        if (ImGui::Button(Id("physics.cloth.delete").c_str(), ImVec2(third, 0.0f)))
            ribbon_.DeleteCloth();
        ClothFields::Tip("physics.cloth.delete");
    } else {
        Note("physics.cloth.imported_note");
    }

    ImGui::SeparatorText(T("physics.cloth.tuning"));
    fields.Preset();
    fields.Active();
    fields.Tuning();
    if (cloth.sc2 && ImGui::CollapsingHeader(Id("physics.cloth.sc2").c_str()))
        fields.Sc2();
    if (!owner.physics.colliders.empty()) {
        ImGui::SeparatorText(T("physics.cloth.colliders"));
        fields.Colliders();
    }
    Note("physics.cloth.preview_note");
}

void PhysicsInspector::BuildClothPart(edit::EditSession& session, u32 id, ClothPart part) {
    const wem::Model& owner = session.Document().models[session.ModelIndex()];
    const wem::Cloth* stored = owner.physics.cloth(id);
    if (stored == nullptr)
        return;
    // The frame's first part takes the document's cloth again, unless a field
    // was held through the last frame: its draft is what the field shows.
    const int frame = ImGui::GetFrameCount();
    if (partFrame_ != frame) {
        if (partId_ != id || !partEditing_)
            part_ = *stored;
        partId_ = id;
        partFrame_ = frame;
        partEditing_ = false;
    }
    bool editing = false;
    const ClothFields fields{session, part_, editing};
    const edit::ClothRows rows = edit::ClothRowsOf(*stored);
    const bool sc2 = !wem::IsWc3(session.Profile());
    ImGui::PushID("physics.cloth.part");
    ImGui::PushID(static_cast<int>(part));
    ImGui::PushItemWidth(-kLabelWidth);
    switch (part) {
    case ClothPart::Hang:
        if (rows.threshold)
            fields.Threshold();
        if (rows.bones)
            fields.Bones();
        if (rows.pinsByRule) {
            // The painted pins taken back: the recipe's rule again (§6.3).
            const bool painted = part_.recipe->pinsByHand;
            ImGui::BeginDisabled(!painted);
            if (ImGui::Button(Id("physics.cloth.pins_by_rule").c_str()))
                session.Commit(edit::PinsByRule(session.Document(), session.ModelIndex(), id));
            ImGui::EndDisabled();
            TipOrRefusal("physics.cloth.pins_by_rule.tip", painted ? nullptr : "physics.cloth.pins_by_rule.none");
        }
        if (rows.bakeInto)
            fields.BakeInto();
        // Where StarCraft II plays the cloth bones' own keys (§6.3's table).
        if (sc2 && rows.bones)
            Note("physics.cloth.hang.sc2");
        Note(rows.threshold ? "physics.cloth.hang.note" : "physics.cloth.hang.file");
        break;
    case ClothPart::Collide:
        if (owner.physics.colliders.empty())
            Note("physics.cloth.collide.none");
        else
            fields.Colliders();
        break;
    case ClothPart::Feel:
        fields.PresetChips();
        fields.Tuning();
        // StarCraft II's eight: open where the game runs them, folded elsewhere.
        if (part_.sc2) {
            if (sc2)
                ImGui::SeparatorText(T("physics.cloth.sc2"));
            if (sc2 || ImGui::CollapsingHeader(Id("physics.cloth.sc2").c_str()))
                fields.Sc2();
        }
        break;
    case ClothPart::Mesh:
        if (!rows.simulationMesh)
            break;
        fields.Cage();
        fields.Particles();
        fields.Reach();
        if (ImGui::Button(Id("physics.cloth.remake").c_str()) && stored->recipe)
            session.Commit(
                edit::RemakeCloth(session.Document(), session.ModelIndex(), id, *stored->recipe));
        ClothFields::Tip("physics.cloth.remake");
        break;
    }
    ImGui::PopItemWidth();
    ImGui::PopID();
    ImGui::PopID();
    partEditing_ |= editing;
}

void PhysicsInspector::BuildRig(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PhysicsRig& rig = rig_;
    const auto commit = [&] { session.Commit(edit::SetRig(document, model, rig)); };
    ImGui::InputText(Id("physics.rig.name").c_str(), &rig.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !rig.name.empty())
        commit();
    if (EnumCombo(Id("physics.rig.start").c_str(), rig.start, static_cast<u32>(wem::RigStart::Count), &StartKey))
        commit();
    Note(rig.start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : rig.start == wem::RigStart::Always ? "physics.start.always.tip"
         : rig.start == wem::RigStart::Never  ? "physics.start.never.tip"
                                              : "physics.start.animated.tip");
    char count[96];
    std::snprintf(count, sizeof count, T("physics.rig.bodies"), static_cast<int>(rig.bodies.size()));
    ImGui::TextUnformatted(count);
    if (ImGui::Button(Id("physics.rig.pick_bodies").c_str()) && !rig.bodies.empty()) {
        session.PhysicsPicks().Clear();
        for (const u32 body : rig.bodies)
            session.PhysicsPicks().Add({Kind::Body, body});
    }
    // The whole-ragdoll tools (§13.7, §13.8).
    if (ImGui::Button(Id("physics.wheel.balance").c_str()))
        ribbon_.Balance();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.balance.tip"));
    ImGui::SameLine();
    if (ImGui::Button(Id("physics.wheel.clear_overlaps").c_str()))
        ribbon_.ClearOverlaps();
    if (ImGui::IsItemHovered())
        ui::Tooltip(T("physics.wheel.clear_overlaps.tip"));
    // Its recipe is the Ragdoll tab's form (§11.4).
    if (ImGui::Button(Id("physics.inspector.open_ragdoll").c_str())) {
        session.PhysicsView().ragdoll = rig.id;
        panel_.ShowTab(PhysicsPanel::Tab::Ragdoll);
    }
}

void PhysicsInspector::BuildGameLine(edit::EditSession& session) {
    EditService& editor = ctx_.app.Edit();
    const EditService::PhysicsGameLineNow now = editor.PhysicsGameLine();
    if (now.line == nullptr)
        return;
    const edit::GameLine& line = *now.line;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const bool starcraft = wem::GameOf(line.profile) == wem::Game::StarCraft;
    char text[512];
    if (starcraft) {
        const char* game = T(line.profile == wem::ProfileId::Heroes ? "physics.game.name.heroes" : "physics.game.name.sc2");
        std::snprintf(text, sizeof text, T("physics.game.live"), game, static_cast<int>(line.onFromStart),
                      static_cast<int>(line.letGoInDeath), static_cast<int>(line.neverOn));
    } else if (line.simulated == 0) {
        std::snprintf(text, sizeof text, "%s", T("physics.game.keys.none"));
    } else {
        std::snprintf(text, sizeof text, T("physics.game.keys"), static_cast<int>(line.simulated),
                      static_cast<int>(line.baked), static_cast<int>(line.baked - line.inDate));
    }
    ImGui::Separator();
    // The last answer, greyed while an edit has made it old (P12).
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (now.current ? 1.0f : 0.5f));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    // Under Warcraft III the count opens Simulate, where a clip is baked.
    if (!starcraft && line.simulated != 0) {
        if (ImGui::IsItemClicked())
            editor.SetPhysicsMode(edit::PhysicsMode::Simulate);
        if (ImGui::IsItemHovered())
            ui::Tooltip(T("physics.game.keys.tip"));
    }
    if (starcraft && !line.exportChanges.empty()) {
        std::snprintf(text, sizeof text, T("physics.game.changes"), static_cast<int>(line.exportChanges.size()));
        if (ImGui::SmallButton((std::string(text) + "##gamechanges").c_str()))
            ImGui::OpenPopup("##gamechanges.list");
        if (ImGui::BeginPopup("##gamechanges.list")) {
            // Each change by its record's name, the kind of change in words.
            const auto nameOf = [&](u32 id) -> std::string {
                if (const wem::PhysicsBody* body = model.physics.body(id))
                    return NodeName(model.nodes, body->node);
                if (const wem::PhysicsRig* rig = model.physics.rig(id))
                    return rig->name;
                if (const wem::Cloth* cloth = model.physics.cloth(id); cloth && cloth->recipe)
                    return cloth->recipe->name;
                return id != 0 ? "#" + std::to_string(id) : std::string();
            };
            for (const edit::GameLine::Change& change : line.exportChanges) {
                using C = wem::DiagCode;
                const char* key = change.code == C::PhysicsRigDropped          ? "physics.game.change.rig_dropped"
                                  : change.code == C::PhysicsGravityScaleDropped ? "physics.game.change.gravity"
                                  : change.code == C::PhysicsJointFieldDropped   ? "physics.game.change.joint_fields"
                                  : change.code == C::ClothParticleLimit         ? "physics.game.change.particles"
                                                                                 : "physics.game.change.other";
                std::snprintf(text, sizeof text, T(key), nameOf(change.record).c_str());
                ImGui::TextUnformatted(text);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopStyleVar();
}

void PhysicsInspector::BuildProblems(edit::EditSession& session, std::optional<edit::ProblemArea> area) {
    std::vector<edit::PhysicsProblem> problems = PhysicsProblemsOf(session, ctx_.app.Edit().SimulateRecording());
    if (area)
        std::erase_if(problems, [&](const edit::PhysicsProblem& row) { return edit::AreaOf(row.kind) != *area; });
    char title[96];
    std::snprintf(title, sizeof title, T("physics.problems.title"), static_cast<int>(problems.size()));
    if (!ImGui::CollapsingHeader((std::string(title) + "##problems").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (problems.empty()) {
        Note("physics.problems.none");
        return;
    }
    // Copied: a Fix commits, and the rows are found again for the next frame.
    const std::vector<edit::PhysicsProblem> rows = problems;
    const auto colourOf = [](wem::Severity severity) {
        return severity == wem::Severity::Error     ? IM_COL32(235, 90, 80, 255)
               : severity == wem::Severity::Warning ? IM_COL32(230, 180, 80, 255)
                                                    : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    };
    const auto fixButton = [&](const char* label, const edit::PhysicsProblem& fixing) {
        ImGui::SameLine();
        // A clip's Bake runs on the worker, as the Clip tab's does.
        const bool bakes = fixing.fix == edit::ProblemFix::Bake || fixing.fix == edit::ProblemFix::Rebake;
        ImGui::BeginDisabled(bakes && ctx_.app.Edit().Baking());
        if (ImGui::SmallButton(label)) {
            if (bakes)
                ctx_.app.Edit().StartBake({fixing.clip});
            else if (edit::ClipFix(fixing.fix))
                session.Commit(edit::FixClipProblem(session.Document(), session.ModelIndex(), fixing));
            else if (edit::StageFix(fixing.fix))
                session.Commit(edit::FixStageProblem(session.Document(), session.ModelIndex(), fixing,
                                                     T("edit.constraints.kind.link")));
            else
                session.Commit(edit::FixProblem(session.Document(), session.ModelIndex(), fixing));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered())
            ui::Tooltip(T(FixKey(fixing.fix)));
    };
    const auto rowOf = [&](const edit::PhysicsProblem& row) {
        std::string sentence = row.subject;
        if (!row.key.empty()) {
            char text[320];
            std::snprintf(text, sizeof text, T(row.key.c_str()), row.subject.c_str());
            sentence = text;
        }
        if (row.profile != wem::ProfileId::Count)
            sentence = std::string(wem::ToString(row.profile)) + ": " + sentence;
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(row.severity)));
        ImGui::TextWrapped("%s", sentence.c_str());
        ImGui::PopStyleColor();
        ImGui::BeginDisabled(row.picks.empty());
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(row.picks);
        ImGui::SameLine();
        if (ImGui::SmallButton(Id("physics.problems.show").c_str())) {
            session.PhysicsPicks().SetAll(row.picks);
            list_.Open();
        }
        ImGui::EndDisabled();
        if (row.fix != edit::ProblemFix::None)
            fixButton(Id("physics.problems.fix").c_str(), row);
    };
    // A kind with several rows is one header, its rows folded under it: a
    // ragdoll made from the rig is unbalanced at every joint at once.
    std::vector<edit::ProblemKind> kinds;
    for (const edit::PhysicsProblem& row : rows)
        if (std::find(kinds.begin(), kinds.end(), row.kind) == kinds.end())
            kinds.push_back(row.kind);
    i32 id = 0;
    for (const edit::ProblemKind kind : kinds) {
        std::vector<edit::PhysicsProblem> group;
        for (const edit::PhysicsProblem& row : rows)
            if (row.kind == kind)
                group.push_back(row);
        const char* title = edit::ProblemKindKey(kind);
        if (group.size() == 1 || title == nullptr) {
            for (const edit::PhysicsProblem& row : group) {
                ImGui::PushID(id++);
                rowOf(row);
                ImGui::PopID();
            }
            continue;
        }
        ImGui::PushID(id++);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ChromeInk(colourOf(group.front().severity)));
        const bool open = ImGui::TreeNodeEx("##kind", ImGuiTreeNodeFlags_SpanAvailWidth, "%s (%d)", T(title),
                                            static_cast<int>(group.size()));
        ImGui::PopStyleColor();
        const edit::PhysicsProblem merged = edit::MergedProblem(group);
        ImGui::Indent();
        if (ImGui::SmallButton(Id("physics.problems.select").c_str()))
            session.PhysicsPicks().SetAll(merged.picks);
        if (edit::FixesTogether(merged.fix))
            fixButton(Id("physics.problems.fix_all").c_str(), merged);
        ImGui::Unindent();
        if (open) {
            for (usize i = 0; i < group.size(); ++i) {
                ImGui::PushID(static_cast<i32>(i));
                rowOf(group[i]);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

} // namespace whiteout::flakes
