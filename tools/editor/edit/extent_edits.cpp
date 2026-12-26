#include "edit/extent_edits.h"

#include "edit/anim_clip_read.h"
#include "edit/anim_sample.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/physics/soft_run.h>
#include <whiteout/models/wem/skinning/deform.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <variant>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

/// One frame at 30 fps: the densest the posed mesh is sampled between keys.
constexpr u32 kSampleStepMs = 33;
/// And a conservative measure's: four times as often.
constexpr u32 kConservativeStepMs = 8;
constexpr f32 kPi = 3.14159265358979f;
/// A Warcraft III ribbon segment lives this long at least, whatever it states.
constexpr f32 kRibbonLifeFloor = 0.25f;
/// Samples per piece of work: small enough that the longest animation spreads
/// over the threads too, large enough that handing one out costs nothing.
constexpr usize kSamplesPerTask = 32;
/// A vertex no bone moves.
constexpr u32 kRest = ~0u;

bool Same(const wem::Extent& a, const wem::Extent& b) {
    return a.minimum.x == b.minimum.x && a.minimum.y == b.minimum.y && a.minimum.z == b.minimum.z &&
           a.maximum.x == b.maximum.x && a.maximum.y == b.maximum.y && a.maximum.z == b.maximum.z &&
           a.sphereRadius == b.sphereRadius;
}

bool Same(const std::vector<wem::Extent>& a, const std::vector<wem::Extent>& b) {
    return std::ranges::equal(a, b, [](const wem::Extent& x, const wem::Extent& y) { return Same(x, y); });
}

void Write(wem::Document& document, u32 model, const ModelExtents& extents) {
    document.bounds = extents.document;
    if (model < document.models.size()) {
        wem::Model& target = document.models[model];
        target.bounds = extents.model;
        for (usize m = 0; m < target.meshes.size() && m < extents.meshes.size(); ++m) {
            wem::Mesh& mesh = target.meshes[m];
            mesh.bounds = extents.meshes[m];
            for (usize s = 0; s < mesh.sections.size() && s < extents.sections[m].size(); ++s)
                mesh.sections[s].bounds = extents.sections[m][s];
        }
    }
    for (usize c = 0; c < document.clips.size() && c < extents.clips.size(); ++c)
        document.clips[c].bounds = extents.clips[c];
}

/// The vertices of one section that share one influence set: a run of
/// `DrawnVertices`' coordinate arrays.
struct VertexRun {
    u32 binding = kRest; ///< An index into `DrawnVertices::bindings`, or kRest.
    u32 first = 0;
    u32 count = 0;
};

/// One section's vertices, grouped by what moves them.
struct SectionVertices {
    u32 mesh = 0;
    const wem::MeshSection* section = nullptr;
    const wem::AnimChannel* alpha = nullptr; ///< Its alpha channel, or null.
    std::vector<VertexRun> runs;
};

/// @p model's drawn vertices, per section as `toMdx` splits them into geosets:
/// the corners of the section's faces, so a vertex two sections share counts in
/// each. Laid out coordinate by coordinate, one run per influence set, so a
/// sample blends each of the few hundred sets once and the loop over the
/// vertices is a straight line.
struct DrawnVertices {
    std::vector<f32> x, y, z;
    std::vector<std::vector<geom::Influence>> bindings;
    std::vector<SectionVertices> sections;
};

