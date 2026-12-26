// ============================================================================
// Diablo IV actors exported to WEM (d4_wem_export.h) and, through it, glTF.
//
// What the viewer draws of an actor, as a Generic document: one mesh per drawn
// geoset with its triangles, weights that sum to one, its maps by storage path,
// a clip per listed sequence opening on the rest, the document valid, and the
// pose a clip plays equal to the one the adapter evaluates, bone by bone and
// vertex by vertex. What a character holds is there once, on the hand's node,
// where the view hangs it. For the interchange formats the ORM and the dyed albedo
// are composed, and a dressed Barbarian writes a `.glb` that reads back. The skin,
// hair and eyes take the outfit's colours, and a `.wem` has them beside it.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "export/export_common.h"
#include "export/gltf_export.h"
#include "export/interchange_export.h"
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_paths.h"
#include "io/d4/d4_player.h"
#include "io/d4/d4_wem_export.h"
#include "io/d4/d4_wem_maps.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "io/wem/wem_import.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/profiles/diablo4/d4_surface_table.h"
#include "renderer/profiles/diablo4/diablo4_profile.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/models/gltf/parser.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/validate.h>
#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/player.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D4AssetCache;
using ::whiteout::flakes::io::D4ModelAdapter;
using ::whiteout::flakes::io::FileContentProvider;
namespace fs = std::filesystem;
namespace fio = ::whiteout::flakes::io;
namespace rm = ::whiteout::flakes::renderer::model;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;
namespace tx = ::whiteout::textures;

