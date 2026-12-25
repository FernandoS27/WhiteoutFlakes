// ============================================================================
// Diablo II Resurrected units exported to WEM (d2r_wem_export.h).
//
// What the viewer draws of a unit, as a Generic document: one mesh per shown
// geoset with its triangles and its vertices, weights that sum to one, a
// material per geoset material with its three maps, a clip per listed
// sequence, the document valid, and the pose a clip plays equal to the one the
// adapter evaluates, bone by bone and vertex by vertex.
//
// `[install]`: reads the install through CASC. Without one it skips, and
// skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/d2r/d2r_animation.h"
#include "io/d2r/d2r_asset_cache.h"
#include "io/d2r/d2r_model_adapter.h"
#include "io/d2r/d2r_paths.h"
#include "io/d2r/d2r_unit_assembly.h"
#include "io/d2r/d2r_wem_export.h"
#include "io/file_content_provider.h"
#include "io/wem/wem_export.h"
#include "renderer/profiles/diablo2r/d2r_unit_appearance.h"
#include "renderer/profiles/diablo2r/diablo2r_profile.h"

#include <whiteout/models/d2r/model.h>
#include <whiteout/models/wem/anim/pose.h>
#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/render_view.h>
#include <whiteout/models/wem/validate.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D2rAssetCache;
using ::whiteout::flakes::io::D2rModelAdapter;
using ::whiteout::flakes::io::D2rPlayerItems;
using ::whiteout::flakes::io::FileContentProvider;
using ::whiteout::flakes::renderer::profiles::diablo2r::D2rUnitAppearance;
namespace rm = ::whiteout::flakes::renderer::model;
namespace wem = ::whiteout::models::wem;
namespace geom = ::whiteout::models::wem::geom;

namespace {

constexpr f32 kScale = ::whiteout::flakes::renderer::profiles::diablo2r::Diablo2rProfile::kD2rUnitsToRendererUnits;

struct Install {
    FileContentProvider reader;
    std::unique_ptr<D2rAssetCache> cache;
};

std::unique_ptr<Install> OpenInstall() {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D2r);
    if (root.empty())
        return nullptr;
    auto install = std::make_unique<Install>();
    install->reader.SetGame(ProductId::D2r);
    install->reader.SetInstallPath(root);
    install->cache = std::make_unique<D2rAssetCache>(&install->reader);
    return install;
}

/// The unit dressed as the viewer dresses it.
std::shared_ptr<D2rModelAdapter> Open(Install& install, const std::string& path, const D2rPlayerItems& items = {},
                                      const char* weaponClass = nullptr) {
    const auto bytes = install.reader.ReadFile(::whiteout::flakes::io::D2rCascPath(path));
    if (!bytes || bytes->empty())
        return nullptr;
    auto unit = ::whiteout::flakes::io::AssembleD2rUnit(path, *bytes, *install.cache, items);
    if (!unit)
        return nullptr;
    REQUIRE(D2rUnitAppearance().Apply(*unit));
    if (weaponClass)
        REQUIRE(unit->Animation()->SetWeaponClass(weaponClass));
    return unit;
}

