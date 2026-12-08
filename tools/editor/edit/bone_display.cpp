#include "edit/bone_display.h"

#include "edit/node_limbs.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

void Apply(wem::NodeTree& tree, const DisplayRecords& records) {
    for (const auto& [node, display] : records)
        if (node < tree.size())
            tree.nodes[node].display = display;
}

/// A vertex counts toward a bone's size from this share of it: a vertex the
/// bone barely moves says little about where the bone is.
constexpr f32 kSizeWeight = 0.05f;

/// One weighted vertex: where it is at rest, and how much of it a bone moves.
struct Weighted {
    Vector3f at{0, 0, 0};
    f32 weight = 0.0f;
};

/// Every vertex's influences, a rigid section's vertices whole on its node,
/// normalised as the renderer divides.
struct Bindings {
    std::vector<Vector3f> at;
    std::vector<std::vector<geom::Influence>> influences;
    /// Per vertex, the bone that carries it as part of a rigid island, or
    /// `wem::kInvalidNode` (see `Carriers`).
    std::vector<u32> carrier;
};

/// A vertex moved by one bone at this share or more is moved by it alone.
constexpr f32 kAlone = 0.99f;

/// Per vertex of @p mesh, the bone that carries it: the one that moves it alone,
/// where every vertex joined to it by faces, or standing where it stands, is
/// moved by one bone alone too, that one or another. Such an island is a rigid
/// thing, a weapon, a hero's glow or a machine's plates cut into pieces, and
/// what a bone carries of it is no body of the bone's: sized by it, the bone
/// is as big as the thing, or runs from a pivot left anywhere out to its piece
/// (RIGGING §4). One vertex two bones share makes the island a skin.
std::vector<u32> Carriers(const wem::Mesh& mesh, const Bindings& bindings) {
    const u32 count = static_cast<u32>(bindings.at.size());
    std::vector<u32> root(count);
    for (u32 v = 0; v < count; ++v)
        root[v] = v;
    const auto find = [&](u32 v) {
        while (root[v] != v)
            v = root[v] = root[root[v]];
        return v;
    };
    const auto join = [&](u32 a, u32 b) {
        a = find(a);
        b = find(b);
        if (a != b)
            root[std::max(a, b)] = std::min(a, b);
    };
    const geom::FaceSet& faces = mesh.faceSet();
    usize cursor = 0;
    for (usize f = 0; f < faces.faceCount(); ++f) {
        const u32 valence = faces.faceValence[f];
        for (u32 i = 1; i < valence; ++i) {
            const u32 a = faces.cornerVertex[cursor];
            const u32 b = faces.cornerVertex[cursor + i];
            if (a < count && b < count)
                join(a, b);
        }
        cursor += valence;
    }
    // A seam splits one surface into vertices standing at the same place.
    std::vector<u32> order(count);
    for (u32 v = 0; v < count; ++v)
        order[v] = v;
    const auto key = [&](u32 v) { return std::tuple(bindings.at[v].x, bindings.at[v].y, bindings.at[v].z); };
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return key(a) < key(b); });
    for (u32 i = 1; i < count; ++i)
        if (key(order[i]) == key(order[i - 1]))
            join(order[i], order[i - 1]);

    std::vector<u32> alone(count, wem::kInvalidNode);
    std::vector<u8> shared(count, 0);
    for (u32 v = 0; v < count; ++v) {
        const std::vector<geom::Influence>& influences = bindings.influences[v];
        if (influences.empty())
            continue;
        for (const geom::Influence& one : influences)
            if (one.weight >= kAlone)
                alone[v] = one.bone;
        if (alone[v] == wem::kInvalidNode)
            shared[find(v)] = 1;
    }
    std::vector<u32> out(count, wem::kInvalidNode);
    for (u32 v = 0; v < count; ++v)
        if (!shared[find(v)])
            out[v] = alone[v];
    return out;
}