namespace {

constexpr f32 kScale = d4p::Diablo4Profile::kD4UnitsToRendererUnits;
constexpr usize kStride = 60;

struct Install {
    FileContentProvider reader;
    std::unique_ptr<D4AssetCache> cache;
};

// One open per run: the CoreTOC takes a second.
Install* OpenInstall() {
    static std::unique_ptr<Install> install = [] {
        FileContentProvider probe;
        const std::string root = probe.GamePath(ProductId::D4);
        if (root.empty())
            return std::unique_ptr<Install>();
        auto in = std::make_unique<Install>();
        in->reader.SetGame(ProductId::D4);
        in->reader.SetInstallPath(root);
        in->cache = std::make_unique<D4AssetCache>(&in->reader);
        return in;
    }();
    return install.get();
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               ("wdx_d4_export_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

Vector3f Point(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
}

Vector3f Scaled(const Vector3f& v) {
    return {v.x * kScale, v.y * kScale, v.z * kScale};
}

f32 Distance(const Vector3f& a, const Vector3f& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

Vector3f Cross(const Vector3f& a, const Vector3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

f32 Dot(const Vector3f& a, const Vector3f& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

std::string Key(const Vector3f& p) {
    return std::string(reinterpret_cast<const char*>(&p), sizeof(p));
}

Vector3f PositionOf(const rm::MeshData& mesh, usize k) {
    Vector3f v;
    std::memcpy(&v, mesh.baked.data.data() + k * kStride, sizeof(v));
    return v;
}

/// The geosets the export draws, as it decides: a mesh family's surface.
std::vector<u8> Drawn(const D4ModelAdapter& adapter) {
    const auto surfaces = d4p::BuildD4SurfaceTable(adapter);
    std::vector<u8> drawn(adapter.Geosets().size(), 0);
    for (usize g = 0; g < drawn.size(); ++g) {
        const d4p::D4Surface* surface = surfaces->Surface(static_cast<u32>(g));
        drawn[g] = surface && surface->family != d4p::D4Family::NotDrawn ? 1 : 0;
    }
    return drawn;
}

/// No area within the float noise of its corners: what the mesh builder drops
/// (geometry/repair.cpp, isZeroArea).
bool NoArea(const Vector3f& a, const Vector3f& b, const Vector3f& c) {
    const f64 ux = static_cast<f64>(b.x) - a.x, uy = static_cast<f64>(b.y) - a.y, uz = static_cast<f64>(b.z) - a.z;
    const f64 vx = static_cast<f64>(c.x) - a.x, vy = static_cast<f64>(c.y) - a.y, vz = static_cast<f64>(c.z) - a.z;
    const f64 nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    const f64 longest = std::sqrt(std::max({ux * ux + uy * uy + uz * uz, vx * vx + vy * vy + vz * vz,
                                            (vx - ux) * (vx - ux) + (vy - uy) * (vy - uy) + (vz - uz) * (vz - uz)}));
    f64 reach = 0.0;
    for (const Vector3f& p : {a, b, c})
        reach = std::max({reach, std::fabs(static_cast<f64>(p.x)), std::fabs(static_cast<f64>(p.y)),
                          std::fabs(static_cast<f64>(p.z))});
    return std::sqrt(nx * nx + ny * ny + nz * nz) <=
           longest * std::max(reach, longest) * 4.0 * static_cast<f64>(std::numeric_limits<f32>::epsilon());
}

/// The first sequence whose name holds @p word, any case; -1 without one.
i32 SequenceWith(const D4ModelAdapter& adapter, const std::string& word) {
    const auto table = adapter.GetSequences();
    for (usize s = 0; s < table.size(); ++s) {
        std::string name = table[s].name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        if (name.find(word) != std::string::npos && table[s].endMs - table[s].startMs > 300)
            return static_cast<i32>(s);
    }
    return -1;
}

/// The document's clip of sequence @p s: the rest first, then the rest in order.
u32 ClipOf(const D4ModelAdapter& adapter, i32 s) {
    const i32 rest = adapter.RestSequence();
    if (s == rest)
        return 0;
    return static_cast<u32>(rest >= 0 && s < rest ? s + 1 : s);
}

struct PoseMiss {
    f32 frames = 0.0f;   ///< Worst bone origin, in the document's units.
    f32 vertices = 0.0f; ///< Worst skinned vertex.
    usize matched = 0;   ///< Adapter vertices found in the document.
    usize total = 0;
    std::string worstNode;
};

/// How far a pose at @p ms may land from the adapter's, in the document's units
/// (an actor stands about 120 tall): on a key, exact but for float noise;
/// between two, keys 1/30 s apart joined in straight lines.
f32 Tolerance(i32 ms) {
    const i32 frame = static_cast<i32>(std::lround(ms * 30 / 1000.0));
    const bool onKey = std::lround(frame * 1000.0 / 30) == ms;
    static_assert(fio::kD4ExportFps == 30, "the tolerances were measured at 30 fps");
    return onKey ? 0.05f : 0.6f;
}

void PrintDiagnostics(const wem::Diagnostics& diagnostics, const char* what) {
    for (const wem::Diagnostic& entry : diagnostics.all())
        std::printf("[d4-wem] %s: %s\n", what, entry.message.c_str());
}

/// The adapter's pose of @p sequence at @p ms against the document's clip of
/// it at the same time: each node's origin, and every drawn vertex skinned
/// both ways (a welded vertex shares its place, so the nearest of those there).
PoseMiss ComparePose(D4ModelAdapter& adapter, const wem::Document& document, i32 sequence, i32 ms) {
    PoseMiss miss;
    const rm::SequenceInfo info = adapter.GetSequences()[static_cast<usize>(sequence)];
    flakes::ClipRef play;
    play.sequence = sequence;
    play.timeMs = info.startMs + ms;
    play.elapsedMs = ms;
    play.loop = !info.nonLooping;
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest::OneClip(play));
    const rm::SkeletonData skeleton = adapter.GetSkeleton();

    const u32 index = ClipOf(adapter, sequence);
    REQUIRE(index < document.clips.size());
    REQUIRE(document.clips[index].name == info.name);
    const wem::ClipPose clip(document, 0, index);
    REQUIRE_FALSE(clip.empty());
    std::vector<Matrix44f> frames, skinning;
    clip.framesAt(static_cast<f32>(ms) / 1000.0f, frames);
    clip.skinningAt(static_cast<f32>(ms) / 1000.0f, skinning);

    const wem::Model& model = document.models.front();
    REQUIRE(model.nodes.size() >= adapter.NodeCount());
    for (u32 n = 0; n < adapter.NodeCount(); ++n) {
        const Matrix44f& a = pose.boneWorldMatrices[n];
        const f32 d = Distance(Scaled({a.data[3][0], a.data[3][1], a.data[3][2]}),
                               {frames[n].data[3][0], frames[n].data[3][1], frames[n].data[3][2]});
        if (d > miss.frames) {
            miss.frames = d;
            miss.worstNode = model.nodes.nodes[n].name;
        }
    }

    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<u8> drawn = Drawn(adapter);
    usize m = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!drawn[g])
            continue;
        REQUIRE(m < model.meshes.size());
        const wem::Mesh& mesh = model.meshes[m++];
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::unordered_multimap<std::string, u32> at;
        for (u32 v = 0; v < positions.size(); ++v)
            at.emplace(Key(positions[v]), v);
        const usize count = meshes[g].baked.data.size() / kStride;
        for (usize k = 0; k < count; ++k) {
            const Vector3f v = PositionOf(meshes[g], k);
            ++miss.total;
            const auto [first, last] = at.equal_range(Key(Scaled(v)));
            if (first == last)
                continue;
            ++miss.matched;
            Vector3f ours{0, 0, 0};
            f32 total = 0.0f;
            const rm::VertexInfluence* in = g < skins.size() ? &skins[g].influences[k] : nullptr;
            for (int lane = 0; in && lane < 4; ++lane) {
                if (!(in->weight[lane] > 0.0f))
                    continue;
                const usize n = static_cast<usize>(in->boneIdx[lane]);
                const Vector3f p = Point(skeleton.inverseBindMatrices[n] * pose.boneWorldMatrices[n], v);
                ours = {ours.x + p.x * in->weight[lane], ours.y + p.y * in->weight[lane],
                        ours.z + p.z * in->weight[lane]};
                total += in->weight[lane];
            }
            ours = total > 0.0f ? Scaled({ours.x / total, ours.y / total, ours.z / total})
                                : Scaled(Point(skeleton.inverseBindMatrices[0] * pose.boneWorldMatrices[0], v));
            f32 nearest = std::numeric_limits<f32>::max();
            for (auto it = first; it != last; ++it) {
                Vector3f theirs{0, 0, 0};
                for (const geom::Influence& influence : mesh.skin.forVertex(it->second)) {
                    const Vector3f p = Point(skinning[influence.bone], positions[it->second]);
                    theirs = {theirs.x + p.x * influence.weight, theirs.y + p.y * influence.weight,
                              theirs.z + p.z * influence.weight};
                }
                nearest = std::min(nearest, Distance(ours, theirs));
            }
            miss.vertices = std::max(miss.vertices, nearest);
        }
    }
    return miss;
}

/// Times to compare a clip at: on a key and halfway to the next.
void CheckPoses(D4ModelAdapter& adapter, const wem::Document& document, i32 sequence, const char* what) {
    REQUIRE(sequence >= 0);
    const rm::SequenceInfo info = adapter.GetSequences()[static_cast<usize>(sequence)];
    for (const i32 ms : {200, 250}) {
        const PoseMiss miss = ComparePose(adapter, document, sequence, ms);
        std::printf("[d4-wem] %s '%s' %d ms: bones within %.5f (%s), %zu of %zu vertices within %.5f\n", what,
                    info.name.c_str(), ms, miss.frames, miss.worstNode.c_str(), miss.matched, miss.total,
                    miss.vertices);
        CHECK(miss.matched == miss.total);
        CHECK(miss.frames < Tolerance(ms));
        CHECK(miss.vertices < Tolerance(ms));
    }
}

/// An item the adapter hangs, read as the export reads it, and its first node
/// and mesh in the document.
struct Hung {
    D4ModelAdapter::Attachment at;
    std::shared_ptr<D4ModelAdapter> model;
    u32 firstNode = 0;
    usize firstMesh = 0;
    usize meshes = 0;
};

std::vector<Hung> ItemsOf(const D4ModelAdapter& adapter, Install& install) {
    std::vector<Hung> out;
    const std::vector<u8> body = Drawn(adapter);
    u32 node = static_cast<u32>(adapter.NodeCount());
    usize mesh = static_cast<usize>(std::count(body.begin(), body.end(), u8{1}));
    for (const D4ModelAdapter::Attachment& at : adapter.Attachments()) {
        Hung item{at, D4ModelAdapter::LoadActor(adapter.SharedGame(), at.actor, *install.cache, {}), node, mesh};
        REQUIRE(item.model);
        const std::vector<u8> drawn = Drawn(*item.model);
        item.meshes = static_cast<usize>(std::count(drawn.begin(), drawn.end(), u8{1}));
        if (item.meshes == 0)
            continue;
        node += static_cast<u32>(item.model->NodeCount());
        mesh += item.meshes;
        out.push_back(std::move(item));
    }
    return out;
}

/// Each item in the document against the view's own hanging of it: its rest
/// under the offset, on the body's node, at @p ms of @p sequence.
void CheckItems(D4ModelAdapter& adapter, Install& install, const wem::Document& document, i32 sequence, i32 ms,
                const char* what) {
    const rm::SequenceInfo info = adapter.GetSequences()[static_cast<usize>(sequence)];
    flakes::ClipRef play;
    play.sequence = sequence;
    play.timeMs = info.startMs + ms;
    play.elapsedMs = ms;
    play.loop = !info.nonLooping;
    const std::vector<Matrix44f> worlds = adapter.Evaluate(flakes::PoseRequest::OneClip(play)).boneWorldMatrices;
    const wem::ClipPose clip(document, 0, ClipOf(adapter, sequence));
    REQUIRE_FALSE(clip.empty());
    std::vector<Matrix44f> skinning;
    clip.skinningAt(static_cast<f32>(ms) / 1000.0f, skinning);

    const wem::Model& model = document.models.front();
    for (const wem::Clip& c : document.clips)
        for (const wem::SubTrackContainer& container : c.containers)
            for (const wem::SubTrack& track : container.subTracks)
                for (const wem::AnimChannel& channel : model.animChannels.channels)
                    if (channel.id == track.channel && channel.target.kind == wem::TrackTarget::Kind::Node)
                        REQUIRE(channel.target.node < adapter.NodeCount());
    for (const Hung& item : ItemsOf(adapter, install)) {
        const std::string hand = std::string("item_") + fio::D4ArmName(item.at.arm);
        INFO(what << " " << hand);
        REQUIRE(item.firstNode + item.model->NodeCount() <= model.nodes.size());
        const wem::Node& root = model.nodes.nodes[item.firstNode];
        CHECK(root.name.starts_with(hand));
        CHECK(root.parent == static_cast<u32>(item.at.node));
        const Matrix44f hung = item.at.offset * worlds[static_cast<usize>(item.at.node)];
        const std::vector<rm::MeshData> meshes = item.model->GetMeshes();
        const std::vector<u8> drawn = Drawn(*item.model);
        usize m = item.firstMesh, vertices = 0, triangles = 0, ours = 0;
        f32 worst = 0.0f;
        for (usize g = 0; g < meshes.size(); ++g) {
            if (!drawn[g])
                continue;
            REQUIRE(m < model.meshes.size());
            const wem::Mesh& mesh = model.meshes[m++];
            const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
            std::vector<Vector3f> posed(positions.size());
            for (u32 v = 0; v < positions.size(); ++v)
                for (const geom::Influence& influence : mesh.skin.forVertex(v)) {
                    REQUIRE(influence.bone >= item.firstNode);
                    REQUIRE(influence.bone < item.firstNode + item.model->NodeCount());
                    const Vector3f p = Point(skinning[influence.bone], positions[v]);
                    posed[v] = {posed[v].x + p.x * influence.weight, posed[v].y + p.y * influence.weight,
                                posed[v].z + p.z * influence.weight};
                }
            std::set<std::string> seen;
            triangles += meshes[g].indices.size() / 3;
            ours += mesh.faceCount();
            for (const u32 index : meshes[g].indices) {
                const Vector3f v = PositionOf(meshes[g], index);
                if (!seen.insert(Key(v)).second)
                    continue;
                ++vertices;
                const Vector3f want = Scaled(Point(hung, v));
                f32 nearest = std::numeric_limits<f32>::max();
                for (const Vector3f& p : posed)
                    nearest = std::min(nearest, Distance(want, p));
                worst = std::max(worst, nearest);
            }
        }
        std::printf("[d4-wem] %s %s on node %d, '%s' %d ms: %zu meshes, %zu of %zu triangles, %zu places within %.5f\n",
                    what, root.name.c_str(), item.at.node, info.name.c_str(), ms, item.meshes, ours, triangles, vertices,
                    worst);
        CHECK(vertices > 0);
        CHECK(ours > triangles * 9 / 10);
        CHECK(worst < Tolerance(ms));
    }
}

struct Counts {
    usize orm = 0;          ///< Materials with an ORM bound.
    usize separate = 0;     ///< Materials with a roughness, metal or AO map left beside one.
    usize composedAlbedo = 0;
};

/// What the document holds against what the adapter draws. With @p media, the
/// textures not in storage are the composed ones it holds.
Counts CheckDocument(D4ModelAdapter& adapter, Install& install, const wem::Document& document, const char* what,
                     const std::map<u32, ::whiteout::textures::Texture>* media = nullptr) {
    Counts counts;
    REQUIRE(document.models.size() == 1);
    const wem::Model& model = document.models.front();
    CHECK(document.defaultProfile == wem::ProfileId::Generic);
    CHECK(model.nodes.rig == wem::RigConvention::ExplicitBind);

    // Nodes: the adapter's, the root first and each bone by its hash, then the items'.
    const std::vector<Hung> items = ItemsOf(adapter, install);
    usize itemNodes = 0, itemMeshes = 0;
    for (const Hung& item : items) {
        itemNodes += item.model->NodeCount();
        itemMeshes += item.meshes;
    }
    const auto points = static_cast<usize>(
        std::count_if(model.nodes.nodes.begin(), model.nodes.nodes.end(),
                      [](const wem::Node& node) { return node.kind == wem::NodeKind::Attachment; }));
    // Then what its creation leaves standing.
    REQUIRE(model.nodes.size() >= adapter.NodeCount() + itemNodes + points);
    CHECK(model.nodes.nodes[0].name == "root");
    usize named = 0;
    const auto& bones = adapter.Appearance().skeleton.bones;
    for (u32 n = 1; n < adapter.NodeCount(); ++n) {
        char name[24];
        std::snprintf(name, sizeof(name), "bone_%08x", n - 1 < bones.size() ? bones[n - 1].hash : 0u);
        named += model.nodes.nodes[n].name.starts_with(name);
    }
    CHECK(named + 1 == adapter.NodeCount());

    // Geometry: a mesh per drawn geoset with its triangles, less those with no
    // area; the render view holds the adapter's vertices those triangles use.
    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::SkinWeightData> skins = adapter.GetSkinWeights();
    const std::vector<u8> drawn = Drawn(adapter);
    usize shown = 0, triangles = 0, noArea = 0, ourTriangles = 0, vertices = 0, used = 0, renderVertices = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!drawn[g])
            continue;
        ++shown;
        const usize count = meshes[g].baked.data.size() / kStride;
        REQUIRE(meshes[g].baked.stride == kStride);
        triangles += meshes[g].indices.size() / 3;
        vertices += count;
        std::vector<std::string> record(count);
        for (usize k = 0; k < count; ++k) {
            // Position, normal, uv and tangent: what the view keeps (uv1 and colour are not exported).
            record[k].assign(reinterpret_cast<const char*>(meshes[g].baked.data.data() + k * kStride), 48);
            if (g < skins.size())
                record[k].append(reinterpret_cast<const char*>(&skins[g].influences[k]), sizeof(rm::VertexInfluence));
        }
        std::set<std::string> distinct;
        const std::vector<u32>& indices = meshes[g].indices;
        for (usize i = 0; i + 2 < indices.size(); i += 3) {
            if (NoArea(PositionOf(meshes[g], indices[i]), PositionOf(meshes[g], indices[i + 1]),
                       PositionOf(meshes[g], indices[i + 2]))) {
                ++noArea;
                continue;
            }
            for (usize c = 0; c < 3; ++c)
                distinct.insert(record[indices[i + c]]);
        }
        used += distinct.size();
    }
    // What its creation leaves standing (a staff) comes on top.
    REQUIRE(model.meshes.size() >= shown + itemMeshes);
    usize badWeights = 0, upTexture = 0, downTexture = 0;
    for (const wem::Mesh& mesh : std::span(model.meshes).first(shown)) {
        ourTriangles += mesh.faceCount();
        for (u32 v = 0; v < mesh.vertexCount(); ++v) {
            f32 sum = 0.0f;
            const auto influences = mesh.skin.forVertex(v);
            for (const geom::Influence& influence : influences)
                sum += influence.weight;
            badWeights += influences.empty() || influences.size() > 4 || std::fabs(sum - 1.0f) > 1e-5f;
        }
        geom::RenderMeshDesc desc;
        desc.attributes.push_back({geom::names::kPosition, utils::AttributeClass::Position, utils::AttributeEncoding::Float32, 0, 0});
        desc.attributes.push_back({geom::names::kNormal, utils::AttributeClass::Normal, utils::AttributeEncoding::Float32, 0, 0});
        desc.attributes.push_back({geom::names::kTangent, utils::AttributeClass::Tangent, utils::AttributeEncoding::Float32, 0, 0});
        desc.attributes.push_back({geom::names::uv(0), utils::AttributeClass::UV, utils::AttributeEncoding::Float32, 0, 0});
        const geom::RenderMesh render = geom::BuildRenderMesh(mesh, desc);
        renderVertices += render.vertexCount();
        // WEM's tangent side: w * cross(N, T) runs up the texture, as the game's does.
        const auto p = render.vertices.getPositions();
        const auto n = render.vertices.getNormals();
        const auto t = render.vertices.getTangents();
        const auto uv = render.vertices.getUVs(0);
        for (usize i = 0; i + 2 < render.indices.size(); i += 3) {
            const u32 a = render.indices[i], b = render.indices[i + 1], c = render.indices[i + 2];
            const Vector3f e1{p[b].x - p[a].x, p[b].y - p[a].y, p[b].z - p[a].z};
            const Vector3f e2{p[c].x - p[a].x, p[c].y - p[a].y, p[c].z - p[a].z};
            const f32 du1 = uv[b].x - uv[a].x, dv1 = uv[b].y - uv[a].y;
            const f32 du2 = uv[c].x - uv[a].x, dv2 = uv[c].y - uv[a].y;
            const f32 det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f)
                continue;
            const Vector3f dPdv{(e2.x * du1 - e1.x * du2) / det, (e2.y * du1 - e1.y * du2) / det,
                                (e2.z * du1 - e1.z * du2) / det};
            const Vector3f bitangent = Cross(n[a], {t[a].x, t[a].y, t[a].z});
            (Dot(bitangent, dPdv) * t[a].w < 0.0f ? upTexture : downTexture)++;
        }
    }
    std::printf("[d4-wem] %s: %u nodes, %zu meshes, %zu triangles (adapter %zu, %zu with no area), "
                "%zu vertices, %zu render vertices (adapter %zu distinct of those used)"
                ", bitangent up the texture %zu, down %zu\n",
                what, model.nodes.size(), model.meshes.size(), ourTriangles, triangles, noArea, vertices,
                renderVertices, used, upTexture, downTexture);
    CHECK(ourTriangles == triangles - noArea);
    CHECK(renderVertices == used);
    CHECK(badWeights == 0);
    CHECK(upTexture > 90 * downTexture);

