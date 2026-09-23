// `--live-skin-check`: the live skin draws what a rebuild would
// (EDIT_MODE_SKIN_DESIGN.md §11.6, gate S5).
//
// A weight edit reaches the screen twice over: at once, by rewriting the
// spawned actor's bone stream, and a quarter second later, when the rebuilt
// actor arrives with the new weights baked in. If those two pictures differ,
// a stroke would jump when the rebuild lands — so this harness renders both
// and compares them pixel for pixel.
//
// The edit is the one a mechanical model starts with: every point rigid to its
// heaviest bone. It is written into a copy of the document, and what the file
// would then hold (`MdxConverter::writtenSkin`) is what the live path sends —
// the same function the export writes, which is the point of the chokepoint.

#include "harness/harness.h"
#include "harness/harness_common.h"

#include "io/mdx_model_adapter.h"
#include "io/wem/wem_import.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "renderer/frame_ticker.h"

#include <whiteout/models/wem/converters.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

namespace whiteout::flakes::harness {

namespace {

namespace wem = ::whiteout::models::wem;
namespace model = renderer::model;

constexpr const char* kTag = "[liveskin]";
constexpr i32 kFailed = 11;

std::vector<u8> ReadFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return {};
    return std::vector<u8>((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
}

/// Every point of @p mesh rigid to the heaviest bone it already binds: the
/// first command a mechanical model gets, and an edit whose result cannot be
/// mistaken for the original.
u32 RigidToHeaviest(wem::Mesh& mesh) {
    u32 changed = 0;
    for (u32 v = 0; v < mesh.skin.vertexCount(); ++v) {
        const std::span<const wem::geom::Influence> influences = mesh.skin.forVertex(v);
        if (influences.size() < 2)
            continue;
        // Sorted heaviest first, which `SkinBinding` documents and the import
        // establishes.
        const wem::geom::Influence one{influences[0].bone, 1.0f};
        mesh.skin.assignVertex(v, std::span<const wem::geom::Influence>(&one, 1));
        ++changed;
    }
    return changed;
}

/// Two frames with no time passing, then the pixels: the same instant twice.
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

/// A few frames at the trace's own step, then the pixels.
std::optional<Readback> Frame(renderer::RenderService& renderer, renderer::SceneManager& scene,
                              renderer::RenderTargetId target) {
    renderer::Viewport vp;
    vp.target = target;
    vp.camera = &scene.Camera();
    for (i32 i = 0; i < 4; ++i) {
        scene.Update(kTraceStep);
        renderer.Ticker().Tick(kTraceStep);
        renderer.Pipeline().RenderViewport(vp);
        renderer.Pipeline().Present(target);
    }
    renderer.Pipeline().Gfx()->WaitIdle();
    return ReadFrame(renderer.Pipeline(), target, kTraceTargetSize, kTraceTargetSize);
}

} // namespace

i32 RunLiveSkinCheck(const GateContext& ctx) {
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

    const std::vector<u8> bytes = ReadFile(ctx.model);
    const wem::MdxConverter converter;
    wem::Result<wem::Document> imported =
        converter.importFromBytes(std::span<const u8>(bytes.data(), bytes.size()));
    if (!imported.ok() || imported->models.empty()) {
        std::cerr << kTag << " not an .mdx this build can import\n";
        return exit_code::kUsage;
    }

    // The edit, on a copy: the live path sends it, and the baked path is spawned
    // from it.
    auto edited = std::make_shared<io::WemDocument>();
    edited->document = *imported.value;
    edited->name = io::PathToUtf8(ctx.model.filename());
    const wem::ProfileId profile = edited->document.defaultProfile;
    wem::Model& editedModel = edited->document.models.front();
    // The mesh with the most to change, and ONLY that one: the live path sends
    // the geosets a command touched, so the baked one must hold exactly the
    // same edit and nothing else.
    u32 mesh = 0;
    u32 points = 0;
    for (u32 m = 0; m < editedModel.meshes.size(); ++m) {
        u32 blended = 0;
        const wem::geom::SkinBinding& skin = editedModel.meshes[m].skin;
        for (u32 v = 0; v < skin.vertexCount(); ++v)
            blended += skin.forVertex(v).size() > 1 ? 1 : 0;
        if (blended > points) {
            points = blended;
            mesh = m;
        }
    }
    if (points != 0)
        RigidToHeaviest(editedModel.meshes[mesh]);
    if (points == 0) {
        std::cerr << kTag << " nothing blended to rewrite\n";
        return exit_code::kUsage;
    }
    std::cout << kTag << " mesh " << mesh << ", " << points << " points rigid to their heaviest\n";

    auto original = std::make_shared<io::WemDocument>();
    original->document = *imported.value;
    original->name = edited->name;

    // --- the noise floor -----------------------------------------------------
    //
    // The same document spawned twice, with no edit at all. A model whose frame
    // moves between two spawns — a seeded emitter, an asset that arrives late —
    // would otherwise look like a live-skin defect, so it is measured first and
    // named.
    u64 control = 0;
    {
        model::Actor* a = renderer.Loader().SpawnWemDocument(*original, profile);
        if (!a) {
            std::cerr << kTag << " spawn failed\n";
            return exit_code::kSpawn;
        }
        SettleAssets(renderer, ctx.scene);
        const std::optional<Readback> first = Frame(renderer, ctx.scene, target);
        renderer.Loader().RequestClearAll();
        {
            renderer::Viewport vp;
            vp.target = target;
            vp.camera = &ctx.scene.Camera();
            renderer.Pipeline().RenderViewport(vp);
        }
        model::Actor* b = renderer.Loader().SpawnWemDocument(*original, profile);
        if (!b || !first) {
            std::cerr << kTag << " control respawn failed\n";
            return exit_code::kSpawn;
        }
        SettleAssets(renderer, ctx.scene);
        const std::optional<Readback> second = Frame(renderer, ctx.scene, target);
        if (!second) {
            std::cerr << kTag << " no readback\n";
            return exit_code::kTraceIo;
        }
        for (usize i = 0; i < first->rgba.size() && i < second->rgba.size(); ++i)
            control += first->rgba[i] != second->rgba[i] ? 1 : 0;
        std::cout << kTag << " control (no edit, respawned): bytes differing " << control << "\n";
        renderer.Loader().RequestClearAll();
        renderer::Viewport vp;
        vp.target = target;
        vp.camera = &ctx.scene.Camera();
        renderer.Pipeline().RenderViewport(vp);
    }

    // --- the live path -------------------------------------------------------
    model::Actor* live = renderer.Loader().SpawnWemDocument(*original, profile);
    if (!live) {
        std::cerr << kTag << " spawn failed\n";
        return exit_code::kSpawn;
    }
    SettleAssets(renderer, ctx.scene);
    if (!renderer.EnableLiveSkin(live->handle)) {
        std::cerr << kTag << " EnableLiveSkin refused\n";
        return kFailed;
    }

    const auto* adapter = dynamic_cast<const io::MdxModelAdapter*>(live->animation.Source().get());
    if (!adapter) {
        std::cerr << kTag << " the actor is not an .mdx actor\n";
        return kFailed;
    }
    const wem::MdxExportMap map = wem::MdxExportMapOf(edited->document, 0, profile);
    // What the file would hold for the edited mesh — the export's own answer.
    const wem::WrittenSkin written = converter.writtenSkin(edited->document, 0, profile, mesh);
    u32 sent = 0;
    u32 refused = 0;
    for (usize g = 0; g < written.geosets.size() && g < map.geosetsOfMesh[mesh].size(); ++g) {
        const wem::WrittenGeosetSkin& geoset = written.geosets[g];
        std::vector<model::VertexInfluence> influences(geoset.influences.size());
        bool mapped = true;
        for (usize v = 0; v < geoset.influences.size(); ++v) {
            model::VertexInfluence& out = influences[v];
            for (i32 k = 0; k < 4; ++k) {
                out.boneIdx[k] = 0;
                out.weight[k] = 0.0f;
            }
            for (usize k = 0; k < geoset.influences[v].size() && k < 4; ++k) {
                const wem::WrittenInfluence& in = geoset.influences[v][k];
                const u32 objectId =
                    in.node < map.nodeObjectId.size() ? map.nodeObjectId[in.node] : 0xFFFFFFFFu;
                const i32 node = objectId == 0xFFFFFFFFu
                                     ? -1
                                     : adapter->Hierarchy().ObjectIdToNodeIndex(
                                           static_cast<i32>(objectId));
                if (node < 0) {
                    mapped = false;
                    break;
                }
                out.boneIdx[k] = node;
                out.weight[k] = in.weight;
            }
            if (!mapped)
                break;
        }
        if (!mapped ||
            !renderer.SetGeosetSkin(live->handle, static_cast<i32>(map.geosetsOfMesh[mesh][g]),
                                    influences)) {
            ++refused;
            continue;
        }
        ++sent;
    }
    std::cout << kTag << " geosets sent " << sent << ", refused " << refused << "\n";
    if (sent == 0) {
        std::cerr << kTag << " nothing was sent\n";
        return kFailed;
    }

    const std::optional<Readback> liveFrame = Frame(renderer, ctx.scene, target);
    if (!liveFrame) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }

