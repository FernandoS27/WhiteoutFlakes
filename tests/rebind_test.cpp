// ============================================================================
// T4 — `Rebind`, the chokepoint (EDIT_MODE_TPOSE_DESIGN.md §5;
// EDIT_MODE_TPOSE_PLAN.md §7).
//
// The claim a re-bind lives or dies by: the animations come out looking the
// same. So this evaluates the rig the way the runtime does — `T(-p) * S * R *
// T(p + t)` composed up the chain, row vectors — before and after, at every
// key time AND at every midpoint between keys, and asks that the posed mesh has
// not moved.
//
// Then the rest of §5.1's table: no translation track gains a key, only
// rotation tracks do, `tcb` is untouched, no bone changes length, normals stay
// unit and a tangent's `w` keeps its sign. The conjugation's order gets a case
// of its own, because writing it the other way round is the single most likely
// bug in the phase and it costs hundreds of units rather than a rounding.
//
// The HD corpus where it is there; the fixtures below where it is not.
// ============================================================================

#include <whiteout/models/mdx/structures.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace whiteout;
namespace wem = ::whiteout::models::wem;
namespace fs = std::filesystem;

namespace {

constexpr f32 kPi = 3.14159265358979323846f;

fs::path MdlRoot() {
    if (const char* v = std::getenv("WDX_TEST_WC3_CORPUS"); v && *v)
        return fs::path(v);
    return fs::path("C:/Projects/WhiteoutLib/Corpus/MDL");
}

std::string Utf8(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::optional<wem::Document> ImportMdx(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)),
                                std::istreambuf_iterator<char>());
    if (bytes.empty())
        return std::nullopt;
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.importFromBytes(std::span<const u8>(bytes));
    if (!imported.ok() || imported.value->models.empty())
        return std::nullopt;
    return std::move(*imported.value);
}

Vector3f Turn(const Quaternion& q, const Vector3f& v) {
    const Vector3f u{q.x, q.y, q.z};
    const Vector3f t = ::whiteout::cross(u, v) * 2.0f;
    return v + t * q.w + ::whiteout::cross(u, t);
}

/// `T(-p) * S * R * T(p + t)` — the local matrix a pivot rig composes, row
/// vectors, stated here rather than borrowed so the gate does not measure the
/// code against itself.
Matrix44f PivotLocal(const wem::Transform& trs, const Vector3f& pivot) {
    Matrix44f out = wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, trs.rotation, trs.scale});
    const Vector3f moved = Turn(trs.rotation, Vector3f{-pivot.x * trs.scale.x,
                                                       -pivot.y * trs.scale.y,
                                                       -pivot.z * trs.scale.z});
    out.data[3][0] = moved.x + pivot.x + trs.translation.x;
    out.data[3][1] = moved.y + pivot.y + trs.translation.y;
    out.data[3][2] = moved.z + pivot.z + trs.translation.z;
    return out;
}

/// One node's animated TRS at @p ms of @p clip, straight off the sub-tracks.
struct Sampler {
    const wem::Document& document;
    u32 model = 0;
    u32 clip = 0;
    /// Per node, its three channel ids.
    std::vector<std::array<u32, 3>> channelOf;

    explicit Sampler(const wem::Document& d, u32 m, u32 c) : document(d), model(m), clip(c) {
        const wem::Model& owner = document.models[model];
        channelOf.assign(owner.nodes.size(), {wem::kInvalidIndex, wem::kInvalidIndex,
                                              wem::kInvalidIndex});
        for (const wem::AnimChannel& channel : owner.animChannels.channels) {
            if (channel.target.kind != wem::TrackTarget::Kind::Node ||
                channel.target.node >= channelOf.size())
                continue;
            const u32 slot = channel.target.channel == wem::Channel::Translation  ? 0
                             : channel.target.channel == wem::Channel::Rotation   ? 1
                             : channel.target.channel == wem::Channel::Scale      ? 2
                                                                                  : 3;
            if (slot < 3)
                channelOf[channel.target.node][slot] = channel.id;
        }
    }

    const wem::SubTrack* track(u32 channel) const {
        if (channel == wem::kInvalidIndex)
            return nullptr;
        for (const wem::SubTrackContainer& container : document.clips[clip].containers)
            for (const wem::SubTrack& one : container.subTracks)
                if (one.channel == channel)
                    return &one;
        return nullptr;
    }

