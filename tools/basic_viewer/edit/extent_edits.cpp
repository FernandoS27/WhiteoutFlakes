#include "edit/extent_edits.h"

#include "edit/anim_edits.h"
#include "edit/anim_sample.h"

#include <whiteout/models/wem/geometry/attributes.h>

#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include <span>
#include <thread>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

namespace geom = wem::geom;

/// One frame at 30 fps: the densest the posed mesh is sampled between keys.
constexpr u32 kSampleStepMs = 33;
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

/// Whether @p extent says anything: all zeros is what "no bound" is stored as.
bool HasVolume(const wem::Extent& extent) {
    return extent.valid() && (extent.maximum.x > extent.minimum.x || extent.maximum.y > extent.minimum.y ||
                              extent.maximum.z > extent.minimum.z);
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

/// Where @p clip is sampled: every 33 ms, its end, and every key inside it.
std::vector<u32> SampleTimes(const wem::Clip& clip) {
    const u32 duration = ClipMs(clip);
    std::vector<u32> times;
    for (u32 ms = 0; ms < duration; ms += kSampleStepMs)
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

/// @p box grown by the posed mesh of @p clip at @p times.
void GrowPosed(const wem::Document& document, u32 model, u32 clip, std::span<const u32> times,
               const DrawnVertices& vertices, LaneBox& box) {
    std::vector<Matrix44f> blended(vertices.bindings.size());
    for (const u32 ms : times) {
        const PoseTime when{clip, ms, static_cast<i32>(ms)};
        const std::vector<Matrix44f> skin = PoseAt(document, model, when);
        for (usize b = 0; b < vertices.bindings.size(); ++b) {
            Matrix44f& sum = blended[b];
            for (usize r = 0; r < 4; ++r)
                for (usize c = 0; c < 4; ++c)
                    sum.data[r][c] = 0.0f;
            for (const geom::Influence& influence : vertices.bindings[b]) {
                const Matrix44f& bone = influence.bone < skin.size() ? skin[influence.bone] : Matrix44f::identity();
                for (usize r = 0; r < 4; ++r)
                    for (usize c = 0; c < 4; ++c)
                        sum.data[r][c] += bone.data[r][c] * influence.weight;
            }
        }
        for (const SectionVertices& section : vertices.sections) {
            if (!SectionDrawn(document, model, *section.section, section.alpha, when))
                continue;
            for (const VertexRun& run : section.runs)
                box.Grow(run.binding == kRest ? Matrix44f::identity() : blended[run.binding], vertices, run.first,
                         run.count);
        }
    }
}

/// Every animation in @p clips measured, side by side on as many threads as
/// there are while there is work: a box is a min and a max, so the pieces merge
/// to the same box in any order. The document is only read until they are all
/// done.
std::vector<wem::Extent> PosedExtents(const wem::Document& document, u32 model, std::span<const u32> clips,
                                      const DrawnVertices& vertices) {
    struct Task {
        usize clip = 0; ///< Into @p clips.
        std::span<const u32> times;
    };
    std::vector<std::vector<u32>> times(clips.size());
    std::vector<Task> tasks;
    for (usize c = 0; c < clips.size(); ++c) {
        times[c] = SampleTimes(document.clips[clips[c]]);
        const std::span<const u32> all(times[c]);
        for (usize first = 0; first < all.size(); first += kSamplesPerTask)
            tasks.push_back({c, all.subspan(first, std::min(kSamplesPerTask, all.size() - first))});
    }

    std::vector<LaneBox> pieces(tasks.size());
    std::atomic<usize> next{0};
    const auto work = [&] {
        for (usize t = next++; t < tasks.size(); t = next++)
            GrowPosed(document, model, clips[tasks[t].clip], tasks[t].times, vertices, pieces[t]);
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
        out.push_back(box.Finish());
    return out;
}

} // namespace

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
    return PosedExtents(document, model, clips, GatherVertices(document.models[model])).front();
}

ExtentEdit RecomputeExtents(wem::Document& document, u32 model) {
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
    const std::vector<wem::Extent> measured = PosedExtents(document, model, animations, vertices);
    for (usize i = 0; i < animations.size(); ++i)
        document.clips[animations[i]].bounds = measured[i];

    // The model's is every animation's together, which is what the shipped
    // models state (the footman's is the union of its 27 to the hundredth);
    // with no animation to measure, the rest pose's.
    wem::Extent bounds;
    wem::ResetExtent(bounds);
    for (const u32 clip : animations)
        if (HasVolume(document.clips[clip].bounds)) {
            wem::GrowExtent(bounds, document.clips[clip].bounds.minimum);
            wem::GrowExtent(bounds, document.clips[clip].bounds.maximum);
        }
    if (!bounds.valid())
        for (const wem::Mesh& mesh : target.meshes)
            if (mesh.vertexCount() != 0) {
                wem::GrowExtent(bounds, mesh.bounds.minimum);
                wem::GrowExtent(bounds, mesh.bounds.maximum);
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