Vector3f Point(const Matrix44f& m, const Vector3f& v) {
    return {v.x * m.data[0][0] + v.y * m.data[1][0] + v.z * m.data[2][0] + m.data[3][0],
            v.x * m.data[0][1] + v.y * m.data[1][1] + v.z * m.data[2][1] + m.data[3][1],
            v.x * m.data[0][2] + v.y * m.data[1][2] + v.z * m.data[2][2] + m.data[3][2]};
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

i32 SequenceNamed(const D2rModelAdapter& adapter, const std::string& name) {
    const auto table = adapter.GetSequences();
    for (usize s = 0; s < table.size(); ++s)
        if (table[s].name == name)
            return static_cast<i32>(s);
    return -1;
}

/// Whether geoset @p g is exported: shown, and not an object effect's copy of
/// its model, which draws only through the effect.
bool Exported(const D2rModelAdapter& adapter, std::span<const u8> hidden, usize g) {
    return !(g < hidden.size() && hidden[g]) && adapter.Geosets()[g].fxEffect < 0;
}

/// The adapter's nodes the document keeps, in order: the unit's, and each
/// graft's that something shown rides.
std::vector<usize> KeptNodes(const D2rModelAdapter& adapter) {
    const std::span<const u8> hidden = adapter.GeosetHidden();
    std::vector<u8> graftShown(adapter.Grafts().size(), 0);
    for (usize g = 0; g < adapter.Geosets().size(); ++g) {
        const i32 graft = adapter.Parts()[adapter.Geosets()[g].part].graft;
        if (graft >= 0 && Exported(adapter, hidden, g))
            graftShown[static_cast<usize>(graft)] = 1;
    }
    std::vector<usize> kept;
    for (usize n = 0; n < adapter.NodeCount(); ++n)
        if (adapter.NodeGraft(n) < 0 || graftShown[static_cast<usize>(adapter.NodeGraft(n))])
            kept.push_back(n);
    return kept;
}

std::string Key(const Vector3f& p) {
    return std::string(reinterpret_cast<const char*>(&p), sizeof(p));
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

struct PoseMiss {
    f32 frames = 0.0f;   ///< Worst bone origin, in the document's units.
    f32 vertices = 0.0f; ///< Worst skinned vertex.
    usize matched = 0;   ///< Adapter vertices found in the document.
    usize total = 0;
    std::string worstNode;
};

/// How far a pose at @p ms may land from the adapter's, in the document's units
/// (a unit stands about 100 tall). On a key, exact but where the key could not
/// hold a shear (the Barbarian's toes, 0.03); between two, keys 1/30 s apart
/// joined in straight lines across a foot strike (measured 0.5; 0.15 at 60).
f32 Tolerance(i32 ms) {
    const i32 frame = static_cast<i32>(std::lround(ms * 30 / 1000.0));
    const bool onKey = std::lround(frame * 1000.0 / 30) == ms;
    static_assert(::whiteout::flakes::io::kD2rExportFps == 30, "the tolerances were measured at 30 fps");
    return onKey ? 0.05f : 0.6f;
}

void PrintDiagnostics(const wem::Diagnostics& diagnostics, const char* what) {
    for (const wem::Diagnostic& entry : diagnostics.all())
        std::printf("[d2r-wem] %s: %s\n", what, entry.message.c_str());
}

/// The adapter's pose of @p sequence at @p ms against the document's clip of
/// the same index at the same time: each kept node's origin, and every shown
/// vertex skinned both ways.
PoseMiss ComparePose(D2rModelAdapter& adapter, const wem::Document& document, i32 sequence, i32 ms) {
    PoseMiss miss;
    flakes::ClipRef play;
    play.sequence = sequence;
    play.timeMs = ms;
    play.elapsedMs = ms;
    play.loop = !adapter.GetSequences()[static_cast<usize>(sequence)].nonLooping;
    const rm::FrameState pose = adapter.Evaluate(flakes::PoseRequest::OneClip(play));
    const rm::SkeletonData skeleton = adapter.GetSkeleton();

    const std::string name = adapter.GetSequences()[static_cast<usize>(sequence)].name;
    u32 index = 0;
    while (index < document.clips.size() && document.clips[index].name != name)
        ++index;
    REQUIRE(index < document.clips.size());
    const wem::ClipPose clip(document, 0, index);
    REQUIRE_FALSE(clip.empty());
    std::vector<Matrix44f> frames, skinning;
    clip.framesAt(static_cast<f32>(ms) / 1000.0f, frames);
    clip.skinningAt(static_cast<f32>(ms) / 1000.0f, skinning);

    const wem::Model& model = document.models.front();
    const std::vector<usize> oldOf = KeptNodes(adapter);
    REQUIRE(oldOf.size() == model.nodes.size());
    for (u32 w = 0; w < model.nodes.size(); ++w) {
        const Matrix44f& a = pose.boneWorldMatrices[oldOf[w]];
        const Vector3f origin{a.data[3][0] * kScale, a.data[3][1] * kScale, a.data[3][2] * kScale};
        const f32 d = Distance(origin, {frames[w].data[3][0], frames[w].data[3][1], frames[w].data[3][2]});
        if (d > miss.frames) {
            miss.frames = d;
            miss.worstNode = model.nodes.nodes[w].name;
        }
    }

    // Every adapter vertex, found in its mesh by where it is at bind.
    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::SkinWeightData> skins = adapter.GetSkinWeights();
    const std::span<const u8> hidden = adapter.GeosetHidden();
    usize m = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!Exported(adapter, hidden, g))
            continue;
        REQUIRE(m < model.meshes.size());
        const wem::Mesh& mesh = model.meshes[m++];
        const auto positions = mesh.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        std::unordered_map<std::string, u32> at;
        for (u32 v = 0; v < positions.size(); ++v)
            at.emplace(Key(positions[v]), v);
        const usize count = meshes[g].baked.data.size() / 48;
        for (usize k = 0; k < count; ++k) {
            Vector3f v;
            std::memcpy(&v, meshes[g].baked.data.data() + k * 48, sizeof(v));
            const rm::VertexInfluence& in = skins[g].influences[k];
            Vector3f bind = Point(adapter.BindPalette(static_cast<usize>(std::max(in.boneIdx[0], 0))), v);
            bind = {bind.x * kScale, bind.y * kScale, bind.z * kScale};
            ++miss.total;
            const auto found = at.find(Key(bind));
            if (found == at.end())
                continue;
            ++miss.matched;
            Vector3f ours{0, 0, 0};
            f32 total = 0.0f;
            for (int lane = 0; lane < 4; ++lane) {
                if (in.weight[lane] <= 0.0f)
                    continue;
                const usize n = static_cast<usize>(in.boneIdx[lane]);
                const Vector3f p = Point(skeleton.inverseBindMatrices[n] * pose.boneWorldMatrices[n], v);
                ours = {ours.x + p.x * in.weight[lane], ours.y + p.y * in.weight[lane], ours.z + p.z * in.weight[lane]};
                total += in.weight[lane];
            }
            ours = {ours.x / total * kScale, ours.y / total * kScale, ours.z / total * kScale};
            Vector3f theirs{0, 0, 0};
            for (const geom::Influence& influence : mesh.skin.forVertex(found->second)) {
                const Vector3f p = Point(skinning[influence.bone], positions[found->second]);
                theirs = {theirs.x + p.x * influence.weight, theirs.y + p.y * influence.weight,
                          theirs.z + p.z * influence.weight};
            }
            miss.vertices = std::max(miss.vertices, Distance(ours, theirs));
        }
    }
    return miss;
}