    /// Every key time this node's three tracks hold, in seconds.
    std::vector<f32> times(u32 node) const {
        std::vector<f32> out;
        for (u32 slot = 0; slot < 3; ++slot)
            if (const wem::SubTrack* one = track(channelOf[node][slot]))
                out.insert(out.end(), one->times.begin(), one->times.end());
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    template <class T>
    static T At(const wem::SubTrack& one, f32 seconds, const T& fallback, bool slerp) {
        const u32 stride = wem::ValuesPerKey(one.interp);
        const std::size_t each = sizeof(T);
        const std::size_t count =
            std::min(one.times.size(), one.values.size() / (stride * each));
        if (count == 0)
            return fallback;
        const auto read = [&](std::size_t k) {
            T value{};
            std::memcpy(&value, one.values.data() + k * stride * each, each);
            return value;
        };
        if (seconds <= one.times.front())
            return read(0);
        if (seconds >= one.times[count - 1])
            return read(count - 1);
        std::size_t k = 0;
        while (k + 1 < count && one.times[k + 1] < seconds)
            ++k;
        const f32 span = one.times[k + 1] - one.times[k];
        const f32 alpha = span > 0 ? (seconds - one.times[k]) / span : 0.0f;
        const T a = read(k), b = read(k + 1);
        if (one.interp == wem::Interpolation::Step)
            return a;
        const f32* fa = reinterpret_cast<const f32*>(&a);
        const f32* fb = reinterpret_cast<const f32*>(&b);
        T out{};
        f32* fo = reinterpret_cast<f32*>(&out);
        const u32 parts = static_cast<u32>(each / sizeof(f32));
        f32 sign = 1.0f;
        if (slerp) {
            f32 dot = 0;
            for (u32 c = 0; c < parts; ++c)
                dot += fa[c] * fb[c];
            sign = dot < 0 ? -1.0f : 1.0f;
        }
        f32 length = 0;
        for (u32 c = 0; c < parts; ++c) {
            fo[c] = fa[c] + alpha * (sign * fb[c] - fa[c]);
            length += fo[c] * fo[c];
        }
        if (slerp && length > 1e-12f) {
            length = std::sqrt(length);
            for (u32 c = 0; c < parts; ++c)
                fo[c] /= length;
        }
        return out;
    }

    wem::Transform trs(u32 node, f32 seconds) const {
        wem::Transform out;
        if (const wem::SubTrack* one = track(channelOf[node][0]))
            out.translation = At<Vector3f>(*one, seconds, Vector3f{0, 0, 0}, false);
        if (const wem::SubTrack* one = track(channelOf[node][1]))
            out.rotation = At<Quaternion>(*one, seconds, Quaternion::identity(), true);
        if (const wem::SubTrack* one = track(channelOf[node][2]))
            out.scale = At<Vector3f>(*one, seconds, Vector3f{1, 1, 1}, false);
        return out;
    }

    Matrix44f world(u32 node, f32 seconds) const {
        const wem::NodeTree& tree = document.models[model].nodes;
        Matrix44f out = Matrix44f::identity();
        for (u32 at = node; at != wem::kInvalidNode;) {
            out = out * PivotLocal(trs(at, seconds), tree.nodes[at].pivot);
            const u32 parent = tree.nodes[at].parent;
            at = parent < tree.size() && parent != at ? parent : wem::kInvalidNode;
        }
        return out;
    }
};

Vector3f Apply(const Matrix44f& m, const Vector3f& p) {
    return Vector3f{p.x * m.data[0][0] + p.y * m.data[1][0] + p.z * m.data[2][0] + m.data[3][0],
                    p.x * m.data[0][1] + p.y * m.data[1][1] + p.z * m.data[2][1] + m.data[3][1],
                    p.x * m.data[0][2] + p.y * m.data[1][2] + p.z * m.data[2][2] + m.data[3][2]};
}

f32 ModelSize(const wem::Model& model) {
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    bool any = false;
    for (const wem::Mesh& mesh : model.meshes)
        for (const Vector3f& p : mesh.attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                               wem::geom::Domain::Vertex)) {
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            any = true;
        }
    if (!any)
        return 1.0f;
    const Vector3f span = high - low;
    return std::max(1.0f, std::max(span.x, std::max(span.y, span.z)));
}