    // Materials: each mesh's albedo is the map the viewer draws, by storage
    // path, unless composed; every texture is in storage or composed here.
    const std::vector<rm::TextureData> textures = adapter.GetTextures();
    const auto surfaces = d4p::BuildD4SurfaceTable(adapter);
    usize m = 0, albedoAsDrawn = 0, albedos = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!drawn[g])
            continue;
        const wem::Mesh& mesh = model.meshes[m++];
        REQUIRE(mesh.sections.size() == 1);
        const wem::Material* material = wem::Resolve(model, mesh.sections[0].materialSlot, wem::ProfileId::Generic);
        REQUIRE(material);
        const wem::PbrDeferredBody* body = material->Common().pbr();
        REQUIRE(body);
        const d4p::D4Surface& surface = *surfaces->Surface(static_cast<u32>(g));
        if (surface.family != d4p::D4Family::Actor && surface.family != d4p::D4Family::Environment)
            continue;
        const i32 binding = surface.data.binding[d4p::kD4Albedo >> 2][d4p::kD4Albedo & 3];
        const i32 map = binding >= 0 && static_cast<u32>(binding) < d4p::kD4Bindings
                            ? surface.textures[static_cast<usize>(binding)]
                            : -1;
        if (map < 0)
            continue;
        ++albedos;
        const wem::TextureInput* input = body->find(wem::PbrSlot::BaseColor);
        REQUIRE(input);
        REQUIRE(input->texture < document.textures.size());
        const std::string& path = document.textures[input->texture].path;
        albedoAsDrawn += path == textures[static_cast<usize>(map)].sharedKey;
        counts.composedAlbedo += path.ends_with("_albedo.png");
    }
    std::printf("[d4-wem] %s: %zu of %zu albedos as drawn, %zu composed\n", what, albedoAsDrawn, albedos,
                counts.composedAlbedo);
    CHECK(albedoAsDrawn + counts.composedAlbedo == albedos);
    if (!media)
        CHECK(counts.composedAlbedo == 0);

    const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic);
    REQUIRE(set);
    for (const wem::Material& material : set->materials) {
        const wem::PbrDeferredBody* body = material.Common().pbr();
        if (!body || !body->find(wem::PbrSlot::Orm))
            continue;
        ++counts.orm;
        counts.separate += body->find(wem::PbrSlot::Roughness) || body->find(wem::PbrSlot::Metallic) ||
                           body->find(wem::PbrSlot::AmbientOcclusion);
    }
    usize stored = 0, composed = 0;
    for (u32 t = 0; t < document.textures.size(); ++t) {
        if (fio::D4IsCascPath(document.textures[t].path))
            ++stored;
        else if (media && media->contains(t))
            ++composed;
        else
            std::printf("[d4-wem] %s: texture %u '%s' is neither in storage nor composed\n", what, t,
                        document.textures[t].path.c_str());
    }
    std::printf("[d4-wem] %s: %zu materials (%zu with an ORM), %zu textures (%zu in storage, %zu composed)\n", what,
                set->materials.size(), counts.orm, document.textures.size(), stored, composed);
    CHECK(stored + composed == document.textures.size());
    CHECK(counts.separate == 0);

    // Clips: one per listed sequence, the rest first; none for the clock a
    // model without animation lists.
    const auto table = adapter.GetSequences();
    CHECK(document.clips.size() == (adapter.Animation() ? table.size() : 0u));
    if (adapter.RestSequence() >= 0 && !document.clips.empty())
        CHECK(document.clips.front().name == table[static_cast<usize>(adapter.RestSequence())].name);

    const wem::Diagnostics validation = wem::Validate(document, wem::ValidateLevel::Profile);
    for (const wem::Diagnostic& entry : validation.all())
        if (entry.severity == wem::Severity::Error)
            std::printf("[d4-wem] %s: validate: %s\n", what, entry.message.c_str());
    std::printf("[d4-wem] %s: %zu clips, validate %zu diagnostic(s)\n", what, document.clips.size(),
                validation.size());
    CHECK_FALSE(validation.hasErrors());
    return counts;
}

