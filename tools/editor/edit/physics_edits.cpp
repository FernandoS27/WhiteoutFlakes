#include "edit/physics_edits.h"

#include "edit/edit_units.h"
#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/physics/cloth_cage.h>
#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/record.h>
#include <whiteout/models/wem/skinning/setup.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

using namespace fit;

namespace {

namespace geom = wem::geom;

/// The vertices a face of @p section uses, one byte each.
std::vector<u8> SectionVertices(const wem::Mesh& mesh, u32 section) {
    const geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sections = mesh.faceSections();
    std::vector<u8> used(faces.vertexCount, 0);
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); ++f) {
        for (u32 k = 0; k < faces.faceValence[f]; ++k)
            if (f < sections.size() && sections[f] == section)
                used[faces.cornerVertex[corner + k]] = 1;
        corner += faces.faceValence[f];
    }
    return used;
}

bool SameLayer(const std::optional<geom::AttrLayer>& a, const std::optional<geom::AttrLayer>& b) {
    if (a.has_value() != b.has_value())
        return false;
    return !a || (a->type == b->type && a->storage == b->storage && a->data == b->data);
}

/// The reflection across the plane square to @p axis.
Matrix44f Reflection(wem::skinning::MirrorAxis axis) {
    Matrix44f s = Matrix44f::identity();
    const int k = static_cast<int>(axis);
    s.data[k][k] = -1.0f;
    return s;
}

template <class Record>
Record* FindRecord(std::vector<Record>& records, u32 id) {
    const auto found =
        std::find_if(records.begin(), records.end(), [id](const Record& record) { return record.id == id; });
    return found == records.end() ? nullptr : &*found;
}

template <class Record>
PhysicsEdit SetRecord(wem::Document& document, u32 model, std::vector<Record> wem::PhysicsSet::*list,
                      const Record& value) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    Record* record = FindRecord(document.models[model].physics.*list, value.id);
    if (record == nullptr)
        return {};
    *record = value;
    return FinishPhysics(document, model, std::move(before));
}

} // namespace

Matrix44f RestFrame(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return Matrix44f::identity();
    if (tree.rig != wem::RigConvention::PivotRelative)
        return wem::ToMatrix(tree.worldBind(node));
    Matrix44f frame = Matrix44f::identity();
    frame.data[3][0] = tree.nodes[node].pivot.x;
    frame.data[3][1] = tree.nodes[node].pivot.y;
    frame.data[3][2] = tree.nodes[node].pivot.z;
    return frame;
}

PhysicsState CapturePhysics(const wem::Document& document, u32 model, bool pins, bool meshes, bool clips) {
    PhysicsState state;
    if (model >= document.models.size())
        return state;
    const wem::Model& owner = document.models[model];
    state.physics = owner.physics;
    state.channels = owner.animChannels;
    state.stages = owner.poseStages;
    for (u32 n = 0; n < owner.nodes.size(); ++n)
        if (const auto* field = owner.nodes.nodes[n].kind == wem::NodeKind::ForceField
                                    ? std::get_if<wem::ForceFieldPayload>(&owner.nodes.nodes[n].payload)
                                    : nullptr)
            state.forces.push_back({n, *field});
    state.keepsPins = pins;
    if (pins) {
        std::set<u32> cages;
        for (const wem::Cloth& cloth : owner.physics.cloths)
            if (cloth.cage.mesh < owner.meshes.size())
                cages.insert(cloth.cage.mesh);
        for (const u32 mesh : cages) {
            MovableLayer layer;
            layer.mesh = mesh;
            if (const geom::AttrLayer* found =
                    owner.meshes[mesh].attributes.layer(geom::names::kClothMovable, geom::Domain::Vertex))
                layer.layer = *found;
            state.pins.push_back(std::move(layer));
        }
    }
    state.keepsMeshes = meshes;
    if (meshes)
        state.meshes = owner.meshes;
    state.keepsClips = clips;
    for (u32 c = 0; clips && c < document.clips.size(); ++c)
        if (document.clips[c].model == model)
            state.clips.emplace_back(c, document.clips[c]);
    return state;
}