/// A two-bone arm on a root, one clip, and a mesh bound rigidly to the elbow.
wem::Document Figure(bool withCollision, u32 collisionParent) {
    mdx::Model source;
    source.version = 800;
    source.modelName = "rebind";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 600;
    source.sequences.push_back(stand);

    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},
        {"L_upr_arm_bind_jnt", 0, Vector3f{0, 10, 60}},
        {"L_lwr_arm_bind_jnt", 1, Vector3f{10, 24, 52}},
        {"bone_hand_left", 2, Vector3f{18, 34, 44}},
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        mdx::Track<Quaternion>& turn = bone.node.rotationTracks;
        turn.isUsed = true;
        turn.interpolationType = mdx::InterpolationType::Linear;
        for (u32 k = 0; k < 7; ++k) {
            const f32 half = (5.0f + 12.0f * static_cast<f32>(k) + 3.0f * static_cast<f32>(b)) *
                             kPi / 360.0f;
            turn.timestamps.push_back(k * 100);
            turn.keys_data.push_back(Quaternion{0, std::sin(half), 0, std::cos(half)});
        }
        turn.keyCount = turn.timestamps.size();
        if (b == 0) {
            mdx::Track<Vector3f>& step = bone.node.translationTracks;
            step.isUsed = true;
            step.interpolationType = mdx::InterpolationType::Linear;
            for (u32 k = 0; k < 7; ++k) {
                step.timestamps.push_back(k * 100);
                step.keys_data.push_back(Vector3f{static_cast<f32>(k), 0, 0});
            }
            step.keyCount = step.timestamps.size();
        }
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    if (withCollision) {
        mdx::CollisionShape shape;
        shape.node.name = "collision";
        shape.node.objectId = static_cast<u32>(source.bones.size());
        shape.node.parentId = collisionParent;
        shape.type = mdx::CollisionShape::ShapeType::Box;
        shape.vertices.push_back(Vector3f{8, 20, 48});
        shape.vertices.push_back(Vector3f{14, 28, 56});
        source.collisionShapes.push_back(shape);
        source.pivotPoints.push_back(Vector3f{10, 24, 52});
    }

    mdx::Texture texture;
    texture.fileName = "textures/body.blp";
    source.textures.push_back(texture);
    mdx::Material material;
    mdx::Layer layer;
    layer.filterMode = mdx::Layer::FilterMode::None;
    layer.textureId = 0;
    layer.textureAnimationId = 0xFFFFFFFF;
    material.layers.push_back(layer);
    source.materials.push_back(material);
    mdx::Geoset geoset;
    geoset.vertexPositions = {Vector3f{10, 24, 52}, Vector3f{14, 28, 48}, Vector3f{12, 30, 50}};
    geoset.vertexNormals.assign(3, Vector3f{0, 0, 1});
    geoset.textureCoordinateSets.push_back({Vector2f{0, 0}, Vector2f{1, 0}, Vector2f{1, 1}});
    geoset.faces = {0, 1, 2};
    geoset.materialId = 0;
    geoset.matrixIndices = {2};
    geoset.matrixGroups = {1};
    geoset.vertexGroups.assign(3, 0);
    source.geosets.push_back(geoset);

    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::EnsureRig(imported.value->models.front());
    return std::move(*imported.value);
}

/// A rest that turns every bone by a quarter turn about +Y, about its own rest
/// point where the turns above it have left it — the shape `TPoseRest` builds.
std::vector<wem::Transform> TurnedRest(const wem::Model& model, f32 degrees) {
    const wem::NodeTree& tree = model.nodes;
    const Quaternion step = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, degrees * kPi / 180.0f);
    std::vector<wem::Transform> rest(tree.size());
    std::vector<Quaternion> carried(tree.size(), Quaternion::identity());
    std::vector<Vector3f> at(tree.size(), Vector3f{0, 0, 0});
    for (u32 n = 0; n < tree.size(); ++n) {
        const u32 parent = tree.nodes[n].parent;
        const bool hasParent = parent < tree.size() && parent != n;
        const Quaternion above = hasParent ? carried[parent] : Quaternion::identity();
        const Vector3f moved =
            hasParent ? at[parent] + Turn(above, tree.nodes[n].pivot - tree.nodes[parent].pivot)
                      : tree.nodes[n].pivot;
        const bool turns = tree.nodes[n].kind == wem::NodeKind::Bone;
        carried[n] = turns ? (step * above).normalized() : above;
        at[n] = moved;
        rest[n].translation = moved;
        rest[n].rotation = carried[n];
    }
    return rest;
}

} // namespace

namespace {

/// The rules these cases solve under: a strict T, band off. They test the
/// mechanics on rigs already in HD's pose, which the default canon (R§2)
/// would leave alone.
wem::TPoseRules Tee() {
    wem::TPoseRules rules;
    rules.canon = wem::TPoseCanon::StrictT();
    return rules;
}

} // namespace

TEST_CASE("a re-bind leaves every animated frame where it was", "[rebind][exact]") {
    wem::Document before = Figure(false, 0);
    wem::Document after = before;
    const std::vector<wem::Transform> rest = TurnedRest(after.models.front(), 25.0f);
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);
    REQUIRE(result.nodesMoved > 0);

    const Sampler was(before, 0, 0);
    const Sampler now(after, 0, 0);
    const wem::NodeTree& tree = before.models.front().nodes;
    const f32 size = ModelSize(before.models.front());
    f32 worst = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        std::vector<f32> times = was.times(n);
        // Every key time AND every midpoint: the claim is about the curve, not
        // about the keys, and a rewrite that is right only at the keys is a
        // rewrite that is wrong.
        const std::size_t keys = times.size();
        for (std::size_t k = 0; k + 1 < keys; ++k)
            times.push_back(0.5f * (times[k] + times[k + 1]));
        std::sort(times.begin(), times.end());
        for (const f32 t : times) {
            const Matrix44f a = was.world(n, t);
            const Matrix44f b = now.world(n, t);
            // A vertex bound to this node, posed both ways. `B(b)` is the
            // node's own move; the mesh went with it, so the posed point must
            // not have.
            const Quaternion turn = rest[n].rotation;
            const Vector3f from = tree.nodes[n].pivot;
            const Vector3f to = rest[n].translation;
            for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2},
                                         Vector3f{-4, 9, -6}}) {
                const Vector3f v = from + probe;
                const Vector3f moved = Turn(turn, v - from) + to;
                worst = std::max(worst, (Apply(b, moved) - Apply(a, v)).length() / size);
            }
        }
    }
    std::printf("[rebind] worst posed point %.3e of the model over every key and midpoint\n",
                static_cast<double>(worst));
    CHECK(worst < 1e-4f);
}