DrawnVertices GatherVertices(const wem::Model& model) {
    DrawnVertices out;
    std::map<std::vector<std::pair<u32, f32>>, u32> known;
    const auto bind = [&](std::vector<std::pair<u32, f32>> key) {
        if (key.empty())
            return kRest;
        const auto [at, added] = known.try_emplace(std::move(key), static_cast<u32>(out.bindings.size()));
        if (added) {
            std::vector<geom::Influence>& influences = out.bindings.emplace_back();
            for (const auto& [bone, weight] : at->first)
                influences.push_back({bone, weight});
        }
        return at->second;
    };

    for (u32 m = 0; m < model.meshes.size(); ++m) {
        const wem::Mesh& mesh = model.meshes[m];
        const auto positions = mesh.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        const auto sectionOf = mesh.faceSections();
        const geom::FaceSet& faces = mesh.faceSet();

        // Each section's vertices, once each.
        std::vector<std::vector<u32>> used(mesh.sections.size());
        usize cursor = 0;
        for (usize f = 0; f < faces.faceCount(); ++f) {
            const u32 section = f < sectionOf.size() ? sectionOf[f] : 0;
            const u32 valence = faces.faceValence[f];
            if (section < mesh.sections.size())
                for (u32 i = 0; i < valence; ++i)
                    if (const u32 v = faces.cornerVertex[cursor + i]; v < positions.size())
                        used[section].push_back(v);
            cursor += valence;
        }
        for (std::vector<u32>& vertices : used) {
            std::ranges::sort(vertices);
            vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
        }

        for (u32 s = 0; s < mesh.sections.size(); ++s) {
            const wem::MeshSection& section = mesh.sections[s];
            SectionVertices& drawn = out.sections.emplace_back();
            drawn.mesh = m;
            drawn.section = &section;
            for (const wem::AnimChannel& channel : model.animChannels.channels)
                if (channel.target.kind == wem::TrackTarget::Kind::Section && channel.target.mesh == m &&
                    channel.target.sub == s && channel.target.channel == wem::Channel::Alpha)
                    drawn.alpha = &channel;

            std::map<u32, std::vector<u32>> byBinding;
            for (const u32 v : used[s]) {
                std::vector<std::pair<u32, f32>> key;
                f32 total = 0.0f;
                if (!mesh.skin.empty() && v < mesh.skin.vertexCount())
                    for (const geom::Influence& influence : mesh.skin.forVertex(v))
                        if (influence.weight > 0.0f) {
                            key.emplace_back(influence.bone, influence.weight);
                            total += influence.weight;
                        }
                // Weights that do not sum to one are scaled to: the renderer's
                // classic path averages a vertex's group, and an HD weight set
                // sums to 255/255 already. A rigid section's vertex follows its
                // node whole (§5.6 of WEM's design).
                for (auto& [bone, weight] : key)
                    weight /= total;
                if (key.empty() && section.rigidNode)
                    key.emplace_back(*section.rigidNode, 1.0f);
                byBinding[bind(std::move(key))].push_back(v);
            }
            for (const auto& [binding, vertices] : byBinding) {
                drawn.runs.push_back({binding, static_cast<u32>(out.x.size()), static_cast<u32>(vertices.size())});
                for (const u32 v : vertices) {
                    out.x.push_back(positions[v].x);
                    out.y.push_back(positions[v].y);
                    out.z.push_back(positions[v].z);
                }
            }
        }
    }
    return out;
}

/// A value an emitter states, and the channel that keys it, or null.
struct Keyed {
    f32 rest = 0.0f;
    const wem::AnimChannel* channel = nullptr;
};

/// One emitter an animation's box may count: its node, the channel that shows
/// and hides it, and what its payload says its particles or its strip reach.
struct Emitter {
    enum class Kind : u8 { Point, Flight, Ribbon };
    u32 node = 0;
    Kind kind = Kind::Point;
    const wem::AnimChannel* visibility = nullptr;
    /// A flight: the speed, its variation as a share, the cone's half-angle
    /// about the node's +Z in `coneUnit` radians, the pull toward -Z, and the
    /// emission area along the node's X and Y.
    Keyed speed, variation, cone, gravity, life, length, width;
    f32 coneUnit = 1.0f;
    /// The largest particle, on every side.
    f32 size = 0.0f;
    /// A ribbon: its span along the node's +Y and -Y.
    Keyed above, below;
};

