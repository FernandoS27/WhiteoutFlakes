#include "edit/physics_ragdoll.h"

#include "edit/physics_fit.h"
#include "edit/physics_tune.h"

#include <whiteout/models/wem/physics/materials.h>
#include <whiteout/models/wem/physics/references.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace whiteout::flakes::edit {

namespace {

using namespace fit;

/// A spine or neck bone this much of the figure short folds into the link
/// above: a short link between two heavy ones is what a solver cannot hold.
constexpr f32 kShortLink = 0.12f;

bool SameShape(const wem::PhysicsShape& a, const wem::PhysicsShape& b) {
    return wem::ReflectBytes(a) == wem::ReflectBytes(b);
}

wem::PhysicsRig* RigIn(wem::PhysicsSet& physics, u32 id) {
    const auto found = std::find_if(physics.rigs.begin(), physics.rigs.end(),
                                    [&](const wem::PhysicsRig& rig) { return rig.id == id; });
    return found != physics.rigs.end() ? &*found : nullptr;
}

/// The recipe column a bone's shape comes from (§8.3).
wem::PhysicsShapeKind KindOf(const wem::RagdollRecipe& recipe, wem::RigRole role, bool prop) {
    if (prop)
        return recipe.props;
    switch (role) {
    case wem::RigRole::Body:
    case wem::RigRole::Spine:
        return recipe.torso;
    case wem::RigRole::Neck:
    case wem::RigRole::Head:
        return recipe.head;
    default:
        return recipe.limbs;
    }
}

/// @p kind fitted to @p cloud on @p node, as the recipe fits (§8.8). A capsule
/// is `FitCapsule`'s own, the fit *Ragdoll from rig* has always made.
wem::PhysicsShape ShapeOn(const wem::NodeTree& tree, u32 node, wem::PhysicsShapeKind kind,
                          std::span<const Vector3f> cloud, std::optional<Vector3f> toward,
                          const wem::RagdollRecipe& recipe) {
    if (kind == wem::PhysicsShapeKind::Capsule)
        return CapsuleShape(tree, node, FitCapsule(PivotOf(tree, node), cloud, toward, recipe.tightness, recipe.thickness));
    FitParams params;
    params.tightness = recipe.tightness;
    params.thickness = recipe.thickness;
    params.hullPoints = recipe.hullPoints;
    return FitShape(kind, tree, node, cloud, toward, params);
}

/// Every body's node in @p physics, but those of @p skip, and @p more: what
/// owns skin. Read from the physics being written, never the model's.
std::vector<u8> LinkedIn(const wem::PhysicsSet& physics, u32 count, std::span<const u32> more,
                         std::span<const u32> skip) {
    std::vector<u8> linked(count, 0);
    for (const wem::PhysicsBody& body : physics.bodies)
        if (body.node < count && std::find(skip.begin(), skip.end(), body.id) == skip.end())
            linked[body.node] = 1;
    for (const u32 node : more)
        if (node < count)
            linked[node] = 1;
    return linked;
}

/// §8.2's links: the figure, less the clavicles and the short torso links.
std::vector<u32> FigureLinks(const Figure& figure, bool fold) {
    const wem::NodeTree& tree = figure.tree;
    std::vector<u32> links;
    for (u32 node = 0; node < tree.size(); ++node) {
        if (figure.figure[node] == 0)
            continue;
        const wem::RigRole role = figure.Role(node);
        const u32 next = figure.ChainChild(node);
        const bool torso = role == wem::RigRole::Body || role == wem::RigRole::Spine || role == wem::RigRole::Neck;
        const bool shortLink = next != wem::kInvalidNode &&
                               (PivotOf(tree, next) - PivotOf(tree, node)).length() < kShortLink * figure.height;
        const bool folds =
            role == wem::RigRole::Clavicle || (fold && figure.above[node] != wem::kInvalidNode && torso && shortLink);
        if (!folds)
            links.push_back(node);
    }
    return links;
}

/// W§9.1's prop rule, by size: skin the figure does not own, enough of it to
/// be a thing and less than half the figure's (a mount is another figure),
/// and not a root at the origin that rides nothing (a gib pile).
bool PropSized(const Figure& figure, u32 node, usize stray, usize figureSkin) {
    const wem::NodeTree& tree = figure.tree;
    const u32 rides = tree.nodes[node].rig.ridesWith;
    return stray >= 8 && stray * 2 <= figureSkin && Live(tree, node) &&
           !(rides >= tree.size() && PivotOf(tree, node).length() < 1e-3f * figure.height);
}

usize SkinOf(const std::vector<std::vector<Vector3f>>& clouds) {
    usize total = 0;
    for (const std::vector<Vector3f>& cloud : clouds)
        total += cloud.size();
    return total;
}

/// The points, as links and props (§8.3). The figure's own links among them
/// are links; any other is a prop when the figure does not own its skin -- a
/// sword, or a clavicle at the root with no link above -- else a link, as a
/// tail is. With no figure link at all every point is a link, chained by the
/// tree.
struct Points {
    std::vector<u32> links;
    std::vector<u32> props;
    bool Has(u32 node) const {
        return std::find(links.begin(), links.end(), node) != links.end() ||
               std::find(props.begin(), props.end(), node) != props.end();
    }
};

Points Classify(const Figure& figure, const wem::PhysicsSet& physics, std::span<const u32> bones,
                std::span<const u32> skip, const wem::RagdollRecipe& recipe) {
    const wem::NodeTree& tree = figure.tree;
    const std::vector<u32> own = FigureLinks(figure, recipe.foldShortLinks);
    Points points;
    std::vector<u32> outside;
    for (const u32 node : bones) {
        if (!Live(tree, node) || points.Has(node) ||
            std::find(outside.begin(), outside.end(), node) != outside.end())
            continue;
        (std::find(own.begin(), own.end(), node) != own.end() ? points.links : outside).push_back(node);
    }
    if (points.links.empty()) {
        points.links = std::move(outside);
        return points;
    }
    const Owners owners = OwnersOf(tree, LinkedIn(physics, tree.size(), points.links, skip));
    const std::vector<std::vector<Vector3f>> strays = CloudsOf(figure, owners.stray);
    const usize figureSkin = SkinOf(CloudsOf(figure, owners.link));
    std::sort(outside.begin(), outside.end());
    for (const u32 node : outside)
        (PropSized(figure, node, strays[node].size(), figureSkin) ? points.props : points.links).push_back(node);
    return points;
}

/// The body on @p node in @p rig, when it has one.
u32 MemberOn(const wem::PhysicsSet& physics, const wem::PhysicsRig& rig, u32 node) {
    for (const u32 id : rig.bodies)
        if (const wem::PhysicsBody* body = physics.body(id); body != nullptr && body->node == node)
            return id;
    return 0;
}

bool IsMember(const wem::PhysicsRig& rig, u32 id) {
    return std::find(rig.bodies.begin(), rig.bodies.end(), id) != rig.bodies.end();
}

/// The rig's joint holding @p body, from another member, when there is one.
wem::PhysicsJoint* JointAbove(wem::PhysicsSet& physics, const wem::PhysicsRig& rig, u32 body) {
    for (wem::PhysicsJoint& joint : physics.joints)
        if (joint.bodyB == body && IsMember(rig, joint.bodyA))
            return &joint;
    return nullptr;
}

/// One Build or Update, over the physics it writes.
struct Run {
    const wem::Model& model;
    const Figure& figure;
    wem::PhysicsSet& physics;
    wem::PhysicsRig& rig;
    const wem::RagdollRecipe& recipe;
    const wem::RagdollRecipe& old;
    bool refitAll = false;
    std::vector<u32>* made = nullptr;
    RagdollPlan plan;
    /// Every record that went, for the channels and stages that name them.
    std::vector<u32> gone;