Bindings InfluencesOf(const wem::Mesh& mesh) {
    Bindings out;
    const std::span<const Vector3f> positions =
        mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    out.at.assign(positions.begin(), positions.end());
    out.influences.resize(positions.size());
    if (!mesh.skin.empty())
        for (u32 v = 0; v < positions.size() && v < mesh.skin.vertexCount(); ++v) {
            f32 total = 0.0f;
            for (const geom::Influence& one : mesh.skin.forVertex(v))
                if (one.weight > 0.0f) {
                    out.influences[v].push_back(one);
                    total += one.weight;
                }
            for (geom::Influence& one : out.influences[v])
                one.weight /= total;
        }
    // A rigid section binds every vertex of its faces to its node at weight 1.
    bool rigid = false;
    for (const wem::MeshSection& section : mesh.sections)
        rigid = rigid || section.rigidNode.has_value();
    if (!rigid)
        return out;
    const auto sectionOf = mesh.faceSections();
    const geom::FaceSet& faces = mesh.faceSet();
    usize cursor = 0;
    for (usize f = 0; f < faces.faceCount(); ++f) {
        const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
        const u32 valence = faces.faceValence[f];
        if (section < mesh.sections.size() && mesh.sections[section].rigidNode)
            for (u32 i = 0; i < valence; ++i)
                if (const u32 v = faces.cornerVertex[cursor + i]; v < out.influences.size() && out.influences[v].empty())
                    out.influences[v].push_back({*mesh.sections[section].rigidNode, 1.0f});
        cursor += valence;
    }
    return out;
}

Bindings BindingsOf(const wem::Mesh& mesh) {
    Bindings out = InfluencesOf(mesh);
    out.carrier = Carriers(mesh, out);
    return out;
}

std::vector<Bindings> BindingsOf(const wem::Model& model) {
    std::vector<Bindings> out;
    out.reserve(model.meshes.size());
    for (const wem::Mesh& mesh : model.meshes)
        out.push_back(BindingsOf(mesh));
    return out;
}

/// Every bone's weighted vertices, in one pass over the meshes, but for the
/// rigid islands' pieces each carries.
std::vector<std::vector<Weighted>> VerticesByBone(const std::vector<Bindings>& meshes, u32 bones) {
    std::vector<std::vector<Weighted>> out(bones);
    for (const Bindings& mesh : meshes)
        for (usize v = 0; v < mesh.influences.size(); ++v)
            for (const geom::Influence& one : mesh.influences[v])
                if (one.bone < bones && one.weight >= kSizeWeight && mesh.carrier[v] != one.bone)
                    out[one.bone].push_back({mesh.at[v], one.weight});
    return out;
}

Vector3f JointOf(const wem::NodeTree& tree, u32 node) {
    return tree.worldBind(node).translation;
}

/// The box round what a node and every node under it move: the part of the
/// model its limb is made of.
struct Reach {
    Vector3f lo{1e30f, 1e30f, 1e30f};
    Vector3f hi{-1e30f, -1e30f, -1e30f};

