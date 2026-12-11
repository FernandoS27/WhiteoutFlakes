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
#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/anim/curves.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/retarget.h>
#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/rigging/limbs.h>
#include <whiteout/models/wem/rigging/rebind.h>
#include <whiteout/models/wem/rigging/tpose.h>
#include <whiteout/models/wem/writer.h>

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
    /// Rotations read as the engine reads them: `Wc3Slerp`, whose raw-dot
    /// test a sign flip would change. Off for the cases written before it.
    bool engine = false;
    /// A pose laid over each node's local, as the editor's `PoseNodes` lays one
    /// over a sampled frame: the delta's turn after the track's, through
    /// matrices, and its step added. Empty for none.
    std::span<const wem::PoseDelta> layer;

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
        // `{value, inTan, outTan}` per key: the span from k to k+1 reads k's
        // out tangent and k+1's in tangent.
        if (!slerp && stride == 3) {
            T outTan{}, inTan{};
            std::memcpy(&outTan, one.values.data() + (k * stride + 2) * each, each);
            std::memcpy(&inTan, one.values.data() + ((k + 1) * stride + 1) * each, each);
            const f32* fout = reinterpret_cast<const f32*>(&outTan);
            const f32* fin = reinterpret_cast<const f32*>(&inTan);
            for (u32 c = 0; c < parts; ++c)
                fo[c] = one.interp == wem::Interpolation::Bezier
                            ? wem::BezierInterp(fa[c], fout[c], fin[c], fb[c], alpha)
                            : wem::HermiteInterp(fa[c], fout[c], fin[c], fb[c], alpha);
            return out;
        }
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
            out.rotation = engine ? EngineQuat(*one, seconds) : At<Quaternion>(*one, seconds, Quaternion::identity(), true);
        if (const wem::SubTrack* one = track(channelOf[node][2]))
            out.scale = At<Vector3f>(*one, seconds, Vector3f{1, 1, 1}, false);
        if (node < layer.size()) {
            const auto turn = [](const Quaternion& q) {
                return wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, q, Vector3f{1, 1, 1}});
            };
            out.rotation = wem::FromMatrix(turn(out.rotation) * turn(layer[node].rotation)).rotation.normalized();
            out.translation = out.translation + layer[node].translation;
        }
        return out;
    }

    static Quaternion EngineQuat(const wem::SubTrack& one, f32 seconds) {
        const u32 stride = wem::ValuesPerKey(one.interp);
        const std::size_t each = sizeof(Quaternion);
        const std::size_t count = std::min(one.times.size(), one.values.size() / (stride * each));
        if (count == 0)
            return Quaternion::identity();
        const auto read = [&](std::size_t k) {
            Quaternion q;
            std::memcpy(&q, one.values.data() + k * stride * each, each);
            return q;
        };
        if (seconds <= one.times.front())
            return read(0);
        if (seconds >= one.times[count - 1])
            return read(count - 1);
        std::size_t k = 0;
        while (k + 1 < count && one.times[k + 1] < seconds)
            ++k;
        if (one.interp == wem::Interpolation::Step)
            return read(k);
        const f32 span = one.times[k + 1] - one.times[k];
        return wem::Wc3Slerp(read(k), read(k + 1), span > 0 ? (seconds - one.times[k]) / span : 0.0f);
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
/// @p smooth adds a Bezier translation track on the upper arm and a Hermite
/// one on the elbow, whose tangents are not zero, and leaves the hand with
/// none.
wem::Document Figure(bool withCollision, u32 collisionParent, bool smooth = false) {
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
        if (smooth && (b == 1 || b == 2)) {
            mdx::Track<Vector3f>& step = bone.node.translationTracks;
            step.isUsed = true;
            step.interpolationType =
                b == 1 ? mdx::InterpolationType::Bezier : mdx::InterpolationType::Hermite;
            for (u32 k = 0; k < 7; ++k) {
                const f32 f = static_cast<f32>(k);
                step.timestamps.push_back(k * 100);
                step.keys_data.push_back(Vector3f{0.5f * f, -0.25f * f, 0.1f * f * f});
                step.keys_data.push_back(Vector3f{1.5f, 2.0f - f, -0.75f});
                step.keys_data.push_back(Vector3f{-1.0f + f, 0.5f, 1.25f});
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

u32 NodeNamed(const wem::NodeTree& tree, const char* name) {
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].name == name)
            return n;
    return wem::kInvalidNode;
}

std::vector<u8> Bytes(const wem::Document& document) {
    wem::Writer writer;
    return writer.write(document);
}

/// Every key time any node holds in the clip @p clip reads, and the quarters
/// between them: a node with no track of its own is measured where the others
/// move it, and a constant on both tangents of a Hermite span cancels at its
/// midpoint but not at a quarter.
std::vector<f32> SampleTimes(const Sampler& clip, u32 nodes) {
    std::vector<f32> keys;
    for (u32 n = 0; n < nodes; ++n) {
        const std::vector<f32> own = clip.times(n);
        keys.insert(keys.end(), own.begin(), own.end());
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    std::vector<f32> out = keys;
    for (std::size_t k = 0; k + 1 < keys.size(); ++k)
        for (const f32 f : {0.25f, 0.5f, 0.75f})
            out.push_back(keys[k] + f * (keys[k + 1] - keys[k]));
    return out;
}

/// The worst posed point over every clip of model 0, at every node's
/// `SampleTimes`, as a share of the model: `[exact]`'s measure, for any rest.
f32 WorstPosed(const wem::Document& before, const wem::Document& after,
               std::span<const wem::Transform> rest) {
    const wem::NodeTree& tree = before.models.front().nodes;
    const f32 size = ModelSize(before.models.front());
    f32 worst = 0;
    for (u32 clip = 0; clip < before.clips.size(); ++clip) {
        if (before.clips[clip].model != 0)
            continue;
        const Sampler was(before, 0, clip);
        const Sampler now(after, 0, clip);
        const std::vector<f32> times = SampleTimes(was, tree.size());
        for (u32 n = 0; n < tree.size(); ++n) {
            for (const f32 t : times) {
                const Matrix44f a = was.world(n, t);
                const Matrix44f b = now.world(n, t);
                const Vector3f from = tree.nodes[n].pivot;
                for (const Vector3f probe :
                     {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = from + probe;
                    const Vector3f moved = Turn(rest[n].rotation, v - from) + rest[n].translation;
                    worst = std::max(worst, (Apply(b, moved) - Apply(a, v)).length() / size);
                }
            }
        }
    }
    return worst;
}

std::size_t TranslationTracks(const wem::Document& document) {
    std::size_t tracks = 0;
    const wem::Model& model = document.models.front();
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& one : container.subTracks) {
                const wem::AnimChannel* c = model.animChannels.find(one.channel);
                if (c != nullptr && c->target.kind == wem::TrackTarget::Kind::Node &&
                    c->target.channel == wem::Channel::Translation)
                    ++tracks;
            }
    return tracks;
}

/// For a rotation-only rest: how many translation values `Rebind` did NOT
/// leave at exactly `Turn(above, t)` — the parent's turn as `Rebind` reads it,
/// normalised unless it is the identity — compared bit for bit.
std::size_t TranslationsOffTheTurn(const wem::Document& before, const wem::Document& after,
                                   std::span<const wem::Transform> rest) {
    const wem::Model& model = before.models.front();
    const wem::NodeTree& tree = model.nodes;
    std::vector<Quaternion> turn(tree.size(), Quaternion::identity());
    std::vector<u8> moves(tree.size(), 0);
    for (u32 n = 0; n < tree.size(); ++n) {
        const Quaternion& q = rest[n].rotation;
        const bool still = std::fabs(std::fabs(q.w) - 1.0f) < 1e-7f;
        turn[n] = still ? Quaternion::identity() : q.normalized();
        moves[n] = !still || (rest[n].translation - tree.nodes[n].pivot).length() > 1e-6f;
    }
    std::size_t off = 0;
    for (u32 c = 0; c < before.clips.size(); ++c) {
        if (before.clips[c].model != 0)
            continue;
        for (std::size_t i = 0; i < before.clips[c].containers.size(); ++i) {
            const auto& had = before.clips[c].containers[i].subTracks;
            const auto& has = after.clips[c].containers[i].subTracks;
            for (std::size_t j = 0; j < had.size(); ++j) {
                const wem::AnimChannel* channel = model.animChannels.find(had[j].channel);
                if (channel == nullptr || channel->target.kind != wem::TrackTarget::Kind::Node ||
                    channel->target.channel != wem::Channel::Translation ||
                    channel->target.node >= tree.size())
                    continue;
                if (j >= has.size() || has[j].values.size() != had[j].values.size()) {
                    ++off;
                    continue;
                }
                const u32 parent = tree.nodes[channel->target.node].parent;
                const bool carried = parent < tree.size() &&
                                     parent != channel->target.node && moves[parent] != 0;
                for (std::size_t at = 0; at + sizeof(Vector3f) <= had[j].values.size();
                     at += sizeof(Vector3f)) {
                    Vector3f value;
                    std::memcpy(&value, had[j].values.data() + at, sizeof(value));
                    const Vector3f want = carried ? Turn(turn[parent], value) : value;
                    if (std::memcmp(&want, has[j].values.data() + at, sizeof(want)) != 0)
                        ++off;
                }
            }
        }
    }
    return off;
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

    // And the clips do not follow it. The lift is an offset on every root, so
    // before the re-bind knew `o_b` it moved every frame of every clip by the
    // lift, up or down with the figure.
    wem::Document grid = document;
    REQUIRE(wem::Rebind(grid, 0, lifted).ok);
    const f32 worst = WorstPosed(document, grid, lifted);
    std::printf("[grid] lifted %.3f units; worst posed point %.3e of the model\n",
                static_cast<double>(-stands.minimum.z), static_cast<double>(worst));
    CHECK(worst < 1e-4f);
}

TEST_CASE("a node moved on its own leaves every clip where it was", "[rebind][offset]") {
    // D§5.1's missing term. The root is lifted and the elbow moved off where
    // its parent carries it, so every node below either has an offset; the
    // upper arm's translation is Bezier, the elbow's Hermite, and the hand has
    // no translation track at all.
    wem::Document before = Figure(false, 0, true);
    const wem::NodeTree& tree = before.models.front().nodes;
    const u32 root = NodeNamed(tree, "pelvis_bind_jnt");
    const u32 elbow = NodeNamed(tree, "L_lwr_arm_bind_jnt");
    REQUIRE(root != wem::kInvalidNode);
    REQUIRE(elbow != wem::kInvalidNode);
    bool bezier = false, hermite = false;
    for (const wem::SubTrack& one : before.clips.front().containers.front().subTracks) {
        bezier = bezier || one.interp == wem::Interpolation::Bezier;
        hermite = hermite || one.interp == wem::Interpolation::Hermite;
    }
    REQUIRE(bezier);
    REQUIRE(hermite);

    std::vector<wem::Transform> rest = TurnedRest(before.models.front(), 25.0f);
    rest[root].translation = rest[root].translation + Vector3f{0, 0, 5};
    rest[elbow].translation = rest[elbow].translation + Vector3f{2, -1, 3};
    wem::Document after = before;
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);
    // The hand's constant, and no other track: every other node has one.
    CHECK(result.keysAdded >= 1u);
    CHECK(TranslationTracks(after) == TranslationTracks(before) + 1);
    const f32 worst = WorstPosed(before, after, rest);
    std::printf("[offset] worst posed point %.3e of the model over every key and quarter\n",
                static_cast<double>(worst));
    CHECK(worst < 1e-4f);

    // And under a grid lift on every rest transform as well.
    std::vector<wem::Transform> lifted = rest;
    for (wem::Transform& one : lifted)
        one.translation.z += 7.5f;
    wem::Document grid = before;
    REQUIRE(wem::Rebind(grid, 0, lifted).ok);
    const f32 worstLifted = WorstPosed(before, grid, lifted);
    std::printf("[offset] lifted: worst posed point %.3e of the model\n",
                static_cast<double>(worstLifted));
    CHECK(worstLifted < 1e-4f);
}

TEST_CASE("a rotation-only rest writes no translation it did not write before",
          "[rebind][unchanged]") {
    // D§5.1's byte identity. `o_b` is rounding for a rotation-only rest, and
    // unsnapped it would add a translation track to every node that has none.
    wem::Document before = Figure(false, 0, true);
    wem::Document after = before;
    const std::vector<wem::Transform> rest = TurnedRest(after.models.front(), 25.0f);
    REQUIRE(wem::Rebind(after, 0, rest).ok);
    CHECK(TranslationTracks(after) == TranslationTracks(before));
    CHECK(TranslationsOffTheTurn(before, after, rest) == 0u);
}

TEST_CASE("the footman's T-pose writes no translation it did not write before",
          "[rebind][unchanged][corpus]") {
    const fs::path path = MdlRoot() / "war3.w3mod/_hd.w3mod/units/human/footman/footman.mdx";
    std::optional<wem::Document> before = ImportMdx(path);
    if (!before) {
        WARN("no HD footman at " << Utf8(path));
        return;
    }
    wem::EnsureRig(before->models.front());
    const wem::TPoseResult solved = wem::SolveTPose(*before, 0, Tee());
    REQUIRE_FALSE(solved.empty());
    const std::vector<wem::Transform> rest = wem::TPoseRest(before->models.front(), solved);
    wem::Document after = *before;
    REQUIRE(wem::Rebind(after, 0, rest).ok);
    CHECK(TranslationTracks(after) == TranslationTracks(*before));
    CHECK(TranslationsOffTheTurn(*before, after, rest) == 0u);
}

TEST_CASE("a global loop gains no constant", "[rebind][loop]") {
    // A global sequence plays over every clip and keys only what it animates:
    // its container abstains on the rest. A constant written into it would
    // key the node there and override it in every clip.
    mdx::Model source;
    source.version = 800;
    source.modelName = "loop";
    mdx::Sequence stand;
    stand.name = "Stand";
    stand.intervalStart = 0;
    stand.intervalEnd = 600;
    source.sequences.push_back(stand);
    source.globalSequences.push_back(1000);
    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},
        {"L_upr_arm_bind_jnt", 0, Vector3f{0, 10, 60}},
        {"spinner", 0, Vector3f{0, -10, 60}},
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        mdx::Track<Quaternion>& turn = bone.node.rotationTracks;
        turn.isUsed = true;
        turn.interpolationType = mdx::InterpolationType::Linear;
        // The spinner turns on the loop; the arm and the pelvis in Stand.
        turn.globalSequenceId = b == 2 ? 0u : mdx::Track<Quaternion>::kNoGlobalSequence;
        for (u32 k = 0; k < 3; ++k) {
            const f32 half = (10.0f + 20.0f * static_cast<f32>(k)) * kPi / 360.0f;
            turn.timestamps.push_back(k * 300);
            turn.keys_data.push_back(Quaternion{0, 0, std::sin(half), std::cos(half)});
        }
        turn.keyCount = turn.timestamps.size();
        // And steps on it: its translation is the loop's alone too.
        if (b == 2) {
            mdx::Track<Vector3f>& step = bone.node.translationTracks;
            step.isUsed = true;
            step.interpolationType = mdx::InterpolationType::Linear;
            step.globalSequenceId = 0;
            for (u32 k = 0; k < 3; ++k) {
                step.timestamps.push_back(k * 300);
                step.keys_data.push_back(Vector3f{0, 0, static_cast<f32>(k)});
            }
            step.keyCount = step.timestamps.size();
        }
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
    }
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported = converter.fromMdx(source);
    REQUIRE(imported.ok());
    wem::Document document = std::move(*imported.value);
    u32 loop = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (wem::hasFlag(document.clips[c].flags, wem::ClipFlags::WorldClocked))
            loop = c;
    REQUIRE(loop != wem::kInvalidIndex);
    const auto keyed = [&](const wem::Document& d) {
        std::vector<u32> out;
        for (const wem::SubTrackContainer& container : d.clips[loop].containers)
            for (const wem::SubTrack& track : container.subTracks)
                out.push_back(track.channel);
        std::sort(out.begin(), out.end());
        return out;
    };
    const std::vector<u32> was = keyed(document);

    // Every bone turned, so each one's constant would be the identity nowhere;
    // the figure lifted, which offsets the root; and the spinner moved off its
    // parent's carry on its own, which offsets it.
    const u32 spinner = NodeNamed(document.models.front().nodes, "spinner");
    std::vector<wem::Transform> rest = TurnedRest(document.models.front(), 25.0f);
    for (wem::Transform& one : rest)
        one.translation = one.translation + Vector3f{0, 0, 4};
    rest[spinner].translation = rest[spinner].translation + Vector3f{1.5f, 0, -2.0f};
    // The spinner's channels: no clip but the loop may key them, or the MDX
    // it goes out as would have two tracks for one channel.
    const auto spinnerIn = [&](const wem::Document& d, u32 clip) {
        u32 tracks = 0;
        for (const wem::SubTrackContainer& container : d.clips[clip].containers)
            for (const wem::SubTrack& track : container.subTracks) {
                const wem::AnimChannel* channel = d.models.front().animChannels.find(track.channel);
                tracks += channel != nullptr && channel->target.node == spinner ? 1u : 0u;
            }
        return tracks;
    };
    const u32 host = loop == 0 ? 1u : 0u;
    REQUIRE(spinnerIn(document, loop) == 2u);
    for (const bool carry : {false, true}) {
        INFO("take the change: " << carry);
        wem::Document bound = document;
        std::vector<wem::PoseDelta> deltas(bound.models.front().nodes.size());
        deltas[spinner] = wem::PoseDelta{Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.3f), Vector3f{0, 1, 0}};
        wem::RebindOptions options;
        if (carry)
            options.carry = deltas;
        const wem::RebindResult result = wem::Rebind(bound, 0, rest, options);
        REQUIRE(result.ok);
        CHECK(result.keysAdded > 0u); // Stand gained what the loop did not
        CHECK(keyed(bound) == was);
        CHECK(spinnerIn(bound, host) == 0u);
    }
}