std::vector<Emitter> GatherEmitters(const wem::Model& model, const ExtentOptions& options) {
    std::vector<Emitter> out;
    if (!options.particles && !options.ribbons)
        return out;
    const auto channelOf = [&](u32 node, wem::Channel channel, u32 sub) {
        wem::TrackTarget target;
        target.kind = wem::TrackTarget::Kind::Node;
        target.node = node;
        target.channel = channel;
        target.sub = sub;
        return FindChannel(model, target);
    };
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const wem::Node& node = model.nodes.nodes[n];
        if (node.removed)
            continue;
        const auto keyed = [&](f32 rest, auto property) {
            return Keyed{rest, channelOf(n, wem::Channel::EmitterProperty,
                                         wem::EmitterPropertySub(static_cast<u32>(property)))};
        };
        Emitter emitter;
        emitter.node = n;
        emitter.visibility = channelOf(n, wem::Channel::Visibility, 0);
        if (const auto* pe2 = std::get_if<wem::Wc3ParticleEmitter2Payload>(&node.payload)) {
            using P = wem::Wc3Particle2Property;
            emitter.kind = Emitter::Kind::Flight;
            emitter.speed = keyed(pe2->speed, P::Speed);
            emitter.variation = keyed(pe2->variation, P::Variation);
            emitter.cone = keyed(pe2->latitude, P::Latitude);
            emitter.coneUnit = kPi / 180.0f;
            emitter.gravity = keyed(pe2->gravity, P::Gravity);
            emitter.life.rest = pe2->lifespan;
            emitter.length = keyed(pe2->length, P::Length);
            emitter.width = keyed(pe2->width, P::Width);
            // A quad turned to the camera reaches its corner on any side.
            emitter.size = std::max({pe2->start.scaling, pe2->middle.scaling, pe2->end.scaling, 0.0f}) *
                           std::sqrt(2.0f);
        } else if (const auto* prem = std::get_if<wem::Wc3ParticleEmitter1Payload>(&node.payload)) {
            using P = wem::Wc3Particle1Property;
            emitter.kind = Emitter::Kind::Flight;
            emitter.speed = keyed(prem->speed, P::Speed);
            emitter.cone = keyed(prem->latitude, P::Latitude);
            emitter.gravity = keyed(prem->gravity, P::Gravity);
            emitter.life = keyed(prem->lifespan, P::Lifespan);
        } else if (const auto* ribbon = std::get_if<wem::Wc3RibbonEmitterPayload>(&node.payload)) {
            using P = wem::Wc3RibbonProperty;
            emitter.kind = Emitter::Kind::Ribbon;
            emitter.above = keyed(ribbon->heightAbove, P::HeightAbove);
            emitter.below = keyed(ribbon->heightBelow, P::HeightBelow);
            emitter.gravity.rest = ribbon->gravity;
            emitter.life.rest = ribbon->lifespan;
        } else if (const auto* m2Ribbon = std::get_if<wem::M2RibbonEmitterPayload>(&node.payload)) {
            using P = wem::M2RibbonProperty;
            emitter.kind = Emitter::Kind::Ribbon;
            emitter.above = keyed(m2Ribbon->heightAbove, P::HeightAbove);
            emitter.below = keyed(m2Ribbon->heightBelow, P::HeightBelow);
            emitter.gravity.rest = -1.5f * m2Ribbon->gravity;
            emitter.life.rest = m2Ribbon->lifetime;
        } else if (!std::holds_alternative<wem::Wc3CornEmitterPayload>(node.payload) &&
                   !std::holds_alternative<wem::M2ParticleEmitterPayload>(node.payload) &&
                   !std::holds_alternative<wem::Sc2ParticleEmitterPayload>(node.payload) &&
                   !std::holds_alternative<wem::Sc2RibbonEmitterPayload>(node.payload) &&
                   !std::holds_alternative<wem::ParticlePayload>(node.payload) &&
                   !std::holds_alternative<wem::RibbonPayload>(node.payload)) {
            continue;
        }
        const bool ribbon = emitter.kind == Emitter::Kind::Ribbon ||
                            std::holds_alternative<wem::Sc2RibbonEmitterPayload>(node.payload) ||
                            std::holds_alternative<wem::RibbonPayload>(node.payload);
        if (ribbon ? options.ribbons : options.particles)
            out.push_back(emitter);
    }
    return out;
}

