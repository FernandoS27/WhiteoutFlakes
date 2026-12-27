#include "sc2_corn_surface.h"

#include "sc2_corn_lanes.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/anim/track_read.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/nodes/emitters.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

/// A part under this much of the emission goes to a neighbour.
constexpr f32 kSmallPart = 0.02f;

/// Past this spread of its corners' masks a triangle is cut into sixteen, so
/// that the mask is felt inside it.
constexpr f32 kMaskSpread = 1.0f / 8.0f;
constexpr u32 kMaskCuts = 4;

/// One place a particle can land: a triangle, or a piece of one.
struct Spot {
    std::array<Vector3f, 3> corners;
    f32 weight = 0.0f;
    u32 node = wem::kInvalidNode;

    Vector3f Centre() const {
        return (corners[0] + corners[1] + corners[2]) * (1.0f / 3.0f);
    }
};

/// What the tracks do to each node of a model, its ancestors' left out.
struct Moves {
    /// Turned, shifted or scaled from its rest, which for a staged rig is no
    /// transform at all; scaled by more than shows; and by a global loop or
    /// towards the camera.
    std::vector<bool> any;
    std::vector<bool> scales;
    std::vector<bool> untold;
};

Moves MovesOf(const wem::Document& staged, u32 model) {
    constexpr f32 kEps = 1e-3f;
    constexpr f32 kScaleShows = 0.02f;
    const wem::Model& m = staged.models[model];
    Moves moves;
    moves.any.assign(m.nodes.size(), false);
    moves.scales = moves.any;
    moves.untold = moves.any;
    for (u32 n = 0; n < m.nodes.size(); ++n) {
        const auto& billboards = m.nodes.nodes[n].sc2Billboards;
        if (!billboards.empty() && billboards.front().type != 4) // read, never applied
            moves.any[n] = moves.untold[n] = true;
    }
    std::map<u32, const wem::AnimChannel*> channels;
    const auto departs = [&](const wem::AnimChannel& channel, const u8* bytes, f32 scaled) {
        std::array<f32, 4> v{0.0f, 0.0f, 0.0f, 0.0f};
        std::memcpy(v.data(), bytes, std::min<std::size_t>(sizeof(v), geom::AttrTypeSize(channel.valueType)));
        switch (channel.target.channel) {
        case wem::Channel::Translation:
            return std::abs(v[0]) + std::abs(v[1]) + std::abs(v[2]) > kSc2CornSimUnit * kEps;
        case wem::Channel::Rotation:
            return std::abs(v[0]) + std::abs(v[1]) + std::abs(v[2]) > kEps;
        default:
            return std::abs(v[0] - 1.0f) + std::abs(v[1] - 1.0f) + std::abs(v[2] - 1.0f) > scaled;
        }
    };
    for (const wem::AnimChannel& channel : m.animChannels.channels) {
        const bool placed = channel.target.channel == wem::Channel::Translation ||
                            channel.target.channel == wem::Channel::Rotation ||
                            channel.target.channel == wem::Channel::Scale;
        if (!placed || channel.target.kind != wem::TrackTarget::Kind::Node || channel.target.node >= m.nodes.size())
            continue;
        channels.emplace(channel.id, &channel);
    }
    for (const wem::Clip& clip : staged.clips) {
        if (clip.model != model)
            continue;
        for (const wem::SubTrackContainer& container : clip.containers) {
            for (const wem::SubTrack& track : container.subTracks) {
                const auto found = channels.find(track.channel);
                if (found == channels.end() || !track.wellSized(found->second->valueType))
                    continue;
                const wem::AnimChannel& channel = *found->second;
                const u32 node = channel.target.node;
                const std::size_t stride = track.keyCount() != 0 ? track.values.size() / track.keyCount() : 0;
                for (std::size_t k = 0; k < track.keyCount(); ++k) {
                    const u8* const key = track.values.data() + k * stride;
                    if (!departs(channel, key, kEps))
                        continue;
                    moves.any[node] = true;
                    moves.untold[node] = moves.untold[node] || wem::IsGlobalLoop(clip);
                    if (channel.target.channel != wem::Channel::Scale || departs(channel, key, kScaleShows)) {
                        moves.scales[node] = moves.scales[node] || channel.target.channel == wem::Channel::Scale;
                        break;
                    }
                }
            }
        }
    }
    return moves;
}