    const wem::NodeTree& Tree() const {
        return model.nodes;
    }

    void Made(u32 id) {
        if (made)
            made->push_back(id);
    }

    /// A new body with the recipe's material, or the body already on @p node.
    u32 BodyOn(u32 node, wem::PhysicsShape shape) {
        if (const wem::PhysicsBody* existing = physics.firstBodyOn(node))
            return existing->id;
        wem::PhysicsBody body = NewBody(physics, node, std::move(shape));
        // The recipe's material (D2), and its drag, a little more than the
        // preset's so a limb does not swing as long.
        ApplyPreset(body, recipe.material);
        body.linearDamping = recipe.linearDamping;
        body.angularDamping = recipe.angularDamping;
        physics.bodies.push_back(body);
        Made(body.id);
        ++plan.added;
        plan.shapes.push_back({physics.bodies.back().shapes.front(), node, false});
        return body.id;
    }

    /// Build's joint from @p holder to @p body (§8.3, step 4).
    void Join(const wem::PhysicsBody& holder, const wem::PhysicsBody& body) {
        wem::PhysicsJoint joint;
        if (recipe.hinges) {
            joint = JointFor(physics, figure, holder, body);
        } else {
            joint.id = physics.allocateId();
            joint.bodyA = holder.id;
            joint.bodyB = body.id;
            ShapeJoint(joint, figure, holder, body, wem::JointKind::ConeTwist, PivotOf(Tree(), body.node));
        }
        if (recipe.range != static_cast<u8>(RangePreset::Normal))
            ApplyRange(joint, figure, holder, body, static_cast<RangePreset>(recipe.range));
        if (recipe.collideConnected)
            joint.collideConnected = true;
        physics.joints.push_back(joint);
        Made(joint.id);
    }

