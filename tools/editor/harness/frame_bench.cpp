#include "harness/frame_bench.h"

#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "documents/document_loader.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "io/file_content_provider.h"
#include "io/load_task.h"
#include "session/storage_session.h"
#include "renderer/effects/splat_service.h"
#include "renderer/model/actor_manager.h"
#include "renderer/particle/particle_service.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/scene_manager.h"

#include "gfx/gfx.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>

namespace whiteout::flakes {

namespace {

constexpr f32 kStep = 1.0f / 60.0f;
constexpr i32 kWindow = 30;
constexpr i32 kQuietFrames = 30;
constexpr auto kSettleTimeout = std::chrono::seconds(180);

using Clock = std::chrono::steady_clock;

f64 Ms(Clock::duration d) {
    return std::chrono::duration<f64, std::milli>(d).count();
}

i32 FindClip(const std::vector<std::string>& names, const std::string& wanted) {
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };
    for (usize i = 0; i < names.size(); ++i)
        if (lower(names[i]) == lower(wanted))
            return (i32)i;
    i32 index = -1;
    const auto [end, ec] = std::from_chars(wanted.data(), wanted.data() + wanted.size(), index);
    if (ec == std::errc{} && end == wanted.data() + wanted.size() && index >= 0 && index < (i32)names.size())
        return index;
    return -1;
}

struct Window {
    f64 tickSum = 0, tickMax = 0, gpuSum = 0, gpuMax = 0;
    i32 frames = 0;
};

bool Settle(ViewerApp& app) {
    auto& service = app.Service();
    const auto deadline = Clock::now() + kSettleTimeout;
    u64 lastActivity = ~0ull;
    i32 quiet = 0;
    while (quiet < kQuietFrames && Clock::now() < deadline) {
        app.Tick(0.0f);
        const u64 activity = service.AssetActivityCounter();
        const bool busy = app.Tasks().Busy() || app.Explorer().Loading();
        quiet = (activity == lastActivity && !busy) ? quiet + 1 : 0;
        lastActivity = activity;
    }
    return quiet >= kQuietFrames;
}

} // namespace

i32 RunFrameBench(ViewerApp& app, const FrameBenchOptions& options) {
    auto& service = app.Service();
    auto* dev = service.Pipeline().Gfx();

    if (options.explorerFirst) {
        // The panel restores its ini folder and loads its thumbnails before
        // the document opens, as a browse-then-double-click session does.
        app.Explorer().SetOpen(true);
        if (!Settle(app)) {
            std::fprintf(stderr, "[bench] explorer never settled\n");
            return 3;
        }
    }

    if (!options.storagePath.empty()) {
        // What StorageExplorer::SettleOn arms on the panel's provider.
        auto provider = std::make_shared<io::FileContentProvider>();
        provider->SetGame(ProductId::Wc3);
        provider->SetInstallPath(app.Session().Provider().GamePath(ProductId::Wc3));
        provider->SetArtTier(Wc3ArtTier::Reforged);
        if (!app.Loader().OpenStorageDocument(options.storagePath, false, provider)) {
            std::fprintf(stderr, "[bench] storage open failed for %s\n", options.storagePath.c_str());
            return 2;
        }
    }

    if (!Settle(app)) {
        std::fprintf(stderr, "[bench] never settled\n");
        return 3;
    }

    // The tick leaves the default scene published; the playback calls below
    // resolve the focus actor through the document's.
    service.SetActiveScene(app.Documents().ActiveScene());
    if (app.Playback().SequenceNames().empty()) {
        // A model without sequences (a WMO) is timed as it stands.
        std::printf("[bench] no sequences, %d frame(s) at %.4f s\n", options.frames, kStep);
    } else {
        const i32 clip = FindClip(app.Playback().SequenceNames(), options.clip);
        if (clip < 0) {
            std::fprintf(stderr, "[bench] no clip '%s'\n", options.clip.c_str());
            return 2;
        }
        app.Playback().SetPaused(false);
        app.Playback().SelectSequence(clip);
        std::printf("[bench] clip [%d] %s, %d frame(s) at %.4f s\n", clip,
                    app.Playback().SequenceNames()[clip].c_str(), options.frames, kStep);
    }

    Window window, total;
    for (i32 f = 0; f < options.frames && !app.ShouldClose(); ++f) {
        const auto t0 = Clock::now();
        service.Scene().Update(kStep);
        app.Tick(kStep);
        const auto t1 = Clock::now();
        if (dev)
            dev->WaitIdle();
        const auto t2 = Clock::now();

        const f64 tick = Ms(t1 - t0);
        const f64 gpu = Ms(t2 - t1);
        for (Window* w : {&window, &total}) {
            w->tickSum += tick;
            w->tickMax = std::max(w->tickMax, tick);
            w->gpuSum += gpu;
            w->gpuMax = std::max(w->gpuMax, gpu);
            ++w->frames;
        }
        if (window.frames == kWindow || f + 1 == options.frames) {
            // The counts are the document's scene, not whichever one the tick left published.
            service.SetActiveScene(app.Documents().ActiveScene());
            std::printf("[bench] frames %4d-%4d t=%6.2fs tick avg %6.2f max %6.2f | gpu avg %6.2f max %6.2f | "
                        "actors %zu particles %d splats %d\n",
                        f + 1 - window.frames, f, (f + 1) * kStep, window.tickSum / window.frames,
                        window.tickMax, window.gpuSum / window.frames, window.gpuMax,
                        service.Scene().Actors().All().size(), service.Particles().TotalParticleCount(),
                        service.Splats().Count());
            window = {};
        }
    }
    std::printf("[bench] total tick avg %.2f max %.2f | gpu avg %.2f max %.2f ms\n",
                total.tickSum / std::max(1, total.frames), total.tickMax,
                total.gpuSum / std::max(1, total.frames), total.gpuMax);
    return 0;
}

} // namespace whiteout::flakes
