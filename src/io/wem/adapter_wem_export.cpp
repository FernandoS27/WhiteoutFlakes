#include "io/wem/adapter_wem_export.h"

#include "whiteout/flakes/pose_request.h"
#include "whiteout/flakes/pose_stage.h"

#include <whiteout/models/wem/diagnostics.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/builder.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <unordered_map>

namespace whiteout::flakes::io::adapter_export {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

// A track's keys are these, packed.
static_assert(sizeof(Vector3f) == 12 && sizeof(Quaternion) == 16);

struct Influences {
    std::array<u32, 4> node{};
    std::array<f32, 4> weight{};
    u32 count = 0;
};

/// A vertex's live lanes, one a node, summing to 1; @p root without any.
Influences InfluencesOf(const renderer::model::VertexInfluence* in, std::span<const i32> nodeOf, u32 root) {
    Influences out;
    f32 total = 0.0f;
    for (int lane = 0; in && lane < 4; ++lane) {
        const i32 node = in->boneIdx[lane];
        if (!(in->weight[lane] > 0.0f) || node < 0 || static_cast<usize>(node) >= nodeOf.size() ||
            nodeOf[static_cast<usize>(node)] < 0)
            continue;
        const u32 mapped = static_cast<u32>(nodeOf[static_cast<usize>(node)]);
        u32 k = 0;
        while (k < out.count && out.node[k] != mapped)
            ++k;
        if (k == out.count) {
            out.node[k] = mapped;
            out.weight[k] = 0.0f;
            ++out.count;
        }
        out.weight[k] += in->weight[lane];
        total += in->weight[lane];
    }
    for (u32 k = 0; k < out.count; ++k)
        out.weight[k] /= total;
    if (out.count == 0) {
        out.node[0] = root;
        out.weight[0] = 1.0f;
        out.count = 1;
    }
    return out;
}

/// One key per frame at @p fps over [0, endMs], the last on the end.
std::vector<i32> KeyTimesMs(i32 endMs, u32 fps) {
    std::vector<i32> out;
    for (u32 k = 0;; ++k) {
        const i32 ms = static_cast<i32>(std::lround(static_cast<f64>(k) * 1000.0 / fps));
        if (ms >= endMs)
            break;
        out.push_back(ms);
    }
    out.push_back(std::max(endMs, 0));
    if (out.size() > 1 && out[out.size() - 2] == out.back())
        out.pop_back();
    return out;
}

bool Near(const Vector3f& a, const Vector3f& b, f32 eps) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps && std::fabs(a.z - b.z) <= eps;
}

bool Near(const Quaternion& a, const Quaternion& b, f32 eps) {
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::fabs(dot) >= 1.0f - eps;
}

u32 ChannelFor(wem::Model& model, u32 node, wem::Channel property, geom::AttrType type) {
    for (const wem::AnimChannel& channel : model.animChannels.channels)
        if (channel.target.kind == wem::TrackTarget::Kind::Node && channel.target.node == node &&
            channel.target.channel == property)
            return channel.id;
    wem::AnimChannel channel;
    channel.id = model.animChannels.nextFreeId();
    channel.target.kind = wem::TrackTarget::Kind::Node;
    channel.target.node = node;
    channel.target.channel = property;
    channel.valueType = type;
    return model.animChannels.add(channel);
}

/// @p keys as a track, one key when they hold still, none when they hold the bind.
template <class T>
void Track(wem::Model& model, u32 node, wem::Channel property, const std::vector<f32>& times,
           const std::vector<T>& keys, const T& bind, f32 eps, wem::SubTrackContainer& container) {
    const auto still = [&](const T& value) {
        return std::all_of(keys.begin(), keys.end(), [&](const T& key) { return Near(key, value, eps); });
    };
    if (keys.empty() || still(bind))
        return;
    constexpr bool rotation = std::is_same_v<T, Quaternion>;
    wem::SubTrack track;
    track.channel = ChannelFor(model, node, property, rotation ? geom::AttrType::Quat : geom::AttrType::F32x3);
    track.interp = rotation ? wem::Interpolation::Slerp : wem::Interpolation::Linear;
    const usize used = still(keys.front()) ? 1 : keys.size();
    track.times.assign(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(used));
    track.values.resize(used * sizeof(T));
    std::memcpy(track.values.data(), keys.data(), used * sizeof(T));
    container.subTracks.push_back(std::move(track));
}

