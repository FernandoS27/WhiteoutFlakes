#include "edit/physics_list.h"

#include "edit/physics_fit.h"
#include "edit/physics_forces.h"
#include "edit/physics_tune.h"
#include "localization.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <set>

namespace whiteout::flakes::edit {

namespace {

using Kind = PhysicsPick::Kind;
using Row = PhysicsListRow;

constexpr f32 kDegrees = 57.29578f;

std::string Lower(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string NodeName(const wem::NodeTree& tree, u32 node) {
    if (node >= tree.size())
        return "?";
    const wem::Node& self = tree.nodes[node];
    return self.name.empty() ? std::string(wem::ToString(self.kind)) : self.name;
}

/// @p pattern with one or two numbers, as a catalog sentence carries them.
std::string Format(const char* pattern, int a, int b = 0) {
    char text[160];
    std::snprintf(text, sizeof text, pattern, a, b);
    return text;
}

std::string ShapeWords(const wem::PhysicsBody& body, const char* (*tr)(const char*)) {
    if (body.shapes.size() == 1)
        return tr(ShapeKindKey(body.shapes.front().kind));
    return Format(tr("physics.list.shapes"), static_cast<int>(body.shapes.size()));
}

/// The joint holding @p body among @p within, the first in the list; else any
/// joint holding it.
const wem::PhysicsJoint* HolderOf(const wem::PhysicsSet& physics, u32 body, const std::set<u32>& within) {
    const wem::PhysicsJoint* any = nullptr;
    for (const wem::PhysicsJoint& joint : physics.joints) {
        if (joint.bodyB != body || joint.bodyA == body)
            continue;
        if (within.count(joint.bodyA) != 0)
            return &joint;
        if (any == nullptr)
            any = &joint;
    }
    return any;
}

struct Builder {
    const wem::Model& model;
    const PhysicsListFilter& filter;
    const char* (*tr)(const char*);
    wem::Game game;
    std::vector<Row> rows;

    Row LinkRow(const wem::PhysicsBody& body, const wem::PhysicsJoint* joint, u32 depth) const {
        Row row;
        row.kind = Row::Kind::Link;
        row.depth = depth;
        row.pick = PhysicsPick{Kind::Body, body.id};
        if (joint != nullptr && filter.joints) {
            row.jointPick = PhysicsPick{Kind::Joint, joint->id};
            row.joint = JointWords(*joint, tr);
        }
        row.name = NodeName(model.nodes, body.node);
        if (filter.bodies) {
            row.shape = ShapeWords(body, tr);
            row.state = tr(BodyStateKey(BodyStateOf(model.physics, body, game)));
            row.mass = fit::MassOf(model.nodes, body);
            row.weighed = true;
        }
        row.locked = body.locked;
        row.lockable = true;
        return row;
    }

    /// @p members as a forest by joints, each held body under the body that
    /// holds it first, at @p depth and below.
    void Forest(const std::vector<u32>& members, u32 depth) {
        const wem::PhysicsSet& physics = model.physics;
        const std::set<u32> within(members.begin(), members.end());
        std::set<u32> done;
        const auto visit = [&](auto&& self, u32 id, u32 at) -> void {
            if (!done.insert(id).second)
                return;
            const wem::PhysicsBody* body = physics.body(id);
            if (body == nullptr)
                return;
            rows.push_back(LinkRow(*body, HolderOf(physics, id, within), at));
            for (const wem::PhysicsJoint& joint : physics.joints)
                if (joint.bodyA == id && within.count(joint.bodyB) != 0 &&
                    HolderOf(physics, joint.bodyB, within) == &joint)
                    self(self, joint.bodyB, at + 1);
        };
        for (const u32 id : members) {
            const wem::PhysicsJoint* holder = HolderOf(physics, id, within);
            if (holder == nullptr || within.count(holder->bodyA) == 0)
                visit(visit, id, depth);
        }
        // What only a cycle of joints holds.
        for (const u32 id : members)
            visit(visit, id, depth);
    }

    void Heading(const std::string& name, std::optional<PhysicsPick> pick, std::string detail = {}) {
        Row row;
        row.kind = Row::Kind::Heading;
        row.name = name;
        row.pick = pick;
        row.detail = std::move(detail);
        rows.push_back(std::move(row));
    }

    void Ragdolls() {
        const wem::PhysicsSet& physics = model.physics;
        std::set<u32> rigged;
        for (const wem::PhysicsRig& rig : physics.rigs) {
            std::vector<u32> members;
            for (const u32 id : rig.bodies)
                if (physics.body(id) != nullptr && std::find(members.begin(), members.end(), id) == members.end())
                    members.push_back(id);
            rigged.insert(members.begin(), members.end());
            const std::set<u32> within(members.begin(), members.end());
            int joints = 0;
            for (const wem::PhysicsJoint& joint : physics.joints)
                joints += within.count(joint.bodyA) != 0 && within.count(joint.bodyB) != 0 ? 1 : 0;
            const i18n::FormatArg counts[] = {static_cast<int>(members.size()), joints};
            Heading(rig.name + "  (" + tr(RigStartKey(rig.start)) + ")", PhysicsPick{Kind::Rig, rig.id},
                    filter.format ? filter.format("physics.list.counts", {counts, 2}) : std::string());
            Forest(members, 1);
        }
        std::vector<u32> loose;
        for (const wem::PhysicsBody& body : physics.bodies)
            if (rigged.count(body.id) == 0)
                loose.push_back(body.id);
        if (!loose.empty()) {
            Heading(tr("physics.list.loose"), std::nullopt);
            Forest(loose, 1);
        }
    }

    void Bones() {
        const wem::NodeTree& tree = model.nodes;
        const wem::PhysicsSet& physics = model.physics;
        const auto visit = [&](auto&& self, u32 node, u32 depth) -> void {
            const wem::Node& self_node = tree.nodes[node];
            const bool shown = !self_node.removed &&
                               (self_node.kind == wem::NodeKind::Bone || self_node.kind == wem::NodeKind::Helper);
            if (shown) {
                Row row;
                row.kind = Row::Kind::Bone;
                row.depth = depth;
                row.pick = PhysicsPick{Kind::Bone, node};
                row.name = NodeName(tree, node);
                if (const wem::PhysicsBody* body = physics.firstBodyOn(node)) {
                    if (filter.bodies) {
                        row.shape = ShapeWords(*body, tr);
                        row.state = tr(BodyStateKey(BodyStateOf(physics, *body, game)));
                        for (const wem::PhysicsBody& on : physics.bodies)
                            row.mass += on.node == node ? fit::MassOf(tree, on) : 0.0f;
                        row.weighed = true;
                    }
                    row.locked = body->locked;
                    row.lockable = true;
                    const std::vector<u32> above = JointsAbove(physics, body->id);
                    if (!above.empty() && filter.joints) {
                        row.jointPick = PhysicsPick{Kind::Joint, above.front()};
                        row.joint = JointWords(*physics.joint(above.front()), tr);
                    }
                }
                rows.push_back(std::move(row));
            }
            for (const u32 child : tree.children(node))
                self(self, child, shown ? depth + 1 : depth);
        };
        for (const u32 root : tree.roots())
            visit(visit, root, 0);
    }

    /// A row per force field: its kind and volume, and its channels.
    void Forces() {
        const std::vector<u32> fields = ForceFieldsOf(model);
        if (fields.empty())
            return;
        Heading(tr("physics.list.forces"), std::nullopt);
        for (const u32 node : fields) {
            const wem::ForceFieldPayload& field = *ForceFieldOf(model, node);
            Row row;
            row.kind = Row::Kind::Force;
            row.depth = 1;
            row.pick = PhysicsPick{Kind::Force, node};
            row.name = NodeName(model.nodes, node);
            row.shape = std::string(tr(ForceKindKey(field.kind))) + " Â· " + tr(ForceVolumeKey(field.volume));
            for (u32 bit = 0; bit < kFirstWorldChannel + kWorldChannels; ++bit) {
                if ((field.channels >> bit & 1u) == 0)
                    continue;
                char word[64];
                if (bit < kFirstWorldChannel)
                    std::snprintf(word, sizeof word, tr("physics.channels.local_n"), static_cast<int>(bit + 1));
                else
                    std::snprintf(word, sizeof word, "%s", tr(WorldChannelKey(bit - kFirstWorldChannel)));
                row.state += (row.state.empty() ? "" : ", ") + std::string(word);
            }
            rows.push_back(std::move(row));
        }
    }

    void Flat() {
        const wem::PhysicsSet& physics = model.physics;
        if (filter.bodies && !physics.bodies.empty()) {
            Heading(tr("physics.list.bodies"), std::nullopt);
            for (const wem::PhysicsBody& body : physics.bodies) {
                Row row = LinkRow(body, nullptr, 1);
                row.kind = Row::Kind::Body;
                rows.push_back(std::move(row));
            }
        }
        if (filter.joints && !physics.joints.empty()) {
            Heading(tr("physics.list.joints"), std::nullopt);
            for (const wem::PhysicsJoint& joint : physics.joints) {
                const wem::PhysicsBody* a = physics.body(joint.bodyA);
                const wem::PhysicsBody* b = physics.body(joint.bodyB);
                Row row;
                row.kind = Row::Kind::Joint;
                row.depth = 1;
                row.pick = PhysicsPick{Kind::Joint, joint.id};
                row.jointPick = row.pick;
                row.name = NodeName(model.nodes, b ? b->node : wem::kInvalidNode) + " < " +
                           NodeName(model.nodes, a ? a->node : wem::kInvalidNode);
                row.joint = JointWords(joint, tr);
                row.locked = joint.locked;
                row.lockable = true;
                rows.push_back(std::move(row));
            }
        }
    }
};

bool Touches(const Row& row, const wem::Model& model, std::span<const PhysicsPick> picks) {
    const auto in = [&](const PhysicsPick& pick) { return std::find(picks.begin(), picks.end(), pick) != picks.end(); };
    if ((row.pick && in(*row.pick)) || (row.jointPick && in(*row.jointPick)))
        return true;
    // A body's row touches a pick of its bone.
    if (row.pick && row.pick->kind == Kind::Body)
        if (const wem::PhysicsBody* body = model.physics.body(row.pick->id))
            return in(PhysicsPick{Kind::Bone, body->node});
    return false;
}

} // namespace

const char* JointKindKey(wem::JointKind kind) {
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

const char* ShapeKindKey(wem::PhysicsShapeKind kind) {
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

const char* BodyStateKey(const wem::PhysicsBody& body) {
    return BodyStateKey(BodyStateOf(body));
}

std::string MaterialKey(u32 preset) {
    return "physics.material." + std::to_string(preset);
}

const char* BodyStateKey(BodyState state) {
    switch (state) {
    case BodyState::Dynamic:
        return "physics.state.dynamic";
    case BodyState::Follows:
        return "physics.state.follows";
    case BodyState::Static:
        return "physics.state.static";
    case BodyState::Inherit:
        return "physics.state.inherit";
    default:
        return "physics.state.custom";
    }
}

const char* RigStartKey(wem::RigStart start) {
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

std::string JointWords(const wem::PhysicsJoint& joint, const char* (*tr)(const char*)) {
    std::string out = tr(JointKindKey(joint.kind));
    char text[96];
    const auto degrees = [](f32 radians) { return static_cast<int>(std::lround(radians * kDegrees)); };
    switch (joint.kind) {
    case wem::JointKind::ConeTwist:
        if (!joint.limitEnabled)
            std::snprintf(text, sizeof text, " %d\xC2\xB0", degrees(joint.cone));
        else if (degrees(joint.lower) == -degrees(joint.upper))
            std::snprintf(text, sizeof text, " %d\xC2\xB0 \xC2\xB1%d\xC2\xB0", degrees(joint.cone), degrees(joint.upper));
        else
            std::snprintf(text, sizeof text, " %d\xC2\xB0 %d\xC2\xB0\xE2\x80\xA6%d\xC2\xB0", degrees(joint.cone),
                          degrees(joint.lower), degrees(joint.upper));
        return out + text;
    case wem::JointKind::Revolute:
        if (!joint.limitEnabled)
            return out;
        std::snprintf(text, sizeof text, " %d\xC2\xB0\xE2\x80\xA6%d\xC2\xB0", degrees(joint.lower),
                      degrees(joint.upper));
        return out + text;
    case wem::JointKind::Prismatic:
        if (!joint.limitEnabled)
            return out;
        std::snprintf(text, sizeof text, " %.3g\xE2\x80\xA6%.3g", static_cast<double>(joint.lower),
                      static_cast<double>(joint.upper));
        return out + text;
    default:
        return out;
    }
}

std::string MassWords(f32 mass) {
    static constexpr const char* kSteps[] = {"", "k", "M", "G", "T"};
    u32 step = 0;
    while (std::abs(mass) >= 999.5f && step + 1 < std::size(kSteps)) {
        mass /= 1000.0f;
        ++step;
    }
    char text[32];
    std::snprintf(text, sizeof text, "%.3g%s", static_cast<double>(mass), kSteps[step]);
    return text;
}

std::vector<PhysicsListRow> BuildPhysicsRows(const wem::Model& model, PhysicsListView view,
                                             const PhysicsListFilter& filter, const PhysicsSelection& selection,
                                             const char* (*tr)(const char*), std::span<const PhysicsPick> problems,
                                             wem::Game game) {
    Builder builder{model, filter, tr, game, {}};
    switch (view) {
    case PhysicsListView::Bones:
        builder.Bones();
        break;
    case PhysicsListView::Flat:
        builder.Flat();
        break;
    default:
        builder.Ragdolls();
        break;
    }
    builder.Forces();
    const std::string search = Lower(filter.search);
    const auto keep = [&](const Row& row) {
        // A kind toggled off drops the rows that carry nothing else; a bone's
        // row is the Bones view itself.
        if (view == PhysicsListView::Ragdoll && !filter.bodies && !row.jointPick && row.kind != Row::Kind::Force)
            return false;
        if (!search.empty()) {
            const std::string words = row.name + '\n' + row.joint + '\n' + row.shape + '\n' + row.state;
            if (Lower(filter.plain ? filter.plain(words) : words).find(search) == std::string::npos)
                return false;
        }
        if (filter.selectedOnly && !Touches(row, model, selection.items))
            return false;
        if (filter.problemsOnly && !Touches(row, model, problems))
            return false;
        return true;
    };
    std::vector<Row> out;
    std::vector<Row> under;
    std::optional<Row> heading;
    const auto flush = [&] {
        if (!under.empty()) {
            if (heading)
                out.push_back(std::move(*heading));
            for (Row& row : under)
                out.push_back(std::move(row));
        }
        under.clear();
        heading.reset();
    };
    for (Row& row : builder.rows) {
        if (row.kind == Row::Kind::Heading) {
            flush();
            heading = std::move(row);
            continue;
        }
        if (keep(row))
            under.push_back(std::move(row));
    }
    flush();
    return out;
}

} // namespace whiteout::flakes::edit