    /// Body @p id and every joint on it gone from the physics and every rig.
    void Remove(u32 id) {
        const wem::PhysicsBody* body = physics.body(id);
        if (body == nullptr)
            return;
        plan.shapes.push_back({body->shapes.empty() ? wem::PhysicsShape{} : body->shapes.front(), body->node, true});
        ++plan.removed;
        for (const wem::PhysicsJoint& joint : physics.joints)
            if (joint.bodyA == id && joint.locked && IsMember(rig, joint.bodyB))
                ++plan.lockedRebuilt;
        const u32 ids[] = {id};
        for (const u32 went : wem::RemovePhysicsBodies(physics, ids))
            gone.push_back(went);
        std::erase(rig.bodies, id);
    }

    /// Member @p id refitted to @p cloud, in its own kind or @p column's.
    void Refit(u32 id, std::span<const Vector3f> cloud, std::optional<Vector3f> toward,
               std::optional<wem::PhysicsShapeKind> column) {
        wem::PhysicsBody* body = physics.body(id);
        if (body == nullptr || body->shapes.empty())
            return;
        if (body->locked) {
            ++plan.lockedKept;
            return;
        }
        wem::PhysicsShape shape =
            ShapeOn(Tree(), body->node, column.value_or(body->shapes.front().kind), cloud, toward, recipe);
        shape.material = body->shapes.front().material;
        shape.gameFlags = body->shapes.front().gameFlags;
        if (SameShape(shape, body->shapes.front()))
            return;
        body->shapes.front() = std::move(shape);
        ++plan.refitted;
        plan.shapes.push_back({body->shapes.front(), body->node, false});
    }

    /// Where a point's shape points (§8.3): the figure's way for a figure
    /// bone, else its one point below, else its first child.
    std::optional<Vector3f> TowardOf(u32 node, const Points& points) const {
        if (figure.figure[node] != 0)
            return figure.Toward(node);
        u32 below = wem::kInvalidNode, count = 0;
        for (const u32 other : points.links) {
            u32 at = Tree().nodes[other].parent;
            while (at < Tree().size() && !points.Has(at))
                at = Tree().nodes[at].parent;
            if (at == node) {
                below = other;
                ++count;
            }
        }
        if (count == 1 && (PivotOf(Tree(), below) - PivotOf(Tree(), node)).length() > 1e-4f)
            return PivotOf(Tree(), below);
        return figure.Toward(node);
    }

    /// The nearest ancestor of @p node with a member body.
    u32 HolderOf(u32 node) const {
        for (u32 at = Tree().nodes[node].parent, guard = 0; at < Tree().size() && guard <= Tree().size();
             at = Tree().nodes[at].parent, ++guard)
            if (const u32 id = MemberOn(physics, rig, at))
                return id;
        return 0;
    }

    /// The link member nearest @p centre by its capsule, within a quarter of
    /// the figure: where a prop with nothing to ride is held.
    u32 NearestLink(const Vector3f& centre, std::span<const u32> links) const {
        u32 holder = wem::kInvalidNode;
        f32 nearest = 0.25f * figure.height;
        for (const u32 id : links) {
            const wem::PhysicsBody* body = physics.body(id);
            if (body == nullptr || body->shapes.empty() || body->shapes.front().kind != wem::PhysicsShapeKind::Capsule)
                continue;
            const Matrix44f frame = NodeFrame(Tree(), body->node);
            const auto [a, b] = wem::CapsuleEnds(body->shapes.front());
            const Vector3f pa = Through(frame, a), pb = Through(frame, b);
            const Vector3f ab = pb - pa;
            const f32 t = ab.length() > 1e-6f ? std::clamp((centre - pa).dot(ab) / ab.dot(ab), 0.0f, 1.0f) : 0.0f;
            const f32 d = std::max((centre - (pa + ab * t)).length() - body->shapes.front().radius * ScaleOf(frame), 0.0f);
            if (d <= nearest) {
                nearest = d;
                holder = body->node;
            }
        }
        return holder;
    }