TEST_CASE("the conjugation has one order, and it is not the other one", "[rebind][order]") {
    // A case that exists to fail loudly. `q' = q_parent * q * conj(q_b)` is
    // what row vectors force; the reverse is what a reader expects, and it is
    // wrong by a limb's length rather than by a rounding.
    wem::Document before = Figure(false, 0);
    wem::Document after = before;
    const std::vector<wem::Transform> rest = TurnedRest(after.models.front(), 25.0f);
    REQUIRE(wem::Rebind(after, 0, rest).ok);

    const wem::NodeTree& tree = before.models.front().nodes;
    const Sampler was(before, 0, 0);
    const Sampler now(after, 0, 0);
    const f32 size = ModelSize(before.models.front());
    u32 node = wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == "bone_hand_left")
            node = n;
    REQUIRE(node != wem::kInvalidNode);

    const u32 parent = tree.nodes[node].parent;
    const Quaternion self = rest[node].rotation;
    const Quaternion above = rest[parent].rotation;
    // A key that does not turn about the same axis as the re-bind: two turns
    // about one axis commute, so a fixture whose every turn is about +Y
    // cannot tell the two orders apart and would pass either way.
    const Quaternion key = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.9f);
    const Quaternion right = above * key * self.conjugate();
    const Quaternion wrong = self.conjugate() * key * above;
    const Vector3f arm{0, 0, 10};
    const f32 apart = (Turn(right, arm) - Turn(wrong, arm)).length();
    std::printf("[rebind] the reversed conjugation is %.2f units out on a 10-unit arm\n",
                static_cast<double>(apart));
    CHECK(apart > 1.0f);

    // And the one the code wrote is the one that keeps the pose.
    const f32 t = 0.25f;
    const Vector3f probe = tree.nodes[node].pivot + Vector3f{3, 1, -2};
    const Vector3f moved = Turn(self, probe - tree.nodes[node].pivot) + rest[node].translation;
    CHECK((Apply(now.world(node, t), moved) - Apply(was.world(node, t), probe)).length() <
          1e-4f * size);
}

TEST_CASE("only rotation tracks gain keys, and tcb is not touched", "[rebind][keys]") {
    wem::Document before = Figure(false, 0);
    wem::Document after = before;
    // A TCB stream on the root, so the rewrite has one to leave alone.
    wem::SubTrack& root = after.clips.front().containers.front().subTracks.front();
    root.tcb.assign(root.times.size() * 3, 0.25f);
    const std::vector<f32> tcb = root.tcb;

    const auto count = [](const wem::Document& document, wem::Channel channel) {
        std::size_t tracks = 0, keys = 0;
        const wem::Model& model = document.models.front();
        for (const wem::Clip& clip : document.clips)
            for (const wem::SubTrackContainer& container : clip.containers)
                for (const wem::SubTrack& one : container.subTracks) {
                    const wem::AnimChannel* c = model.animChannels.find(one.channel);
                    if (c != nullptr && c->target.kind == wem::TrackTarget::Kind::Node &&
                        c->target.channel == channel) {
                        ++tracks;
                        keys += one.times.size();
                    }
                }
        return std::pair<std::size_t, std::size_t>{tracks, keys};
    };
    const auto wasT = count(before, wem::Channel::Translation);
    const auto wasR = count(before, wem::Channel::Rotation);

    const std::vector<wem::Transform> rest = TurnedRest(after.models.front(), 25.0f);
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);

    const auto nowT = count(after, wem::Channel::Translation);
    const auto nowR = count(after, wem::Channel::Rotation);
    // The translation rewrite is `t * L(parent)` and nothing else, so a track
    // that had no key gains none and a track that had keys keeps their number.
    CHECK(nowT == wasT);
    CHECK(nowR.first >= wasR.first);
    CHECK(after.clips.front().containers.front().subTracks.front().tcb == tcb);
}