/// A running box kept per lane, so the loop that grows it compiles to vector
/// min and max: no lane waits on another, which a single running box would
/// make every vertex do.
struct LaneBox {
    static constexpr usize kLanes = 8;
    f32 lo[3][kLanes];
    f32 hi[3][kLanes];

    LaneBox() {
        const f32 infinity = std::numeric_limits<f32>::infinity();
        for (usize a = 0; a < 3; ++a)
            for (usize l = 0; l < kLanes; ++l) {
                lo[a][l] = infinity;
                hi[a][l] = -infinity;
            }
    }

    /// @p count vertices from @p first on, through the row-vector matrix @p m,
    /// as the renderer skins.
    void Grow(const Matrix44f& m, const DrawnVertices& v, u32 first, u32 count) {
        const f32* x = v.x.data() + first;
        const f32* y = v.y.data() + first;
        const f32* z = v.z.data() + first;
        const f32 m00 = m.data[0][0], m01 = m.data[0][1], m02 = m.data[0][2];
        const f32 m10 = m.data[1][0], m11 = m.data[1][1], m12 = m.data[1][2];
        const f32 m20 = m.data[2][0], m21 = m.data[2][1], m22 = m.data[2][2];
        const f32 m30 = m.data[3][0], m31 = m.data[3][1], m32 = m.data[3][2];
        const auto one = [&](usize i, usize l) {
            const f32 tx = x[i] * m00 + y[i] * m10 + z[i] * m20 + m30;
            const f32 ty = x[i] * m01 + y[i] * m11 + z[i] * m21 + m31;
            const f32 tz = x[i] * m02 + y[i] * m12 + z[i] * m22 + m32;
            lo[0][l] = std::min(lo[0][l], tx);
            lo[1][l] = std::min(lo[1][l], ty);
            lo[2][l] = std::min(lo[2][l], tz);
            hi[0][l] = std::max(hi[0][l], tx);
            hi[1][l] = std::max(hi[1][l], ty);
            hi[2][l] = std::max(hi[2][l], tz);
        };
        usize i = 0;
        for (; i + kLanes <= count; i += kLanes)
            for (usize l = 0; l < kLanes; ++l)
                one(i + l, l);
        for (; i < count; ++i)
            one(i, 0);
    }

    void Point(const Vector3f& p) {
        const f32 at[3] = {p.x, p.y, p.z};
        for (usize a = 0; a < 3; ++a) {
            lo[a][0] = std::min(lo[a][0], at[a]);
            hi[a][0] = std::max(hi[a][0], at[a]);
        }
    }

    void Merge(const LaneBox& other) {
        for (usize a = 0; a < 3; ++a)
            for (usize l = 0; l < kLanes; ++l) {
                lo[a][l] = std::min(lo[a][l], other.lo[a][l]);
                hi[a][l] = std::max(hi[a][l], other.hi[a][l]);
            }
    }

    wem::Extent Finish() const {
        // Each side from its own lanes: a lane no vertex reached still holds
        // +inf low and -inf high, which neither side then picks.
        wem::Extent out;
        wem::ResetExtent(out);
        for (usize l = 0; l < kLanes; ++l) {
            out.minimum.x = std::min(out.minimum.x, lo[0][l]);
            out.minimum.y = std::min(out.minimum.y, lo[1][l]);
            out.minimum.z = std::min(out.minimum.z, lo[2][l]);
            out.maximum.x = std::max(out.maximum.x, hi[0][l]);
            out.maximum.y = std::max(out.maximum.y, hi[1][l]);
            out.maximum.z = std::max(out.maximum.z, hi[2][l]);
        }
        // Nothing drawn at all leaves the box inverted, which this makes zero.
        wem::FinishExtent(out);
        return out;
    }
};

