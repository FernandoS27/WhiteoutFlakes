// Lifecycle + content-provider + error surface for the browser facade.
// Settings/camera/actor/assets exports live in sibling TUs; the shared
// `WfRenderer` and helpers are in `wf_web_internal.h`.

#include "wf_web_internal.h"

#include "gfx/webgpu/webgpu_stats.h"
#include "renderer/bls/bls_container.h"
#include "web_audio_emitter.h"
#include "whiteout/flakes/event_data.h"
#include "whiteout/flakes/gfx_types.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include <cstdio>
#include <new>

using wf_web::WfRenderer;
using wf_web::Guard;
using whiteout::flakes::gfx::GfxApi;
using whiteout::flakes::io::FetchContentProvider;

namespace wf_web {

std::string g_lastError;

void UpdateAnimatedCameraPreset(WfRenderer* h) {
    if (!h || h->cameraPresetIdx < 0) return;
    auto av = h->renderer.Actor(h->cameraPresetActor);
    if (!av.IsValid()) {
        h->cameraPresetIdx = -1;
        return;
    }
    const auto presets = av.CameraPresets();
    if (h->cameraPresetIdx >= static_cast<int>(presets.size())) return;
    const auto& p = presets[h->cameraPresetIdx];
    auto cam = h->renderer.Camera();
    if (!p.lensAnimator) cam.ClearDepthOfField();
    if (!p.animator && !p.lensAnimator) return;

    const auto seqs   = av.Sequences();
    const int  seqIdx = av.ActiveSequenceIndex();
    whiteout::flakes::CameraPresetClock clock;
    clock.seqEnd = 1 << 30;
    if (seqIdx >= 0 && seqIdx < static_cast<int>(seqs.size())) {
        clock.seqStart = seqs[seqIdx].startMs;
        clock.seqEnd   = seqs[seqIdx].endMs;
    }
    clock.timeMs       = av.AnimationTimeMs();
    clock.globalTimeMs = av.GlobalTimeMs();
    // A hidden Warcraft III 3.0 camera holds its last pose and focus.
    whiteout::flakes::CameraPresetLens lens;
    if (p.lensAnimator) p.lensAnimator(lens, clock);
    if (!lens.visible) return;
    if (p.animator) {
        whiteout::flakes::Vector3f pos = p.position;
        whiteout::flakes::Vector3f tgt = p.target;
        whiteout::flakes::f32      roll = p.staticRoll;
        p.animator(pos, tgt, roll, clock);
        cam.SetDirectPose(pos, tgt, roll);
    }
    if (p.lensAnimator) cam.SetDepthOfField(lens.focusDistance, lens.focusScale);
}

} // namespace wf_web