namespace {

/// Every node's skinning matrix at @p seconds of @p clip, as the runtime plays
/// it: each clip read by its own rule, the global loops over it.
std::vector<Matrix44f> Played(const wem::Document& document, u32 clip, f32 seconds) {
    const wem::Animator animator(document, 0);
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, seconds, 1.0f, true});
    mix.worldSeconds = seconds;
    wem::Pose pose;
    animator.evaluate(mix, pose);
    return pose.skinning;
}

/// `WorstPosed`, measured by the runtime rather than the sampler above: a
/// track keyed only outside a clip's window is no track there, as the game
/// reads one. Every 25 ms of every clip of model 0.
f32 WorstPlayed(const wem::Document& before, const wem::Document& after, std::span<const wem::Transform> rest) {
    const wem::NodeTree& tree = before.models.front().nodes;
    const f32 size = ModelSize(before.models.front());
    f32 worst = 0;
    for (u32 clip = 0; clip < before.clips.size(); ++clip) {
        if (before.clips[clip].model != 0 || wem::IsGlobalLoop(before.clips[clip]))
            continue;
        for (u32 ms = 0; ms <= wem::ClipMs(before.clips[clip]); ms += 25) {
            const std::vector<Matrix44f> a = Played(before, clip, static_cast<f32>(ms) / 1000.0f);
            const std::vector<Matrix44f> b = Played(after, clip, static_cast<f32>(ms) / 1000.0f);
            REQUIRE(a.size() == tree.size());
            REQUIRE(b.size() == tree.size());
            for (u32 n = 0; n < tree.size(); ++n)
                for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                    const Vector3f v = tree.nodes[n].pivot + probe;
                    const Vector3f moved = Turn(rest[n].rotation, probe) + rest[n].translation;
                    worst = std::max(worst, (Apply(b[n], moved) - Apply(a[n], v)).length() / size);
                }
        }
    }
    return worst;
}

} // namespace