TEST_CASE("a re-bind turns the rig and never stretches it", "[rebind][mesh]") {
    wem::Document before = Figure(false, 0);
    wem::Document after = before;
    const std::vector<wem::Transform> rest = TurnedRest(after.models.front(), 25.0f);
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);

    const wem::NodeTree& had = before.models.front().nodes;
    const wem::NodeTree& has = after.models.front().nodes;
    REQUIRE(has.size() == had.size());
    for (u32 n = 0; n < has.size(); ++n) {
        const u32 parent = had.nodes[n].parent;
        if (parent >= had.size())
            continue;
        CAPTURE(n);
        const f32 was = (had.nodes[n].pivot - had.nodes[parent].pivot).length();
        const f32 now = (has.nodes[n].pivot - has.nodes[parent].pivot).length();
        CHECK(std::fabs(now - was) < 1e-3f);
    }
    for (const wem::Mesh& mesh : after.models.front().meshes) {
        const std::span<const Vector3f> normals =
            mesh.attributes.get<Vector3f>(wem::geom::names::kNormal, wem::geom::Domain::Halfedge);
        // Only the halfedges a face owns: a boundary one carries no normal and
        // never did.
        wem::Mesh& writable = const_cast<wem::Mesh&>(mesh);
        writable.ensureConnectivity();
        const wem::geom::Topology& topology = mesh.topology();
        for (u32 h = 0; h < topology.halfedgeCount() && h < normals.size(); ++h)
            if (!topology.isBoundary(wem::geom::HalfedgeId{h}))
                CHECK(std::fabs(normals[h].length() - 1.0f) < 1e-5f);
    }
    CHECK(result.verticesMoved > 0);
    // Every vertex here is held by one bone, so the re-bind costs nothing at
    // all: the loss is a blended vertex being skinned twice, and there are
    // none. The corpus case below is where it is not zero.
    CHECK(result.worstVertexFraction == 0.0f);
}

TEST_CASE("the posed rest reads back before anything moves", "[rebind][grid]") {
    // Q3, "put the feet on the grid", is one translation on every rest
    // transform — and to know which translation, the figure has to be measured
    // where the re-bind is about to leave it, not where it stands now.
    wem::Document document = Figure(false, 0);
    const std::vector<wem::Transform> rest = TurnedRest(document.models.front(), 25.0f);
    const wem::Extent stands = wem::RestExtent(document.models.front(), rest);
    REQUIRE(stands.valid());

    wem::Document after = document;
    REQUIRE(wem::Rebind(after, 0, rest).ok);
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (const wem::Mesh& mesh : after.models.front().meshes)
        for (const Vector3f& p : mesh.attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                               wem::geom::Domain::Vertex)) {
            low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    // The reading and the move agree, which is the whole point of asking the
    // chokepoint rather than skinning the mesh a second time in the caller.
    CHECK(std::fabs(stands.minimum.z - low.z) < 1e-4f);
    CHECK(std::fabs(stands.maximum.z - high.z) < 1e-4f);
    CHECK(std::fabs(stands.minimum.x - low.x) < 1e-4f);
    CHECK(std::fabs(stands.maximum.y - high.y) < 1e-4f);

    // And the lift lands: adding it to every rest transform puts the low
    // corner on z = 0 and moves nothing else.
    std::vector<wem::Transform> lifted = rest;
    for (wem::Transform& one : lifted)
        one.translation.z -= stands.minimum.z;
    const wem::Extent onGrid = wem::RestExtent(document.models.front(), lifted);
    REQUIRE(onGrid.valid());
    CHECK(std::fabs(onGrid.minimum.z) < 1e-4f);
    CHECK(std::fabs((onGrid.maximum.z - onGrid.minimum.z) -
                    (stands.maximum.z - stands.minimum.z)) < 1e-4f);
    CHECK(std::fabs(onGrid.minimum.x - stands.minimum.x) < 1e-4f);
}

TEST_CASE("a collision shape under a turned node moves, and says so", "[rebind][shapes]") {
    // 9,834 of the corpus's 9,842 shapes hang off the root and none off an arm,
    // so the case that matters is hand-built.
    wem::Document under = Figure(true, 2); // parented to the elbow
    const wem::Extent was = [&] {
        for (const wem::Node& node : under.models.front().nodes.nodes)
            if (const auto* c = std::get_if<wem::CollisionPayload>(&node.payload))
                return c->shape.box;
        return wem::Extent{};
    }();
    const wem::RebindResult moved =
        wem::Rebind(under, 0, TurnedRest(under.models.front(), 25.0f));
    REQUIRE(moved.ok);
    CHECK(moved.shapesMoved == 1u);
    bool reported = false;
    for (const wem::RebindStructural& row : moved.cases)
        if (row.which == wem::RebindCase::CollisionShape)
            reported = true;
    CHECK(reported);
    for (const wem::Node& node : under.models.front().nodes.nodes)
        if (const auto* c = std::get_if<wem::CollisionPayload>(&node.payload))
            CHECK((c->shape.box.minimum - was.minimum).length() > 1e-3f);

    // One on the root does not move at all: its parent did not.
    wem::Document root = Figure(true, mdx::Node::NO_PARENT);
    const wem::Extent still = [&] {
        for (const wem::Node& node : root.models.front().nodes.nodes)
            if (const auto* c = std::get_if<wem::CollisionPayload>(&node.payload))
                return c->shape.box;
        return wem::Extent{};
    }();
    REQUIRE(wem::Rebind(root, 0, TurnedRest(root.models.front(), 25.0f)).ok);
    for (const wem::Node& node : root.models.front().nodes.nodes)
        if (const auto* c = std::get_if<wem::CollisionPayload>(&node.payload))
            CHECK((c->shape.box.minimum - still.minimum).length() < 1e-4f);
}