    void Go(std::span<const u32> bones);
};

void Run::Go(std::span<const u32> bones) {
    const wem::NodeTree& tree = Tree();
    const std::vector<u32> before = rig.bodies;
    // What the members were: their share of the skin before, to tell a
    // member whose neighbours came or went (§8.4).
    std::vector<u32> wereNodes;
    for (const u32 id : before)
        if (const wem::PhysicsBody* body = physics.body(id))
            wereNodes.push_back(body->node);
    const Points were = Classify(figure, physics, wereNodes, before, old);
    const Owners wereOwners = OwnersOf(tree, LinkedIn(physics, tree.size(), were.links, before));
    const std::vector<std::vector<Vector3f>> wereClouds = CloudsOf(figure, wereOwners.link);
    const std::vector<std::vector<Vector3f>> wereStrays = CloudsOf(figure, wereOwners.stray);

    const Points points = Classify(figure, physics, bones, before, recipe);
    // A member whose bone is no longer a point goes, with its joints.
    for (const u32 id : before)
        if (const wem::PhysicsBody* body = physics.body(id); body == nullptr || !points.Has(body->node))
            Remove(id);

    const Owners owners = OwnersOf(tree, LinkedIn(physics, tree.size(), points.links, rig.bodies));
    const std::vector<std::vector<Vector3f>> clouds = CloudsOf(figure, owners.link);
    const bool fit = recipe.tightness != old.tightness || recipe.thickness != old.thickness ||
                     recipe.hullPoints != old.hullPoints;

    // The links, parents first, each joined to its nearest member above.
    for (const u32 node : ParentsFirst(tree, points.links)) {
        const wem::PhysicsShapeKind column = KindOf(recipe, figure.Role(node), false);
        const std::optional<Vector3f> toward = TowardOf(node, points);
        u32 id = MemberOn(physics, rig, node);
        if (id == 0) {
            id = BodyOn(node, ShapeOn(tree, node, column, clouds[node], toward, recipe));
            rig.bodies.push_back(id);
        } else {
            const bool rekind = column != KindOf(old, figure.Role(node), false);
            if (rekind || fit || refitAll || clouds[node] != wereClouds[node])
                Refit(id, clouds[node], toward, rekind ? std::optional(column) : std::nullopt);
        }
        const wem::PhysicsBody body = *physics.body(id);
        const u32 holder = HolderOf(node);
        if (wem::PhysicsJoint* above = JointAbove(physics, rig, id)) {
            // Kept while its holder is; a locked one even when the holder
            // moved, as long as the holder is still a member.
            if (above->bodyA == holder)
                continue;
            if (above->locked) {
                ++plan.lockedKept;
                continue;
            }
            const u32 was = above->id;
            std::erase_if(physics.joints, [&](const wem::PhysicsJoint& joint) { return joint.id == was; });
            gone.push_back(was);
            ++plan.rejoined;
        } else if (holder != 0 && std::find(before.begin(), before.end(), id) != before.end()) {
            ++plan.rejoined;
        }
        if (holder == 0 || Joined(physics, holder, id))
            continue;
        Join(*physics.body(holder), body);
    }

    // The props, each welded to what holds it: what it rides, else its
    // parent's link, else the link nearest where it is held.
    const std::vector<std::vector<Vector3f>> strays = CloudsOf(figure, owners.stray);
    const std::vector<u32> links = rig.bodies;
    for (const u32 node : points.props) {
        const u32 rides = tree.nodes[node].rig.ridesWith;
        u32 holderNode = wem::kInvalidNode;
        if (rides < tree.size())
            holderNode = owners.link[rides];
        if (holderNode == wem::kInvalidNode && tree.nodes[node].parent < tree.size())
            holderNode = owners.link[tree.nodes[node].parent];
        if (holderNode == wem::kInvalidNode)
            holderNode = NearestLink(PivotOf(tree, node), links);
        const u32 heldId = holderNode < tree.size() ? MemberOn(physics, rig, holderNode) : 0;
        const u32 member = MemberOn(physics, rig, node);
        if (heldId == 0) {
            // Its holder is not a point: left out (§8.3, step 6).
            ++plan.propsLeftOut;
            if (member != 0)
                Remove(member);
            continue;
        }
        if (member != 0) {
            const wem::PhysicsShapeKind column = KindOf(recipe, wem::RigRole::None, true);
            const bool rekind = column != KindOf(old, wem::RigRole::None, true);
            if (rekind || fit || refitAll || strays[node] != wereStrays[node])
                Refit(member, strays[node], std::nullopt, rekind ? std::optional(column) : std::nullopt);
            continue;
        }
        // A copy before the prop's body is made, which may move the list.
        const wem::PhysicsBody heldBody = *physics.body(heldId);
        const usize had = physics.bodies.size();
        const u32 id =
            BodyOn(node, ShapeOn(tree, node, KindOf(recipe, wem::RigRole::None, true), strays[node], std::nullopt, recipe));
        rig.bodies.push_back(id);
        // No heavier than what holds it: a greatsword on a hand is a lever no
        // joint holds.
        if (physics.bodies.size() > had) {
            wem::PhysicsBody& fresh = *physics.body(id);
            const f32 carried = MassOf(tree, fresh), holding = MassOf(tree, heldBody);
            if (carried > holding && holding > 0.0f)
                for (wem::PhysicsShape& shape : fresh.shapes)
                    shape.material.density *= holding / carried;
        }
        const wem::PhysicsBody prop = *physics.body(id);
        if (Joined(physics, heldBody.id, prop.id))
            continue;
        wem::PhysicsJoint weld;
        weld.id = physics.allocateId();
        weld.bodyA = heldBody.id;
        weld.bodyB = prop.id;
        ShapeJoint(weld, figure, heldBody, prop, wem::JointKind::Weld, PivotOf(tree, node));
        physics.joints.push_back(weld);
        Made(weld.id);
    }

    // The recipe's joints: its kinds, range and collision on every unlocked
    // joint between members but a prop's weld (§8.4).
    const bool joints = recipe.range != old.range || recipe.hinges != old.hinges ||
                        recipe.collideConnected != old.collideConnected;
    if (joints)
        for (wem::PhysicsJoint& joint : physics.joints) {
            if (!IsMember(rig, joint.bodyA) || !IsMember(rig, joint.bodyB) || joint.kind == wem::JointKind::Weld)
                continue;
            if (joint.locked) {
                ++plan.lockedKept;
                continue;
            }
            const wem::PhysicsBody a = *physics.body(joint.bodyA), b = *physics.body(joint.bodyB);
            const wem::JointKind kind = recipe.hinges ? KindFor(figure.Role(b.node)) : wem::JointKind::ConeTwist;
            ShapeJoint(joint, figure, a, b, kind, PivotOf(tree, b.node));
            if (recipe.range != static_cast<u8>(RangePreset::Normal))
                ApplyRange(joint, figure, a, b, static_cast<RangePreset>(recipe.range));
            joint.collideConnected = recipe.collideConnected;
            ++plan.rejoined;
        }

    // The recipe's material moves only the members still on the old one's.
    if (recipe.material != old.material || recipe.linearDamping != old.linearDamping ||
        recipe.angularDamping != old.angularDamping)
        for (const u32 id : rig.bodies) {
            wem::PhysicsBody* body = physics.body(id);
            if (body == nullptr || !body->sc2 || body->sc2->physicsMaterial != old.material ||
                body->linearDamping != old.linearDamping || body->angularDamping != old.angularDamping)
                continue;
            ApplyPreset(*body, recipe.material);
            body->linearDamping = recipe.linearDamping;
            body->angularDamping = recipe.angularDamping;
            ++plan.refitted;
        }
    rig.recipe = recipe;
}

wem::RagdollRecipe RecipeOf(const wem::PhysicsRig& rig) {
    return rig.recipe.value_or(wem::RagdollRecipe{});
}

/// Update of rig @p rig in @p document, as one entry.
PhysicsEdit Update(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                   const wem::RagdollRecipe& recipe, bool refitAll, RagdollPlan* summary) {
    if (model >= document.models.size() || document.models[model].physics.rig(rig) == nullptr)
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    wem::PhysicsSet physics = owner.physics;
    wem::PhysicsRig& target = *RigIn(physics, rig);
    const wem::RagdollRecipe old = RecipeOf(target);
    Run run{owner, figure, physics, target, recipe, old, refitAll, nullptr, {}, {}};
    run.Go(bones);
    owner.physics = std::move(physics);
    wem::Diagnostics ignored;
    wem::InvalidatePhysicsChannels(owner.animChannels, run.gone, ignored);
    wem::DetachPoseStages(owner.poseStages, run.gone);
    if (summary)
        *summary = std::move(run.plan);
    return FinishPhysics(document, model, std::move(before));
}

} // namespace