Matrix44f LocalRest(std::span<const Node> nodes, const Node& node) {
    return node.parent >= 0 ? node.rest * Matrix44f::inverse(nodes[static_cast<usize>(node.parent)].rest) : node.rest;
}

/// A node collapsed onto its origin, which is how an adapter hides what hangs on it.
bool HasNoSize(const Matrix44f& m) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            if (m.data[r][c] != 0.0f)
                return false;
    return true;
}

constexpr i32 kSettleMs = 2500;
constexpr i32 kJoinMs = 250;

wem::Transform Between(const wem::Transform& a, const wem::Transform& b, f32 t) {
    const auto mix = [t](f32 x, f32 y) { return x + (y - x) * t; };
    const auto mix3 = [&](const Vector3f& x, const Vector3f& y) {
        return Vector3f{mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)};
    };
    wem::Transform out;
    out.translation = mix3(a.translation, b.translation);
    out.scale = mix3(a.scale, b.scale);
    out.rotation = Quaternion::slerp(a.rotation, b.rotation, t);
    return out;
}

/// The poses of one sequence at the times asked of it, in their order.
class Player {
public:
    Player(const renderer::model::IModelSource& source, i32 sequence, const renderer::model::SequenceInfo& info,
           bool physics)
        : source_(source), info_(info), sequence_(sequence) {
        if (physics) {
            source.CreatePoseStages(stages_);
            // Those that wait for a host's ground or target have neither here.
            std::erase_if(stages_, [](const auto& stage) { return stage->NeedsHostInputs(); });
        }
    }
    bool simulates() const {
        return !stages_.empty();
    }

    std::vector<Matrix44f> At(i32 ms) {
        // The stages step as at 60 frames a second.
        while (simulates() && at_ >= 0 && ms - at_ > 25)
            Run(at_ + 17);
        return Run(ms);
    }

private:
    std::vector<Matrix44f> Run(i32 ms) {
        ClipRef play;
        play.sequence = sequence_;
        play.timeMs = info_.startMs + ms;
        play.elapsedMs = ms;
        play.loop = !info_.nonLooping;
        renderer::model::FrameState state = source_.Evaluate(PoseRequest::OneClip(play));
        renderer::animation::PoseStageContext context;
        // Back at the start of a loop is where its end left off.
        context.frameDtMs = at_ >= 0 ? std::max(ms - at_, 0) : 0;
        for (const auto& stage : stages_)
            stage->Run(state, context);
        at_ = ms;
        return std::move(state.boneWorldMatrices);
    }

    const renderer::model::IModelSource& source_;
    const renderer::model::SequenceInfo& info_;
    renderer::animation::PoseStageList stages_;
    i32 sequence_;
    i32 at_ = -1;
};

/// Whether a sequence ends in the pose it starts in, within a hundredth of the
/// model's size.
bool Closes(const renderer::model::IModelSource& source, i32 sequence, const renderer::model::SequenceInfo& info,
            i32 length, std::span<const Node> nodes) {
    Player player(source, sequence, info, false);
    const std::vector<Matrix44f> first = player.At(0), last = player.At(length);
    f32 size = 0.0f, apart = 0.0f;
    const auto reach = [](const Matrix44f& a, const Matrix44f& b) {
        return std::hypot(a.data[3][0] - b.data[3][0], a.data[3][1] - b.data[3][1], a.data[3][2] - b.data[3][2]);
    };
    for (const Node& node : nodes) {
        size = std::max(size, reach(node.rest, nodes.front().rest));
        if (node.source < first.size() && node.source < last.size())
            apart = std::max(apart, reach(first[node.source], last[node.source]));
    }
    return apart <= size * 0.01f;
}

} // namespace

std::string UniqueName(std::string name, std::set<std::string>& used) {
    if (used.insert(name).second)
        return name;
    for (u32 k = 2;; ++k)
        if (std::string candidate = name + "_" + std::to_string(k); used.insert(candidate).second)
            return candidate;
}

