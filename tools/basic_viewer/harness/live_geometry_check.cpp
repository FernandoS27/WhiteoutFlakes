// `--live-geometry-check`: a geoset's vertex data rewritten in place
// (EDIT_MODE_MODELLING_DESIGN.md §6.1, EDIT_MODE_MODELLING_PLAN.md MR1, G27).
//
// A drag in the Mesh workspace reaches the screen by rewriting the spawned
// actor's own buffers, one geoset at a time, until the rebuild lands. This
// spawns a `.wem` as Edit Mode does, moves one geoset, and checks:
//
//   - its pixels moved;
//   - no other geoset's did: drawn with the moved geoset hidden, the frame
//     before the write and the frame after it are the same frame;
//   - it kept every stream it had and gained none, so its pipeline
//     permutation is the one it was drawn with (C37);
//   - writing the originals back restores the frame, UV1's occlusion with it.
//
// An `.m3` actor (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §6) is checked the same
// way through its packed records. Two writes must give the upload's bytes
// exactly: every region's, from the document through the drawn file, as Edit
// Mode writes it -- what lets a release keep the actor -- and the values
// decoded from the upload.
//
// Every frame is drawn at the same instant, so nothing but the write moves.
// It also reports what a rebuild spends of the backend's shared CPU-writable
// block with the overlay up (C38).

#include "harness/harness.h"
#include "harness/harness_common.h"

#include "edit/drawn_file.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_import.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "renderer/frame_ticker.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <vector>

namespace whiteout::flakes::harness {

namespace {

namespace model = renderer::model;
namespace core = renderer::core;

constexpr const char* kTag = "[livegeom]";
constexpr i32 kFailed = 12;
/// What writing the originals back may leave, per channel: the records are
/// rebuilt from the same floats, so this is a floor for a backend that rounds
/// differently between an initial upload and a mapped write.
constexpr i32 kPackFloor = 1;
/// The profile the document itself names, as Edit Mode opens it.
constexpr auto kDocumentProfile = ::whiteout::models::wem::ProfileId::Count;

/// Two frames with no time passing, then the pixels.
std::optional<Readback> Still(renderer::RenderService& renderer, renderer::SceneManager& scene,
                              renderer::RenderTargetId target) {
    renderer::Viewport vp;
    vp.target = target;
    vp.camera = &scene.Camera();
    for (i32 i = 0; i < 2; ++i) {
        scene.Update(0.0f);
        renderer.Ticker().Tick(0.0f);
        renderer.Pipeline().RenderViewport(vp);
        renderer.Pipeline().Present(target);
    }
    renderer.Pipeline().Gfx()->WaitIdle();
    return ReadFrame(renderer.Pipeline(), target, kTraceTargetSize, kTraceTargetSize);
}

struct Difference {
    u64 bytes = 0;
    i32 worst = 0;
};

Difference Compare(const Readback& a, const Readback& b) {
    Difference d;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) {
        const i32 delta = std::abs(static_cast<i32>(a.rgba[i]) - static_cast<i32>(b.rgba[i]));
        d.bytes += delta != 0 ? 1 : 0;
        d.worst = std::max(d.worst, delta);
    }
    return d;
}

/// One geoset's vertex data as the upload read it from the adapter's model
/// (`MdxModelAdapter::GetMeshes`), in the geoset's own order.
struct GeosetData {
    std::vector<Vector3f> positions;
    std::vector<Vector3f> normals;
    std::vector<Vector4f> tangents;
    std::vector<Vector2f> uvs;
    std::vector<Vector2f> uvs1;
};

GeosetData DataOf(const ::whiteout::mdx::Geoset& gs) {
    GeosetData d;
    const usize count = gs.vertexPositions.size();
    d.positions = gs.vertexPositions;
    d.normals.assign(count, Vector3f{0, 0, 1});
    for (usize v = 0; v < count && v < gs.vertexNormals.size(); ++v)
        d.normals[v] = gs.vertexNormals[v];
    d.uvs.assign(count, Vector2f{0, 0});
    if (!gs.textureCoordinateSets.empty())
        for (usize v = 0; v < count && v < gs.textureCoordinateSets[0].size(); ++v)
            d.uvs[v] = {gs.textureCoordinateSets[0][v].x, gs.textureCoordinateSets[0][v].y};
    if (gs.textureCoordinateSets.size() >= 2 && gs.textureCoordinateSets[1].size() == count)
        for (usize v = 0; v < count; ++v)
            d.uvs1.push_back({gs.textureCoordinateSets[1][v].x, gs.textureCoordinateSets[1][v].y});
    if (gs.tangents.size() == count)
        d.tangents = gs.tangents;
    return d;
}

bool Write(renderer::RenderService& renderer, u32 actor, i32 geosetId, const GeosetData& d,
           std::span<const Vector3f> positions) {
    return renderer.SetGeosetGeometry(actor, geosetId, positions, d.normals, d.tangents, d.uvs,
                                      d.uvs1);
}

/// A baked geoset's values, decoded from its retained records by its layout:
/// what a write must pack back into the same bytes.
struct BakedData {
    std::vector<Vector3f> positions;
    std::vector<Vector3f> normals;
    std::vector<Vector4f> tangents;
    std::array<std::vector<Vector2f>, 5> uvs;