fio::WemExportResult Export(D4ModelAdapter& adapter, Install& install, bool media, const char* what) {
    REQUIRE(fio::CanExportModelToWem(adapter));
    fio::WemExportOptions options;
    options.composedMedia = media;
    const auto t0 = std::chrono::steady_clock::now();
    fio::WemExportResult exported = fio::ExportModelToWem(adapter, &install.reader, options);
    const auto t1 = std::chrono::steady_clock::now();
    REQUIRE(exported.ok());
    CHECK(exported.formatId == "d4");
    std::printf("[d4-wem] %s: exported in %.1f ms, %zu diagnostic(s), %zu composed map(s)\n", what,
                std::chrono::duration<double, std::milli>(t1 - t0).count(), exported.diagnostics.size(),
                exported.media.size());
    PrintDiagnostics(exported.diagnostics, what);
    if (!media)
        CHECK(exported.media.empty());
    return exported;
}

/// Actor @p name with an item of its own body slot in each equipment slot.
std::shared_ptr<D4ModelAdapter> Armed(Install& install, const char* name, bool sheathed) {
    const sno::d4::Game* game = install.cache->Game();
    REQUIRE(game);
    const sno::TocEntry* entry = game->find(sno::SnoGroup::Actor, name);
    REQUIRE(entry);
    const auto actor = game->actor(entry->snoId);
    REQUIRE(actor);
    fio::D4PlayerDesc outfit = fio::D4PlayerDesc::Bare(*game, *actor);
    outfit.sheathed = sheathed;
    for (const fio::D4Arm arm : fio::D4ArmsOf(*actor))
        for (const sno::TocEntry& e : game->toc().entriesForGroup(sno::SnoGroup::Item)) {
            const auto item = game->item(e.snoId);
            const auto type = item && item->actor >= 0 ? game->itemType(item->itemType) : std::nullopt;
            if (!type || std::find(type->bodySlots.begin(), type->bodySlots.end(), fio::D4BodySlot(arm)) ==
                             type->bodySlots.end())
                continue;
            // One that shows something, and a trophy that names what it hangs by.
            const auto worn = game->actor(item->actor);
            if (arm == fio::D4Arm::Trophy && !(worn && worn->item && worn->item->attachHardpoint.hash))
                continue;
            const auto model = D4ModelAdapter::LoadActor(install.cache->SharedGame(), item->actor, *install.cache, {});
            if (!model)
                continue;
            const std::vector<u8> drawn = Drawn(*model);
            if (std::find(drawn.begin(), drawn.end(), u8{1}) == drawn.end())
                continue;
            outfit.arms[static_cast<usize>(arm)] = e.snoId;
            break;
        }
    return D4ModelAdapter::LoadActor(install.cache->SharedGame(), entry->snoId, *install.cache, outfit);
}