TEST_CASE("a clip that reads a node nowhere takes its constant, in the channel's own curve",
          "[rebind][window]") {
    // An importer slices every sequence a sub-track of each channel keyed
    // anywhere, bracket keys and all: Stand keys the arm nowhere in its own
    // window, so it reads that bracket as no track — the rest, which the
    // re-bind moves. The constant has to go where the clip reads it, and in
    // the curve the channel has, or `toMdx` flattens the arm's Walk to Linear.
    mdx::Model source;
    source.version = 800;
    source.modelName = "window";
    for (const auto& [name, start, end] : {std::tuple{"Stand", 0u, 600u}, std::tuple{"Walk", 1000u, 1600u}}) {
        mdx::Sequence sequence;
        sequence.name = name;
        sequence.intervalStart = start;
        sequence.intervalEnd = end;
        source.sequences.push_back(sequence);
    }
    const std::vector<std::tuple<const char*, u32, Vector3f>> bones = {
        {"pelvis_bind_jnt", mdx::Node::NO_PARENT, Vector3f{0, 0, 60}},
        {"L_upr_arm_bind_jnt", 0, Vector3f{0, 10, 60}},
        {"L_lwr_arm_bind_jnt", 1, Vector3f{10, 24, 52}},
    };
    for (u32 b = 0; b < bones.size(); ++b) {
        mdx::Bone bone;
        bone.node.name = std::get<0>(bones[b]);
        bone.node.objectId = b;
        bone.node.parentId = std::get<1>(bones[b]);
        mdx::Track<Quaternion>& turn = bone.node.rotationTracks;
        turn.isUsed = true;
        // The pelvis in both sequences; the arm in Walk alone, and smooth.
        const bool arm = b == 1;
        turn.interpolationType = arm ? mdx::InterpolationType::Hermite : mdx::InterpolationType::Linear;
        for (u32 k = 0; k < 7; ++k) {
            const u32 at = arm ? 1000 + k * 100 : (k < 4 ? k * 200 : 1000 + (k - 4) * 300);
            const f32 deg = 8.0f + 11.0f * static_cast<f32>(k) + 4.0f * static_cast<f32>(b);
            const auto about = [&](f32 d) {
                return Quaternion::from_axis_angle(Vector3f{0.2f, 0.9f, 0.3f}.normalized(), d * kPi / 180.0f);
            };
            turn.timestamps.push_back(at);
            turn.keys_data.push_back(about(deg));
            if (arm) {
                turn.keys_data.push_back(about(deg - 3.0f));
                turn.keys_data.push_back(about(deg + 5.0f));
            }
        }
        turn.keyCount = turn.timestamps.size();
        if (arm) {
            mdx::Track<Vector3f>& step = bone.node.translationTracks;
            step.isUsed = true;
            step.interpolationType = mdx::InterpolationType::Bezier;
            for (u32 k = 0; k < 7; ++k) {
                const f32 f = static_cast<f32>(k);
                step.timestamps.push_back(1000 + k * 100);
                step.keys_data.push_back(Vector3f{0.5f * f, -0.25f * f, 0.1f * f * f});
                step.keys_data.push_back(Vector3f{1.5f, 2.0f - f, -0.75f});
                step.keys_data.push_back(Vector3f{-1.0f + f, 0.5f, 1.25f});
            }
            step.keyCount = step.timestamps.size();
        }
        source.bones.push_back(bone);
        source.pivotPoints.push_back(std::get<2>(bones[b]));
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
    wem::Document document = std::move(*imported.value);
    wem::EnsureRig(document.models.front());

    const wem::Model& model = document.models.front();
    const u32 arm = NodeNamed(model.nodes, "L_upr_arm_bind_jnt");
    u32 stand = wem::kInvalidIndex;
    for (u32 c = 0; c < document.clips.size(); ++c)
        if (document.clips[c].name == "Stand")
            stand = c;
    REQUIRE(stand != wem::kInvalidIndex);
    const auto channelOf = [&](wem::Channel which) {
        for (const wem::AnimChannel& channel : document.models.front().animChannels.channels)
            if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == arm &&
                channel.target.channel == which)
                return channel;
        return wem::AnimChannel{};
    };
    const auto reads = [&](const wem::Document& d, wem::Channel which) {
        const wem::AnimChannel channel = channelOf(which);
        const wem::SubTrack* track = wem::FindSubTrack(d.clips[stand], channel.id);
        return track != nullptr &&
               wem::ReadTrack(d.clips[stand], *track, channel.valueType, wem::ClipWindow(d.clips[stand], 0, -1));
    };
    // The bracket is there, and read as nothing.
    REQUIRE(wem::FindSubTrack(document.clips[stand], channelOf(wem::Channel::Rotation).id) != nullptr);
    REQUIRE_FALSE(reads(document, wem::Channel::Rotation));
    REQUIRE_FALSE(reads(document, wem::Channel::Translation));

    const wem::Document before = document;
    std::vector<wem::Transform> rest = TurnedRest(model, 25.0f);
    rest[arm].translation = rest[arm].translation + Vector3f{0, 0, 3};
    const wem::RebindResult result = wem::Rebind(document, 0, rest);
    REQUIRE(result.ok);
    const f32 worst = WorstPlayed(before, document, rest);
    std::printf("[rebind] a clip reading the arm nowhere: worst played point %.3e of the model\n",
                static_cast<double>(worst));
    CHECK(worst < 1e-5f);
    CHECK(reads(document, wem::Channel::Rotation));
    CHECK(reads(document, wem::Channel::Translation));
    for (const auto& [which, interp] : {std::pair{wem::Channel::Rotation, wem::Interpolation::Hermite},
                                        std::pair{wem::Channel::Translation, wem::Interpolation::Bezier}}) {
        const wem::SubTrack* track = wem::FindSubTrack(document.clips[stand], channelOf(which).id);
        REQUIRE(track != nullptr);
        CHECK(track->interp == interp);
    }
}