TEST_CASE("every structural case is reported, none worked around", "[rebind][structural]") {
    const auto has = [](const wem::RebindResult& result, wem::RebindCase which) {
        for (const wem::RebindStructural& row : result.cases)
            if (row.which == which)
                return true;
        return false;
    };
    {
        wem::Document document = Figure(false, 0);
        document.models.front().nodes.nodes[2].local.scale = Vector3f{1.0f, 2.0f, 1.0f};
        const wem::RebindResult result =
            wem::Rebind(document, 0, TurnedRest(document.models.front(), 25.0f));
        CHECK(has(result, wem::RebindCase::NonUniformScale));
    }
    {
        wem::Document document = Figure(false, 0);
        document.models.front().nodes.nodes[2].flags =
            document.models.front().nodes.nodes[2].flags | wem::NodeFlags::DontInheritRotation;
        const wem::RebindResult result =
            wem::Rebind(document, 0, TurnedRest(document.models.front(), 25.0f));
        CHECK(has(result, wem::RebindCase::DontInherit));
    }
    {
        wem::Document document = Figure(false, 0);
        document.models.front().nodes.nodes[2].flags =
            document.models.front().nodes.nodes[2].flags | wem::NodeFlags::Billboarded;
        const wem::RebindResult result =
            wem::Rebind(document, 0, TurnedRest(document.models.front(), 25.0f));
        CHECK(has(result, wem::RebindCase::Billboard));
    }
    {
        // A rest of the wrong length is refused, not half-applied.
        wem::Document document = Figure(false, 0);
        std::vector<wem::Transform> rest = TurnedRest(document.models.front(), 25.0f);
        rest.pop_back();
        const wem::RebindResult result = wem::Rebind(document, 0, rest);
        CHECK_FALSE(result.ok);
        CHECK(result.diagnostics.hasErrors());
    }
}

TEST_CASE("the HD corpus keeps its animations through a T-pose re-bind",
          "[rebind][exact][corpus]") {
    const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    std::optional<wem::Document> before = ImportMdx(path);
    if (!before) {
        WARN("no HD footman at " << Utf8(path));
        return;
    }
    wem::EnsureRig(before->models.front());
    wem::Document after = *before;
    const wem::TPoseResult solved = wem::SolveTPose(*before, 0, Tee());
    REQUIRE_FALSE(solved.empty());
    const std::vector<wem::Transform> rest = wem::TPoseRest(before->models.front(), solved);
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);

    const wem::NodeTree& tree = before->models.front().nodes;
    const f32 size = ModelSize(before->models.front());
    f32 worst = 0;
    std::size_t sampled = 0;
    for (u32 clip = 0; clip < before->clips.size() && clip < 6; ++clip) {
        if (before->clips[clip].model != 0)
            continue;
        const Sampler was(*before, 0, clip);
        const Sampler now(after, 0, clip);
        for (u32 n = 0; n < tree.size(); ++n) {
            std::vector<f32> times = was.times(n);
            const std::size_t keys = times.size();
            for (std::size_t k = 0; k + 1 < keys; ++k)
                times.push_back(0.5f * (times[k] + times[k + 1]));
            std::sort(times.begin(), times.end());
            for (const f32 t : times) {
                ++sampled;
                const Matrix44f a = was.world(n, t);
                const Matrix44f b = now.world(n, t);
                const Vector3f from = tree.nodes[n].pivot;
                for (const Vector3f probe :
                     {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = from + probe;
                    const Vector3f moved =
                        Turn(rest[n].rotation, v - from) + rest[n].translation;
                    worst = std::max(worst, (Apply(b, moved) - Apply(a, v)).length() / size);
                }
            }
        }
    }
    std::printf("[rebind] footman: %u nodes moved, %u vertices, %u keys rewritten, %u added, "
                "worst vertex %.3f%%; %zu samples, worst posed point %.3e of the model\n",
                result.nodesMoved, result.verticesMoved, result.keysRewritten, result.keysAdded,
                static_cast<double>(result.worstVertexFraction * 100.0f), sampled,
                static_cast<double>(worst));
    REQUIRE(sampled > 1000);
    // §5.3's cost, measured at rest rather than over frames: the spread
    // between what a blended vertex's own bones each wanted, which is an
    // upper bound on the animated difference the design sampled (1.11% on
    // this model at 36 frames). Measured here: 4.4%.
    CHECK(result.worstVertexFraction > 0.0f);
    CHECK(result.worstVertexFraction < 0.10f);
    // Float32 accumulating down a 54-node chain, and nothing else: the fixture
    // above, three nodes deep, comes out under 1e-5. Measured 1.18e-4.
    CHECK(worst < 3e-4f);
}

// ---- T7: favour the animations (D§5.5) --------------------------------------