/// @p extent grown on every side by @p percent of its longest side, its sphere
/// with it. One that bounds nothing stays as it is.
wem::Extent Padded(wem::Extent extent, f32 percent) {
    if (!(percent > 0.0f) || !extent.valid())
        return extent;
    const Vector3f size = extent.maximum - extent.minimum;
    const f32 margin = std::max({size.x, size.y, size.z}) * percent * 0.01f;
    if (!(margin > 0.0f))
        return extent;
    extent.minimum = extent.minimum - Vector3f{margin, margin, margin};
    extent.maximum = extent.maximum + Vector3f{margin, margin, margin};
    wem::FinishExtent(extent);
    return extent;
}

/// Where @p clip is sampled: every @p stepMs, its end, and every key inside it.
std::vector<u32> SampleTimes(const wem::Clip& clip, u32 stepMs) {
    const u32 duration = ClipMs(clip);
    std::vector<u32> times;
    for (u32 ms = 0; ms < duration; ms += stepMs)
        times.push_back(ms);
    times.push_back(duration);
    for (const wem::SubTrackContainer& container : clip.containers)
        for (const wem::SubTrack& track : container.subTracks)
            for (const f32 time : track.times)
                if (time >= 0.0f && Milliseconds(time) <= duration)
                    times.push_back(Milliseconds(time));
    std::ranges::sort(times);
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

/// What the samples of one measure share.
struct Measure {
    const wem::Document& document;
    u32 model = 0;
    const ExtentOptions& options;
    const DrawnVertices& vertices;
    /// Per mesh, whether the options leave it out.
    std::vector<u8> ignored;
    std::vector<Emitter> emitters;
};

/// @p box grown by what @p emitter reaches from @p frame, its node's own, at
/// @p when.
void GrowEmitter(const Measure& measure, const Emitter& emitter, const Matrix44f& frame, const PoseTime& when,
                 LaneBox& box) {
    const auto value = [&](const Keyed& keyed) {
        if (!keyed.channel)
            return keyed.rest;
        const std::vector<u8> bytes = SampleChannel(measure.document, measure.model, *keyed.channel, when);
        f32 out = keyed.rest;
        if (bytes.size() == sizeof(f32))
            std::memcpy(&out, bytes.data(), sizeof(f32));
        return out;
    };
    if (!measure.options.conservative && emitter.visibility && value(Keyed{1.0f, emitter.visibility}) <= 0.0f)
        return;
    const Vector3f origin = transform_point(Vector3f{0, 0, 0}, frame);
    if (emitter.kind == Emitter::Kind::Point) {
        box.Point(origin);
        return;
    }
    if (emitter.kind == Emitter::Kind::Ribbon) {
        // An edge sinks by g t^2, not half of it (`RibbonEmitter`).
        const f32 life = std::max(emitter.life.rest, kRibbonLifeFloor);
        const Vector3f sunk{0.0f, 0.0f, -emitter.gravity.rest * life * life};
        for (const Vector3f& edge : {transform_point(Vector3f{0.0f, value(emitter.above), 0.0f}, frame),
                                     transform_point(Vector3f{0.0f, -value(emitter.below), 0.0f}, frame)}) {
            box.Point(edge);
            box.Point(edge + sunk);
        }
        return;
    }

    // A flight: p(t) = d v t - g t^2 / 2 along -Z, for every direction d of
    // the cone and every t of the life. Along one axis the cone's reach is the
    // cosine of how far the axis lies outside it.
    const f32 speed = std::abs(value(emitter.speed)) * (1.0f + std::abs(value(emitter.variation)));
    const f32 life = std::max(value(emitter.life), 0.0f);
    const f32 cone = std::clamp(std::abs(value(emitter.cone)) * emitter.coneUnit, 0.0f, kPi);
    const f32 gravity = value(emitter.gravity);
    Vector3f axis = transform_point(Vector3f{0, 0, 1}, frame) - origin;
    axis = axis.length() > 1e-6f ? axis * (1.0f / axis.length()) : Vector3f{0, 0, 1};
    const f32 along[3] = {axis.x, axis.y, axis.z};
    f32 lo[3] = {0, 0, 0};
    f32 hi[3] = {0, 0, 0};
    for (usize a = 0; a < 3; ++a) {
        const f32 angle = std::acos(std::clamp(along[a], -1.0f, 1.0f));
        const f32 toward = std::cos(std::max(0.0f, angle - cone));
        const f32 away = -std::cos(std::max(0.0f, (kPi - angle) - cone));
        const f32 pull = a == 2 ? gravity : 0.0f;
        for (const f32 d : {away, toward}) {
            const auto grow = [&](f32 at) {
                lo[a] = std::min(lo[a], at);
                hi[a] = std::max(hi[a], at);
            };
            grow(d * speed * life - 0.5f * pull * life * life);
            // The turn of a climb against the pull, when the life reaches it.
            if (const f32 apex = pull != 0.0f ? d * speed / pull : -1.0f; apex > 0.0f && apex < life)
                grow(0.5f * d * speed * apex);
        }
    }
    const f32 hx = std::abs(value(emitter.length)) * 0.5f;
    const f32 hy = std::abs(value(emitter.width)) * 0.5f;
    const Vector3f size{emitter.size, emitter.size, emitter.size};
    for (const f32 sx : {-1.0f, 1.0f})
        for (const f32 sy : {-1.0f, 1.0f}) {
            const Vector3f born = transform_point(Vector3f{sx * hx, sy * hy, 0.0f}, frame);
            box.Point(born + Vector3f{lo[0], lo[1], lo[2]} - size);
            box.Point(born + Vector3f{hi[0], hi[1], hi[2]} + size);
        }
}

/// @p box grown by the posed mesh of @p clip at @p times, and by the emitters
/// the measure counts. With @p soft, the clip holds soft bodies' baked tracks:
/// their points where the lumps put them too, as a file's bones will
/// (EDIT_MODE_SOFTBODY_DESIGN.md §12).
void GrowPosed(const Measure& measure, u32 clip, std::span<const u32> times, const wem::SoftDeformer* soft,
               LaneBox& box) {
    const DrawnVertices& vertices = measure.vertices;
    std::vector<Matrix44f> blended(vertices.bindings.size());
    for (const u32 ms : times) {
        const PoseTime when{clip, ms, static_cast<i32>(ms)};
        const NodePose pose = PoseNodes(measure.document, measure.model, when);
        // The blend is WhiteoutLib's, so the box a clip grows and the posed
        // positions the Skin workspace picks against are the same arithmetic
        // (EDIT_MODE_SKIN_DESIGN.md §3.5).
        for (usize b = 0; b < vertices.bindings.size(); ++b)
            blended[b] = wem::skinning::BlendSkinMatrix(vertices.bindings[b], pose.skin);
        for (const SectionVertices& section : vertices.sections) {
            if (measure.ignored[section.mesh])
                continue;
            if (!measure.options.conservative &&
                !SectionDrawn(measure.document, measure.model, *section.section, section.alpha, when))
                continue;
            for (const VertexRun& run : section.runs)
                box.Grow(run.binding == kRest ? Matrix44f::identity() : blended[run.binding], vertices, run.first,
                         run.count);
        }
        for (const Emitter& emitter : measure.emitters)
            if (emitter.node < pose.frame.size())
                GrowEmitter(measure, emitter, pose.frame[emitter.node], when, box);
        if (soft != nullptr) {
            const std::vector<Matrix44f> palette = soft->palette(
                pose.skin, wem::SoftDeparturesAt(measure.document, measure.model, clip, static_cast<f32>(ms) / 1000.0f));
            for (const u32 mesh : soft->meshes()) {
                if (measure.ignored[mesh])
                    continue;
                for (const Vector3f& at : soft->positions(mesh, palette))
                    box.Point(at);
            }
        }
    }
}

/// Every animation in @p clips measured, side by side on as many threads as
/// there are while there is work: a box is a min and a max, so the pieces merge
/// to the same box in any order. The document is only read until they are all
/// done.
std::vector<wem::Extent> PosedExtents(const wem::Document& document, u32 model, std::span<const u32> clips,
                                      const DrawnVertices& vertices, const ExtentOptions& options) {
    Measure measure{document, model, options, vertices, {}, GatherEmitters(document.models[model], options)};
    measure.ignored.assign(document.models[model].meshes.size(), 0);
    for (const u32 mesh : options.ignoredMeshes)
        if (mesh < measure.ignored.size())
            measure.ignored[mesh] = 1;
    const u32 stepMs = options.conservative ? kConservativeStepMs : kSampleStepMs;

    struct Task {
        usize clip = 0; ///< Into @p clips.
        std::span<const u32> times;
    };
    std::vector<std::vector<u32>> times(clips.size());
    std::vector<Task> tasks;
    for (usize c = 0; c < clips.size(); ++c) {
        times[c] = SampleTimes(document.clips[clips[c]], stepMs);
        const std::span<const u32> all(times[c]);
        for (usize first = 0; first < all.size(); first += kSamplesPerTask)
            tasks.push_back({c, all.subspan(first, std::min(kSamplesPerTask, all.size() - first))});
    }

    // The clips a bake left soft bodies' tracks in, posed through one deformer.
    std::vector<u8> keysSoft(clips.size(), 0);
    std::unique_ptr<wem::SoftDeformer> soft;
    if (!document.models[model].physics.soft.empty()) {
        bool any = false;
        for (usize c = 0; c < clips.size(); ++c) {
            keysSoft[c] = wem::ClipKeysSoftLumps(document, clips[c]) ? 1 : 0;
            any = any || keysSoft[c] != 0;
        }
        if (any)
            soft = std::make_unique<wem::SoftDeformer>(document.models[model]);
    }
    std::vector<LaneBox> pieces(tasks.size());
    std::atomic<usize> next{0};
    const auto work = [&] {
        for (usize t = next++; t < tasks.size(); t = next++)
            GrowPosed(measure, clips[tasks[t].clip], tasks[t].times,
                      keysSoft[tasks[t].clip] != 0 ? soft.get() : nullptr, pieces[t]);
    };
    const usize threads = std::min<usize>(tasks.size(), std::max(1u, std::thread::hardware_concurrency()));
    std::vector<std::thread> helpers;
    for (usize t = 1; t < threads; ++t)
        helpers.emplace_back(work);
    work();
    for (std::thread& helper : helpers)
        helper.join();

    std::vector<LaneBox> boxes(clips.size());
    for (usize t = 0; t < tasks.size(); ++t)
        boxes[tasks[t].clip].Merge(pieces[t]);
    std::vector<wem::Extent> out;
    for (const LaneBox& box : boxes)
        out.push_back(Padded(box.Finish(), options.padding));
    return out;
}

} // namespace