    // --- the held buffer (EDIT_MODE_MODELLING_PLAN.md MR0, C33) --------------
    //
    // The live skin is written once and then held while the frame goes on. A
    // backend whose written-once buffers borrow transient upload memory would
    // hand that memory to later uploads: push more than any such ring holds
    // through a buffer of its own, filled with a pattern, then draw the held
    // skin again, unchanged.
    {
        // The same instant before and after, so nothing but the uploads moves.
        const std::optional<Readback> before = Still(renderer, ctx.scene, target);
        gfx::IGFXDevice* device = pipeline.Gfx();
        constexpr u64 kFloodBytes = 16ull * 1024 * 1024;
        constexpr u32 kFloods = 24; // 384 MiB, past a 256 MiB ring
        // The flood goes through the transient upload memory itself: a buffer
        // with no CPU-writable memory of its own stages every write there,
        // whether or not a written-once buffer keeps a ring of its own.
        gfx::BufferDesc desc;
        desc.size = kFloodBytes;
        desc.usage = gfx::BufferUsage::Vertex;
        const gfx::BufferHandle flood = device->CreateBuffer(desc);
        const std::vector<u8> pattern(kFloodBytes, 0xA5);
        u32 floods = 0;
        for (u32 i = 0; i < kFloods && flood != gfx::BufferHandle::Invalid; ++i) {
            device->UpdateBuffer(flood, pattern.data(), kFloodBytes);
            ++floods;
        }
        if (flood != gfx::BufferHandle::Invalid)
            device->Destroy(flood);
        const std::optional<Readback> held = Still(renderer, ctx.scene, target);
        if (!held || !before || held->rgba.size() != before->rgba.size()) {
            std::cerr << kTag << " no readback of the held frame\n";
            return exit_code::kTraceIo;
        }
        u64 moved = 0;
        for (usize i = 0; i < held->rgba.size(); ++i)
            moved += held->rgba[i] != before->rgba[i] ? 1 : 0;
        std::cout << kTag << " held after " << floods * (kFloodBytes >> 20)
                  << " MiB of uploads: bytes differing " << moved << "; ring memory "
                  << device->SharedBlockUsed() / 1024 << " KiB\n";
        if (moved > control) {
            std::cerr << kTag << " FAIL: the held live skin changed under later uploads (past the "
                      << control << " bytes this model moves on its own)\n";
            return kFailed;
        }
    }