std::vector<u32> SelectFigure(const wem::Model& model, const wem::RagdollRecipe& recipe) {
    const Figure figure(model);
    std::vector<u32> bones = FigureLinks(figure, recipe.foldShortLinks);
    if (!recipe.weldProps || bones.empty())
        return bones;
    // The props are what a Build over the links and every bone of the prop
    // rule's size welds: finding a holder needs the links' fitted bodies.
    const wem::NodeTree& tree = model.nodes;
    const Owners owners = OwnersOf(tree, LinkedIn(model.physics, tree.size(), bones, {}));
    const std::vector<std::vector<Vector3f>> strays = CloudsOf(figure, owners.stray);
    const usize figureSkin = SkinOf(CloudsOf(figure, owners.link));
    std::vector<u32> sized = bones;
    for (u32 node = 0; node < tree.size(); ++node)
        if (std::find(bones.begin(), bones.end(), node) == bones.end() &&
            PropSized(figure, node, strays[node].size(), figureSkin))
            sized.push_back(node);
    wem::PhysicsSet scratch = model.physics;
    wem::PhysicsRig rig;
    rig.id = scratch.allocateId();
    Run run{model, figure, scratch, rig, recipe, recipe, false, nullptr, {}, {}};
    run.Go(sized);
    const usize links = bones.size();
    for (const u32 id : rig.bodies)
        if (const wem::PhysicsBody* body = scratch.body(id);
            body != nullptr && std::find(bones.begin(), bones.begin() + links, body->node) == bones.begin() + links)
            bones.push_back(body->node);
    return bones;
}