extern "C" {

WfRenderer* wf_create() {
    return Guard("wf_create", []() -> WfRenderer* {
        auto* h = new WfRenderer{};
        // Install before InitDevice so all IContentProvider::Request
        // hits go through the JS-pushed cache.
        h->provider = std::make_shared<FetchContentProvider>();
        h->renderer.Scene().SetContentProvider(h->provider);
        // Route MDX SND events to web-audio.js (gated on user gesture).
        h->renderer.SwapSoundEmitter(
            std::make_unique<whiteout::flakes::web::WebAudioSoundEmitter>());
        return h;
    });
}

void wf_destroy(WfRenderer* h) {
    if (!h) return;
    if (h->inited) h->renderer.Pipeline().Shutdown();
    delete h;
}

// Device + swap-chain bring-up. JS must have set
// Module.preinitializedWebGPUDevice before WASM instantiation.
int wf_init(WfRenderer* h, const char* canvasSelector, int width, int height) {
    if (!h || !canvasSelector || width <= 0 || height <= 0) return 0;
    if (h->inited) return 1;

    return Guard("wf_init", [&]() -> int {
        h->canvasSelector.assign(canvasSelector);

        auto pipeline = h->renderer.Pipeline();
        std::fprintf(stderr, "[wf] wf_init: calling Pipeline().InitDevice(WebGPU)\n");
        pipeline.InitDevice(GfxApi::WebGPU);
        if (!pipeline.IsDeviceReady()) {
            wf_web::g_lastError =
                "wf_init: Pipeline().InitDevice returned with IsDeviceReady=false";
            std::fprintf(stderr, "[wf] %s\n", wf_web::g_lastError.c_str());
            return 0;
        }
        std::fprintf(stderr, "[wf] wf_init: device ready, creating swap-chain target\n");

        // EMSCRIPTEN backend casts this back to `const char*` selector.
        void* surfaceHandle = static_cast<void*>(const_cast<char*>(h->canvasSelector.c_str()));
        h->target = pipeline.CreateSwapChainTarget(surfaceHandle, width, height);
        pipeline.SetPrimaryTarget(h->target);

        // Web-viewer overrides on top of the engine defaults — keep the
        // fragment-bound budget low for wgpu/naga:
        //   * AO Quality = Low (2×2 horizon = 8 depth taps vs Medium's 32)
        //   * Shadow cascadeCount = 1 (3-cascade tips zoom-in into
        //     fragment-bound on every browser we've measured)
        //   * Shadow cascadeResolution = 512 (4× cheaper shadow-map
        //     rasterisation; mild softening at zoom-in is acceptable
        //     for the viewer use case)
        // Native viewers get the higher defaults from RenderSettings /
        // ShadowParams.
        h->renderer.Settings().SetAoQuality(0);
        auto sp = h->renderer.Shadow().Params();
        sp.cascadeCount = 1;
        sp.cascadeResolution = 512;
        h->renderer.Shadow().SetParams(sp);

        // Default TOD = 11:30 — pre-noon sun gives the model a clear
        // front-lit framing on first load instead of the engine's
        // 12:00 (sun nearly straight overhead, minimal shadow).
        h->renderer.Dnc().SetTimeOfDay(11.5f);

        std::fprintf(stderr, "[wf] wf_init: done\n");

        h->inited = true;
        return 1;
    });
}

void wf_resize(WfRenderer* h, int width, int height) {
    if (!h || !h->inited || width <= 0 || height <= 0) return;
    h->renderer.Pipeline().ResizePrimaryTarget(width, height);
}

void wf_tick(WfRenderer* h, float dtSeconds) {
    if (!h || !h->inited) return;
    // FetchContentProvider resolves synchronously inside Request();
    // Pump just runs the callbacks on the render thread.
    auto* cp = h->renderer.Scene().ActiveContentProvider();
    if (cp) cp->Pump();
    h->renderer.Scene().Update(dtSeconds);
#ifdef WDX_HAVE_FACE
    wf_web::TickFaces(h, dtSeconds);
#endif
    h->renderer.Tick(dtSeconds);
    wf_web::UpdateAnimatedCameraPreset(h);
}

void wf_render(WfRenderer* h) {
    if (!h || !h->inited) return;
    auto pipeline = h->renderer.Pipeline();
    pipeline.RenderFrame(h->target);
    pipeline.Present(h->target);
}

void wf_provider_put(WfRenderer* h, const char* path, const uint8_t* data, int len) {
    if (!h || !h->provider || !path || !data || len < 0) return;
    h->provider->Put(std::string(path),
                     std::vector<uint8_t>(data, data + static_cast<std::size_t>(len)));
}

int wf_provider_count(WfRenderer* h) {
    if (!h || !h->provider) return 0;
    return static_cast<int>(h->provider->CachedFileCount());
}

// JS evicts MDX bytes post-spawn so they don't pile up.
int wf_provider_evict(WfRenderer* h, const char* path) {
    if (!h || !h->provider || !path) return 0;
    return h->provider->Evict(std::string(path)) ? 1 : 0;
}

// JS put a shader family's bundles into the provider after wf_init: load the
// programs they complete. 1 once every program is loaded.
int wf_shaders_changed(WfRenderer* h) {
    if (!h || !h->inited) return 0;
    return h->renderer.Pipeline().LoadMissingShaders() ? 1 : 0;
}

// The engine-file groups JS puts into the provider after wf_init, as bits
// (wf-prefetch.js ENGINE_GROUPS).
enum : int { kGroupDnc = 1, kGroupIbl = 2, kGroupEvents = 4, kGroupTrees = 8 };

// JS will put these groups in later: until then a missing IBL probe is left
// unbound rather than drawn as the debug cube.
void wf_engine_data_pending(WfRenderer* h, int groups) {
    if (!h || !h->inited) return;
    if (groups & kGroupIbl) h->renderer.Pipeline().SetIblProbesPending(true);
}

// JS put these groups into the provider: the engine reads them again.
void wf_engine_data_changed(WfRenderer* h, int groups) {
    if (!h || !h->inited) return;
    auto* cp = h->renderer.Scene().ActiveContentProvider();
    if (groups & kGroupDnc) h->renderer.Dnc().RetryLoad();
    if (groups & kGroupIbl) h->renderer.Pipeline().SetIblProbesPending(false);
    if ((groups & kGroupEvents) && cp) {
        whiteout::flakes::io::LoadEventDataFiles(cp, /*force=*/true);
        // Per actor, as wf_spawn_unit does: the global prefetch would fetch
        // every splat and spawn the tables name.
        h->renderer.Assets().PrefetchEventAssetsForActors();
    }
    if ((groups & kGroupTrees) && cp) {
        whiteout::flakes::io::LoadGameDataFiles(cp, /*force=*/true);
        h->renderer.Replaceables().Reread();
    }
}

// Paths the engine asked the provider for and has not been given, for the
// boot gate.
int wf_provider_miss_count(WfRenderer* h) {
    if (!h || !h->provider) return 0;
    return static_cast<int>(h->provider->MissCount());
}

const char* wf_provider_miss_get(WfRenderer* h, int i) {
    static std::string out;
    out = (h && h->provider && i >= 0) ? h->provider->MissAt(static_cast<std::size_t>(i))
                                       : std::string{};
    return out.c_str();
}

// Boot counters, process-wide: 0 shader modules created, 1 render pipelines
// created, 2 and 3 microseconds spent creating them, 4 shader-bundle bytes
// inflated, 5 render pipelines the browser is still compiling (their draws do
// nothing yet). double avoids i64 marshaling.
double wf_boot_stat(WfRenderer* /*h*/, int which) {
    const auto s = whiteout::flakes::gfx::webgpu::GetCreationStats();
    switch (which) {
        case 0: return static_cast<double>(s.shaderModules);
        case 1: return static_cast<double>(s.renderPipelines);
        case 2: return static_cast<double>(s.shaderMicros);
        case 3: return static_cast<double>(s.pipelineMicros);
        case 4: return static_cast<double>(whiteout::flakes::renderer::bls::InflatedBytesTotal());
        case 5: return static_cast<double>(s.pendingPipelines);
        default: return 0.0;
    }
}

// package.json's version at build time; wf-viewer.js refuses a core of another.
const char* wf_version() {
    return WF_PACKAGE_VERSION;
}

// Read when an entry returns 0/null. "" = no captured error.
const char* wf_last_error() {
    return wf_web::g_lastError.c_str();
}

} // extern "C"