/// Whether @p of holds for @p n or a node it hangs from.
bool AlongChain(const wem::NodeTree& tree, const std::vector<bool>& of, u32 n) {
    for (u32 depth = 0; n < tree.size() && depth < 256; n = tree.nodes[n].parent, ++depth)
        if (of[n])
            return true;
    return false;
}

/// The node @p n moves with: itself or the nearest ancestor a track moves, and
/// where none does the root of its chain.
u32 Carrier(const wem::NodeTree& tree, const std::vector<bool>& moving, u32 n) {
    for (u32 depth = 0; depth < 256; ++depth) {
        if (moving[n] || tree.nodes[n].parent >= tree.size())
            return n;
        n = tree.nodes[n].parent;
    }
    return n;
}

/// The bone most of the triangle's skin hangs on.
u32 BoneOf(const wem::Mesh& mesh, const geom::RenderMesh& view, const geom::RenderRange& range,
           const std::array<u32, 3>& corners) {
    if (range.section < mesh.sections.size() && mesh.sections[range.section].rigidNode)
        return *mesh.sections[range.section].rigidNode;
    std::map<u32, f32> weights;
    for (const u32 corner : corners) {
        const u32 vertex = corner < view.vertexToWemVertex.size() ? view.vertexToWemVertex[corner] : wem::kInvalidNode;
        if (vertex >= mesh.skin.vertexCount())
            continue;
        for (const auto& influence : mesh.skin.forVertex(vertex))
            weights[influence.bone] += influence.weight;
    }
    const auto best = std::max_element(weights.begin(), weights.end(),
                                       [](const auto& a, const auto& b) { return a.second < b.second; });
    return best == weights.end() ? wem::kInvalidNode : best->first;
}