RagdollPlan PlanRagdoll(const wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                        const wem::RagdollRecipe& recipe) {
    if (model >= document.models.size())
        return {};
    const wem::Model& owner = document.models[model];
    const Figure figure(owner);
    wem::PhysicsSet physics = owner.physics;
    wem::PhysicsRig fresh;
    wem::PhysicsRig* target = rig != 0 ? RigIn(physics, rig) : nullptr;
    if (target == nullptr) {
        fresh.id = physics.allocateId();
        target = &fresh;
    }
    const wem::RagdollRecipe old = target == &fresh ? recipe : RecipeOf(*target);
    Run run{owner, figure, physics, *target, recipe, old, false, nullptr, {}, {}};
    run.Go(bones);
    for (const u32 id : target->bodies)
        if (owner.physics.body(id) != nullptr &&
            std::none_of(owner.physics.rigs.begin(), owner.physics.rigs.end(), [&](const wem::PhysicsRig& each) {
                return std::find(each.bodies.begin(), each.bodies.end(), id) != each.bodies.end();
            }))
            ++run.plan.adopted;
    return std::move(run.plan);
}

PhysicsEdit BuildRagdoll(wem::Document& document, u32 model, std::span<const u32> bones,
                         const wem::RagdollRecipe& recipe, wem::RigStart start, const char* rigName,
                         std::vector<u32>* made, RagdollPlan* summary) {
    if (model >= document.models.size() || bones.empty())
        return {};
    PhysicsState before = CapturePhysics(document, model);
    wem::Model& owner = document.models[model];
    const Figure figure(owner);
    wem::PhysicsSet physics = owner.physics;
    wem::PhysicsRig rig;
    rig.id = physics.allocateId();
    rig.name = rigName;
    rig.start = start;
    Run run{owner, figure, physics, rig, recipe, recipe, false, made, {}, {}};
    run.Go(bones);
    if (rig.bodies.empty())
        return {};
    if (made)
        made->push_back(rig.id);
    physics.rigs.push_back(std::move(rig));
    owner.physics = std::move(physics);
    if (summary)
        *summary = std::move(run.plan);
    return FinishPhysics(document, model, std::move(before));
}