/// What the document holds against what the adapter shows.
void CheckDocument(D2rModelAdapter& adapter, const wem::Document& document, const char* what) {
    REQUIRE(document.models.size() == 1);
    const wem::Model& model = document.models.front();
    CHECK(document.defaultProfile == wem::ProfileId::Generic);
    CHECK(model.nodes.rig == wem::RigConvention::ExplicitBind);

    // Nodes: the unit's and the shown grafts', by the names the adapter gives.
    const std::span<const u8> hidden = adapter.GeosetHidden();
    const std::vector<usize> kept = KeptNodes(adapter);
    REQUIRE(model.nodes.size() == kept.size());
    usize named = 0;
    for (u32 w = 0; w < model.nodes.size(); ++w) {
        const std::string& own = adapter.NodeName(kept[w]);
        const std::string& ours = model.nodes.nodes[w].name;
        named += ours == own || ours.ends_with("_" + own);
    }
    CHECK(named == kept.size());

    // Geometry: a mesh per shown geoset with its triangles, less those with no
    // area, which draw nothing; its render view's vertices are the adapter's
    // that those triangles use, seams and all, each distinct one once.
    const std::vector<rm::MeshData> meshes = adapter.GetMeshes();
    const std::vector<rm::SkinWeightData> skins = adapter.GetSkinWeights();
    usize shown = 0, triangles = 0, noArea = 0, ourTriangles = 0, vertices = 0, used = 0, renderVertices = 0,
          weldedVertices = 0;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!Exported(adapter, hidden, g))
            continue;
        ++shown;
        const usize count = meshes[g].baked.data.size() / 48;
        triangles += meshes[g].indices.size() / 3;
        vertices += count;
        std::vector<Vector3f> bind(count);
        std::vector<std::string> record(count);
        for (usize k = 0; k < count; ++k) {
            const u8* raw = meshes[g].baked.data.data() + k * 48;
            const rm::VertexInfluence& in = skins[g].influences[k];
            Vector3f v;
            std::memcpy(&v, raw, sizeof(v));
            bind[k] = Point(adapter.BindPalette(static_cast<usize>(std::max(in.boneIdx[0], 0))), v);
            record[k].assign(reinterpret_cast<const char*>(raw), 48);
            record[k].append(reinterpret_cast<const char*>(&in), sizeof(in));
        }
        std::set<std::string> distinct;
        const std::vector<u32>& indices = meshes[g].indices;
        for (usize i = 0; i + 2 < indices.size(); i += 3) {
            if (NoArea(bind[indices[i]], bind[indices[i + 1]], bind[indices[i + 2]])) {
                ++noArea;
                continue;
            }
            for (usize c = 0; c < 3; ++c)
                distinct.insert(record[indices[i + c]]);
        }
        used += distinct.size();
    }
    REQUIRE(model.meshes.size() == shown);
    usize badWeights = 0, upTexture = 0, downTexture = 0;
    for (const wem::Mesh& mesh : model.meshes) {
        ourTriangles += mesh.faceCount();
        weldedVertices += mesh.vertexCount();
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
        // WEM's tangent side: w * cross(N, T) runs up the texture.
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
    std::printf("[d2r-wem] %s: %u nodes, %zu meshes, %zu triangles (adapter %zu, %zu with no area), "
                "%zu vertices welded to %zu, %zu render vertices (adapter %zu distinct of those used)"
                ", bitangent up the texture %zu, down %zu\n",
                what, model.nodes.size(), model.meshes.size(), ourTriangles, triangles, noArea, vertices,
                weldedVertices, renderVertices, used, upTexture, downTexture);
    CHECK(ourTriangles == triangles - noArea);
    CHECK(renderVertices == used);
    CHECK(badWeights == 0);
    CHECK(upTexture > 90 * downTexture);

    // Materials: one per material and maps the shown geosets draw with (parts
    // repeat them), each with the maps the viewer draws by storage path: all
    // three, but on hair, which has its albedo alone.
    const wem::ProfileMaterialSet* set = model.setFor(wem::ProfileId::Generic);
    REQUIRE(set);
    const std::vector<rm::TextureData> textures = adapter.GetTextures();
    usize m = 0, threeMaps = 0, mapsAsDrawn = 0;
    std::set<std::string> materials;
    for (usize g = 0; g < meshes.size(); ++g) {
        if (!Exported(adapter, hidden, g))
            continue;
        const wem::Mesh& mesh = model.meshes[m++];
        REQUIRE(mesh.sections.size() == 1);
        const wem::Material* material = wem::Resolve(model, mesh.sections[0].materialSlot, wem::ProfileId::Generic);
        REQUIRE(material);
        const wem::PbrDeferredBody* body = material->Common().pbr();
        REQUIRE(body);
        const D2rModelAdapter::GeosetMaps maps = adapter.MapsOf(g);
        const auto path = [&](wem::PbrSlot slot) {
            const wem::TextureInput* input = body->find(slot);
            return input && input->texture < document.textures.size() ? document.textures[input->texture].path
                                                                      : std::string();
        };
        const auto drawn = [&](i32 map) {
            return map >= 0 ? textures[static_cast<usize>(map)].sharedKey : std::string();
        };
        const bool asDrawn = path(wem::PbrSlot::BaseColor) == drawn(maps.albedo) &&
                             path(wem::PbrSlot::Normal) == drawn(maps.normal) &&
                             path(wem::PbrSlot::Orm) == drawn(maps.orm);
        if (!asDrawn || maps.normal < 0 || maps.orm < 0)
            std::printf("[d2r-wem] %s: geoset %zu material '%s' (%s): albedo %d, normal %d, orm %d%s\n", what, g,
                        material->name.c_str(), adapter.MaterialOf(g) ? adapter.MaterialOf(g)->techniqueName.c_str() : "",
                        maps.albedo, maps.normal, maps.orm, asDrawn ? "" : ", NOT as drawn");
        mapsAsDrawn += asDrawn;
        const std::string key = (adapter.MaterialOf(g) ? adapter.MaterialOf(g)->name : std::string()) + "|" +
                                std::to_string(maps.albedo) + "|" + std::to_string(maps.normal) + "|" +
                                std::to_string(maps.orm);
        if (materials.insert(key).second)
            threeMaps += maps.albedo >= 0 && maps.normal >= 0 && maps.orm >= 0;
    }
    std::printf("[d2r-wem] %s: %zu materials (%zu with all three maps), %zu textures\n", what,
                set->materials.size(), threeMaps, document.textures.size());
    CHECK(set->materials.size() == materials.size());
    CHECK(mapsAsDrawn == shown);
    for (const wem::TextureRef& texture : document.textures)
        CHECK(::whiteout::flakes::io::D2rIsCascPath(texture.path));

    // Clips: one per listed sequence.
    CHECK(document.clips.size() == adapter.GetSequences().size());
    usize tracks = 0, keys = 0;
    for (const wem::Clip& clip : document.clips)
        for (const wem::SubTrackContainer& container : clip.containers)
            for (const wem::SubTrack& track : container.subTracks) {
                ++tracks;
                keys += track.keyCount();
            }
    std::printf("[d2r-wem] %s: %zu clips, %zu tracks, %zu keys\n", what, document.clips.size(), tracks, keys);

    const wem::Diagnostics validation = wem::Validate(document, wem::ValidateLevel::Profile);
    for (const wem::Diagnostic& entry : validation.all())
        if (entry.severity == wem::Severity::Error)
            std::printf("[d2r-wem] %s: validate: %s\n", what, entry.message.c_str());
    std::printf("[d2r-wem] %s: validate %zu diagnostic(s)\n", what, validation.size());
    CHECK_FALSE(validation.hasErrors());
}

} // namespace