    renderer::RenderService::GeosetVertices Vertices(std::span<const Vector3f> at) const {
        renderer::RenderService::GeosetVertices v{at, normals, tangents, {}};
        for (usize k = 0; k < uvs.size(); ++k)
            v.uvs[k] = uvs[k];
        return v;
    }
};

BakedData DecodeBaked(std::span<const model::VertexAttribute> attributes, std::span<const u8> records, u32 stride) {
    BakedData d;
    const usize count = records.size() / stride;
    const auto unit = [](u8 b) { return static_cast<f32>(b) / 255.0f * 2.0f - 1.0f; };
    for (const model::VertexAttribute& a : attributes) {
        const u8* at = records.data() + a.offset;
        switch (a.semantic) {
        case model::VertexSemantic::Position:
            d.positions.resize(count);
            for (usize i = 0; i < count; ++i)
                std::memcpy(&d.positions[i], at + i * stride, sizeof(Vector3f));
            break;
        case model::VertexSemantic::Normal:
            d.normals.resize(count);
            for (usize i = 0; i < count; ++i) {
                const u8* b = at + i * stride;
                d.normals[i] = {unit(b[0]), unit(b[1]), unit(b[2])};
            }
            break;
        case model::VertexSemantic::Tangent:
            d.tangents.resize(count);
            for (usize i = 0; i < count; ++i) {
                const u8* b = at + i * stride;
                d.tangents[i] = {unit(b[0]), unit(b[1]), unit(b[2]), 1.0f};
            }
            break;
        case model::VertexSemantic::TexCoord:
            if (a.semanticIndex < d.uvs.size()) {
                auto& set = d.uvs[a.semanticIndex];
                set.resize(count);
                for (usize i = 0; i < count; ++i) {
                    i16 raw[2];
                    std::memcpy(raw, at + i * stride, sizeof(raw));
                    set[i] = {static_cast<f32>(raw[0]) / 2048.0f, static_cast<f32>(raw[1]) / 2048.0f};
                }
            }
            break;
        default:
            break;
        }
    }
    // The handedness rides the normal's fourth byte.
    for (const model::VertexAttribute& a : attributes)
        if (a.semantic == model::VertexSemantic::Normal && d.tangents.size() == count)
            for (usize i = 0; i < count; ++i)
                d.tangents[i].w = records[i * stride + a.offset + 3] == 0 ? -1.0f : 1.0f;
    return d;
}

/// Every region written from @p document through a drawn file of @p live, as
/// Edit Mode writes one, must pack to the bytes `toM3` uploaded.
bool DocumentPacksToUpload(renderer::RenderService& renderer, model::Actor& live,
                           const ::whiteout::models::wem::Document& document) {
    const auto profile = io::DefaultWemProfile(document);
    edit::DrawnFile drawn;
    drawn.Map(document, 0, profile, &live);
    drawn.MapElements(document, 0, profile);
    const auto& meshes = document.models.front().meshes;
    usize regions = 0;
    for (u32 mesh = 0; mesh < drawn.Parts().size() && mesh < meshes.size(); ++mesh) {
        for (const u32 part : drawn.Parts()[mesh]) {
            const auto retained = live.render.deformStaging.find(static_cast<i32>(part));
            if (retained == live.render.deformStaging.end())
                continue;
            const std::vector<u8> upload = retained->second;
            if (!drawn.WriteGeometry(renderer, live.handle, part, meshes[mesh])) {
                std::cerr << kTag << " FAIL: region " << part << " of mesh " << mesh << " refused the write\n";
                return false;
            }
            const std::vector<u8>& now = live.render.deformStaging.at(static_cast<i32>(part));
            if (now != upload) {
                usize first = 0;
                while (first < now.size() && first < upload.size() && now[first] == upload[first])
                    ++first;
                const model::GPUGeoset* geo = nullptr;
                for (const model::GPUGeoset& g : live.render.gpuGeosets)
                    if (g.geosetId == static_cast<i32>(part))
                        geo = &g;
                const u32 stride = geo ? geo->baseStride : 1;
                std::cerr << kTag << " FAIL: region " << part << " of mesh " << mesh
                          << " written from the document is not the upload, first at vertex " << first / stride
                          << " byte " << first % stride << "\n";
                return false;
            }
            ++regions;
        }
    }
    std::cout << kTag << " " << regions << " region(s) written from the document: the upload's bytes\n";
    return regions > 0;
}

/// The `.m3` arm: the geoset with the most vertices, moved, its corners moved,
/// and both written back to the upload's own bytes.
i32 CheckBaked(renderer::RenderService& renderer, renderer::SceneManager& scene, renderer::RenderTargetId target,
               model::Actor& live, const std::filesystem::path& file,
               const ::whiteout::models::wem::Document& document) {
    const model::GPUGeoset* chosen = nullptr;
    for (const model::GPUGeoset& geo : live.render.gpuGeosets) {
        const auto retained = live.render.deformStaging.find(geo.geosetId);
        if (retained == live.render.deformStaging.end() || geo.baseStride == sizeof(renderer::Vertex))
            continue;
        if (!chosen || geo.vertexCount > chosen->vertexCount)
            chosen = &geo;
    }
    if (!chosen) {
        std::cerr << kTag << " FAIL: no baked geoset kept its records for a live write\n";
        return kFailed;
    }
    // GTAO's history carries one frame into the next, a hidden geoset's
    // included, and each comparison here is of single frames.
    renderer.Settings().SetAoEnabled(false);
    const i32 geosetId = chosen->geosetId;
    const u32 stride = chosen->baseStride;
    const std::vector<u8> upload = live.render.deformStaging.at(geosetId);
    const auto attributes = renderer.Pipeline().VertexLayouts().Attributes(chosen->layoutId);
    const BakedData original = DecodeBaked(attributes, upload, stride);
    std::cout << kTag << " " << io::PathToUtf8(file.filename()) << ": baked geoset " << geosetId << ", "
              << chosen->vertexCount << " vertices of " << stride << " bytes, of "
              << live.render.gpuGeosets.size() << " geosets\n";

    if (!DocumentPacksToUpload(renderer, live, document))
        return kFailed;

    const std::optional<Readback> before = Still(renderer, scene, target);
    const std::optional<Readback> again = Still(renderer, scene, target);
    const i32 hidden[] = {geosetId};
    renderer.SetGeosetsViewHidden(live.handle, hidden);
    const std::optional<Readback> othersBefore = Still(renderer, scene, target);
    renderer.SetGeosetsViewHidden(live.handle, {});
    if (!before || !again || !othersBefore) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const u64 control = Compare(*before, *again).bytes;
    std::cout << kTag << " control (the same instant twice): bytes differing " << control << "\n";
    if (Mean(before->rgba, kTraceTargetSize * kTraceTargetSize).Black()) {
        std::cerr << kTag << " the frame is black\n";
        return kFailed;
    }

    // The values decoded from the upload pack back into its bytes: the
    // encodings are the converter's own.
    if (!renderer.SetGeosetGeometry(live.handle, geosetId, original.Vertices(original.positions))) {
        std::cerr << kTag << " FAIL: SetGeosetGeometry refused the baked geoset\n";
        return kFailed;
    }
    if (live.render.deformStaging.at(geosetId) != upload) {
        usize first = 0;
        const std::vector<u8>& now = live.render.deformStaging.at(geosetId);
        while (first < now.size() && now[first] == upload[first])
            ++first;
        std::cerr << kTag << " FAIL: the decoded values packed to other bytes, first at vertex " << first / stride
                  << " byte " << first % stride << "\n";
        return kFailed;
    }

    Vector3f lo = original.positions.front();
    Vector3f hi = lo;
    for (const Vector3f& p : original.positions) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const f32 lift = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}) / 3.0f;
    std::vector<Vector3f> moved = original.positions;
    for (Vector3f& p : moved)
        p.z += lift;
    if (!renderer.SetGeosetGeometry(live.handle, geosetId, original.Vertices(moved))) {
        std::cerr << kTag << " FAIL: the move was refused\n";
        return kFailed;
    }
    const std::optional<Readback> after = Still(renderer, scene, target);
    renderer.SetGeosetsViewHidden(live.handle, hidden);
    const std::optional<Readback> othersAfter = Still(renderer, scene, target);
    renderer.SetGeosetsViewHidden(live.handle, {});
    if (!after || !othersAfter) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference movedBy = Compare(*before, *after);
    const Difference others = Compare(*othersBefore, *othersAfter);
    std::cout << kTag << " moved: bytes differing " << movedBy.bytes << "; the other geosets: " << others.bytes
              << "\n";
    if (movedBy.bytes <= control) {
        std::cerr << kTag << " FAIL: the moved geoset's pixels did not move\n";
        return kFailed;
    }
    if (others.bytes > control) {
        std::cerr << kTag << " FAIL: another geoset's pixels moved with it\n";
        return kFailed;
    }

    // The corners half a tile over, positions back: every texel it samples changes.
    BakedData shifted = original;
    for (Vector2f& uv : shifted.uvs[0])
        uv.x += 0.5f;
    if (shifted.uvs[0].empty() || !renderer.SetGeosetGeometry(live.handle, geosetId, shifted.Vertices(original.positions))) {
        std::cerr << kTag << " FAIL: the UV write was refused\n";
        return kFailed;
    }
    const std::optional<Readback> uvAfter = Still(renderer, scene, target);
    if (!uvAfter) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference uvMoved = Compare(*before, *uvAfter);
    std::cout << kTag << " uv drag: bytes differing " << uvMoved.bytes << "\n";
    if (uvMoved.bytes <= control) {
        std::cerr << kTag << " FAIL: the UV write moved no texel\n";
        return kFailed;
    }

    if (!renderer.SetGeosetGeometry(live.handle, geosetId, original.Vertices(original.positions))) {
        std::cerr << kTag << " FAIL: the restore was refused\n";
        return kFailed;
    }
    const std::optional<Readback> restored = Still(renderer, scene, target);
    if (!restored) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference back = Compare(*before, *restored);
    std::cout << kTag << " restored: bytes differing " << back.bytes << ", worst " << back.worst << "\n";
    if (live.render.deformStaging.at(geosetId) != upload || (back.bytes > control && back.worst > kPackFloor)) {
        std::cerr << kTag << " FAIL: writing the originals back did not restore the upload\n";
        return kFailed;
    }
    std::cout << kTag << " PASS\n";
    return exit_code::kPass;
}

} // namespace