namespace {

/// Which bones hold each vertex: the binding where there is one, and a
/// section's `rigidNode` where every vertex of it binds at weight 1. Stated
/// here rather than borrowed, like the sampler above.
std::vector<std::vector<wem::geom::Influence>> Holds(const wem::Mesh& mesh, std::size_t count) {
    std::vector<std::vector<wem::geom::Influence>> holds(count);
    if (!mesh.skin.empty()) {
        for (u32 v = 0; v < count && v < mesh.skin.vertexCount(); ++v)
            for (const wem::geom::Influence& one : mesh.skin.forVertex(v))
                holds[v].push_back(one);
        return holds;
    }
    const wem::geom::FaceSet& faces = mesh.faceSet();
    const std::span<const u32> sectionOf = mesh.faceSections();
    std::size_t corner = 0;
    for (std::size_t f = 0; f < faces.faceValence.size(); ++f) {
        const u32 section = f < sectionOf.size() ? sectionOf[f] : 0u;
        const std::optional<u32> rigid =
            section < mesh.sections.size() ? mesh.sections[section].rigidNode : std::nullopt;
        for (u32 k = 0; k < faces.faceValence[f]; ++k, ++corner) {
            if (!rigid || corner >= faces.cornerVertex.size())
                continue;
            const u32 v = faces.cornerVertex[corner];
            if (v < holds.size() && holds[v].empty())
                holds[v].push_back(wem::geom::Influence{*rigid, 1.0f});
        }
    }
    return holds;
}

/// The size D§5.5's table is a share of: the DIAGONAL of the pivot box, which
/// is not the mesh's widest side. Quoting the design's columns means measuring
/// in the design's unit.
f32 PivotSpan(const wem::Model& model) {
    Vector3f low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const Vector3f& p = model.nodes.nodes[n].pivot;
        low = Vector3f{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = Vector3f{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    const f32 span = (high - low).length();
    return span > 0 ? span : 1.0f;
}

/// One column of D§5.5, over every vertex: each one's WORST frame, then the
/// spread across vertices.
struct Spread {
    f32 worst = 0;
    f32 p99 = 0;
    f32 over = 0; ///< Share of vertices past 0.5% of the model, in per cent.
};

Spread SpreadOf(std::vector<f32> error, f32 size) {
    Spread out;
    if (error.empty())
        return out;
    std::sort(error.begin(), error.end());
    const std::size_t at = static_cast<std::size_t>(0.99 * static_cast<double>(error.size() - 1));
    out.worst = error.back() / size * 100.0f;
    out.p99 = error[at] / size * 100.0f;
    const auto past = std::upper_bound(error.begin(), error.end(), 0.005f * size);
    out.over = 100.0f * static_cast<f32>(error.end() - past) / static_cast<f32>(error.size());
    return out;
}

/// The design's sampling: the first six clips, six frames of each.
std::vector<std::pair<u32, f32>> FitFrames(const wem::Document& document) {
    std::vector<std::pair<u32, f32>> out;
    u32 taken = 0;
    for (u32 c = 0; c < document.clips.size() && taken < 6; ++c) {
        if (document.clips[c].model != 0 || document.clips[c].containers.empty())
            continue;
        ++taken;
        for (u32 f = 0; f < 6; ++f)
            out.emplace_back(c, document.clips[c].duration * static_cast<f32>(f) / 5.0f);
    }
    return out;
}

} // namespace

TEST_CASE("favouring the animations trades the rest mesh for the frames", "[rebind][fit]") {
    // D§5.5's five, in its order. The columns printed below are the columns
    // that table quotes, in the same unit and at the same sampling.
    const char* models[] = {"human/footman/footman.mdx", "orc/grunt/grunt.mdx",
                            "human/arthas/arthas.mdx", "nightelf/huntress/huntress.mdx",
                            "undead/abomination/abomination.mdx"};
    u32 measured = 0;
    f32 overOnce = 0, overLeast = 0;
    for (const char* name : models) {
        const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units" / name;
        std::optional<wem::Document> before = ImportMdx(path);
        if (!before) {
            WARN("no model at " << Utf8(path));
            continue;
        }
        wem::EnsureRig(before->models.front());
        const wem::TPoseResult solved = wem::SolveTPose(*before, 0, Tee());
        if (solved.empty()) {
            WARN("no limb solved on " << name);
            continue;
        }
        const std::vector<wem::Transform> rest = wem::TPoseRest(before->models.front(), solved);

        wem::Document naive = *before;
        const wem::RebindResult skinned = wem::Rebind(naive, 0, rest);
        REQUIRE(skinned.ok);
        wem::Document fitted = *before;
        wem::RebindOptions options;
        options.favourAnimations = true;
        const wem::RebindResult report = wem::Rebind(fitted, 0, rest, options);
        REQUIRE(report.ok);

        const f32 size = PivotSpan(before->models.front());
        const std::vector<std::pair<u32, f32>> frames = FitFrames(*before);
        REQUIRE_FALSE(frames.empty());

        // Every node's frame at every sample, before and after, built once for
        // the model rather than once per mesh.
        const std::size_t nodes = before->models.front().nodes.size();
        std::vector<std::vector<Matrix44f>> was(frames.size()), now(frames.size());
        {
            std::optional<Sampler> a, b;
            u32 clip = wem::kInvalidIndex;
            for (std::size_t f = 0; f < frames.size(); ++f) {
                if (frames[f].first != clip) {
                    clip = frames[f].first;
                    a.emplace(*before, 0, clip);
                    b.emplace(naive, 0, clip);
                }
                was[f].resize(nodes);
                now[f].resize(nodes);
                for (u32 n = 0; n < nodes; ++n) {
                    was[f][n] = a->world(n, frames[f].second);
                    now[f][n] = b->world(n, frames[f].second);
                }
            }
        }

        std::vector<f32> errorNaive, errorFit;
        for (std::size_t m = 0; m < before->models.front().meshes.size(); ++m) {
            const std::span<const Vector3f> source =
                before->models.front().meshes[m].attributes.get<Vector3f>(
                    wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            const std::span<const Vector3f> plain =
                naive.models.front().meshes[m].attributes.get<Vector3f>(
                    wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            const std::span<const Vector3f> fit =
                fitted.models.front().meshes[m].attributes.get<Vector3f>(
                    wem::geom::names::kPosition, wem::geom::Domain::Vertex);
            if (source.empty() || plain.size() != source.size() || fit.size() != source.size())
                continue;
            const std::vector<std::vector<wem::geom::Influence>> holds =
                Holds(before->models.front().meshes[m], source.size());
            const std::size_t first = errorNaive.size();
            errorNaive.resize(first + source.size(), 0.0f);
            errorFit.resize(first + source.size(), 0.0f);
            for (std::size_t f = 0; f < frames.size(); ++f) {
                for (std::size_t v = 0; v < source.size(); ++v) {
                    f32 weight = 0;
                    Vector3f target{0, 0, 0}, gotNaive{0, 0, 0}, gotFit{0, 0, 0};
                    for (const wem::geom::Influence& one : holds[v]) {
                        if (one.bone >= nodes || one.weight <= 0)
                            continue;
                        weight += one.weight;
                        target = target + Apply(was[f][one.bone], source[v]) * one.weight;
                        gotNaive = gotNaive + Apply(now[f][one.bone], plain[v]) * one.weight;
                        gotFit = gotFit + Apply(now[f][one.bone], fit[v]) * one.weight;
                    }
                    if (weight <= 1e-6f)
                        continue;
                    const f32 share = 1.0f / weight;
                    errorNaive[first + v] =
                        std::max(errorNaive[first + v],
                                 ((gotNaive - target) * share).length());
                    errorFit[first + v] =
                        std::max(errorFit[first + v], ((gotFit - target) * share).length());
                }
            }
        }
        REQUIRE_FALSE(errorNaive.empty());
        const Spread once = SpreadOf(errorNaive, size);
        const Spread least = SpreadOf(errorFit, size);
        std::printf("[fit] %-28s p99 %.2f -> %.2f%%   over 0.5%% %.2f -> %.2f%%   "
                    "worst %.2f -> %.2f%%   rest drifts %.2f%%  (%zu frames, %zu verts)\n",
                    name, static_cast<double>(once.p99), static_cast<double>(least.p99),
                    static_cast<double>(once.over), static_cast<double>(least.over),
                    static_cast<double>(once.worst), static_cast<double>(least.worst),
                    static_cast<double>(report.restDrift * 100.0f), frames.size(),
                    errorNaive.size());
        ++measured;

        // The claim, model by model: the fit serves the ANIMATION better in the
        // two columns D§5.5 quotes it on, and pays for that by moving the rest
        // mesh. The single worst frame is deliberately not in the claim — on
        // two of the five the fit makes it worse, and a gate that only allowed
        // improvement would be measuring the wrong thing.
        CHECK(least.p99 <= once.p99 + 1e-3f);
        CHECK(least.over <= once.over + 1e-3f);
        CHECK(report.restDrift > 0.0f);
        // What it costs, which is the whole reason it is not the default:
        // 1.30% of the model on the Footman and 3.79% on the Abomination.
        // D5.5 said "up to 2%" of a prototype whose targets were not this
        // solver's; the shipped one moves the rest mesh further.
        CHECK(report.restDrift < 0.05f);
        // And the default is untouched by any of it.
        CHECK(skinned.restDrift == 0.0f);
        overOnce += once.over;
        overLeast += least.over;
    }
    if (measured == 0) {
        WARN("no HD corpus: the fit was not measured");
        return;
    }
    // Not merely "no worse": the badly served vertices are what the fit is
    // FOR, and over the five it has to take a real bite out of them. Measured
    // 7.79% -> 5.49%, a 29% cut.
    std::printf("[fit] over 0.5%% across the five: %.2f%% -> %.2f%%\n",
                static_cast<double>(overOnce), static_cast<double>(overLeast));
    CHECK(overLeast < 0.80f * overOnce);
}