TEST_CASE("a collision shape turned by its own move is a row", "[rebind][shapes]") {
    wem::Document document = Figure(true, 0);
    const wem::NodeTree& tree = document.models.front().nodes;
    const u32 shape = NodeNamed(tree, "collision");
    REQUIRE(shape != wem::kInvalidNode);
    std::vector<wem::Transform> rest(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        rest[n].translation = tree.nodes[n].pivot;
    rest[shape].rotation = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.6f);
    const wem::RebindResult result = wem::Rebind(document, 0, rest);
    REQUIRE(result.ok);
    CHECK(result.shapesMoved == 1u);
    CHECK(std::any_of(result.cases.begin(), result.cases.end(), [&](const wem::RebindStructural& row) {
        return row.which == wem::RebindCase::CollisionShape && row.node == shape;
    }));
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
        // Every node at every node's key times and the quarters between: a
        // node with no track in a clip is where its constant lands.
        const std::vector<f32> times = SampleTimes(was, tree.size());
        for (u32 n = 0; n < tree.size(); ++n) {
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
    // above, three nodes deep, comes out under 1e-5. Measured 1.06e-6 over
    // every node's key times and quarters (1.18e-4 when a sequence's bracket
    // keys were read as keys, and the constant it needed never written).
    CHECK(worst < 3e-4f);
}

// ---- Take the change (EDIT_MODE_REPOSING_PLAN.md P5, the DESIGN's §5.3) ----------

namespace {

/// The rest a pose makes: each node's frame under @p carry with nothing keyed,
/// composed as the runtime composes — where the preview stands it.
std::vector<wem::Transform> RestUnder(const wem::NodeTree& tree, std::span<const wem::PoseDelta> carry) {
    std::vector<wem::Transform> rest(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        Matrix44f skin = Matrix44f::identity();
        for (u32 at = n; at != wem::kInvalidNode;) {
            skin = skin * PivotLocal(wem::Transform{carry[at].translation, carry[at].rotation, Vector3f{1, 1, 1}},
                                     tree.nodes[at].pivot);
            const u32 parent = tree.nodes[at].parent;
            at = parent < tree.size() && parent != at ? parent : wem::kInvalidNode;
        }
        rest[n].translation = Apply(skin, tree.nodes[n].pivot);
        rest[n].rotation = wem::FromMatrix(skin).rotation.normalized();
    }
    return rest;
}

/// The figure with a pose on it and a key pair whose raw dot is 0.905: a sign
/// the carry flipped would move it across `Wc3Slerp`'s 0.9 and change the
/// curve between them.
struct Carried {
    wem::Document before;
    std::vector<wem::PoseDelta> carry;
    u32 pair = wem::kInvalidNode;
};

Carried CarriedFigure() {
    Carried out{Figure(true, 2, true), {}, wem::kInvalidNode};
    const wem::NodeTree& tree = out.before.models.front().nodes;
    out.carry.assign(tree.size(), wem::PoseDelta{});
    const auto put = [&](const char* name, const Quaternion& turn, const Vector3f& move) {
        const u32 n = NodeNamed(tree, name);
        REQUIRE(n != wem::kInvalidNode);
        out.carry[n] = wem::PoseDelta{turn, move};
        return n;
    };
    put("pelvis_bind_jnt", Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.25f), Vector3f{1.0f, -2.0f, 3.0f});
    // A step on the Bezier track, so its handles have to take it too.
    put("L_upr_arm_bind_jnt", Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.4f), Vector3f{0.5f, -1.0f, 0.75f});
    put("L_lwr_arm_bind_jnt", Quaternion::identity(), Vector3f{0.5f, 1.5f, -1.0f});
    out.pair = put("bone_hand_left", Quaternion::from_axis_angle(Vector3f{0.3f, 0.2f, 0.9f}.normalized(), -0.6f),
                   Vector3f{0, 0, 0});
    put("collision", Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 0.2f), Vector3f{2.0f, 0, 0});
    // The hand's first two keys 50.3 degrees apart, raw dot 0.905, placed so
    // that once the pose is laid over them they stand at 150 and 200.3 degrees
    // about one axis: the second's w is negative, so a sign canonicalised on
    // the way would flip exactly one of them and move the dot across 0.9.
    const Vector3f axis = Vector3f{0.2f, 0.4f, 0.9f}.normalized();
    const Quaternion undo = out.carry[out.pair].rotation.conjugate();
    const Quaternion keys[2] = {undo * Quaternion::from_axis_angle(axis, 150.0f * kPi / 180.0f),
                                undo * Quaternion::from_axis_angle(axis, (150.0f + 2.0f * std::acos(0.905f) *
                                                                                      180.0f / kPi) *
                                                                             kPi / 180.0f)};
    const wem::Model& model = out.before.models.front();
    for (wem::SubTrack& one : out.before.clips.front().containers.front().subTracks) {
        const wem::AnimChannel* channel = model.animChannels.find(one.channel);
        if (channel == nullptr || channel->target.node != out.pair || channel->target.channel != wem::Channel::Rotation)
            continue;
        std::memcpy(one.values.data(), keys, sizeof(keys));
    }
    return out;
}

} // namespace