i32 RunLiveGeometryCheck(const GateContext& ctx) {
    auto& renderer = ctx.renderer;
    auto& pipeline = renderer.Pipeline();
    if (ctx.model.empty()) {
        std::cerr << kTag << " no model\n";
        return exit_code::kUsage;
    }
    if (!InitDevice(pipeline, ctx.backend, kTag))
        return exit_code::kDevice;
    const renderer::RenderTargetId target =
        pipeline.CreateOffscreenTarget(kTraceTargetSize, kTraceTargetSize);
    if (!target) {
        std::cerr << kTag << " CreateOffscreenTarget failed\n";
        return exit_code::kDevice;
    }
    pipeline.SetPrimaryTarget(target);
    pipeline.EnableFrameCapture(true);
    ctx.scene.SetPE1BasePath(ctx.model.parent_path());

    const std::shared_ptr<io::WemDocument> document = io::ParseWemFile(ctx.model);
    if (!document || document->document.models.empty()) {
        std::cerr << kTag << " not a .wem this build can read\n";
        return exit_code::kUsage;
    }

    // The trace's own camera, so the whole model is in the frame.
    auto& cam = ctx.scene.Camera();
    cam.SetOrbitalMode();
    cam.SetTarget(0.0f, 0.0f, 50.0f);
    cam.SetPitch(0.35f);
    cam.SetYaw(0.7f);
    cam.SetDistance(350.0f);

    gfx::IGFXDevice* device = pipeline.Gfx();
    // As Edit Mode spawns it: a baked geoset keeps its records for the write.
    io::WemMdxOptions spawnOptions;
    spawnOptions.liveGeometry = true;
    model::Actor* live =
        renderer.Loader().SpawnWemDocument(*document, kDocumentProfile, Matrix44f::identity(), spawnOptions);
    if (!live) {
        std::cerr << kTag << " spawn failed\n";
        return exit_code::kSpawn;
    }
    SettleAssets(renderer, ctx.scene);
    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(live->animation.Source().get());
    if (!adapter && !live->render.deformStaging.empty())
        return CheckBaked(renderer, ctx.scene, target, *live, ctx.model, document->document);
    if (!adapter) {
        std::cerr << kTag << " the actor is not an .mdx actor\n";
        return kFailed;
    }
    const auto& mdxModel = adapter->SourceModel();

    // The geoset with the most vertices of those the write can reach, one
    // with a UV1 stream first when there is one: its occlusion is what a
    // write that dropped the stream would lose.
    i32 geosetId = -1;
    i32 most = 0;
    bool mostHasUv1 = false;
    u32 withUv1 = 0;
    u32 withTangents = 0;
    for (const model::GPUGeoset& geo : live->render.gpuGeosets) {
        withUv1 += geo.uv1Vb != gfx::BufferHandle::Invalid ? 1u : 0u;
        withTangents += geo.tangentVb != gfx::BufferHandle::Invalid ? 1u : 0u;
        if (geo.unskinnedVb == gfx::BufferHandle::Invalid || geo.deformActive ||
            geo.baseStride != sizeof(renderer::Vertex) || geo.geosetId < 0 ||
            static_cast<usize>(geo.geosetId) >= mdxModel.geosets.size())
            continue;
        const bool uv1 = geo.uv1Vb != gfx::BufferHandle::Invalid;
        if ((uv1 && !mostHasUv1) || (uv1 == mostHasUv1 && geo.vertexCount > most)) {
            most = geo.vertexCount;
            mostHasUv1 = uv1;
            geosetId = geo.geosetId;
        }
    }
    if (geosetId < 0) {
        std::cerr << kTag << " no geoset the write can reach\n";
        return kFailed;
    }
    const auto find = [&]() -> const model::GPUGeoset* {
        for (const model::GPUGeoset& geo : live->render.gpuGeosets)
            if (geo.geosetId == geosetId)
                return &geo;
        return nullptr;
    };
    const model::GPUGeoset* geo = find();
    const bool hadTangents = geo->tangentVb != gfx::BufferHandle::Invalid;
    const bool hadUv1 = geo->uv1Vb != gfx::BufferHandle::Invalid;
    const GeosetData original = DataOf(mdxModel.geosets[static_cast<usize>(geosetId)]);
    std::cout << kTag << " " << io::PathToUtf8(ctx.model.filename()) << ": geoset " << geosetId
              << ", " << most << " vertices, tangents " << (hadTangents ? "yes" : "no")
              << ", uv1 " << (hadUv1 ? "yes" : "no") << ", of " << live->render.gpuGeosets.size()
              << " geosets (" << withTangents << " with tangents, " << withUv1 << " with uv1)\n";

    // --- the noise floor and the frames before ---------------------------------
    const std::optional<Readback> before = Still(renderer, ctx.scene, target);
    const std::optional<Readback> again = Still(renderer, ctx.scene, target);
    const i32 hidden[] = {geosetId};
    renderer.SetGeosetsViewHidden(live->handle, hidden);
    const std::optional<Readback> othersBefore = Still(renderer, ctx.scene, target);
    renderer.SetGeosetsViewHidden(live->handle, {});
    if (!before || !again || !othersBefore) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const u64 control = Compare(*before, *again).bytes;
    std::cout << kTag << " control (the same instant twice): bytes differing " << control << "\n";
    const MeanRgb mean = Mean(before->rgba, kTraceTargetSize * kTraceTargetSize);
    if (mean.Black()) {
        std::cerr << kTag << " the frame is black\n";
        return kFailed;
    }

    // --- the write ----------------------------------------------------------
    // Up by a third of the geoset's largest extent: far enough to leave its
    // own footprint, whichever way the camera looks.
    Vector3f lo = original.positions.front();
    Vector3f hi = lo;
    for (const Vector3f& p : original.positions) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const f32 lift = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}) / 3.0f;
    std::vector<Vector3f> moved = original.positions;
    for (Vector3f& p : moved)
        p.z += lift;
    // A count that differs is refused, and so is a template's actor.
    if (renderer.SetGeosetGeometry(live->handle, geosetId,
                                   std::span<const Vector3f>(moved).first(moved.size() - 1),
                                   original.normals, original.tangents, original.uvs,
                                   original.uvs1)) {
        std::cerr << kTag << " FAIL: a short write was taken\n";
        return kFailed;
    }
    const u64 liveBefore = device->SharedBlockUsed();
    if (!Write(renderer, live->handle, geosetId, original, moved)) {
        std::cerr << kTag << " FAIL: SetGeosetGeometry refused the geoset\n";
        return kFailed;
    }
    const u64 liveSpend = device->SharedBlockUsed() - liveBefore;
    geo = find();
    const bool hasTangents = geo->tangentVb != gfx::BufferHandle::Invalid;
    const bool hasUv1 = geo->uv1Vb != gfx::BufferHandle::Invalid;
    std::cout << kTag << " the write's own buffers: " << liveSpend
              << " bytes of the shared block\n";
    if (hasTangents != hadTangents || hasUv1 != hadUv1 || !geo->liveGeometry) {
        std::cerr << kTag << " FAIL: the write changed the geoset's streams (tangents "
                  << hadTangents << "->" << hasTangents << ", uv1 " << hadUv1 << "->" << hasUv1
                  << ")\n";
        return kFailed;
    }

    const std::optional<Readback> after = Still(renderer, ctx.scene, target);
    renderer.SetGeosetsViewHidden(live->handle, hidden);
    const std::optional<Readback> othersAfter = Still(renderer, ctx.scene, target);
    renderer.SetGeosetsViewHidden(live->handle, {});
    if (!after || !othersAfter) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference movedBy = Compare(*before, *after);
    const Difference others = Compare(*othersBefore, *othersAfter);
    std::cout << kTag << " moved: bytes differing " << movedBy.bytes << "; the other geosets: "
              << others.bytes << "\n";
    if (movedBy.bytes <= control) {
        std::cerr << kTag << " FAIL: the moved geoset's pixels did not move\n";
        return kFailed;
    }
    if (others.bytes > control) {
        std::cerr << kTag << " FAIL: another geoset's pixels moved with it\n";
        return kFailed;
    }

    // --- the originals back ---------------------------------------------------
    if (!Write(renderer, live->handle, geosetId, original, original.positions)) {
        std::cerr << kTag << " FAIL: the second write was refused\n";
        return kFailed;
    }
    const std::optional<Readback> restored = Still(renderer, ctx.scene, target);
    if (!restored) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference back = Compare(*before, *restored);
    std::cout << kTag << " restored: bytes differing " << back.bytes << ", worst " << back.worst
              << "\n";
    if (back.bytes > control && back.worst > kPackFloor) {
        std::cerr << kTag << " FAIL: writing the originals back did not restore the frame\n";
        return kFailed;
    }

    // --- the UV workspace's drag (EDIT_MODE_UV_PLAN.md U9) ----------------------
    // The window's drag writes the same geoset through the same call with its
    // positions untouched and its corners moved: half a tile over, so every
    // texel it samples changes.
    const auto uvWrite = [&](const std::vector<Vector2f>& uvs,
                             const std::vector<Vector2f>& uvs1) {
        return renderer.SetGeosetGeometry(live->handle, geosetId, original.positions,
                                          original.normals, original.tangents, uvs, uvs1);
    };
    std::vector<Vector2f> shifted = original.uvs;
    for (Vector2f& uv : shifted)
        uv.x += 0.5f;
    if (!uvWrite(shifted, original.uvs1)) {
        std::cerr << kTag << " FAIL: the UV write was refused\n";
        return kFailed;
    }
    geo = find();
    if ((geo->uv1Vb != gfx::BufferHandle::Invalid) != hadUv1 ||
        (geo->tangentVb != gfx::BufferHandle::Invalid) != hadTangents) {
        std::cerr << kTag << " FAIL: the UV write changed the geoset's streams\n";
        return kFailed;
    }
    const std::optional<Readback> uvAfter = Still(renderer, ctx.scene, target);
    renderer.SetGeosetsViewHidden(live->handle, hidden);
    const std::optional<Readback> uvOthers = Still(renderer, ctx.scene, target);
    renderer.SetGeosetsViewHidden(live->handle, {});
    if (!uvAfter || !uvOthers) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference uvMoved = Compare(*before, *uvAfter);
    const Difference uvOthersMoved = Compare(*othersBefore, *uvOthers);
    std::cout << kTag << " uv drag: bytes differing " << uvMoved.bytes << "; the other geosets: "
              << uvOthersMoved.bytes << "\n";
    if (uvMoved.bytes <= control) {
        std::cerr << kTag << " FAIL: the UV write moved no texel\n";
        return kFailed;
    }
    if (uvOthersMoved.bytes > control) {
        std::cerr << kTag << " FAIL: another geoset's texels moved with the UV write\n";
        return kFailed;
    }
    // The second set's drag, seen as the workspace sees it: through the second
    // checker, which reads the slot-0 copy a layer naming set 1 draws from.
    if (hadUv1) {
        renderer::RenderSettings& settings = renderer.Settings();
        const DebugView was = settings.GetDebugView();
        settings.SetDebugView(DebugView::UvChecker2);
        // From the originals, so only set 1 differs between the two frames.
        const bool restored = uvWrite(original.uvs, original.uvs1);
        const std::optional<Readback> checkerBefore = Still(renderer, ctx.scene, target);
        std::vector<Vector2f> shifted1 = original.uvs1;
        for (Vector2f& uv : shifted1)
            uv.x += 0.5f / 8.0f;
        const bool written = restored && uvWrite(original.uvs, shifted1);
        const std::optional<Readback> uv1After = Still(renderer, ctx.scene, target);
        settings.SetDebugView(was);
        if (!written) {
            std::cerr << kTag << " FAIL: the second set's write was refused\n";
            return kFailed;
        }
        if (!checkerBefore || !uv1After) {
            std::cerr << kTag << " no readback\n";
            return exit_code::kTraceIo;
        }
        const Difference uv1Moved = Compare(*checkerBefore, *uv1After);
        std::cout << kTag << " second set's drag, under the second checker: bytes differing "
                  << uv1Moved.bytes << "\n";
        if (uv1Moved.bytes <= control) {
            std::cerr << kTag << " FAIL: the second set's write never reached the screen\n";
            return kFailed;
        }
    }
    if (!uvWrite(original.uvs, original.uvs1)) {
        std::cerr << kTag << " FAIL: the UV restore was refused\n";
        return kFailed;
    }
    const std::optional<Readback> uvRestored = Still(renderer, ctx.scene, target);
    if (!uvRestored) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }
    const Difference uvBack = Compare(*before, *uvRestored);
    std::cout << kTag << " uv restored: bytes differing " << uvBack.bytes << ", worst "
              << uvBack.worst << "\n";
    if (uvBack.bytes > control && uvBack.worst > kPackFloor) {
        std::cerr << kTag << " FAIL: writing the corners back did not restore the frame\n";
        return kFailed;
    }

    // --- a rebuild's spend of the shared block (C38) ----------------------------
    // What every topology edit does: the actor respawned, and the level's
    // display packing an element buffer for each of its geosets. Twice: the
    // first overlay draw of the run also makes the overlay's constant ring,
    // once, so the second is what each edit after it spends.
    for (i32 round = 0; round < 2; ++round) {
        renderer.Loader().RequestClearAll();
        {
            renderer::Viewport vp;
            vp.target = target;
            vp.camera = &ctx.scene.Camera();
            renderer.Pipeline().RenderViewport(vp);
        }
        const u64 rebuildBefore = device->SharedBlockUsed();
        model::Actor* rebuilt = renderer.Loader().SpawnWemDocument(*document, kDocumentProfile);
        if (!rebuilt) {
            std::cerr << kTag << " respawn failed\n";
            return exit_code::kSpawn;
        }
        SettleAssets(renderer, ctx.scene);
        const u64 spawnSpend = device->SharedBlockUsed() - rebuildBefore;
        std::vector<core::GeosetElementDisplay> every;
        for (const model::GPUGeoset& g : rebuilt->render.gpuGeosets)
            every.push_back({.geosetId = g.geosetId, .cage = true, .dots = true});
        renderer.SetGeosetElementDisplay(rebuilt->handle, every);
        const u64 packBefore = device->SharedBlockUsed();
        if (!Still(renderer, ctx.scene, target)) {
            std::cerr << kTag << " no readback\n";
            return exit_code::kTraceIo;
        }
        const u64 packSpend = device->SharedBlockUsed() - packBefore;
        std::cout << kTag << (round == 0 ? " the first rebuild" : " each rebuild after it")
                  << " with the overlay up spends " << spawnSpend + packSpend
                  << " bytes of the shared block (spawn " << spawnSpend << ", overlay pack "
                  << packSpend << "); " << device->SharedBlockUsed() << " used in all\n";
    }

    std::cout << kTag << " PASS\n";
    return exit_code::kPass;
}

} // namespace whiteout::flakes::harness