PhysicsEdit UpdateRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                          const wem::RagdollRecipe& recipe, RagdollPlan* summary) {
    return Update(document, model, rig, bones, recipe, false, summary);
}

PhysicsEdit AddToRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones) {
    if (model >= document.models.size() || document.models[model].physics.rig(rig) == nullptr)
        return {};
    std::vector<u32> points = RagdollBones(document.models[model], rig);
    for (const u32 node : bones)
        if (std::find(points.begin(), points.end(), node) == points.end())
            points.push_back(node);
    return Update(document, model, rig, points, RecipeOf(*document.models[model].physics.rig(rig)), false, nullptr);
}

PhysicsEdit RemoveFromRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones) {
    if (model >= document.models.size() || document.models[model].physics.rig(rig) == nullptr)
        return {};
    std::vector<u32> points = RagdollBones(document.models[model], rig);
    std::erase_if(points, [&](u32 node) { return std::find(bones.begin(), bones.end(), node) != bones.end(); });
    return Update(document, model, rig, points, RecipeOf(*document.models[model].physics.rig(rig)), false, nullptr);
}

PhysicsEdit RefitAll(wem::Document& document, u32 model, u32 rig) {
    if (model >= document.models.size() || document.models[model].physics.rig(rig) == nullptr)
        return {};
    const std::vector<u32> points = RagdollBones(document.models[model], rig);
    return Update(document, model, rig, points, RecipeOf(*document.models[model].physics.rig(rig)), true, nullptr);
}

PhysicsEdit DeleteRagdoll(wem::Document& document, u32 model, u32 rig) {
    if (model >= document.models.size() || document.models[model].physics.rig(rig) == nullptr)
        return {};
    std::vector<u32> ids = document.models[model].physics.rig(rig)->bodies;
    ids.push_back(rig);
    return RemoveRecords(document, model, ids);
}

PhysicsEdit GrowRagdoll(wem::Document& document, u32 model, u32 rig, std::span<const u32> bones,
                        const char* rigName, std::vector<u32>* made) {
    if (model >= document.models.size())
        return {};
    const wem::PhysicsRig* found = document.models[model].physics.rig(rig);
    if (found != nullptr && !found->bodies.empty())
        return AddToRagdoll(document, model, rig, bones);
    const wem::RagdollRecipe recipe = found != nullptr ? RecipeOf(*found) : wem::RagdollRecipe{};
    const std::vector<u32> figure =
        bones.empty() ? SelectFigure(document.models[model], recipe) : std::vector<u32>(bones.begin(), bones.end());
    if (found != nullptr)
        return UpdateRagdoll(document, model, rig, figure, recipe);
    return BuildRagdoll(document, model, figure, recipe, wem::RigStart::OnDeath, rigName, made);
}

PhysicsEdit RagdollFromRig(wem::Document& document, u32 model, const char* rigName, std::vector<u32>* made) {
    if (CanRagdollFromRig(document, model) != nullptr)
        return {};
    const wem::RagdollRecipe recipe;
    return BuildRagdoll(document, model, SelectFigure(document.models[model], recipe), recipe, wem::RigStart::OnDeath,
                        rigName, made);
}

std::vector<u32> RagdollBones(const wem::Model& model, u32 rig) {
    std::vector<u32> bones;
    if (const wem::PhysicsRig* found = model.physics.rig(rig))
        for (const u32 id : found->bodies)
            if (const wem::PhysicsBody* body = model.physics.body(id);
                body != nullptr && std::find(bones.begin(), bones.end(), body->node) == bones.end())
                bones.push_back(body->node);
    return bones;
}

u32 ChosenRagdoll(const wem::PhysicsSet& physics, u32 chosen) {
    if (chosen == 0 || physics.rig(chosen) != nullptr)
        return chosen;
    return DefaultRagdoll(physics);
}

std::vector<PhysicsPick> PointPicks(std::span<const u32> bones) {
    std::vector<PhysicsPick> picks;
    for (const u32 node : bones)
        picks.push_back({PhysicsPick::Kind::Bone, node});
    return picks;
}

u32 DefaultRagdoll(const wem::PhysicsSet& physics) {
    for (const wem::PhysicsRig& rig : physics.rigs)
        if (rig.start == wem::RigStart::OnDeath)
            return rig.id;
    return physics.rigs.empty() ? 0 : physics.rigs.front().id;
}

} // namespace whiteout::flakes::edit