bool HasVolume(const wem::Extent& extent) {
    return extent.valid() && (extent.maximum.x > extent.minimum.x || extent.maximum.y > extent.minimum.y ||
                              extent.maximum.z > extent.minimum.z);
}

ModelExtents ReadExtents(const wem::Document& document, u32 model) {
    ModelExtents out;
    out.document = document.bounds;
    if (model < document.models.size()) {
        const wem::Model& source = document.models[model];
        out.model = source.bounds;
        for (const wem::Mesh& mesh : source.meshes) {
            out.meshes.push_back(mesh.bounds);
            std::vector<wem::Extent>& sections = out.sections.emplace_back();
            for (const wem::MeshSection& section : mesh.sections)
                sections.push_back(section.bounds);
        }
    }
    for (const wem::Clip& clip : document.clips)
        out.clips.push_back(clip.bounds);
    return out;
}

bool ExtentEdit::empty() const {
    if (!Same(before.document, after.document) || !Same(before.model, after.model) ||
        !Same(before.meshes, after.meshes) || !Same(before.clips, after.clips) ||
        before.sections.size() != after.sections.size())
        return false;
    for (usize m = 0; m < before.sections.size(); ++m)
        if (!Same(before.sections[m], after.sections[m]))
            return false;
    return true;
}