TEST_CASE("Diablo II Resurrected units export to WEM as they are drawn", "[d2r][install]") {
    auto install = OpenInstall();
    if (!install)
        SKIP("no Diablo II Resurrected install found");

    SECTION("Fallen") {
        auto fallen = Open(*install, "data/hd/character/enemy/fallen1.json");
        REQUIRE(fallen);
        REQUIRE(::whiteout::flakes::io::CanExportModelToWem(*fallen));
        const auto t0 = std::chrono::steady_clock::now();
        const ::whiteout::flakes::io::WemExportResult exported = ::whiteout::flakes::io::ExportModelToWem(*fallen);
        const auto t1 = std::chrono::steady_clock::now();
        REQUIRE(exported.ok());
        CHECK(exported.formatId == "d2r");
        std::printf("[d2r-wem] fallen: exported in %.1f ms, %zu diagnostic(s)\n",
                    std::chrono::duration<double, std::milli>(t1 - t0).count(), exported.diagnostics.size());
        PrintDiagnostics(exported.diagnostics, "fallen");
        const wem::Document& document = *exported.document;
        CheckDocument(*fallen, document, "fallen");

        // It opens where the unit does: on its rest state.
        CHECK(document.clips.front().name == "Neutral");
        const i32 walk = SequenceNamed(*fallen, "Walk");
        REQUIRE(walk >= 0);
        for (const i32 ms : {200, 250}) {
            const PoseMiss miss = ComparePose(*fallen, document, walk, ms);
            std::printf("[d2r-wem] fallen Walk %d ms: bones within %.5f (%s), %zu of %zu vertices within %.5f\n", ms,
                        miss.frames, miss.worstNode.c_str(), miss.matched, miss.total, miss.vertices);
            CHECK(miss.matched == miss.total);
            CHECK(miss.frames < Tolerance(ms));
            CHECK(miss.vertices < Tolerance(ms));
        }
    }

    SECTION("A coloured armour's maps are pictures, one for each of its materials") {
        auto paladin = Open(*install, "data/hd/character/player/paladin.json");
        REQUIRE(paladin);
        auto outfit = std::make_shared<::whiteout::flakes::io::D2rOutfit>();
        // Light gold (15) on the armour, which is of the class most are (8).
        outfit->tints[::whiteout::flakes::io::kD2rBodyLocation] = {8, 15};
        paladin->SetOutfit(outfit);
        ::whiteout::flakes::io::WemExportOptions options;
        options.composedMedia = options.recolouredMediaOnly = true;
        const auto gold = ::whiteout::flakes::io::ExportModelToWem(*paladin, &install->reader, options);
        REQUIRE(gold.ok());
        REQUIRE_FALSE(gold.media.empty());
        for (const auto& [index, pixels] : gold.media) {
            REQUIRE(index < gold.document->textures.size());
            CHECK(gold.document->textures[index].path.ends_with("_coloured.png"));
            CHECK(pixels.isSrgb());
            // Gold: more red than blue, by a good deal over the whole of it.
            f64 red = 0, blue = 0;
            const auto texels = pixels.mipData(0);
            for (usize p = 0; p + 4 <= texels.size(); p += 4)
                red += texels[p], blue += texels[p + 2];
            std::printf("[d2r-wem] %s: %ux%u, red %.1f, blue %.1f\n", gold.document->textures[index].path.c_str(),
                        pixels.width(), pixels.height(), red * 4 / texels.size(), blue * 4 / texels.size());
            CHECK(red > blue * 1.2);
        }
        // Without them it is as many materials, on the game's own maps.
        const auto plain = ::whiteout::flakes::io::ExportModelToWem(*paladin, &install->reader);
        REQUIRE(plain.ok());
        CHECK(plain.media.empty());
        CHECK(plain.document->models.front().materialSlots.size() == gold.document->models.front().materialSlots.size());
        CHECK(plain.diagnostics.size() == gold.diagnostics.size() + 1);
    }

    SECTION("The Barbarian, one-handed, with a broad sword") {
        D2rPlayerItems items;
        items[5] = "data/hd/items/weapon/sword/broad_sword.json";
        auto barbarian = Open(*install, "data/hd/character/player/barbarian.json", items, "1hs");
        REQUIRE(barbarian);
        const auto t0 = std::chrono::steady_clock::now();
        const ::whiteout::flakes::io::WemExportResult exported = ::whiteout::flakes::io::ExportModelToWem(*barbarian);
        const auto t1 = std::chrono::steady_clock::now();
        REQUIRE(exported.ok());
        std::printf("[d2r-wem] barbarian: exported in %.1f ms, %zu diagnostic(s)\n",
                    std::chrono::duration<double, std::milli>(t1 - t0).count(), exported.diagnostics.size());
        PrintDiagnostics(exported.diagnostics, "barbarian");
        const wem::Document& document = *exported.document;
        CheckDocument(*barbarian, document, "barbarian");

        // The sword is in his hand: its node is kept, under the weapon bone.
        const wem::NodeTree& tree = document.models.front().nodes;
        bool sword = false;
        for (const wem::Node& node : tree.nodes)
            sword = sword || (node.name == "broad_sword" && node.parent < tree.size() &&
                              tree.nodes[node.parent].name == "R_weapon_attach");
        CHECK(sword);

        const i32 walk = SequenceNamed(*barbarian, "Walk");
        REQUIRE(walk >= 0);
        for (const i32 ms : {200, 250}) {
            const PoseMiss miss = ComparePose(*barbarian, document, walk, ms);
            std::printf("[d2r-wem] barbarian Walk %d ms: bones within %.5f (%s), %zu of %zu vertices within %.5f\n",
                        ms, miss.frames, miss.worstNode.c_str(), miss.matched, miss.total, miss.vertices);
            CHECK(miss.matched == miss.total);
            CHECK(miss.frames < Tolerance(ms));
            CHECK(miss.vertices < Tolerance(ms));
        }
        const i32 attack = SequenceNamed(*barbarian, "Attack1");
        REQUIRE(attack >= 0);
        const PoseMiss swing = ComparePose(*barbarian, document, attack, 400);
        std::printf("[d2r-wem] barbarian Attack1 400 ms: bones within %.5f, vertices within %.5f\n", swing.frames,
                    swing.vertices);
        CHECK(swing.frames < Tolerance(400));
        CHECK(swing.vertices < Tolerance(400));
    }
}
