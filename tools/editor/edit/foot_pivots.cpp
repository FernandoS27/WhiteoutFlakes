#include "edit/foot_pivots.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/rigging/followers.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace whiteout::flakes::edit {

namespace {

namespace wem = ::whiteout::models::wem;

/// The ball with no Toe: this share of the way from heel to toe tip.
constexpr f32 kBallShare = 0.6f;
/// A sole vertex is in the lowest tenth of the foot's height.
constexpr f32 kSoleShare = 0.1f;
/// A foot vertex is weighted half or more to the End and its Toe.
constexpr f32 kFootWeight = 0.5f;

Vector3f OriginOf(const Matrix44f& m) {
    return Vector3f{m.data[3][0], m.data[3][1], m.data[3][2]};
}

} // namespace

u32 ToeOf(const wem::NodeTree& tree, u32 end) {
    if (end >= tree.size())
        return wem::kInvalidNode;
    for (u32 n = 0; n < tree.size(); ++n)
        if (tree.nodes[n].parent == end && !tree.nodes[n].removed && tree.nodes[n].rig.role == wem::RigRole::Toe)
            return n;
    return wem::kInvalidNode;
}

Vector3f PivotAt(const wem::NodeTree& tree, std::span<const Matrix44f> frames, u32 end, const Vector3f& local) {
    if (end >= tree.size() || end >= frames.size())
        return local;
    return transform_point(local, frames[end]);
}

const std::optional<FootPivots>& RollPivots::Of(const wem::Document& document, u32 model, u32 end,
                                                u32 atRevision) {
    if (atRevision != revision) {
        found.clear();
        revision = atRevision;
    }
    auto at = found.find(end);
    if (at == found.end())
        at = found.emplace(end, FootPivotsOf(document, model, end)).first;
    return at->second;
}

std::optional<FootPivots> FootPivotsOf(const wem::Document& document, u32 model, u32 end) {
    if (model >= document.models.size())
        return std::nullopt;
    const wem::Model& owner = document.models[model];
    const wem::NodeTree& tree = owner.nodes;
    if (end >= tree.size())
        return std::nullopt;
    const std::vector<Matrix44f> rest = wem::RestFrames(tree);
    const u32 toeJoint = ToeOf(tree, end);
    // The foot's vertices at rest: skinned half or more to it.
    std::vector<Vector3f> foot;
    for (const wem::Mesh& mesh : owner.meshes) {
        const std::span<const Vector3f> positions =
            mesh.attributes.get<const Vector3f>(wem::geom::names::kPosition, wem::geom::Domain::Vertex);
        for (u32 v = 0; v < positions.size() && v < mesh.skin.vertexCount(); ++v) {
            f32 weight = 0.0f;
            for (const wem::geom::Influence& in : mesh.skin.forVertex(v))
                if (in.bone == end || (toeJoint != wem::kInvalidNode && in.bone == toeJoint))
                    weight += in.weight;
            if (weight >= kFootWeight)
                foot.push_back(positions[v]);
        }
    }
    if (foot.empty())
        return std::nullopt;
    const Vector3f ankle = OriginOf(rest[end]);
    // The foot's line, flat on the ground: ankle to Toe, or to the foot's middle.
    Vector3f middle{0, 0, 0};
    for (const Vector3f& p : foot)
        middle = middle + p;
    middle = middle * (1.0f / static_cast<f32>(foot.size()));
    Vector3f line = (toeJoint != wem::kInvalidNode ? OriginOf(rest[toeJoint]) : middle) - ankle;
    line.z = 0.0f;
    line = line.length() > 1e-5f ? line.normalized() : Vector3f{1, 0, 0};
    f32 low = std::numeric_limits<f32>::max();
    f32 high = std::numeric_limits<f32>::lowest();
    for (const Vector3f& p : foot) {
        low = std::min(low, p.z);
        high = std::max(high, p.z);
    }
    const f32 sole = low + kSoleShare * (high - low);
    Vector3f heel{0, 0, 0};
    Vector3f tip{0, 0, 0};
    f32 rear = std::numeric_limits<f32>::max();
    f32 fore = std::numeric_limits<f32>::lowest();
    for (const Vector3f& p : foot) {
        if (p.z > sole)
            continue;
        const f32 along = (p - ankle).dot(line);
        if (along < rear) {
            rear = along;
            heel = p;
        }
        if (along > fore) {
            fore = along;
            tip = p;
        }
    }
    Vector3f ball = heel + (tip - heel) * kBallShare;
    if (toeJoint != wem::kInvalidNode) {
        // The Toe joint, down on the sole: what the foot rolls over.
        ball = OriginOf(rest[toeJoint]);
        ball.z = low;
    }
    const Matrix44f toLocal = Matrix44f::inverse(rest[end]);
    FootPivots out;
    out.heel = transform_point(heel, toLocal);
    out.ball = transform_point(ball, toLocal);
    out.toe = transform_point(tip, toLocal);
    return out;
}

} // namespace whiteout::flakes::edit