void KeepLayer(PhysicsState& state, const wem::Document& document, u32 model, u32 mesh, const char* name) {
    if (model >= document.models.size() || mesh >= document.models[model].meshes.size())
        return;
    KeptLayer kept;
    kept.mesh = mesh;
    kept.name = name;
    if (const geom::AttrLayer* found = document.models[model].meshes[mesh].attributes.layer(name, geom::Domain::Vertex))
        kept.layer = *found;
    state.layers.push_back(std::move(kept));
}

/// Whether @p a and @p b differ in bodies, joints, rigs and their switches
/// alone: no cloth, collider, soft body, force field, stage or mesh.
bool BodiesAlone(const PhysicsState& a, const PhysicsState& b) {
    if (a.keepsMeshes || a.keepsPins || a.keepsClips || !a.layers.empty() || a.stages.size() != b.stages.size() ||
        a.forces.size() != b.forces.size())
        return false;
    for (usize i = 0; i < a.stages.size(); ++i)
        if (!wem::SameReflected(a.stages[i], b.stages[i]))
            return false;
    for (usize i = 0; i < a.forces.size(); ++i)
        if (a.forces[i].node != b.forces[i].node || !wem::SameReflected(a.forces[i].field, b.forces[i].field))
            return false;
    if (!wem::SameReflected(a.physics.cloths, b.physics.cloths) ||
        !wem::SameReflected(a.physics.colliders, b.physics.colliders) ||
        !wem::SameReflected(a.physics.soft, b.physics.soft))
        return false;
    // A body's or a rig's switch is read by the rigid stage alone.
    const auto drawn = [](const wem::AnimChannelTable& table) {
        std::vector<wem::AnimChannel> out;
        for (const wem::AnimChannel& channel : table.channels) {
            const wem::Channel c = channel.target.channel;
            if (channel.target.kind != wem::TrackTarget::Kind::Physics ||
                (c != wem::Channel::PhysicsDynamic && c != wem::Channel::PhysicsRagdoll && c != wem::Channel::PhysicsBlend))
                out.push_back(channel);
        }
        return out;
    };
    return wem::SameReflected(drawn(a.channels), drawn(b.channels));
}

PhysicsEdit FinishPhysics(wem::Document& document, u32 model, PhysicsState before) {
    // Whatever moved a shape moved the cloth collider following it (§7); a
    // body moved into or out of a ragdoll starts as it did
    // (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §5.6).
    if (model < document.models.size()) {
        wem::FollowShapes(document.models[model].physics);
        RestateMoved(document.models[model].physics, before.physics, wem::GameOf(document.defaultProfile));
    }
    PhysicsEdit edit;
    edit.after = CapturePhysics(document, model, before.keepsPins, before.keepsMeshes, before.keepsClips);
    for (const KeptLayer& kept : before.layers)
        KeepLayer(edit.after, document, model, kept.mesh, kept.name.c_str());
    edit.changed = before.keepsMeshes || wem::ReflectBytes(edit.after.physics) != wem::ReflectBytes(before.physics) ||
                   wem::ReflectBytes(edit.after.channels) != wem::ReflectBytes(before.channels) ||
                   edit.after.stages.size() != before.stages.size() ||
                   edit.after.pins.size() != before.pins.size() || edit.after.forces.size() != before.forces.size();
    for (usize i = 0; !edit.changed && i < before.forces.size(); ++i)
        edit.changed = before.forces[i].node != edit.after.forces[i].node ||
                       wem::ReflectBytes(before.forces[i].field) != wem::ReflectBytes(edit.after.forces[i].field);
    for (usize i = 0; !edit.changed && i < before.stages.size(); ++i)
        edit.changed = wem::ReflectBytes(before.stages[i]) != wem::ReflectBytes(edit.after.stages[i]);
    for (usize i = 0; !edit.changed && i < before.pins.size(); ++i)
        edit.changed = !SameLayer(before.pins[i].layer, edit.after.pins[i].layer);
    for (usize i = 0; !edit.changed && i < before.layers.size() && i < edit.after.layers.size(); ++i)
        edit.changed = !SameLayer(before.layers[i].layer, edit.after.layers[i].layer);
    edit.bodiesOnly = edit.changed && BodiesAlone(before, edit.after);
    edit.before = std::move(before);
    return edit;
}