TEST_CASE("taking the change plays the pose in every clip", "[rebind][carry]") {
    Carried fixture = CarriedFigure();
    const wem::NodeTree& tree = fixture.before.models.front().nodes;
    const std::vector<wem::Transform> rest = RestUnder(tree, fixture.carry);
    wem::Document after = fixture.before;
    wem::RebindOptions options;
    options.carry = fixture.carry;
    const wem::RebindResult result = wem::Rebind(after, 0, rest, options);
    REQUIRE(result.ok);
    // The collision node keys nothing: it gains a constant of each kind.
    CHECK(result.keysAdded >= 2u);

    Sampler was(fixture.before, 0, 0);
    was.engine = true;
    was.layer = fixture.carry;
    Sampler now(after, 0, 0);
    now.engine = true;
    const f32 size = ModelSize(fixture.before.models.front());
    // The quarters too: a slerp and a lerp agree at the midpoint. And every
    // node at every time, the track-less collision node included.
    const std::vector<f32> times = SampleTimes(was, tree.size());
    f32 worst = 0;
    for (u32 n = 0; n < tree.size(); ++n) {
        for (const f32 t : times) {
            const Matrix44f a = was.world(n, t);
            const Matrix44f b = now.world(n, t);
            for (const Vector3f probe : {Vector3f{0, 0, 0}, Vector3f{7, -3, 2}, Vector3f{-4, 9, -6}}) {
                const Vector3f v = tree.nodes[n].pivot + probe;
                const Vector3f moved = Turn(rest[n].rotation, probe) + rest[n].translation;
                worst = std::max(worst, (Apply(b, moved) - Apply(a, v)).length() / size);
            }
        }
    }
    std::printf("[carry] worst posed point %.3e of the model against the old clips with the pose laid over\n",
                static_cast<double>(worst));
    CHECK(worst < 1e-4f);

    // A carry of identities is play as before, bit for bit.
    wem::Document plain = fixture.before;
    wem::Document still = fixture.before;
    REQUIRE(wem::Rebind(plain, 0, rest).ok);
    const std::vector<wem::PoseDelta> identities(tree.size());
    wem::RebindOptions none;
    none.carry = identities;
    REQUIRE(wem::Rebind(still, 0, rest, none).ok);
    CHECK(Bytes(plain) == Bytes(still));
}

