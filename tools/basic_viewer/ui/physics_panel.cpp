#include "ui/physics_panel.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/physics_edits.h"
#include "localization.h"
#include "ui/ui_context.h"
#include "ui/ui_layout.h"
#include "ui/ui_metrics.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = wem::geom;

constexpr f32 kDegrees = 180.0f / 3.14159265f;

const char* T(const char* key) {
    return i18n::tr(key);
}

void Note(const char* key) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", T(key));
    ImGui::PopStyleColor();
}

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

const char* StartKey(wem::RigStart start) {
    switch (start) {
    case wem::RigStart::OnDeath:
        return "physics.start.on_death";
    case wem::RigStart::Always:
        return "physics.start.always";
    case wem::RigStart::Never:
        return "physics.start.never";
    default:
        return "physics.start.animated";
    }
}

const char* ShapeKey(wem::PhysicsShapeKind kind) {
    switch (kind) {
    case wem::PhysicsShapeKind::Box:
        return "physics.shape.box";
    case wem::PhysicsShapeKind::Sphere:
        return "physics.shape.sphere";
    case wem::PhysicsShapeKind::Capsule:
        return "physics.shape.capsule";
    case wem::PhysicsShapeKind::Cylinder:
        return "physics.shape.cylinder";
    case wem::PhysicsShapeKind::ConvexHull:
        return "physics.shape.hull";
    default:
        return "physics.shape.mesh";
    }
}

const char* ColliderKey(wem::ClothColliderKind kind) {
    return kind == wem::ClothColliderKind::Plane ? "physics.collider.plane" : "physics.collider.capsule";
}

/// A combo over @p count values of @p E, each named by @p key. True on a pick.
template <class E>
bool EnumCombo(const char* label, E& value, u32 count, const char* (*key)(E)) {
    bool picked = false;
    if (ImGui::BeginCombo(label, T(key(value)))) {
        for (u32 k = 0; k < count; ++k) {
            const E option = static_cast<E>(k);
            if (ImGui::Selectable(T(key(option)), option == value) && option != value) {
                value = option;
                picked = true;
            }
        }
        ImGui::EndCombo();
    }
    return picked;
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    return node < tree.size() ? tree.nodes[node].name : std::string(T("physics.root"));
}

std::string SectionName(u32 mesh, u32 section) {
    char text[96];
    std::snprintf(text, sizeof text, T("physics.section_name"), static_cast<int>(mesh), static_cast<int>(section));
    return text;
}

/// Picks @p id alone, or with Ctrl adds or takes it away.
void Pick(edit::PhysicsViewOptions& view, u32 id) {
    if (!ImGui::GetIO().KeyCtrl) {
        view.picked = {id};
        view.shape = 0;
        return;
    }
    const auto found = std::find(view.picked.begin(), view.picked.end(), id);
    if (found != view.picked.end())
        view.picked.erase(found);
    else
        view.picked.push_back(id);
}

bool Contains(const std::vector<u32>& ids, u32 id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace

PhysicsPanel::PhysicsPanel(UiContext& ctx) : ctx_(ctx) {}

void PhysicsPanel::Build() {
    ViewerApp& app = ctx_.app;
    const DocumentState& state = app.Documents().ActiveState();
    edit::EditSession* session = app.Edit().Session();
    if (state.mode != ViewerMode::Edit || state.workspace != Workspace::Physics || !session ||
        session->ModelIndex() >= session->Document().models.size())
        return;
    // The Nodes inspector's frame, exactly: the panels are never up together.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 top = ui::ChromeTop(app);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - ui::kNodePanelWidth, vp->WorkPos.y + top));
    ImGui::SetNextWindowSize(ImVec2(ui::kNodePanelWidth, vp->WorkSize.y - top));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin(T("ribbon.mode.physics"), nullptr, kFlags)) {
        Note("physics.panel.intro");
        BuildList(*session);
        BuildInspector(*session);
        BuildNodes(*session);
        BuildTargets(*session);
    }
    ImGui::End();
}