const char* CanAddBodies(const wem::Document& document, u32 model, std::span<const u32> nodes) {
    if (model >= document.models.size() || nodes.empty())
        return "physics.refused.no_nodes";
    const wem::Model& owner = document.models[model];
    const bool any = std::any_of(nodes.begin(), nodes.end(), [&](u32 node) {
        return Live(owner.nodes, node) && owner.physics.firstBodyOn(node) == nullptr;
    });
    return any ? nullptr : "physics.refused.bodied";
}

const char* CanRagdollFromRig(const wem::Document& document, u32 model) {
    if (model >= document.models.size())
        return "physics.refused.no_roles";
    const wem::NodeTree& tree = document.models[model].nodes;
    for (u32 node = 0; node < tree.size(); ++node)
        if (Live(tree, node) && RagdollRole(tree.nodes[node].rig.role))
            return nullptr;
    return "physics.refused.no_roles";
}

const char* CanRigFromStage(const wem::Document& document, u32 model, u32 stage) {
    if (model >= document.models.size() || stage >= document.models[model].poseStages.size())
        return "physics.refused.no_stage";
    const wem::PoseStage& picked = document.models[model].poseStages[stage];
    if (picked.kind != wem::StageKind::Ragdoll || picked.driven.empty())
        return "physics.refused.no_stage";
    if (picked.rig != 0)
        return "physics.refused.stage_rigged";
    return nullptr;
}

const char* CanMakeCloth(const wem::Document& document, u32 model, u32 mesh, u32 section) {
    if (model >= document.models.size() || mesh >= document.models[model].meshes.size() ||
        section >= document.models[model].meshes[mesh].sections.size())
        return "physics.refused.no_section";
    const wem::Model& owner = document.models[model];
    const wem::MeshSection& picked = owner.meshes[mesh].sections[section];
    if (wem::hasFlag(picked.flags, wem::SectionFlags::ClothSimulated) ||
        wem::hasFlag(picked.flags, wem::SectionFlags::ClothInfluenced))
        return "physics.refused.cloth_section";
    const std::vector<u8> used = SectionVertices(owner.meshes[mesh], section);
    if (std::count(used.begin(), used.end(), u8{1}) < 3)
        return "physics.refused.no_section";
    // A soft body's points are its lumps' to move, as a cloth's are no soft
    // body's (`CanMakeSoft`).
    const std::span<const u32> soft =
        owner.meshes[mesh].attributes.get<u32>(geom::names::kSoftBody, geom::Domain::Vertex);
    for (usize v = 0; v < used.size() && v < soft.size(); ++v)
        if (used[v] != 0 && soft[v] != 0)
            return "physics.refused.soft_section";
    return nullptr;
}

const char* CanConnect(const wem::Document& document, u32 model, std::span<const u32> picked) {
    if (model >= document.models.size())
        return "physics.refused.two_bodies";
    const wem::PhysicsSet& physics = document.models[model].physics;
    std::vector<u32> bodies;
    for (const u32 id : picked)
        if (physics.body(id) != nullptr && std::find(bodies.begin(), bodies.end(), id) == bodies.end())
            bodies.push_back(id);
    if (bodies.size() < 2)
        return "physics.refused.two_bodies";
    return Joined(physics, bodies[bodies.size() - 2], bodies.back()) ? "physics.refused.joined" : nullptr;
}