/// Every triangle of @p sections, weighted as the game lands on it.
std::vector<Spot> Spots(const wem::Model& model, std::span<const u32> sections) {
    struct Raw {
        std::array<Vector3f, 3> corners;
        std::array<f32, 3> mask;
        u32 node;
    };
    std::vector<Raw> raw;
    std::map<u32, std::vector<u32>> byMesh;
    for (const u32 entry : sections)
        byMesh[wem::Sc2ShapeSectionMesh(entry)].push_back(wem::Sc2ShapeSectionIndex(entry));
    for (const auto& [index, wanted] : byMesh) {
        if (index >= model.meshes.size())
            continue;
        const wem::Mesh& mesh = model.meshes[index];
        geom::RenderMeshDesc desc = geom::RenderMeshDesc::Standard();
        desc.attributes.push_back({geom::names::color(0), ::whiteout::utils::AttributeClass::Color,
                                   ::whiteout::utils::AttributeEncoding::Float32, 4, 0});
        const geom::RenderMesh view = geom::BuildRenderMesh(mesh, desc);
        const std::vector<Vector3f> positions = view.vertices.getPositions();
        const std::vector<Vector4f> colours = view.vertices.getColors();
        for (const geom::RenderRange& range : view.ranges) {
            // A section named twice is picked from twice as often.
            const auto times = std::count(wanted.begin(), wanted.end(), range.section);
            for (u32 i = range.firstIndex; times != 0 && i + 2 < range.firstIndex + range.indexCount; i += 3) {
                const std::array<u32, 3> at{view.indices[i], view.indices[i + 1], view.indices[i + 2]};
                if (std::any_of(at.begin(), at.end(), [&](u32 v) { return v >= positions.size(); }))
                    continue;
                Raw r;
                for (std::size_t c = 0; c < 3; ++c) {
                    r.corners[c] = positions[at[c]];
                    // The layer's bytes, which the view hands over as they are.
                    r.mask[c] = at[c] < colours.size() ? std::clamp(colours[at[c]].x / 255.0f, 0.0f, 1.0f) : 1.0f;
                }
                r.node = BoneOf(mesh, view, range, at);
                raw.insert(raw.end(), static_cast<std::size_t>(times), r);
            }
        }
    }

    std::vector<Spot> out;
    f32 accepted = 0.0f;
    const auto add = [&](const std::array<Vector3f, 3>& corners, f32 mask, f32 part, u32 node) {
        // `byte < draw` retries, the draw one of 256.
        const f32 taken = (std::floor(mask * 255.0f) + 1.0f) / 256.0f;
        accepted += part * taken;
        out.push_back({corners, taken, node});
        out.back().weight = taken;
    };
    std::vector<f32> parts;
    for (const Raw& r : raw) {
        const auto [lo, hi] = std::minmax_element(r.mask.begin(), r.mask.end());
        const f32 each = 1.0f / static_cast<f32>(raw.size());
        if (*hi - *lo <= kMaskSpread) {
            add(r.corners, (r.mask[0] + r.mask[1] + r.mask[2]) / 3.0f, each, r.node);
            parts.push_back(each);
            continue;
        }
        const f32 step = 1.0f / static_cast<f32>(kMaskCuts);
        const auto at = [&](u32 i, u32 j) {
            const f32 b = static_cast<f32>(i) * step;
            const f32 c = static_cast<f32>(j) * step;
            return std::pair{r.corners[0] * (1.0f - b - c) + r.corners[1] * b + r.corners[2] * c,
                             r.mask[0] * (1.0f - b - c) + r.mask[1] * b + r.mask[2] * c};
        };
        const auto piece = [&](const auto& a, const auto& b, const auto& c) {
            add({a.first, b.first, c.first}, (a.second + b.second + c.second) / 3.0f, each * step * step, r.node);
            parts.push_back(each * step * step);
        };
        for (u32 i = 0; i < kMaskCuts; ++i)
            for (u32 j = 0; i + j < kMaskCuts; ++j) {
                piece(at(i, j), at(i + 1, j), at(i, j + 1));
                if (i + j + 1 < kMaskCuts)
                    piece(at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
            }
    }
    // 31 tries go by the mask; the 32nd is taken where it lands.
    const f32 left = std::pow(std::clamp(1.0f - accepted, 0.0f, 1.0f), 31.0f);
    for (std::size_t k = 0; k < out.size(); ++k)
        out[k].weight = parts[k] * (out[k].weight * (1.0f - left) / std::max(accepted, 1e-9f) + left);
    return out;
}

/// At most `kSc2SurfaceTriangles` of @p spots, each standing as often as it
/// weighs.
std::vector<const Spot*> Table(const std::vector<const Spot*>& spots) {
    const auto [lo, hi] = std::minmax_element(spots.begin(), spots.end(),
                                              [](const Spot* a, const Spot* b) { return a->weight < b->weight; });
    if (spots.size() <= kSc2SurfaceTriangles && (*hi)->weight <= (*lo)->weight * 1.01f)
        return spots;
    f32 total = 0.0f;
    for (const Spot* s : spots)
        total += s->weight;
    std::vector<const Spot*> out;
    std::size_t at = 0;
    f32 passed = spots[0]->weight;
    for (std::size_t k = 0; k < kSc2SurfaceTriangles; ++k) {
        const f32 want = total * (static_cast<f32>(k) + 0.5f) / static_cast<f32>(kSc2SurfaceTriangles);
        while (passed < want && at + 1 < spots.size())
            passed += spots[++at]->weight;
        out.push_back(spots[at]);
    }
    return out;
}

} // namespace