std::shared_ptr<D4ModelAdapter> Barbarian(Install& install) {
    const sno::d4::Game* game = install.cache->Game();
    REQUIRE(game);
    const sno::TocEntry* entry = game->find(sno::SnoGroup::Actor, "barbarianM");
    REQUIRE(entry);
    const auto actor = game->actor(entry->snoId);
    REQUIRE(actor);
    std::vector<std::string> issues;
    const fio::D4PlayerDesc outfit = fio::D4PlayerDesc::Parse(*game, *actor, "tier:0", &issues);
    CHECK(issues.empty());
    return D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Actor\\barbarianM.acr"), *install.cache, &outfit);
}

} // namespace

TEST_CASE("Diablo IV actors export to WEM as they are drawn", "[d4][install]") {
    Install* install = OpenInstall();
    if (!install)
        SKIP("no Diablo IV install found");

    SECTION("The Fallen Shaman, its maps by path") {
        auto shaman = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Actor\\fallen_shaman.acr"), *install->cache);
        REQUIRE(shaman);
        const fio::WemExportResult exported = Export(*shaman, *install, false, "shaman");
        CheckDocument(*shaman, *install, *exported.document, "shaman");
        CheckPoses(*shaman, *exported.document, SequenceWith(*shaman, "walk"), "shaman");
    }

    SECTION("A mummy, whose shell scrolls") {
        auto mummy = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Actor\\cultist_caster_female_mummy.acr"), *install->cache);
        REQUIRE(mummy);
        const fio::WemExportResult exported = Export(*mummy, *install, false, "mummy");
        usize scrolling = 0;
        for (const wem::Material& material : exported.document->models.front().setFor(wem::ProfileId::Generic)->materials)
            for (const wem::MaterialFeature& feature : material.Common().features)
                if (const wem::UvAnimationFeature* motion = feature.uvAnimation()) {
                    ++scrolling;
                    INFO(material.name << " " << motion->scrollRate.x << " " << motion->scrollRate.y);
                    CHECK(feature.layer == 0);
                    CHECK(motion->scrollRate.x > 0.0f);
                    CHECK(std::fabs(motion->scrollRate.x - motion->scrollRate.y) < 1e-3f);
                }
        CHECK(scrolling == 1);
    }

    SECTION("The Barbarian in his first tier, composed") {
        auto barbarian = Barbarian(*install);
        REQUIRE(barbarian);
        const fio::WemExportResult exported = Export(*barbarian, *install, true, "barbarian");
        const Counts counts = CheckDocument(*barbarian, *install, *exported.document, "barbarian", &exported.media);
        CHECK(counts.orm > 0);
        CHECK(counts.composedAlbedo > 0);
        CheckPoses(*barbarian, *exported.document, SequenceWith(*barbarian, "walk"), "barbarian");
    }

    SECTION("A prop, composed") {
        auto barrel = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Actor\\Zakarum_Barrel_01.acr"),
                                           *install->cache);
        REQUIRE(barrel);
        const fio::WemExportResult exported = Export(*barrel, *install, true, "barrel");
        const Counts counts = CheckDocument(*barrel, *install, *exported.document, "barrel", &exported.media);
        CHECK(counts.orm > 0);
    }

    SECTION("A particle system alone has nothing to export") {
        auto torch = D4ModelAdapter::Load(ContentRef::FromPath("base:meta\\Particle\\fire_Torch_flames.prt"),
                                          *install->cache);
        REQUIRE(torch);
        CHECK(torch->PlaysParticlesAlone());
        CHECK_FALSE(fio::CanExportModelToWem(*torch));
    }
}