void PhysicsPanel::BuildList(edit::EditSession& session) {
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    const wem::PhysicsSet& physics = model.physics;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::SeparatorText(T("physics.list"));
    if (physics.empty()) {
        Note("physics.none");
        return;
    }
    const auto row = [&](u32 id, const std::string& label) {
        if (ImGui::Selectable((label + "##physics" + std::to_string(id)).c_str(), Contains(view.picked, id)))
            Pick(view, id);
    };
    const auto group = [&](const char* key, usize count, const char* id) {
        return count != 0 && ImGui::TreeNodeEx((std::string(T(key)) + " (" + std::to_string(count) + ")" + id).c_str(),
                                               ImGuiTreeNodeFlags_DefaultOpen);
    };
    if (group("physics.list.rigs", physics.rigs.size(), "##rigs")) {
        for (const wem::PhysicsRig& rig : physics.rigs)
            row(rig.id, rig.name + "  (" + T(StartKey(rig.start)) + ")");
        ImGui::TreePop();
    }
    if (group("physics.list.bodies", physics.bodies.size(), "##bodies")) {
        for (const wem::PhysicsBody& body : physics.bodies)
            row(body.id, NodeName(model.nodes, body.node) + "  (" + T(MotionKey(body.motion)) + ")");
        ImGui::TreePop();
    }
    if (group("physics.list.joints", physics.joints.size(), "##joints")) {
        for (const wem::PhysicsJoint& joint : physics.joints) {
            const wem::PhysicsBody* a = physics.body(joint.bodyA);
            const wem::PhysicsBody* b = physics.body(joint.bodyB);
            row(joint.id, NodeName(model.nodes, a ? a->node : wem::kInvalidNode) + " > " +
                              NodeName(model.nodes, b ? b->node : wem::kInvalidNode) + "  (" +
                              T(JointKey(joint.kind)) + ")");
        }
        ImGui::TreePop();
    }
    if (group("physics.list.colliders", physics.colliders.size(), "##colliders")) {
        for (const wem::ClothCollider& collider : physics.colliders)
            row(collider.id, NodeName(model.nodes, collider.node) + "  (" + T(ColliderKey(collider.kind)) + ")");
        ImGui::TreePop();
    }
    if (group("physics.list.cloths", physics.cloths.size(), "##cloths")) {
        for (const wem::Cloth& cloth : physics.cloths)
            row(cloth.id, SectionName(cloth.cage.mesh, cloth.cage.section));
        ImGui::TreePop();
    }
}