std::vector<Sc2SurfacePart> Sc2SurfaceParts(const wem::Document& staged, u32 model, std::span<const u32> sections,
                                            u32 fallback) {
    const wem::Model& m = staged.models[model];
    const wem::NodeTree& tree = m.nodes;
    const Moves moves = MovesOf(staged, model);
    const std::vector<bool>& moving = moves.any;
    std::vector<Spot> spots = Spots(m, sections);

    // The parts: each spot under the node that carries its bone. What nothing
    // moves is one part, whichever chain it hangs on.
    struct Part {
        f32 share = 0.0f;
        Vector3f centre{0, 0, 0};
        std::vector<const Spot*> spots;
    };
    std::map<u32, Part> parts;
    u32 stillNode = wem::kInvalidNode;
    const auto carrier = [&](u32 bone) {
        const u32 n = Carrier(tree, moving, bone < tree.size() ? bone : fallback);
        if (moving[n])
            return n;
        if (stillNode == wem::kInvalidNode)
            stillNode = n;
        return stillNode;
    };
    for (const Spot& s : spots) {
        Part& p = parts[carrier(s.node)];
        p.centre = p.centre + s.Centre() * s.weight;
        p.share += s.weight;
        p.spots.push_back(&s);
    }

    // Too many, or too small to be worth an effect: the smallest joins the
    // nearest of its ancestors that has a part, else the nearest part.
    while (parts.size() > 1) {
        const auto small = std::min_element(parts.begin(), parts.end(), [](const auto& a, const auto& b) {
            return a.second.share < b.second.share;
        });
        if (parts.size() <= kSc2SurfaceParts && small->second.share >= kSmallPart)
            break;
        Part gone = std::move(small->second);
        const u32 from = small->first;
        parts.erase(small);
        auto into = parts.end();
        for (u32 n = tree.nodes[from].parent, depth = 0; n < tree.size() && into == parts.end() && depth < 256;
             n = tree.nodes[n].parent, ++depth)
            into = parts.find(n);
        if (into == parts.end()) {
            const Vector3f at = gone.centre * (1.0f / std::max(gone.share, 1e-12f));
            const auto away = [&](const Part& p) {
                return (p.centre * (1.0f / std::max(p.share, 1e-12f)) - at).length();
            };
            into = std::min_element(parts.begin(), parts.end(), [&](const auto& a, const auto& b) {
                return away(a.second) < away(b.second);
            });
        }
        into->second.share += gone.share;
        into->second.centre = into->second.centre + gone.centre;
        into->second.spots.insert(into->second.spots.end(), gone.spots.begin(), gone.spots.end());
    }

    std::vector<Sc2SurfacePart> out;
    f32 total = 0.0f;
    for (const auto& [node, part] : parts)
        total += part.share;
    const auto place = [&](u32 node) {
        Sc2SurfacePart& p = out.emplace_back();
        p.node = node;
        p.surface.still = node >= tree.size() || !moving[node];
        p.scales = AlongChain(tree, moves.scales, node);
        p.untold = AlongChain(tree, moves.untold, node);
        const Vector3f pivot = node < tree.size() ? tree.nodes[node].pivot : Vector3f{0, 0, 0};
        p.surface.modelOrigin = Sc2EffectAxes(pivot) * (-1.0f / kSc2CornSimUnit);
        return pivot;
    };
    for (const auto& [node, part] : parts) {
        const Vector3f pivot = place(node);
        Sc2CornSurface& surface = out.back().surface;
        surface.share = part.share / std::max(total, 1e-12f);
        for (const Spot* s : Table(part.spots)) {
            const auto sim = [](const Vector3f& v) { return Sc2EffectAxes(v) * (1.0f / kSc2CornSimUnit); };
            surface.triangles.push_back({sim(s->corners[0] - pivot), sim(s->corners[1] - s->corners[0]),
                                         sim(s->corners[2] - s->corners[0])});
        }
    }
    if (out.empty())
        place(Carrier(tree, moving, fallback));
    std::stable_sort(out.begin(), out.end(), [](const Sc2SurfacePart& a, const Sc2SurfacePart& b) {
        return a.surface.share > b.surface.share;
    });
    return out;
}

void StandInModel(Sc2CornSurface& surface) {
    surface.told = !surface.still && !surface.triangles.empty();
    if (!surface.told)
        for (Sc2SurfaceTriangle& t : surface.triangles)
            t.corner = t.corner - surface.modelOrigin;
    surface.modelOrigin = {0.0f, 0.0f, 0.0f};
    surface.still = true;
}

} // namespace whiteout::flakes