TEST_CASE("the carry has one order, and it is not the other one", "[rebind][carry][order]") {
    // `delta * key`, as `PoseNodes` lays a delta over a track in row vectors;
    // the reverse is a limb's length out, not a rounding.
    const Quaternion delta = Quaternion::from_axis_angle(Vector3f{0, 0, 1}, 0.8f);
    const Quaternion key = Quaternion::from_axis_angle(Vector3f{1, 0, 0}, 0.9f);
    const Vector3f arm{0, 10, 0};
    const f32 apart = (Turn(delta * key, arm) - Turn(key * delta, arm)).length();
    std::printf("[carry] the reversed product is %.2f units out on a 10-unit arm\n", static_cast<double>(apart));
    CHECK(apart > 1.0f);
    // And the matrix composition the sampler lays a pose with is the product
    // the carry writes.
    const auto turn = [](const Quaternion& q) {
        return wem::ToMatrix(wem::Transform{Vector3f{0, 0, 0}, q, Vector3f{1, 1, 1}});
    };
    const Quaternion composed = wem::FromMatrix(turn(key) * turn(delta)).rotation.normalized();
    CHECK((Turn(composed, arm) - Turn(delta * key, arm)).length() < 1e-4f);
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

// ---- An explicit bind (StarCraft II) ------------------------------------------

namespace {

/// The figure as StarCraft II binds it: an explicit rig, StarCraft II its main
/// profile, so a channel no clip keys plays its `initValue`.
wem::Document ExplicitFigure(wem::ProfileId profile = wem::ProfileId::Sc2) {
    wem::Document document = Figure(false, 0);
    REQUIRE(wem::RetargetSkeleton(document, wem::ProfileId::Sc2).ok);
    REQUIRE(document.models.front().nodes.rig == wem::RigConvention::ExplicitBind);
    document.defaultProfile = profile;
    return document;
}

/// Each node's frame with @p deltas laid over its local, composed as the
/// `Animator` composes an explicit rig: `ToMatrix(local) * parent`.
std::vector<Matrix44f> ExplicitFrames(std::span<const wem::Transform> locals, const wem::NodeTree& tree,
                                      std::span<const wem::PoseDelta> deltas) {
    std::vector<Matrix44f> frame(tree.size(), Matrix44f::identity());
    for (u32 n = 0; n < tree.size(); ++n) {
        wem::Transform local = locals[n];
        if (!deltas.empty()) {
            local.translation = local.translation + deltas[n].translation;
            local.rotation = (deltas[n].rotation * local.rotation).normalized();
        }
        const u32 parent = tree.nodes[n].parent;
        REQUIRE((parent == wem::kInvalidNode || parent < n));
        frame[n] = parent < n ? wem::ToMatrix(local) * frame[parent] : wem::ToMatrix(local);
    }
    return frame;
}

std::vector<wem::Transform> LocalsOf(const wem::NodeTree& tree) {
    std::vector<wem::Transform> locals;
    for (const wem::Node& node : tree.nodes)
        locals.push_back(node.local);
    return locals;
}

/// The rest @p deltas make, as the Reposing preview stands it.
std::vector<wem::Transform> ExplicitRestUnder(const wem::NodeTree& tree, std::span<const wem::PoseDelta> deltas) {
    const std::vector<Matrix44f> frame = ExplicitFrames(LocalsOf(tree), tree, deltas);
    std::vector<wem::Transform> rest(tree.size());
    for (u32 n = 0; n < tree.size(); ++n) {
        rest[n].translation = Vector3f{frame[n].data[3][0], frame[n].data[3][1], frame[n].data[3][2]};
        rest[n].rotation = wem::FromMatrix(frame[n]).rotation.normalized();
    }
    return rest;
}

/// Every bone turned 25 degrees about +Y, the upper arm also stepped up.
std::vector<wem::PoseDelta> ExplicitDeltas(const wem::NodeTree& tree) {
    std::vector<wem::PoseDelta> deltas(tree.size());
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].kind == wem::NodeKind::Bone)
            deltas[n].rotation = Quaternion::from_axis_angle(Vector3f{0, 1, 0}, 25.0f * kPi / 180.0f);
    deltas[NodeNamed(tree, "L_upr_arm_bind_jnt")].translation = Vector3f{0, 0, 4};
    return deltas;
}