    // --- the baked path ------------------------------------------------------
    renderer.Loader().RequestClearAll();
    {
        renderer::Viewport vp;
        vp.target = target;
        vp.camera = &ctx.scene.Camera();
        renderer.Pipeline().RenderViewport(vp);
    }
    model::Actor* baked = renderer.Loader().SpawnWemDocument(*edited, profile);
    if (!baked) {
        std::cerr << kTag << " respawn failed\n";
        return exit_code::kSpawn;
    }
    SettleAssets(renderer, ctx.scene);
    const std::optional<Readback> bakedFrame = Frame(renderer, ctx.scene, target);
    if (!bakedFrame) {
        std::cerr << kTag << " no readback\n";
        return exit_code::kTraceIo;
    }

    // --- the verdict ---------------------------------------------------------
    if (liveFrame->rgba.size() != bakedFrame->rgba.size()) {
        std::cerr << kTag << " readbacks differ in size\n";
        return kFailed;
    }
    u64 differing = 0;
    i32 worst = 0;
    for (usize i = 0; i < liveFrame->rgba.size(); ++i) {
        const i32 delta = std::abs(static_cast<i32>(liveFrame->rgba[i]) -
                                   static_cast<i32>(bakedFrame->rgba[i]));
        differing += delta != 0 ? 1 : 0;
        worst = delta > worst ? delta : worst;
    }
    const MeanRgb mean = Mean(liveFrame->rgba, kTraceTargetSize * kTraceTargetSize);
    std::cout << kTag << " bytes differing " << differing << ", worst " << worst << ", mean rgb "
              << mean.r << "," << mean.g << "," << mean.b << "\n";
    if (mean.Black()) {
        std::cerr << kTag << " the live frame is black\n";
        return kFailed;
    }
    if (differing > control) {
        std::cerr << kTag << " FAIL: the live skin is not the rebuilt skin (past the "
                  << control << " bytes this model moves on its own)\n";
        return kFailed;
    }
    if (control != 0)
        std::cout << kTag << " (within the model's own respawn noise)\n";
    std::cout << kTag << " PASS\n";
    return exit_code::kPass;
}

} // namespace whiteout::flakes::harness