TEST_CASE("What a Diablo IV character holds exports where the view hangs it", "[d4][install]") {
    Install* install = OpenInstall();
    if (!install)
        SKIP("no Diablo IV install found");
    const auto check = [&](const char* name, bool sheathed, usize hung, const char* clip, const char* what) {
        auto model = Armed(*install, name, sheathed);
        REQUIRE(model);
        CHECK(ItemsOf(*model, *install).size() == hung);
        const fio::WemExportResult exported = Export(*model, *install, false, what);
        CheckDocument(*model, *install, *exported.document, what);
        const i32 rest = model->RestSequence();
        CheckItems(*model, *install, *exported.document, rest >= 0 ? rest : 0, 0, what);
        CheckItems(*model, *install, *exported.document, SequenceWith(*model, clip), 200, what);
    };
    // A two-hander of each kind, a pair and the back.
    SECTION("A Barbarian's five slots, drawn") {
        check("barbarianM", false, 5, "walk", "drawn");
    }
    SECTION("A Barbarian's five slots, sheathed") {
        check("barbarianM", true, 5, "walk", "sheathed");
    }
    SECTION("A mount's trophy") {
        check("Mount_White_Horse", false, 1, "walk", "mount");
    }
}

namespace {

/// @p name dressed by @p words, and the words it holds when they change.
std::shared_ptr<D4ModelAdapter> Dressed(Install& install, const char* name, const char* words,
                                        fio::D4PlayerDesc* outfit = nullptr) {
    const sno::d4::Game* game = install.cache->Game();
    REQUIRE(game);
    const sno::TocEntry* entry = game->find(sno::SnoGroup::Actor, name);
    REQUIRE(entry);
    const auto actor = game->actor(entry->snoId);
    REQUIRE(actor);
    std::vector<std::string> issues;
    const fio::D4PlayerDesc desc = fio::D4PlayerDesc::Parse(*game, *actor, words, &issues);
    CHECK(issues.empty());
    if (outfit)
        *outfit = desc;
    return D4ModelAdapter::LoadActor(install.cache->SharedGame(), entry->snoId, *install.cache, desc);
}

/// The base colour @p exported composed for @p model's first drawn material of
/// @p shader; null without one.
const tx::Texture* BaseColour(const D4ModelAdapter& model, const fio::WemExportResult& exported,
                              const std::string& shader) {
    const wem::ProfileMaterialSet& set = exported.document->models.front().profileSets.front();
    const std::vector<u8> drawn = Drawn(model);
    for (usize g = 0; g < drawn.size(); ++g) {
        const D4ModelAdapter::MaterialEntry* entry = model.MaterialOf(g);
        if (!drawn[g] || !entry || entry->shader != shader)
            continue;
        for (const wem::Material& material : set.materials)
            if (material.name == entry->name)
                if (const wem::TextureInput* base = material.Common().pbr()->find(wem::PbrSlot::BaseColor))
                    if (const auto found = exported.media.find(base->texture); found != exported.media.end())
                        return &found->second;
    }
    return nullptr;
}

/// Every covered texel of a hair's @p image lies between the colours of
/// @p hairColor, which its dye runs through.
void CheckHair(Install& install, const tx::Texture& image, i32 hairColor) {
    const sno::d4::Game* game = install.cache->Game();
    const auto color = sno::d4::readHairColor(*game, game->parse(hairColor), nullptr);
    REQUIRE(color);
    // The dye's bytes are linear; the picture's sRGB.
    const auto encoded = [](u8 byte) {
        const f64 c = byte / 255.0;
        return static_cast<int>(std::lround(255.0 * (c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055)));
    };
    const std::span<const u8> px = image.mipData(0);
    usize covered = 0, outside = 0;
    for (usize k = 0; k + 4 <= px.size(); k += 4) {
        if (px[k + 3] < 128)
            continue;
        ++covered;
        for (usize c = 0; c < 3; ++c) {
            const auto [low, high] = std::minmax({encoded(color->colors[0][c]), encoded(color->colors[1][c]),
                                                  encoded(color->colors[2][c])});
            outside += px[k + c] + 1 < low || px[k + c] > high + 1;
        }
    }
    CHECK(covered > px.size() / 4 / 20);
    CHECK(outside == 0);
}

} // namespace