wem::Pose PlayedPose(const wem::Document& document, u32 clip, f32 seconds) {
    const wem::Animator animator(document, 0);
    wem::Mix mix;
    mix.plays.push_back(wem::Play{clip, seconds, 1.0f, true});
    mix.worldSeconds = seconds;
    wem::Pose pose;
    animator.evaluate(mix, pose);
    return pose;
}

/// The worst a vertex of model 0 lands off, over the model's size, at every
/// 25 ms of every clip: @p after's mesh as the runtime plays it, against
/// @p before's as it plays with @p carry laid over each local.
f32 WorstExplicit(const wem::Document& before, const wem::Document& after, std::span<const wem::PoseDelta> carry) {
    const wem::Model& was = before.models.front();
    const wem::Model& now = after.models.front();
    const f32 size = ModelSize(was);
    f32 worst = 0;
    for (u32 clip = 0; clip < before.clips.size(); ++clip) {
        if (before.clips[clip].model != 0 || wem::IsGlobalLoop(before.clips[clip]))
            continue;
        for (u32 ms = 0; ms <= wem::ClipMs(before.clips[clip]); ms += 25) {
            const f32 seconds = static_cast<f32>(ms) / 1000.0f;
            const wem::Pose a = PlayedPose(before, clip, seconds);
            const wem::Pose b = PlayedPose(after, clip, seconds);
            REQUIRE(a.skinning.size() == was.nodes.size());
            REQUIRE(b.skinning.size() == was.nodes.size());
            // The bind the clip played under, carried onto the changed frames.
            const std::vector<Matrix44f> frames = ExplicitFrames(a.local, was.nodes, carry);
            std::vector<Matrix44f> expect(frames.size());
            for (u32 n = 0; n < frames.size(); ++n)
                expect[n] = a.skinning[n] * Matrix44f::inverse(a.frame[n]) * frames[n];
            for (std::size_t m = 0; m < was.meshes.size(); ++m) {
                const auto from = was.meshes[m].attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                                         wem::geom::Domain::Vertex);
                const auto to = now.meshes[m].attributes.get<Vector3f>(wem::geom::names::kPosition,
                                                                       wem::geom::Domain::Vertex);
                REQUIRE(from.size() == to.size());
                const auto holds = Holds(was.meshes[m], from.size());
                for (std::size_t v = 0; v < from.size(); ++v) {
                    Vector3f target{0, 0, 0}, got{0, 0, 0};
                    for (const wem::geom::Influence& one : holds[v]) {
                        target = target + Apply(expect[one.bone], from[v]) * one.weight;
                        got = got + Apply(b.skinning[one.bone], to[v]) * one.weight;
                    }
                    worst = std::max(worst, (got - target).length() / size);
                }
            }
        }
    }
    return worst;
}