PhysicsEdit AddBodies(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made) {
    if (CanAddBodies(document, model, nodes) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    std::vector<u32> wanted;
    for (const u32 node : nodes)
        if (Live(owner.nodes, node) && owner.physics.firstBodyOn(node) == nullptr &&
            std::find(wanted.begin(), wanted.end(), node) == wanted.end())
            wanted.push_back(node);
    const Figure figure(owner);
    const std::vector<u8> linked = Bodied(owner, wanted);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(owner.nodes, linked).link);
    // Parents first, so each finds the body above it already made.
    for (const u32 node : ParentsFirst(owner.nodes, wanted)) {
        owner.physics.bodies.push_back(NewBody(
            owner.physics, node,
            CapsuleShape(owner.nodes, node,
                         FitCapsule(PivotOf(owner.nodes, node), clouds[node], figure.Toward(node), 0.75f, 1.0f,
                                    EditSize(document, 1.0f)))));
        MaterialForGame(document, owner.physics.bodies.back());
        const wem::PhysicsBody body = owner.physics.bodies.back();
        if (made)
            made->push_back(body.id);
        if (const wem::PhysicsBody* parent = AncestorBody(owner, node)) {
            const wem::PhysicsBody held = *parent;
            owner.physics.joints.push_back(JointFor(owner.physics, figure, held, body));
            if (made)
                made->push_back(owner.physics.joints.back().id);
        }
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit FitShapes(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(owner.nodes, Bodied(owner, {})).link);
    for (const u32 id : ids) {
        wem::PhysicsBody* body = owner.physics.body(id);
        if (body == nullptr || !Live(owner.nodes, body->node))
            continue;
        const wem::PhysicsMaterial material =
            body->shapes.empty() ? wem::PhysicsMaterial{} : body->shapes.front().material;
        wem::PhysicsShape shape = CapsuleShape(
            owner.nodes, body->node,
            FitCapsule(PivotOf(owner.nodes, body->node), clouds[body->node], figure.Toward(body->node), 0.75f, 1.0f,
                       EditSize(document, 1.0f)));
        shape.material = material;
        body->shapes = {std::move(shape)};
        // Handed back to the fitter (R§8.7).
        body->locked = false;
    }
    // A joint goes back to what the rig says, where its child's bone starts.
    for (const u32 id : ids) {
        wem::PhysicsJoint* joint = FindRecord(owner.physics.joints, id);
        const wem::PhysicsBody* a = joint ? owner.physics.body(joint->bodyA) : nullptr;
        const wem::PhysicsBody* b = joint ? owner.physics.body(joint->bodyB) : nullptr;
        if (a == nullptr || b == nullptr || !Live(owner.nodes, a->node) || !Live(owner.nodes, b->node))
            continue;
        ShapeJoint(*joint, figure, *a, *b, KindFor(figure.Role(b->node)), PivotOf(owner.nodes, b->node));
        joint->locked = false;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit ConnectBodies(wem::Document& document, u32 model, std::span<const u32> picked, std::vector<u32>* made) {
    if (CanConnect(document, model, picked) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    std::vector<u32> bodies;
    for (const u32 id : picked)
        if (owner.physics.body(id) != nullptr && std::find(bodies.begin(), bodies.end(), id) == bodies.end())
            bodies.push_back(id);
    wem::PhysicsBody parent = *owner.physics.body(bodies[bodies.size() - 2]);
    wem::PhysicsBody child = *owner.physics.body(bodies.back());
    // The one higher in the tree holds the other, whichever was picked first.
    const auto over = [&](u32 high, u32 low) {
        for (u32 at = owner.nodes.nodes[low].parent; at < owner.nodes.size(); at = owner.nodes.nodes[at].parent)
            if (at == high)
                return true;
        return false;
    };
    if (over(child.node, parent.node))
        std::swap(parent, child);
    const Figure figure(owner);
    owner.physics.joints.push_back(JointFor(owner.physics, figure, parent, child));
    if (made)
        made->push_back(owner.physics.joints.back().id);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RetypeJoint(wem::Document& document, u32 model, u32 id, wem::JointKind kind) {
    const u32 ids[1] = {id};
    return RetypeJoints(document, model, ids, kind);
}

PhysicsEdit RetypeJoints(wem::Document& document, u32 model, std::span<const u32> ids, wem::JointKind kind) {
    if (model >= document.models.size())
        return {};
    wem::Model& owner = document.models[model];
    PhysicsState before = CapturePhysics(document, model);
    std::optional<Figure> figure;
    for (const u32 id : ids) {
        const wem::PhysicsJoint* found = owner.physics.joint(id);
        const wem::PhysicsBody* a = found ? owner.physics.body(found->bodyA) : nullptr;
        const wem::PhysicsBody* b = found ? owner.physics.body(found->bodyB) : nullptr;
        if (a == nullptr || b == nullptr || !Live(owner.nodes, a->node) || !Live(owner.nodes, b->node) ||
            found->kind == kind)
            continue;
        if (!figure)
            figure.emplace(owner);
        wem::PhysicsJoint& joint = *FindRecord(owner.physics.joints, id);
        // Where it stands stays; its frame turns to what the kind moves about.
        // A kind chosen by hand is the ragdoll tools' to leave (R§8.7).
        ShapeJoint(joint, *figure, *a, *b, kind, JointOrigin(owner, joint));
        joint.locked = true;
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit MirrorRecords(wem::Document& document, u32 model, std::span<const u32> ids,
                          wem::skinning::MirrorAxis axis, std::vector<u32>* made) {
    if (model >= document.models.size() || ids.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    wem::PhysicsSet& physics = owner.physics;
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<wem::skinning::BoneMirror> mirror = wem::skinning::BuildBoneMirror(tree, axis);
    const Matrix44f s = Reflection(axis);
    const auto partner = [&](u32 node) {
        return node < mirror.size() && mirror[node].source != wem::skinning::MirrorSource::None
                   ? mirror[node].node
                   : wem::kInvalidNode;
    };
    // A frame on @p from restated on @p to, reflected, its own handedness kept.
    const auto across = [&](const Matrix44f& frame, u32 from, u32 to) {
        return s * frame * NodeFrame(tree, from) * s * wem::AffineInverse(NodeFrame(tree, to));
    };
    const std::set<u32> picked(ids.begin(), ids.end());

    // Bodies first: what the joints and rigs then map through.
    std::map<u32, u32> bodyOf;
    const std::vector<wem::PhysicsBody> sources = physics.bodies;
    for (const wem::PhysicsBody& source : sources) {
        const u32 to = partner(source.node);
        if (picked.count(source.id) == 0 || !Live(tree, to) || to == source.node)
            continue;
        wem::PhysicsBody copy = source;
        const Matrix44f point = NodeFrame(tree, source.node) * s * wem::AffineInverse(NodeFrame(tree, to));
        for (wem::PhysicsShape& shape : copy.shapes) {
            if (shape.kind == wem::PhysicsShapeKind::Capsule && shape.points.size() == 2) {
                const Matrix44f full = shape.transform * point;
                shape.points = {Through(full, shape.points[0]), Through(full, shape.points[1])};
                shape.transform = Matrix44f::identity();
                continue;
            }
            shape.transform = across(shape.transform, source.node, to);
            for (Vector3f& p : shape.points)
                p = Through(s, p);
            for (Vector3f& v : shape.vertices)
                v = Through(s, v);
            for (usize t = 0; t + 2 < shape.triangles.size(); t += 3)
                std::swap(shape.triangles[t + 1], shape.triangles[t + 2]);
        }
        copy.node = to;
        if (const wem::PhysicsBody* there = physics.firstBodyOn(to)) {
            copy.id = there->id;
            *physics.body(there->id) = copy;
        } else {
            copy.id = physics.allocateId();
            physics.bodies.push_back(copy);
            if (made)
                made->push_back(copy.id);
        }
        bodyOf[source.id] = copy.id;
    }
    // A body's mirror: the one just made, itself on the plane, or what its
    // node's mirror already carries.
    const auto mapped = [&](u32 id) {
        if (const auto found = bodyOf.find(id); found != bodyOf.end())
            return found->second;
        const wem::PhysicsBody* body = physics.body(id);
        if (body == nullptr)
            return 0u;
        const u32 to = partner(body->node);
        if (to == body->node)
            return id;
        const wem::PhysicsBody* there = Live(tree, to) ? physics.firstBodyOn(to) : nullptr;
        return there != nullptr ? there->id : 0u;
    };

    const std::vector<wem::PhysicsJoint> joints = physics.joints;
    for (const wem::PhysicsJoint& source : joints) {
        const bool wanted = picked.count(source.id) != 0 || bodyOf.count(source.bodyA) != 0 ||
                            bodyOf.count(source.bodyB) != 0;
        const u32 a = mapped(source.bodyA), b = mapped(source.bodyB);
        const wem::PhysicsBody* fromA = physics.body(source.bodyA);
        const wem::PhysicsBody* fromB = physics.body(source.bodyB);
        const wem::PhysicsBody* toA = physics.body(a);
        const wem::PhysicsBody* toB = physics.body(b);
        if (!wanted || !fromA || !fromB || !toA || !toB || (a == source.bodyA && b == source.bodyB))
            continue;
        wem::PhysicsJoint copy = source;
        copy.bodyA = a;
        copy.bodyB = b;
        copy.frameA = across(source.frameA, fromA->node, toA->node);
        copy.frameB = across(source.frameB, fromB->node, toB->node);
        // The reflection turns a twist round.
        copy.lower = -source.upper;
        copy.upper = -source.lower;
        const auto there = std::find_if(physics.joints.begin(), physics.joints.end(), [&](const wem::PhysicsJoint& j) {
            return j.bodyA == a && j.bodyB == b;
        });
        if (there != physics.joints.end()) {
            copy.id = there->id;
            *there = copy;
        } else {
            copy.id = physics.allocateId();
            physics.joints.push_back(copy);
            if (made)
                made->push_back(copy.id);
        }
    }

    const std::vector<wem::ClothCollider> colliders = physics.colliders;
    for (const wem::ClothCollider& source : colliders) {
        const u32 to = partner(source.node);
        if (picked.count(source.id) == 0 || !Live(tree, source.node) || !Live(tree, to) || to == source.node)
            continue;
        wem::ClothCollider copy = source;
        copy.id = physics.allocateId();
        copy.node = to;
        copy.transform = across(source.transform, source.node, to);
        physics.colliders.push_back(copy);
        for (wem::Cloth& cloth : physics.cloths)
            if (std::find(cloth.colliders.begin(), cloth.colliders.end(), source.id) != cloth.colliders.end())
                cloth.colliders.push_back(copy.id);
        for (wem::SoftBody& soft : physics.soft)
            if (std::find(soft.colliders.begin(), soft.colliders.end(), source.id) != soft.colliders.end())
                soft.colliders.push_back(copy.id);
        if (made)
            made->push_back(copy.id);
    }

    for (wem::PhysicsRig& rig : physics.rigs) {
        const std::vector<u32> members = rig.bodies;
        for (const u32 id : members)
            if (const auto found = bodyOf.find(id);
                found != bodyOf.end() && std::find(rig.bodies.begin(), rig.bodies.end(), found->second) == rig.bodies.end())
                rig.bodies.push_back(found->second);
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RigFromStage(wem::Document& document, u32 model, u32 stage, std::vector<u32>* made) {
    if (CanRigFromStage(document, model, stage) != nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    const std::vector<u32> driven = owner.poseStages[stage].driven;
    for (const u32 node : driven)
        if (!Live(tree, node))
            return {};

    wem::PhysicsRig rig;
    rig.id = owner.physics.allocateId();
    rig.name = owner.poseStages[stage].name;
    rig.start = wem::RigStart::Animated;
    const Figure figure(owner);
    const u32 parent = tree.nodes[driven.front()].parent;
    std::vector<u32> hung = driven;
    if (Live(tree, parent))
        hung.push_back(parent);
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, OwnersOf(tree, Bodied(owner, hung)).link);
    const auto bodyOn = [&](u32 node, const Capsule& capsule, wem::BodyMotion motion) {
        if (const wem::PhysicsBody* existing = owner.physics.firstBodyOn(node))
            return existing->id;
        wem::PhysicsBody body = NewBody(owner.physics, node, CapsuleShape(tree, node, capsule));
        body.motion = motion;
        MaterialForGame(document, body);
        owner.physics.bodies.push_back(body);
        if (made)
            made->push_back(body.id);
        return body.id;
    };
    // The stage's chain: each bone to the next, the last along its own bone.
    std::vector<u32> chain;
    for (usize k = 0; k < driven.size(); ++k) {
        std::optional<Vector3f> toward;
        if (k + 1 < driven.size())
            toward = PivotOf(tree, driven[k + 1]);
        chain.push_back(bodyOn(driven[k],
                               FitCapsule(PivotOf(tree, driven[k]), clouds[driven[k]], toward, 0.75f, 1.0f,
                                          EditSize(document, 1.0f)),
                               wem::BodyMotion::Dynamic));
    }
    rig.bodies = chain;
    // Hung from what the chain's parent does in the animation.
    std::vector<u32> hangs = chain;
    if (Live(tree, parent)) {
        Capsule small = FitCapsule(PivotOf(tree, driven.front()), clouds[driven.front()], std::nullopt, 0.75f, 1.0f,
                                   EditSize(document, 1.0f));
        small.radius *= 0.5f;
        small.a = small.b = PivotOf(tree, parent);
        hangs.insert(hangs.begin(), bodyOn(parent, small, wem::BodyMotion::Kinematic));
    }
    for (usize k = 1; k < hangs.size(); ++k) {
        const wem::PhysicsBody a = *owner.physics.body(hangs[k - 1]);
        const wem::PhysicsBody b = *owner.physics.body(hangs[k]);
        if (Joined(owner.physics, a.id, b.id))
            continue;
        wem::PhysicsJoint joint;
        joint.id = owner.physics.allocateId();
        joint.bodyA = a.id;
        joint.bodyB = b.id;
        ShapeJoint(joint, figure, a, b, wem::JointKind::Spherical, PivotOf(tree, b.node));
        owner.physics.joints.push_back(joint);
        if (made)
            made->push_back(joint.id);
    }
    owner.poseStages[stage].rig = rig.id;
    if (made)
        made->push_back(rig.id);
    owner.physics.rigs.push_back(std::move(rig));
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit AddColliders(wem::Document& document, u32 model, std::span<const u32> nodes, std::vector<u32>* made) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    // Each bone's own vertices, as *Bone's vertices* fits a body (§5.3), at its
    // default Influence: a torso's collider stops at the torso and leaves the
    // hips and legs to their own. A bone that moves none takes the skin handed
    // up to it, as before.
    std::optional<std::vector<std::vector<Vector3f>>> shared;
    for (const u32 node : nodes) {
        if (!Live(owner.nodes, node))
            continue;
        std::vector<Vector3f> cloud = BoneCloud(owner, node, 0.25f);
        if (cloud.empty()) {
            if (!shared)
                shared = CloudsOf(figure, OwnersOf(owner.nodes, Bodied(owner, nodes)).link);
            cloud = (*shared)[node];
        }
        const wem::PhysicsShape shape =
            CapsuleShape(owner.nodes, node,
                         FitCapsule(PivotOf(owner.nodes, node), cloud, figure.Toward(node), 0.75f, 1.0f,
                                    EditSize(document, 1.0f)));
        wem::ClothCollider collider;
        collider.id = owner.physics.allocateId();
        collider.node = node;
        collider.kind = wem::ClothColliderKind::Capsule;
        collider.transform = wem::CapsuleFrame(shape.points[0], shape.points[1], collider.length);
        collider.radius = shape.radius;
        owner.physics.colliders.push_back(collider);
        for (wem::Cloth& cloth : owner.physics.cloths)
            cloth.colliders.push_back(collider.id);
        for (wem::SoftBody& soft : owner.physics.soft)
            soft.colliders.push_back(collider.id);
        if (made)
            made->push_back(collider.id);
    }
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit MakeCloth(wem::Document& document, u32 model, u32 mesh, u32 section, std::vector<u32>* made) {
    if (CanMakeCloth(document, model, mesh, section) != nullptr)
        return {};
    // A whole section: Make cloth from faces with every face of it chosen.
    const std::vector<u32> faces = wem::SectionFaces(document.models[model].meshes[mesh], section);
    PhysicsState before = CapturePhysics(document, model, false, true);
    wem::Diagnostics ignored;
    const u32 id = wem::MakeClothFromFaces(document, model, mesh, faces,
                                           wem::DefaultClothRecipe(document.models[model], mesh, faces), ignored);
    if (id == 0) {
        WritePhysics(document, before, model);
        return {};
    }
    if (made)
        made->push_back(id);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit RemoveRecords(wem::Document& document, u32 model, std::span<const u32> ids) {
    if (model >= document.models.size() || ids.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    wem::PhysicsSet& physics = owner.physics;
    const std::set<u32> gone(ids.begin(), ids.end());
    std::vector<u32> bodies;
    for (const wem::PhysicsBody& body : physics.bodies)
        if (gone.count(body.id) != 0)
            bodies.push_back(body.id);
    std::vector<u32> removed = wem::RemovePhysicsBodies(physics, bodies);
    const auto drop = [&](auto& records) {
        std::erase_if(records, [&](const auto& record) {
            if (gone.count(record.id) == 0)
                return false;
            removed.push_back(record.id);
            return true;
        });
    };
    drop(physics.joints);
    drop(physics.colliders);
    drop(physics.cloths);
    drop(physics.rigs);
    for (wem::Cloth& cloth : physics.cloths)
        std::erase_if(cloth.colliders, [&](u32 id) { return gone.count(id) != 0; });
    for (wem::SoftBody& soft : physics.soft)
        std::erase_if(soft.colliders, [&](u32 id) { return gone.count(id) != 0; });
    wem::Diagnostics ignored;
    wem::InvalidatePhysicsChannels(owner.animChannels, removed, ignored);
    wem::DetachPoseStages(owner.poseStages, removed);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetBody(wem::Document& document, u32 model, const wem::PhysicsBody& value) {
    return SetRecord(document, model, &wem::PhysicsSet::bodies, value);
}

PhysicsEdit SetRecords(wem::Document& document, u32 model, std::span<const wem::PhysicsBody> bodies,
                       std::span<const wem::PhysicsJoint> joints) {
    if (model >= document.models.size())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::PhysicsSet& physics = document.models[model].physics;
    for (const wem::PhysicsBody& value : bodies)
        if (wem::PhysicsBody* record = FindRecord(physics.bodies, value.id))
            *record = value;
    for (const wem::PhysicsJoint& value : joints)
        if (wem::PhysicsJoint* record = FindRecord(physics.joints, value.id))
            *record = value;
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit SetJoint(wem::Document& document, u32 model, const wem::PhysicsJoint& value) {
    return SetRecord(document, model, &wem::PhysicsSet::joints, value);
}

PhysicsEdit SetCollider(wem::Document& document, u32 model, const wem::ClothCollider& value) {
    return SetRecord(document, model, &wem::PhysicsSet::colliders, value);
}

PhysicsEdit SetCloth(wem::Document& document, u32 model, const wem::Cloth& value) {
    return SetRecord(document, model, &wem::PhysicsSet::cloths, value);
}

PhysicsEdit SetRig(wem::Document& document, u32 model, const wem::PhysicsRig& value) {
    return SetRecord(document, model, &wem::PhysicsSet::rigs, value);
}

u32 WritePins(wem::Model& model, u32 mesh, std::span<const u32> vertices, bool movable) {
    if (mesh >= model.meshes.size())
        return 0;
    const std::span<u8> layer = model.meshes[mesh].attributes.getOrCreate<u8>(
        geom::names::kClothMovable, geom::Domain::Vertex, geom::AttrType::Bool);
    const u8 value = movable ? 1 : 0;
    u32 changed = 0;
    for (const u32 v : vertices) {
        if (v >= layer.size() || layer[v] == value)
            continue;
        layer[v] = value;
        ++changed;
    }
    return changed;
}

std::vector<u8> CageVertices(const wem::Model& model, const wem::Cloth& cloth) {
    if (cloth.cage.mesh >= model.meshes.size())
        return {};
    return SectionVertices(model.meshes[cloth.cage.mesh], cloth.cage.section);
}

} // namespace whiteout::flakes::edit