TEST_CASE("The colours of a Diablo IV body export as chosen", "[d4][install]") {
    Install* install = OpenInstall();
    if (!install)
        SKIP("no Diablo IV install found");
    const char* first = "face:Caucasian,hair:H01_Wedge,hair_color:026BlueStorm";
    const char* second = "face:Caucasian,hair:H01_Wedge,hair_color:030RedFire,skin:20,eyes:Green Incandescent,"
                         "marking:Sorcerer_bodyMarking_01,makeup:15_peacock";
    fio::D4PlayerDesc outfit;
    auto model = Dressed(*install, "sorcererF", first, &outfit);
    REQUIRE(model);
    const fio::WemExportResult plain = Export(*model, *install, true, "plain body");
    const tx::Texture* hair = BaseColour(*model, plain, "hero_hair_high");
    const tx::Texture* skin = BaseColour(*model, plain, "hero_opaque_skin");
    REQUIRE(hair);
    REQUIRE(skin);
    REQUIRE(BaseColour(*model, plain, "Hero_Eye"));
    CheckHair(*install, *hair, outfit.hairColor);

    // With no skin, marking or makeup chosen, the skin is the game's map.
    const auto& materials = model->Materials();
    const auto own = std::find_if(materials.begin(), materials.end(),
                                  [](const auto& m) { return m.shader == "hero_opaque_skin" && m.material; });
    REQUIRE(own != materials.end());
    const sno::TocEntry* albedo = install->cache->Game()->find(own->material->texture(1)->texture);
    REQUIRE(albedo);
    fio::d4_export::MapCache maps(&install->reader);
    const fio::d4_export::Map8* map = maps.Get(*sno::d4::Game::path(sno::SnoGroup::Texture, albedo->name));
    REQUIRE(map);
    REQUIRE(skin->width() == map->width);
    const std::span<const u8> px = skin->mipData(0);
    int worst = 0;
    for (usize k = 0; k < map->texels.size(); ++k)
        worst = std::max(worst, std::abs(int(px[k]) - int(map->texels[k])));
    CHECK(worst <= 1);

    // Chosen on the open model, as the wardrobe does, the next export has them.
    fio::D4PlayerDesc changed;
    REQUIRE(Dressed(*install, "sorcererF", second, &changed));
    model->SetColours(changed);
    const fio::WemExportResult dyed = Export(*model, *install, true, "chosen body");
    hair = BaseColour(*model, dyed, "hero_hair_high");
    const tx::Texture* tanned = BaseColour(*model, dyed, "hero_opaque_skin");
    REQUIRE(hair);
    REQUIRE(tanned);
    CheckHair(*install, *hair, changed.hairColor);
    REQUIRE(tanned->width() == skin->width());
    usize moved = 0;
    for (usize k = 0; k < px.size(); k += 4)
        moved += std::abs(int(px[k]) - int(tanned->mipData(0)[k])) > 4;
    CHECK(moved > px.size() / 4 / 4);
}