void Undo(wem::Document& document, const ExtentEdit& edit, u32 model) {
    Write(document, model, edit.before);
}

void Redo(wem::Document& document, const ExtentEdit& edit, u32 model) {
    Write(document, model, edit.after);
}

wem::Extent PosedExtent(const wem::Document& document, u32 model, u32 clip) {
    if (model >= document.models.size() || clip >= document.clips.size()) {
        wem::Extent none;
        wem::ResetExtent(none);
        wem::FinishExtent(none);
        return none;
    }
    const u32 clips[] = {clip};
    return PosedExtents(document, model, clips, GatherVertices(document.models[model]), {}).front();
}

ExtentEdit RecomputeExtents(wem::Document& document, u32 model, const ExtentOptions& options) {
    ExtentEdit edit;
    edit.before = ReadExtents(document, model);
    if (model >= document.models.size()) {
        edit.after = edit.before;
        return edit;
    }

    // The rest pose, per mesh and per section: WEM's own definition.
    wem::Model& target = document.models[model];
    for (wem::Mesh& mesh : target.meshes)
        mesh.recomputeBounds();

    // Each animation's: the posed mesh, with the vertices gathered once.
    const DrawnVertices vertices = GatherVertices(target);
    const std::vector<u32> animations = ListTimelineClips(document, model).animations;
    const std::vector<wem::Extent> measured = PosedExtents(document, model, animations, vertices, options);
    for (usize i = 0; i < animations.size(); ++i)
        document.clips[animations[i]].bounds = measured[i];

    // The model's is every animation's together, which is what the shipped
    // models state (the footman's is the union of its 27 to the hundredth),
    // less the ones the options leave out; with no animation to measure, the
    // rest pose's, of the meshes the options count.
    const auto listed = [](const std::vector<u32>& list, u32 index) {
        return std::find(list.begin(), list.end(), index) != list.end();
    };
    wem::Extent bounds;
    wem::ResetExtent(bounds);
    for (const u32 clip : animations)
        if (!listed(options.excludedClips, clip) && HasVolume(document.clips[clip].bounds)) {
            wem::GrowExtent(bounds, document.clips[clip].bounds.minimum);
            wem::GrowExtent(bounds, document.clips[clip].bounds.maximum);
        }
    if (!bounds.valid()) {
        for (u32 m = 0; m < target.meshes.size(); ++m)
            if (!listed(options.ignoredMeshes, m) && target.meshes[m].vertexCount() != 0) {
                wem::GrowExtent(bounds, target.meshes[m].bounds.minimum);
                wem::GrowExtent(bounds, target.meshes[m].bounds.maximum);
            }
        wem::FinishExtent(bounds);
        bounds = Padded(bounds, options.padding);
    }
    wem::FinishExtent(bounds);
    target.bounds = bounds;

    wem::Extent all;
    wem::ResetExtent(all);
    for (const wem::Model& each : document.models)
        if (HasVolume(each.bounds)) {
            wem::GrowExtent(all, each.bounds.minimum);
            wem::GrowExtent(all, each.bounds.maximum);
        }
    wem::FinishExtent(all);
    document.bounds = all;

    edit.after = ReadExtents(document, model);
    return edit;
}

} // namespace whiteout::flakes::edit