void BuildNodes(std::span<const Node> nodes, wem::Model& model) {
    wem::NodeTree& tree = model.nodes;
    tree.rig = wem::RigConvention::ExplicitBind;
    wem::PoseSchema bind;
    bind.name = "bind";
    bind.space = wem::PoseSpace::Model;
    bind.inverse = true;
    bind.storage = wem::PoseStorage::Matrix;
    tree.poseSchema.push_back(bind);
    tree.authoritativePose = 0;

    std::vector<Matrix44f> world;
    for (const Node& from : nodes) {
        wem::Node node;
        node.name = from.name;
        node.kind = wem::NodeKind::Bone;
        node.resetPayloadForKind();
        node.parent = from.parent >= 0 ? static_cast<u32>(from.parent) : wem::kInvalidNode;
        node.local = wem::FromMatrix(LocalRest(nodes, from));
        // The bind is the composition WEM itself makes of the locals, so a
        // vertex at bind skins by the identity.
        const Matrix44f own = wem::ToMatrix(node.local);
        world.push_back(node.parent != wem::kInvalidNode ? own * world[node.parent] : own);
        tree.add(std::move(node));
    }
    tree.conformPoses();
    for (u32 n = 0; n < tree.size(); ++n) {
        wem::Node& node = tree.nodes[n];
        node.poseMatrices.assign(node.poses.size(), Matrix44f::identity());
        node.poseMatrices[0] = Matrix44f::inverse(world[n]);
        node.poses[0] = wem::FromMatrix(node.poseMatrices[0]);
    }
}

u32 AddPoint(wem::Model& model, std::string name, u32 parent, const Matrix44f& local) {
    wem::NodeTree& tree = model.nodes;
    wem::Node node;
    node.name = std::move(name);
    node.kind = wem::NodeKind::Attachment;
    node.resetPayloadForKind();
    node.parent = parent;
    node.local = wem::FromMatrix(local);
    const Matrix44f bind = tree.nodes[parent].poseMatrices[0] * Matrix44f::inverse(wem::ToMatrix(node.local));
    node.poses.push_back(wem::FromMatrix(bind));
    node.poseMatrices.push_back(bind);
    return tree.add(std::move(node));
}

bool BuildMesh(const Geoset& geoset, std::span<const i32> nodeOf, wem::Model& model, wem::Diagnostics& diagnostics) {
    const usize count = geoset.vertices.size();
    if (count == 0 || (geoset.skin && geoset.skin->influences.size() != count))
        return false;

    geom::MeshBuilder builder;
    wem::MeshSection section;
    section.name = geoset.name;
    section.materialSlot = geoset.slot;
    const u32 sectionIndex = builder.addSection(std::move(section));

    // Welded with every vertex at its place that deforms alike: a seam's
    // corners keep their own normals and UVs.
    std::vector<geom::VertexId> vertexOf(count);
    std::unordered_map<std::string, geom::VertexId> welded;
    for (usize k = 0; k < count; ++k) {
        const Influences influences =
            InfluencesOf(geoset.skin ? &geoset.skin->influences[k] : nullptr, nodeOf, geoset.root);
        const Vector3f& position = geoset.vertices[k].position;
        std::string key(reinterpret_cast<const char*>(&position), sizeof(position));
        key.append(reinterpret_cast<const char*>(influences.node.data()), sizeof(u32) * influences.count);
        key.append(reinterpret_cast<const char*>(influences.weight.data()), sizeof(f32) * influences.count);
        if (const auto found = welded.find(key); found != welded.end()) {
            vertexOf[k] = found->second;
            continue;
        }
        const geom::VertexId vertex = builder.addVertex(position);
        for (u32 i = 0; i < influences.count; ++i)
            builder.addInfluence(vertex, influences.node[i], influences.weight[i]);
        welded.emplace(std::move(key), vertex);
        vertexOf[k] = vertex;
    }

    for (usize i = 0; i + 2 < geoset.indices.size(); i += 3) {
        const u32 corners[3] = {geoset.indices[i], geoset.indices[i + 1], geoset.indices[i + 2]};
        if (corners[0] >= count || corners[1] >= count || corners[2] >= count)
            continue;
        const geom::FaceId face =
            builder.addTriangle(vertexOf[corners[0]], vertexOf[corners[1]], vertexOf[corners[2]], sectionIndex);
        for (u32 c = 0; c < 3; ++c) {
            const Vertex& v = geoset.vertices[corners[c]];
            builder.setCornerAttr(face, c, geom::names::kNormal, v.normal);
            builder.setCornerAttr(face, c, geom::names::kTangent, v.tangent);
            for (u32 set = 0; set < geoset.uvSets; ++set)
                builder.setCornerAttr(face, c, geom::names::uv(set), v.uvs[set]);
            if (geoset.occluded) {
                const u8 grey = static_cast<u8>(std::clamp(v.occlusion, 0.0f, 1.0f) * 255.0f + 0.5f);
                builder.setCornerAttr(face, c, geom::names::color(0), std::array<u8, 4>{grey, grey, grey, 255});
            }
        }
    }

    geom::MeshBuilder::BuildOutcome outcome = builder.build();
    if (outcome.mesh.faceCount() == 0)
        return false;
    if (outcome.repairStats.facesDropped != 0)
        diagnostics.info(wem::DiagCode::Unspecified,
                         "geoset " + std::to_string(geoset.index) + ": " +
                             std::to_string(outcome.repairStats.facesDropped) + " triangle(s) with no area left out");
    outcome.mesh.name = geoset.name;
    outcome.mesh.recomputeBounds();
    model.meshes.push_back(std::move(outcome.mesh));
    return true;
}