TEST_CASE("A Diablo IV character's .wem has its recoloured pictures beside it", "[d4][install]") {
    Install* install = OpenInstall();
    if (!install)
        SKIP("no Diablo IV install found");
    auto model = Dressed(*install, "sorcererF", "face:Caucasian,hair:H01_Wedge,hair_color:026BlueStorm,skin:20");
    REQUIRE(model);
    fio::WemExportOptions options;
    options.composedMedia = options.recolouredMediaOnly = true;
    fio::WemExportResult exported = fio::ExportModelToWem(*model, &install->reader, options);
    REQUIRE(exported.ok());
    CHECK(exported.media.size() > 3);
    // Her clothes are undyed: they keep the game's maps.
    CHECK(exported.media.size() < exported.document->textures.size() / 2);

    TempDir temp;
    const fs::path file = temp.path / "sorceress.wem";
    std::string error;
    REQUIRE(flakes::WriteComposedBeside(*exported.document, exported.media, file, error));
    wem::Diagnostics said;
    REQUIRE(fio::WriteWemDocument(*exported.document, file, &said, &error));
    usize files = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(temp.path / "sorceress_textures"))
        files += entry.path().extension() == ".png";
    CHECK(files == exported.media.size());

    const auto read = fio::ParseWemFile(file);
    REQUIRE(read);
    for (const auto& [texture, pixels] : exported.media) {
        REQUIRE(texture < read->document.textures.size());
        CHECK(fs::exists(temp.path / fs::path(read->document.textures[texture].path)));
    }
}

TEST_CASE("A dressed Diablo IV player exports to glTF with its maps", "[d4][install]") {
    Install* install = OpenInstall();
    if (!install)
        SKIP("no Diablo IV install found");
    auto barbarian = Barbarian(*install);
    REQUIRE(barbarian);

    TempDir temp;
    flakes::GltfExportRequest request;
    request.subject = {barbarian.get(), &install->reader, temp.path / "barbarian.glb", "barbarian"};
    const auto t0 = std::chrono::steady_clock::now();
    const flakes::GltfExportReport report = flakes::ExportModelAsGltf(request);
    const auto t1 = std::chrono::steady_clock::now();
    INFO(report.error);
    REQUIRE(report.ok);
    std::printf("[d4-gltf] barbarian: written in %.1f ms, %u texture(s), %u failed\n",
                std::chrono::duration<double, std::milli>(t1 - t0).count(), report.textures.exported,
                report.textures.failed);
    CHECK(report.textures.exported > 0);
    CHECK(report.textures.failed == 0);

    std::ifstream file(temp.path / "barbarian.glb", std::ios::binary);
    const std::vector<u8> glb((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto parsed = ::whiteout::models::gltf::Parser::FromBytes(glb);
    REQUIRE(parsed.ok());
    const auto& asset = *parsed.asset;
    usize packed = 0;
    for (const auto& material : asset.materials)
        packed += material.pbr.metallicRoughnessTexture.present();
    std::printf("[d4-gltf] barbarian: %zu meshes, %zu materials (%zu with a packed ORM), %zu images, "
                "%zu animations\n",
                asset.meshes.size(), asset.materials.size(), packed, asset.images.size(), asset.animations.size());
    CHECK(asset.skins.size() == 1);
    CHECK(packed > 0);
    CHECK(asset.animations.size() == barbarian->GetSequences().size());
    // Named for a reader of the file, not by the library's join key.
    for (const auto& image : asset.images)
        CHECK_FALSE(image.name.starts_with("wem:"));
}