/// The worst a bind and a rest disagree by after a re-bind, against before:
/// `IREF * F` is kept node by node, so the bind is still the rest it was.
f32 BindDrift(const wem::Model& before, const wem::Model& after) {
    const std::vector<Matrix44f> was = ExplicitFrames(LocalsOf(before.nodes), before.nodes, {});
    const std::vector<Matrix44f> now = ExplicitFrames(LocalsOf(after.nodes), after.nodes, {});
    f32 worst = 0;
    for (u32 n = 0; n < before.nodes.size(); ++n) {
        const Matrix44f a = before.nodes.inverseBindMatrix(n) * was[n];
        const Matrix44f b = after.nodes.inverseBindMatrix(n) * now[n];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                worst = std::max(worst, std::fabs(a.data[r][c] - b.data[r][c]));
    }
    return worst;
}

} // namespace

TEST_CASE("an explicit rig re-binds and plays as before", "[rebind][explicit]") {
    const wem::Document before = ExplicitFigure();
    const wem::NodeTree& tree = before.models.front().nodes;
    const std::vector<wem::Transform> rest = ExplicitRestUnder(tree, ExplicitDeltas(tree));
    wem::Document after = before;
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);
    CHECK(result.nodesMoved == tree.size());
    CHECK(result.verticesMoved > 0u);
    // StarCraft II keeps a rest as the channel's `initValue`: no key is added.
    CHECK(result.keysAdded == 0u);
    CHECK(result.keysRewritten == 0u);
    CHECK(WorstExplicit(before, after, {}) < 1e-4f);
    CHECK(BindDrift(before.models.front(), after.models.front()) < 1e-3f);
    // The nodes stand where the rest put them.
    const std::vector<wem::Transform> landed = ExplicitRestUnder(after.models.front().nodes, {});
    for (u32 n = 0; n < tree.size(); ++n) {
        CHECK((landed[n].translation - rest[n].translation).length() < 1e-3f);
        CHECK(std::fabs(landed[n].rotation.dot(rest[n].rotation)) > 1.0f - 1e-5f);
    }
    CHECK(wem::RestExtent(before.models.front(), rest).valid());
}

TEST_CASE("an explicit rig outside StarCraft keeps its rests as constants", "[rebind][explicit]") {
    const wem::Document before = ExplicitFigure(wem::ProfileId::Diablo3);
    const wem::NodeTree& tree = before.models.front().nodes;
    const std::vector<wem::Transform> rest = ExplicitRestUnder(tree, ExplicitDeltas(tree));
    wem::Document after = before;
    const wem::RebindResult result = wem::Rebind(after, 0, rest);
    REQUIRE(result.ok);
    // The upper arm's step, which Stand never keys.
    CHECK(result.keysAdded > 0u);
    CHECK(WorstExplicit(before, after, {}) < 1e-4f);
}

TEST_CASE("an explicit rig takes the change", "[rebind][explicit][carry]") {
    for (const wem::ProfileId profile : {wem::ProfileId::Sc2, wem::ProfileId::Diablo3}) {
        const wem::Document before = ExplicitFigure(profile);
        const wem::NodeTree& tree = before.models.front().nodes;
        const std::vector<wem::PoseDelta> deltas = ExplicitDeltas(tree);
        wem::RebindOptions options;
        options.carry = deltas;
        wem::Document after = before;
        const wem::RebindResult result = wem::Rebind(after, 0, ExplicitRestUnder(tree, deltas), options);
        REQUIRE(result.ok);
        CHECK(result.keysRewritten > 0u);
        CHECK(WorstExplicit(before, after, deltas) < 1e-4f);
    }
}