void SetBounds(wem::Model& model, wem::Document& document) {
    wem::ResetExtent(model.bounds);
    for (const wem::Mesh& mesh : model.meshes) {
        wem::GrowExtent(model.bounds, mesh.bounds.minimum);
        wem::GrowExtent(model.bounds, mesh.bounds.maximum);
    }
    wem::FinishExtent(model.bounds);
    document.bounds = model.bounds;
}

std::vector<usize> ClipOrder(const renderer::model::IModelSource& source) {
    // The rest first: a reader with no rest of its own opens on the first clip.
    const usize count = source.GetSequences().size();
    std::vector<usize> order;
    const i32 rest = source.RestSequence();
    if (rest >= 0 && static_cast<usize>(rest) < count)
        order.push_back(static_cast<usize>(rest));
    for (usize s = 0; s < count; ++s)
        if (static_cast<i32>(s) != rest)
            order.push_back(s);
    return order;
}

namespace {

wem::Clip HeadOf(const renderer::model::SequenceInfo& sequence) {
    wem::Clip clip;
    clip.name = sequence.name;
    clip.model = 0;
    clip.duration = static_cast<f32>(std::max(sequence.endMs - sequence.startMs, 0)) / 1000.0f;
    clip.looping = !sequence.nonLooping;
    return clip;
}

} // namespace

std::vector<wem::Clip> ClipHeads(const renderer::model::IModelSource& source) {
    const std::vector<renderer::model::SequenceInfo> table = source.GetSequences();
    std::vector<wem::Clip> out;
    for (const usize s : ClipOrder(source))
        out.push_back(HeadOf(table[s]));
    return out;
}