void PhysicsPanel::BuildInspector(edit::EditSession& session) {
    const wem::PhysicsSet& physics = session.Document().models[session.ModelIndex()].physics;
    const edit::PhysicsViewOptions& view = session.PhysicsView();
    const u32 id = view.picked.empty() ? 0 : view.picked.back();
    const bool known = physics.hasId(id);
    ImGui::SeparatorText(T("physics.inspector"));
    if (!known) {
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
    ImGui::Spacing();
    if (ImGui::Button(T("physics.delete"))) {
        const std::vector<u32> ids{id};
        if (session.Commit(edit::RemoveRecords(session.Document(), session.ModelIndex(), ids)))
            session.PhysicsView().picked.clear();
    }
    ImGui::PopID();
    draftEditing_ = editing;
}

void PhysicsPanel::BuildBody(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PhysicsBody& body = body_;
    const auto commit = [&] { session.Commit(edit::SetBody(document, model, body)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::TextUnformatted(NodeName(document.models[model].nodes, body.node).c_str());
    if (EnumCombo(T("physics.body.motion"), body.motion, static_cast<u32>(wem::BodyMotion::Count), &MotionKey))
        commit();
    if (ImGui::Checkbox(T("physics.body.simulates"), &body.simulates))
        commit();
    ImGui::DragFloat(T("physics.body.linear_damping"), &body.linearDamping, 0.01f, 0.0f, 100.0f, "%.3f");
    if (settled())
        commit();
    ImGui::DragFloat(T("physics.body.angular_damping"), &body.angularDamping, 0.01f, 0.0f, 100.0f, "%.3f");
    if (settled())
        commit();
    ImGui::DragFloat(T("physics.body.gravity_scale"), &body.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f");
    if (settled())
        commit();
    ImGui::DragFloat(T("physics.body.inertia_scale"), &body.inertiaScale, 0.01f, 0.01f, 100.0f, "%.2f");
    if (settled())
        commit();
    if (ImGui::Checkbox(T("physics.body.inherit"), &body.inheritDynamic))
        commit();
    if (ImGui::Checkbox(T("physics.body.exempt"), &body.exemptFromRagdoll))
        commit();
    for (u32 s = 0; s < body.shapes.size(); ++s) {
        wem::PhysicsShape& shape = body.shapes[s];
        ImGui::PushID(static_cast<int>(s));
        ImGui::SeparatorText(T(ShapeKey(shape.kind)));
        if (ImGui::IsItemClicked())
            session.PhysicsView().shape = s;
        const f32 speed = std::max(shape.radius * 0.01f, 0.01f);
        if (shape.kind == wem::PhysicsShapeKind::Capsule || shape.kind == wem::PhysicsShapeKind::Sphere ||
            shape.kind == wem::PhysicsShapeKind::Cylinder) {
            ImGui::DragFloat(T("physics.shape.radius"), &shape.radius, speed, 0.0f, 1.0e6f, "%.3f");
            if (settled())
                commit();
        }
        if (shape.kind == wem::PhysicsShapeKind::Cylinder ||
            (shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() != 2)) {
            ImGui::DragFloat(T("physics.shape.length"), &shape.length, speed, 0.0f, 1.0e6f, "%.3f");
            if (settled())
                commit();
        }
        if (shape.kind == wem::PhysicsShapeKind::Box) {
            ImGui::DragFloat3(T("physics.shape.half_extents"), &shape.halfExtents.x, 0.1f, 0.0f, 1.0e6f, "%.3f");
            if (settled())
                commit();
        }
        ImGui::DragFloat(T("physics.shape.density"), &shape.material.density, 1.0f, 0.0f, 1.0e6f, "%.2f");
        if (settled())
            commit();
        ImGui::DragFloat(T("physics.shape.friction"), &shape.material.friction, 0.01f, 0.0f, 10.0f, "%.2f");
        if (settled())
            commit();
        ImGui::DragFloat(T("physics.shape.restitution"), &shape.material.restitution, 0.01f, 0.0f, 1.0f, "%.2f");
        if (settled())
            commit();
        ImGui::PopID();
    }
    if (ImGui::Button(T("physics.fit"))) {
        const std::vector<u32> ids{body.id};
        session.Commit(edit::FitShapes(document, model, ids));
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.fit.tip"));
    ImGui::SameLine();
}

void PhysicsPanel::BuildJoint(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    wem::PhysicsJoint& joint = joint_;
    const auto commit = [&] { session.Commit(edit::SetJoint(document, model, joint)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    const auto degrees = [&](const char* key, f32& radians, f32 low, f32 high) {
        f32 value = radians * kDegrees;
        if (ImGui::DragFloat(T(key), &value, 0.5f, low, high, "%.1f\xC2\xB0"))
            radians = value / kDegrees;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("physics.joint.range.tip"));
        if (settled())
            commit();
    };
    const auto amount = [&](const char* key, f32& value) {
        ImGui::DragFloat(T(key), &value, std::max(value * 0.01f, 0.01f), 0.0f, 1.0e12f, "%.3g");
        if (settled())
            commit();
    };
    // The two bodies, each a link that picks it.
    for (const u32 id : {joint.bodyA, joint.bodyB}) {
        const wem::PhysicsBody* body = owner.physics.body(id);
        if (id == joint.bodyB) {
            ImGui::SameLine();
            ImGui::TextUnformatted(">");
            ImGui::SameLine();
        }
        const std::string name = NodeName(owner.nodes, body ? body->node : wem::kInvalidNode) + "##joint" +
                                 std::to_string(id == joint.bodyA ? 0 : 1);
        if (ImGui::SmallButton(name.c_str()) && body != nullptr)
            session.PhysicsView().picked = {id};
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("physics.joint.bodies.tip"));
    }
    // A new kind turns the frame to what it moves about.
    wem::JointKind kind = joint.kind;
    if (EnumCombo(T("physics.joint.kind"), kind, static_cast<u32>(wem::JointKind::Count), &JointKey))
        session.Commit(edit::RetypeJoint(document, model, joint.id, kind));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.joint.kind.tip"));
    if (ImGui::Checkbox(T("physics.joint.collide"), &joint.collideConnected))
        commit();

    const bool turns = joint.kind == wem::JointKind::ConeTwist || joint.kind == wem::JointKind::Revolute;
    if (turns || joint.kind == wem::JointKind::Prismatic) {
        if (ImGui::Checkbox(T("physics.joint.limits"), &joint.limitEnabled))
            commit();
    }
    if (joint.kind == wem::JointKind::ConeTwist)
        degrees("physics.joint.cone", joint.cone, 10.0f, 170.0f);
    if (joint.limitEnabled && joint.kind == wem::JointKind::ConeTwist) {
        degrees("physics.joint.twist_lower", joint.lower, -180.0f, joint.upper * kDegrees);
        degrees("physics.joint.twist_upper", joint.upper, joint.lower * kDegrees, 180.0f);
    }
    if (joint.limitEnabled && joint.kind == wem::JointKind::Revolute) {
        degrees("physics.joint.lower", joint.lower, -180.0f, joint.upper * kDegrees);
        degrees("physics.joint.upper", joint.upper, joint.lower * kDegrees, 180.0f);
    }
    if (joint.limitEnabled && joint.kind == wem::JointKind::Prismatic) {
        ImGui::DragFloat(T("physics.joint.lower_distance"), &joint.lower, 0.1f);
        if (settled())
            commit();
        ImGui::DragFloat(T("physics.joint.upper_distance"), &joint.upper, 0.1f);
        if (settled())
            commit();
    }
    if (joint.kind == wem::JointKind::Weld || joint.kind == wem::JointKind::Distance) {
        wem::JointSpring& spring = joint.kind == wem::JointKind::Weld ? joint.angularSpring : joint.linearSpring;
        ImGui::DragFloat(T("physics.joint.spring_hz"), &spring.hz, 0.05f, 0.0f, 1000.0f, "%.2f");
        if (settled())
            commit();
        ImGui::DragFloat(T("physics.joint.spring_damping"), &spring.damping, 0.01f, 0.0f, 10.0f, "%.2f");
        if (settled())
            commit();
    }

    // How it holds: a friction, and for a joint that moves one way, a motor.
    ImGui::SeparatorText(T("physics.joint.drive"));
    if (EnumCombo(T("physics.joint.friction"), joint.friction, static_cast<u32>(wem::JointFriction::Count),
                  &FrictionKey))
        commit();
    if (joint.friction != wem::JointFriction::None)
        amount("physics.joint.friction_amount", joint.frictionAmount);
    if (turns || joint.kind == wem::JointKind::Prismatic) {
        if (EnumCombo(T("physics.joint.motor"), joint.motor, static_cast<u32>(wem::JointMotorMode::Count), &MotorKey))
            commit();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", T("physics.joint.motor.tip"));
        wem::JointSpring& spring =
            joint.kind == wem::JointKind::Prismatic ? joint.linearSpring : joint.angularSpring;
        if (joint.motor == wem::JointMotorMode::Position) {
            ImGui::DragFloat(T("physics.joint.spring_hz"), &spring.hz, 0.05f, 0.0f, 1000.0f, "%.2f");
            if (settled())
                commit();
            ImGui::DragFloat(T("physics.joint.spring_damping"), &spring.damping, 0.01f, 0.0f, 10.0f, "%.2f");
            if (settled())
                commit();
        }
        if (joint.motor == wem::JointMotorMode::Velocity) {
            if (joint.kind == wem::JointKind::Prismatic) {
                ImGui::DragFloat(T("physics.joint.speed"), &joint.motorSpeed, 0.1f);
            } else {
                f32 speed = joint.motorSpeed * kDegrees;
                if (ImGui::DragFloat(T("physics.joint.speed"), &speed, 1.0f, -3600.0f, 3600.0f, "%.0f\xC2\xB0/s"))
                    joint.motorSpeed = speed / kDegrees;
            }
            if (settled())
                commit();
        }
        if (joint.motor != wem::JointMotorMode::Off)
            amount("physics.joint.strength", joint.maxMotorForce);
    }
    ImGui::DragFloat(T("physics.joint.break_force"), &joint.breakForce, 1.0f, 0.0f, 1.0e12f, "%.1f");
    if (settled())
        commit();
    Note("physics.joint.break_note");
    if (ImGui::Button(T("physics.joint.fit"))) {
        const std::vector<u32> ids{joint.id};
        session.Commit(edit::FitShapes(document, model, ids));
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.joint.fit.tip"));
}

void PhysicsPanel::BuildCollider(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::ClothCollider& collider = collider_;
    const auto commit = [&] { session.Commit(edit::SetCollider(document, model, collider)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    ImGui::TextUnformatted(NodeName(document.models[model].nodes, collider.node).c_str());
    if (EnumCombo(T("physics.collider.kind"), collider.kind, static_cast<u32>(wem::ClothColliderKind::Count),
                  &ColliderKey))
        commit();
    const f32 speed = std::max(collider.radius * 0.01f, 0.01f);
    ImGui::DragFloat(T("physics.shape.radius"), &collider.radius, speed, 0.0f, 1.0e6f, "%.3f");
    if (settled())
        commit();
    if (collider.kind == wem::ClothColliderKind::Capsule) {
        ImGui::DragFloat(T("physics.shape.length"), &collider.length, speed, 0.0f, 1.0e6f, "%.3f");
        if (settled())
            commit();
    }
    if (collider.kind == wem::ClothColliderKind::Plane)
        Note("physics.collider.plane_note");
}

void PhysicsPanel::BuildCloth(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    wem::Cloth& cloth = cloth_;
    const auto commit = [&] { session.Commit(edit::SetCloth(document, model, cloth)); };
    const auto settled = [&] {
        editing |= ImGui::IsItemActive();
        return ImGui::IsItemDeactivatedAfterEdit();
    };
    const auto amount = [&](const char* key, f32& value, f32 high) {
        ImGui::DragFloat(T(key), &value, 0.01f, 0.0f, high, "%.3f");
        if (settled())
            commit();
    };
    ImGui::TextUnformatted(SectionName(cloth.cage.mesh, cloth.cage.section).c_str());
    // How many particles hold on, of how many.
    const std::vector<u8> cage = edit::CageVertices(owner, cloth);
    const auto movable = cloth.cage.mesh < owner.meshes.size()
                             ? owner.meshes[cloth.cage.mesh].attributes.get<u8>(geom::names::kClothMovable,
                                                                                geom::Domain::Vertex)
                             : std::span<const u8>{};
    int particles = 0, pinned = 0;
    for (u32 v = 0; v < cage.size(); ++v) {
        particles += cage[v];
        pinned += cage[v] != 0 && (v >= movable.size() || movable[v] == 0) ? 1 : 0;
    }
    char counts[128];
    std::snprintf(counts, sizeof counts, T("physics.cloth.pins"), pinned, particles);
    ImGui::TextUnformatted(counts);
    if (ImGui::Checkbox(T("physics.cloth.active"), &cloth.active))
        commit();
    amount("physics.cloth.density", cloth.density, 1000.0f);
    amount("physics.cloth.damping", cloth.damping, 100.0f);
    amount("physics.cloth.friction", cloth.friction, 10.0f);
    amount("physics.cloth.stretch", cloth.stretchStiffness, 1.0f);
    amount("physics.cloth.bend", cloth.bendStiffness, 1.0f);
    ImGui::DragFloat(T("physics.body.gravity_scale"), &cloth.gravityScale, 0.01f, -10.0f, 10.0f, "%.2f");
    if (settled())
        commit();
    ImGui::DragFloat3(T("physics.cloth.wind"), &cloth.wind.x, 0.1f);
    if (settled())
        commit();
    if (cloth.sc2 && ImGui::CollapsingHeader(T("physics.cloth.sc2"))) {
        wem::Sc2ClothParams& sc2 = *cloth.sc2;
        amount("physics.cloth.tracking", sc2.tracking, 1.0f);
        amount("physics.cloth.horizontal", sc2.horizontalStiffness, 1.0f);
        amount("physics.cloth.shear", sc2.shearStiffness, 1.0f);
        amount("physics.cloth.explosion", sc2.explosionScale, 10.0f);
        amount("physics.cloth.wind_scale", sc2.windScale, 10.0f);
        amount("physics.cloth.drag", sc2.dragFactor, 10.0f);
        amount("physics.cloth.lift", sc2.liftFactor, 10.0f);
        amount("physics.cloth.sphere", sc2.sphereStiffness, 1.0f);
    }
    if (!owner.physics.colliders.empty()) {
        ImGui::SeparatorText(T("physics.cloth.colliders"));
        for (const wem::ClothCollider& collider : owner.physics.colliders) {
            bool uses = Contains(cloth.colliders, collider.id);
            ImGui::PushID(static_cast<int>(collider.id));
            if (ImGui::Checkbox(NodeName(owner.nodes, collider.node).c_str(), &uses)) {
                if (uses)
                    cloth.colliders.push_back(collider.id);
                else
                    std::erase(cloth.colliders, collider.id);
                commit();
            }
            ImGui::PopID();
        }
    }
    Note("physics.cloth.preview_note");
}

void PhysicsPanel::BuildRig(edit::EditSession& session, bool& editing) {
    wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    wem::PhysicsRig& rig = rig_;
    const auto commit = [&] { session.Commit(edit::SetRig(document, model, rig)); };
    ImGui::InputText(T("physics.rig.name"), &rig.name);
    editing |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && !rig.name.empty())
        commit();
    if (EnumCombo(T("physics.rig.start"), rig.start, static_cast<u32>(wem::RigStart::Count), &StartKey))
        commit();
    Note(rig.start == wem::RigStart::OnDeath ? "physics.start.on_death.tip"
         : rig.start == wem::RigStart::Always ? "physics.start.always.tip"
         : rig.start == wem::RigStart::Never  ? "physics.start.never.tip"
                                              : "physics.start.animated.tip");
    char count[96];
    std::snprintf(count, sizeof count, T("physics.rig.bodies"), static_cast<int>(rig.bodies.size()));
    ImGui::TextUnformatted(count);
    if (ImGui::Button(T("physics.rig.pick_bodies")) && !rig.bodies.empty())
        session.PhysicsView().picked = rig.bodies;
}

void PhysicsPanel::BuildNodes(edit::EditSession& session) {
    const wem::NodeTree& tree = session.Document().models[session.ModelIndex()].nodes;
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::SeparatorText(T("physics.nodes"));
    Note("physics.nodes.tip");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##physics.node_filter", T("physics.nodes.filter"), &nodeFilter_);
    std::string filter = nodeFilter_;
    std::transform(filter.begin(), filter.end(), filter.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (ImGui::BeginChild("##physics.nodes", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f),
                          ImGuiChildFlags_Borders)) {
        for (u32 n = 0; n < tree.size(); ++n) {
            const wem::Node& node = tree.nodes[n];
            if (node.removed || node.kind != wem::NodeKind::Bone)
                continue;
            std::string name = node.name;
            std::transform(name.begin(), name.end(), name.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            if (!filter.empty() && name.find(filter) == std::string::npos)
                continue;
            const bool picked = Contains(view.nodes, n);
            if (ImGui::Selectable((node.name + "##node" + std::to_string(n)).c_str(), picked)) {
                if (!ImGui::GetIO().KeyCtrl)
                    view.nodes = {n};
                else if (picked)
                    std::erase(view.nodes, n);
                else
                    view.nodes.push_back(n);
            }
        }
    }
    ImGui::EndChild();
}

void PhysicsPanel::BuildTargets(edit::EditSession& session) {
    const wem::Document& document = session.Document();
    const u32 model = session.ModelIndex();
    const wem::Model& owner = document.models[model];
    edit::PhysicsViewOptions& view = session.PhysicsView();
    ImGui::SeparatorText(T("physics.targets"));
    const bool aimed = view.clothMesh < owner.meshes.size() &&
                       view.clothSection < owner.meshes[view.clothMesh].sections.size();
    const std::string current = aimed ? SectionName(view.clothMesh, view.clothSection) : T("physics.target.none");
    if (ImGui::BeginCombo(T("physics.target.cloth"), current.c_str())) {
        for (u32 m = 0; m < owner.meshes.size(); ++m)
            for (u32 s = 0; s < owner.meshes[m].sections.size(); ++s) {
                if (edit::CanMakeCloth(document, model, m, s) != nullptr)
                    continue;
                if (ImGui::Selectable(SectionName(m, s).c_str(), view.clothMesh == m && view.clothSection == s)) {
                    view.clothMesh = m;
                    view.clothSection = s;
                }
            }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.target.cloth.tip"));
    const bool staged = view.stage < owner.poseStages.size();
    if (ImGui::BeginCombo(T("physics.target.stage"),
                          staged ? owner.poseStages[view.stage].name.c_str() : T("physics.target.none"))) {
        for (u32 i = 0; i < owner.poseStages.size(); ++i) {
            if (owner.poseStages[i].kind != wem::StageKind::Ragdoll)
                continue;
            if (ImGui::Selectable((owner.poseStages[i].name + "##stage" + std::to_string(i)).c_str(), view.stage == i))
                view.stage = i;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", T("physics.target.stage.tip"));
}

} // namespace whiteout::flakes