    bool empty() const {
        return lo.x > hi.x;
    }
    void add(const Vector3f& p) {
        lo = Vector3f{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = Vector3f{std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
};

std::vector<Reach> ReachOf(const wem::NodeTree& tree, const std::vector<Bindings>& meshes) {
    const u32 n = tree.size();
    std::vector<Reach> own(n);
    for (const Bindings& mesh : meshes)
        for (usize v = 0; v < mesh.influences.size(); ++v)
            for (const geom::Influence& one : mesh.influences[v])
                if (one.bone < n && one.weight >= kSizeWeight)
                    own[one.bone].add(mesh.at[v]);
    std::vector<Reach> out = own;
    for (u32 node = 0; node < n; ++node) {
        if (own[node].empty())
            continue;
        u32 steps = 0;
        for (u32 up = tree.nodes[node].parent; up < n && steps < n; up = tree.nodes[up].parent, ++steps) {
            out[up].add(own[node].lo);
            out[up].add(own[node].hi);
        }
    }
    return out;
}

/// Whether @p node's joint stands in what it and the nodes under it move, a
/// quarter of that box's size outside it at most. A pivot left off its mesh (a
/// part carried from the neck) is no joint of a limb; one that moves nothing
/// is taken at its word.
bool Stands(const wem::NodeTree& tree, std::span<const Reach> reach, u32 node) {
    const Reach& box = reach[node];
    if (box.empty())
        return true;
    const f32 margin = (box.hi - box.lo).length() * 0.25f;
    const Vector3f j = JointOf(tree, node);
    return j.x >= box.lo.x - margin && j.y >= box.lo.y - margin && j.z >= box.lo.z - margin &&
           j.x <= box.hi.x + margin && j.y <= box.hi.y + margin && j.z <= box.hi.z + margin;
}

/// Of @p children, the one @p pick takes; `kInvalidNode` for none or several.
template <class Pick>
u32 OnlyOne(std::span<const u32> children, Pick&& pick) {
    u32 one = wem::kInvalidNode;
    for (const u32 child : children) {
        if (!pick(child))
            continue;
        if (one != wem::kInvalidNode)
            return wem::kInvalidNode;
        one = child;
    }
    return one;
}

/// Where a bone its skin gives no size goes on to, as a 3ds Max bone runs to
/// the next joint of its limb: its one limb child (node_limbs.h), linked or not.
/// Of several, the only one the limb goes on through, or where every one ends,
/// the only one that moves nothing: the nub Max ends a chain with, beside the
/// parts hung on the joint. Between joints that stand in what they move.
/// `kInvalidNode` where the limb ends or branches.
u32 ContinuedBy(const wem::NodeTree& tree, std::span<const Reach> reach, u32 bone) {
    if (!Stands(tree, reach, bone))
        return wem::kInvalidNode;
    std::vector<u32> limbs;
    u32 twist = wem::kInvalidNode;
    u32 twists = 0;
    for (const u32 child : tree.children(bone)) {
        const wem::Node& one = tree.nodes[child];
        if (!IsLimbKind(one.kind) || IsPad(one) || !Stands(tree, reach, child))
            continue;
        if (IsTwist(one)) {
            twist = child;
            ++twists;
            continue;
        }
        limbs.push_back(child);
    }
    if (limbs.empty())
        return twists == 1 ? twist : wem::kInvalidNode;
    if (limbs.size() == 1)
        return limbs[0];
    const auto goesOn = [&](u32 child) {
        const auto below = tree.children(child);
        return std::any_of(below.begin(), below.end(), [&](u32 c) {
            return IsLimbKind(tree.nodes[c].kind) && !IsPad(tree.nodes[c]) && Stands(tree, reach, c);
        });
    };
    if (std::any_of(limbs.begin(), limbs.end(), goesOn))
        return OnlyOne(limbs, goesOn);
    return OnlyOne(limbs, [&](u32 child) { return reach[child].empty(); });
}

/// The weighted RMS distance of @p vertices from the line through @p from along
/// @p dir (unit), counting only those whose foot lies within [lo, hi] along it.
f32 RadialRms(std::span<const Weighted> vertices, const Vector3f& from, const Vector3f& dir, f32 lo, f32 hi) {
    f32 sum = 0.0f;
    f32 weights = 0.0f;
    for (const Weighted& one : vertices) {
        const Vector3f d = one.at - from;
        const f32 along = d.dot(dir);
        if (along < lo || along > hi)
            continue;
        sum += one.weight * (d - dir * along).length_squared();
        weights += one.weight;
    }
    return weights > 0.0f ? std::sqrt(sum / weights) : 0.0f;
}

/// Where a share @p q of @p vertices' weight lies along @p dir from @p from.
f32 Quantile(std::span<const Weighted> vertices, const Vector3f& from, const Vector3f& dir, f32 q) {
    std::vector<std::pair<f32, f32>> along;
    f32 total = 0.0f;
    for (const Weighted& one : vertices) {
        along.emplace_back((one.at - from).dot(dir), one.weight);
        total += one.weight;
    }
    std::sort(along.begin(), along.end());
    f32 seen = 0.0f;
    for (const auto& [t, w] : along) {
        seen += w;
        if (seen >= q * total)
            return t;
    }
    return along.empty() ? 0.0f : along.back().first;
}

/// The major axis of @p vertices' spread about @p centre, and its variance:
/// power iteration on the weighted covariance.
std::pair<Vector3f, f32> MajorAxis(std::span<const Weighted> vertices, const Vector3f& centre) {
    f32 c[3][3] = {};
    f32 weights = 0.0f;
    for (const Weighted& one : vertices) {
        const Vector3f d = one.at - centre;
        const f32 v[3] = {d.x, d.y, d.z};
        for (i32 r = 0; r < 3; ++r)
            for (i32 k = 0; k < 3; ++k)
                c[r][k] += one.weight * v[r] * v[k];
        weights += one.weight;
    }
    if (weights <= 0.0f)
        return {Vector3f{0, 0, 1}, 0.0f};
    Vector3f axis{0.577f, 0.577f, 0.577f};
    for (i32 step = 0; step < 32; ++step) {
        const Vector3f next{c[0][0] * axis.x + c[0][1] * axis.y + c[0][2] * axis.z,
                            c[1][0] * axis.x + c[1][1] * axis.y + c[1][2] * axis.z,
                            c[2][0] * axis.x + c[2][1] * axis.y + c[2][2] * axis.z};
        if (next.length_squared() < 1e-20f)
            break;
        axis = next.normalized();
    }
    const Vector3f spread{c[0][0] * axis.x + c[0][1] * axis.y + c[0][2] * axis.z,
                          c[1][0] * axis.x + c[1][1] * axis.y + c[1][2] * axis.z,
                          c[2][0] * axis.x + c[2][1] * axis.y + c[2][2] * axis.z};
    return {axis, spread.dot(axis) / weights};
}

/// Half the RMS radius reads as a body inside the mesh it moves, not around
/// it; held between a fiftieth and a half of the length, so a sliver or a
/// ball of vertices never turns a bone into a needle or a blob.
f32 WidthOf(f32 rms, f32 length) {
    if (rms <= 0.0f || length <= 0.0f)
        return 0.0f;
    return std::clamp(rms * 0.5f, length * 0.02f, length * 0.5f);
}

wem::NodeDisplay Fit(const wem::NodeTree& tree, std::span<const Weighted> vertices, std::span<const Reach> reach,
                     u32 bone) {
    wem::NodeDisplay display = tree.nodes[bone].display;
    display.source = wem::DisplaySource::Skin;
    display.width = 0.0f;
    display.height = 0.0f;
    display.tip = Vector3f{0, 0, 0};
    const Vector3f joint = JointOf(tree, bone);
    const Matrix44f toLocal = Matrix44f::inverse(wem::ToMatrix(tree.worldBind(bone)));
    const auto tipTo = [&](const Vector3f& world) {
        return whiteout::transform_point(world, toLocal);
    };

    // Toward the linked body child where there is one: the body runs there,
    // and the tip keeps the same look should the child be unlinked later.
    if (const u32 child = BodyChildOf(tree, bone); child < tree.size()) {
        const Vector3f to = JointOf(tree, child);
        const f32 length = (to - joint).length();
        if (length > 1e-6f) {
            const Vector3f dir = (to - joint) / length;
            display.tip = tipTo(to);
            display.width = WidthOf(RadialRms(vertices, joint, dir, -0.15f * length, 1.15f * length), length);
        }
        return display;
    }
    if (vertices.empty()) {
        // Nothing of the skin to size it by: it runs to the next joint of its
        // limb, as the 3ds Max bone it most likely was did.
        if (const u32 on = ContinuedBy(tree, reach, bone);
            on < tree.size() && (JointOf(tree, on) - joint).length() > 1e-6f)
            display.tip = tipTo(JointOf(tree, on));
        return display;
    }

    f32 weights = 0.0f;
    Vector3f centre{0, 0, 0};
    for (const Weighted& one : vertices) {
        centre = centre + one.at * one.weight;
        weights += one.weight;
    }
    centre = centre * (1.0f / weights);
    f32 spread = 0.0f;
    for (const Weighted& one : vertices)
        spread += one.weight * (one.at - centre).length_squared();
    spread = std::sqrt(spread / weights);

    Vector3f dir{0, 0, 1};
    f32 length = 0.0f;
    const Vector3f off = centre - joint;
    if (off.length() > std::max(0.2f * spread, 1e-6f)) {
        // The vertices stand off the joint: the bone runs out to them.
        dir = off.normalized();
        length = Quantile(vertices, joint, dir, 0.9f);
        if (length <= 0.0f)
            length = off.length() * 2.0f;
    } else {
        // They sit round the joint, an eyeball's on its centre: the bone lies
        // along their spread, pointing on from its parent.
        const auto [axis, variance] = MajorAxis(vertices, centre);
        dir = axis;
        length = 2.0f * std::sqrt(std::max(variance, 0.0f));
        const u32 parent = tree.nodes[bone].parent;
        if (parent < tree.size() && dir.dot(joint - JointOf(tree, parent)) < 0.0f)
            dir = dir * -1.0f;
    }
    if (length <= 1e-6f)
        return display;
    display.tip = tipTo(joint + dir * length);
    display.width = WidthOf(RadialRms(vertices, joint, dir, -0.15f * length, 1.15f * length), length);
    return display;
}

/// Per node, whether it shares a vertex with its parent; and whether the
/// model is weighted at all.
std::vector<u8> SharesWithParent(const wem::NodeTree& tree, const std::vector<Bindings>& meshes, bool* weighted) {
    std::vector<u8> shares(tree.size(), 0);
    *weighted = false;
    for (const Bindings& mesh : meshes)
        for (const std::vector<geom::Influence>& vertex : mesh.influences) {
            *weighted = *weighted || !vertex.empty();
            for (const geom::Influence& one : vertex) {
                if (one.bone >= tree.size())
                    continue;
                const u32 parent = tree.nodes[one.bone].parent;
                if (parent < tree.size())
                    for (const geom::Influence& other : vertex)
                        if (other.bone == parent)
                            shares[one.bone] = 1;
            }
        }
    return shares;
}

} // namespace

void Undo(wem::NodeTree& tree, const DisplayEdit& edit) {
    Apply(tree, edit.before);
}

void Redo(wem::NodeTree& tree, const DisplayEdit& edit) {
    Apply(tree, edit.after);
}

void Undo(wem::Document& document, const DisplayEdit& edit, u32 model) {
    if (model < document.models.size())
        Undo(document.models[model].nodes, edit);
}

void Redo(wem::Document& document, const DisplayEdit& edit, u32 model) {
    if (model < document.models.size())
        Redo(document.models[model].nodes, edit);
}

DisplayRecords CaptureDisplays(const wem::NodeTree& tree, std::span<const u32> nodes) {
    DisplayRecords out;
    for (const u32 node : nodes)
        if (node < tree.size())
            out.emplace_back(node, tree.nodes[node].display);
    return out;
}

DisplayEdit MakeDisplayEdit(const wem::NodeTree& tree, const DisplayRecords& before) {
    DisplayEdit edit;
    for (const auto& [node, display] : before) {
        if (node >= tree.size() || tree.nodes[node].display == display)
            continue;
        edit.before.emplace_back(node, display);
        edit.after.emplace_back(node, tree.nodes[node].display);
    }
    return edit;
}

wem::NodeDisplay FitBoneToSkin(const wem::Model& model, u32 bone) {
    if (bone >= model.nodes.size())
        return {};
    const std::vector<Bindings> meshes = BindingsOf(model);
    return Fit(model.nodes, VerticesByBone(meshes, model.nodes.size())[bone], ReachOf(model.nodes, meshes), bone);
}

DisplayEdit FitDisplayToSkin(wem::Model& model, std::span<const u32> nodes) {
    wem::NodeTree& tree = model.nodes;
    const DisplayRecords before = CaptureDisplays(tree, nodes);
    const std::vector<Bindings> meshes = BindingsOf(model);
    bool weighted = false;
    const std::vector<u8> shares = SharesWithParent(tree, meshes, &weighted);
    std::vector<u32> bones;
    for (const u32 node : nodes)
        if (node < tree.size() && tree.nodes[node].kind == wem::NodeKind::Bone)
            bones.push_back(node);
    // The links first, every one of them: a bone's size reads whether its
    // child is linked.
    for (const u32 bone : bones)
        tree.nodes[bone].display.linked = !weighted || tree.nodes[bone].parent >= tree.size() || shares[bone] != 0;
    const std::vector<std::vector<Weighted>> vertices = VerticesByBone(meshes, tree.size());
    const std::vector<Reach> reach = ReachOf(tree, meshes);
    std::vector<wem::NodeDisplay> fitted;
    fitted.reserve(bones.size());
    for (const u32 bone : bones)
        fitted.push_back(Fit(tree, vertices[bone], reach, bone));
    for (usize i = 0; i < bones.size(); ++i)
        tree.nodes[bones[i]].display = fitted[i];
    return MakeDisplayEdit(tree, before);
}

Vector3f TipAtLength(const wem::NodeTree& tree, u32 node, f32 length) {
    if (node >= tree.size() || length <= 0.0f)
        return Vector3f{0, 0, 0};
    const Vector3f tip = tree.nodes[node].display.tip;
    if (tip.length_squared() > 0.0f)
        return tip.normalized() * length;
    Vector3f dir{0, 0, 1};
    const u32 parent = tree.nodes[node].parent;
    if (parent < tree.size()) {
        const Vector3f joint = JointOf(tree, node);
        const Vector3f on = joint - JointOf(tree, parent);
        if (on.length_squared() > 1e-12f) {
            // One step on, brought into the node's frame, where the joint is
            // the origin.
            const Matrix44f toLocal = Matrix44f::inverse(wem::ToMatrix(tree.worldBind(node)));
            const Vector3f local = whiteout::transform_point(joint + on.normalized(), toLocal);
            if (local.length_squared() > 1e-12f)
                dir = local.normalized();
        }
    }
    return dir * length;
}

std::vector<u32> GradientColors(const wem::NodeTree& tree, std::span<const u32> nodes, u32 from, u32 to) {
    std::vector<u32> depth(nodes.size(), 0);
    for (usize i = 0; i < nodes.size(); ++i)
        for (u32 at = nodes[i] < tree.size() ? tree.nodes[nodes[i]].parent : wem::kInvalidNode;
             at < tree.size() && depth[i] <= tree.size(); at = tree.nodes[at].parent)
            ++depth[i];
    std::vector<u32> out(nodes.size(), from);
    if (nodes.empty())
        return out;
    const auto [lo, hi] = std::minmax_element(depth.begin(), depth.end());
    for (usize i = 0; i < nodes.size(); ++i) {
        const f32 t = *hi > *lo            ? static_cast<f32>(depth[i] - *lo) / static_cast<f32>(*hi - *lo)
                      : nodes.size() > 1 ? static_cast<f32>(i) / static_cast<f32>(nodes.size() - 1)
                                         : 0.0f;
        u32 color = 0;
        for (const u32 shift : {0u, 8u, 16u, 24u}) {
            const f32 a = static_cast<f32>((from >> shift) & 0xFFu);
            const f32 b = static_cast<f32>((to >> shift) & 0xFFu);
            color |= static_cast<u32>(std::clamp(a + (b - a) * t + 0.5f, 0.0f, 255.0f)) << shift;
        }
        out[i] = color;
    }
    return out;
}

void EnsureDisplay(wem::Model& model) {
    wem::NodeTree& tree = model.nodes;
    for (const wem::Node& node : tree.nodes)
        if (node.display.source != wem::DisplaySource::None)
            return;
    std::vector<u32> all(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        all[n] = n;
    FitDisplayToSkin(model, all);
    for (wem::Node& node : tree.nodes)
        if (node.display.source == wem::DisplaySource::None)
            node.display.source = wem::DisplaySource::Skin;
}

} // namespace whiteout::flakes::edit