void BuildClips(const renderer::model::IModelSource& source, std::span<const Node> nodes, u32 fps,
                const Sampling& sampling, wem::Document& document, wem::Diagnostics& diagnostics) {
    struct {
        u32 keys = 0;
        f32 worst = 0.0f;
        std::string where;
    } shear;
    wem::Model& model = document.models.front();
    const std::vector<renderer::model::SequenceInfo> table = source.GetSequences();
    for (const usize s : ClipOrder(source)) {
        const i32 length = std::max(table[s].endMs - table[s].startMs, 0);
        const u32 at = static_cast<u32>(document.clips.size());
        if (std::find(sampling.leftOut.begin(), sampling.leftOut.end(), at) != sampling.leftOut.end()) {
            document.clips.push_back(HeadOf(table[s]));
            continue;
        }
        const std::vector<i32> ms = KeyTimesMs(length, fps);
        std::vector<f32> times(ms.size());
        for (usize k = 0; k < ms.size(); ++k)
            times[k] = static_cast<f32>(ms[k]) / 1000.0f;
        const bool loops = !table[s].nonLooping;

        Player player(source, static_cast<i32>(s), table[s], sampling.physics);
        // Whole loops until the cloth has settled into them, unless the pose
        // jumps from the end to the start. The cloth may still swing another
        // way on every other one, so the last keys lead into where the loop
        // before ended, which is where this one began.
        const bool settles = player.simulates() && loops && length > 0 &&
                             Closes(source, static_cast<i32>(s), table[s], length, nodes);
        const i32 joinMs = settles ? std::min(length / 3, kJoinMs) : 0;
        std::vector<std::vector<Matrix44f>> before(ms.size());
        for (i32 played = 0; settles && played < kSettleMs; played += length)
            for (usize k = 0; k < ms.size(); ++k)
                before[k] = player.At(ms[k]);

        std::vector<std::vector<wem::Transform>> keys(nodes.size());
        for (usize k = 0; k < ms.size(); ++k) {
            const std::vector<Matrix44f> worlds = player.At(ms[k]);
            const auto localOf = [&](usize n, const std::vector<Matrix44f>& posed) {
                const auto worldOf = [&](const Node& node) -> const Matrix44f& {
                    return node.source < posed.size() ? posed[node.source] : node.rest;
                };
                const Node& node = nodes[n];
                const Matrix44f& world = worldOf(node);
                if (node.parent < 0)
                    return world;
                const Matrix44f& parent = worldOf(nodes[static_cast<usize>(node.parent)]);
                // Under a parent of no size any local gives the same: nothing.
                return HasNoSize(parent) ? LocalRest(nodes, node) : world * Matrix44f::inverse(parent);
            };
            const f32 join = joinMs > 0 ? 1.0f - static_cast<f32>(length - ms[k]) / static_cast<f32>(joinMs) : 0.0f;
            for (usize n = 0; n < nodes.size(); ++n) {
                const Matrix44f local = localOf(n, worlds);
                wem::Transform key = wem::FromMatrix(local);
                // No size has no direction either.
                if (HasNoSize(local))
                    key.rotation = keys[n].empty() ? model.nodes.nodes[n].local.rotation : keys[n].back().rotation;
                const Matrix44f back = wem::ToMatrix(key);
                f32 residual = 0.0f;
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        residual = std::max(residual, std::fabs(back.data[r][c] - local.data[r][c]));
                if (residual > 1e-4f) {
                    ++shear.keys;
                    if (residual > shear.worst) {
                        shear.worst = residual;
                        shear.where = table[s].name + ", " + model.nodes.nodes[n].name;
                    }
                }
                if (join > 0.0f)
                    if (const Matrix44f other = localOf(n, before[k]); !HasNoSize(other) && other.data != local.data)
                        key = Between(key, wem::FromMatrix(other), join * join * (3.0f - 2.0f * join));
                keys[n].push_back(key);
            }
        }

        wem::Clip clip = HeadOf(table[s]);
        wem::SubTrackContainer container;
        for (usize n = 0; n < nodes.size(); ++n) {
            const wem::Transform& bind = model.nodes.nodes[n].local;
            std::vector<Vector3f> translation, scale;
            std::vector<Quaternion> rotation;
            for (const wem::Transform& key : keys[n]) {
                translation.push_back(key.translation);
                scale.push_back(key.scale);
                Quaternion q = key.rotation;
                // Each key on the side of the one before, so a slerp takes the short way.
                if (!rotation.empty()) {
                    const Quaternion& p = rotation.back();
                    if (p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0.0f)
                        q = Quaternion{-q.x, -q.y, -q.z, -q.w};
                }
                rotation.push_back(q);
            }
            const u32 node = static_cast<u32>(n);
            Track(model, node, wem::Channel::Translation, times, translation, bind.translation, 1e-6f, container);
            Track(model, node, wem::Channel::Rotation, times, rotation, bind.rotation, 1e-7f, container);
            Track(model, node, wem::Channel::Scale, times, scale, bind.scale, 1e-6f, container);
        }
        clip.containers.push_back(std::move(container));
        document.clips.push_back(std::move(clip));
    }
    if (shear.keys != 0)
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(shear.keys) + " key(s) carry a shear a scale on the axes cannot hold; at "
                                                      "worst " + std::to_string(shear.worst) + " (" + shear.where + ")");
}

} // namespace whiteout::flakes::io::adapter_export
