#include "harness/ui_shot.h"

#include "io/load_task.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "app/viewer_app.h"
#include "ui/viewer_ui.h"
#include "whiteout/flakes/util/path_utf8.h"

#include "gfx/gfx.h"

#include <whiteout/textures/png/writer.h>
#include <whiteout/textures/texture.h>

#include <imgui.h>

#include <cfloat>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace whiteout::flakes {

namespace {

// Consecutive frames with no asset activity and no running task before the
// capture. ImGui's auto-resizing popups need a few frames of their own too.
constexpr i32 kQuietFrames = 30;
constexpr auto kSettleTimeout = std::chrono::seconds(180);

} // namespace

i32 RunUiShot(ViewerApp& app, const UiShotOptions& options) {
    // A saved layout in the working directory would move every window.
    ImGui::GetIO().IniFilename = nullptr;

    if (!app.Ui().OpenPanelForShot(options.panel)) {
        std::fprintf(stderr, "[uishot] panel '%s' is unknown or not available for this model\n",
                     options.panel.c_str());
        return 2;
    }
    // The UI is what is being captured. The document still drives every panel;
    // only its pixels are left out — a cloth solver keeps stepping while paused,
    // and those pixels are not what the shot is for.
    //
    // The Nodes workspace is the exception, and deliberately: its whole claim is
    // that the markers land ON the model, and it pins the actor at its rest pose
    // with the cloth solver off (EDIT_MODE_DESIGN.md §5), so the scene under it
    // is as deterministic as the chrome over it.
    const bool editWorkspace = options.panel.rfind("edit-", 0) == 0;
    app.Playback().SetPaused(true);
    app.SetSceneHiddenForCapture(!editWorkspace);

    // The pointer, posted as an ImGui event before every frame that is about
    // to be built. Every frame rather than once: the backend owns `MousePos`
    // at `NewFrame` and adds nothing of its own only because the window is
    // never focused, which is a fact about the harness and not a promise.
    //
    // It has to be in place well before the capture, because a hover takes two
    // frames to appear: one picks what is under the pointer, the next draws
    // the ring and the plate for it.
    //
    // No pointer asked for is posted TOO, off the edge of the world. The
    // window still sits under wherever the operator's mouse happens to be, and
    // ImGui takes that as a real position — so a shot that said nothing about
    // the pointer was hovering whatever the last human hand left it over. That
    // is a capture that cannot be compared with itself.
    const auto placePointer = [&] {
        const ImVec2 at = options.pointer ? ImVec2(options.pointer->x, options.pointer->y)
                                          : ImVec2(-FLT_MAX, -FLT_MAX);
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    };

    auto& service = app.Service();
    auto& pipeline = service.Pipeline();
    const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
    u64 lastActivity = ~0ull;
    i32 quiet = 0;
    i32 frames = 0;
    while (quiet < kQuietFrames && std::chrono::steady_clock::now() < deadline) {
        placePointer();
        app.Tick(0.0f);
        const u64 activity = service.AssetActivityCounter();
        quiet = (activity == lastActivity && !app.Tasks().Busy()) ? quiet + 1 : 0;
        lastActivity = activity;
        ++frames;
    }
    if (quiet < kQuietFrames) {
        std::fprintf(stderr, "[uishot] never settled after %d frame(s)\n", frames);
        return 3;
    }

    // Whatever this panel has to do to a model that is already on the GPU
    // (ViewerUI::EditAfterSettleForShot), and then a few frames for it to take.
    if (app.Ui().EditAfterSettleForShot(options.panel)) {
        for (i32 i = 0; i < kQuietFrames; ++i) {
            placePointer();
            app.Tick(0.0f);
        }
    }

    pipeline.EnableFrameCapture(true);
    placePointer();
    app.Tick(0.0f);
    if (auto* dev = pipeline.Gfx())
        dev->WaitIdle();
    std::vector<u8> rgba;
    i32 w = 0;
    i32 h = 0;
    // Download before disabling: turning capture off frees the ring.
    const i32 slot = pipeline.LastCapturedSlot();
    const bool captured = slot >= 0 && pipeline.DownloadCaptureSlot(slot, rgba, w, h);
    pipeline.EnableFrameCapture(false);
    if (!captured || w <= 0 || h <= 0 ||
        rgba.size() < static_cast<usize>(w) * static_cast<usize>(h) * 4u) {
        std::fprintf(stderr, "[uishot] frame capture failed\n");
        return 3;
    }

    namespace tx = whiteout::textures;
    auto image =
        tx::Texture::create2D(tx::PixelFormat::RGBA8, static_cast<u32>(w), static_cast<u32>(h), 1);
    auto pixels = image.mipData(0);
    std::memcpy(pixels.data(), rgba.data(), pixels.size());
    // The capture's alpha is the scene target's, not coverage.
    for (usize a = 3; a < pixels.size(); a += 4)
        pixels[a] = 0xFF;
    tx::png::Writer writer;
    const std::vector<u8> png = writer.write(image);
    std::error_code ec;
    if (!options.out.parent_path().empty())
        std::filesystem::create_directories(options.out.parent_path(), ec);
    std::ofstream file(options.out, std::ios::binary);
    if (png.empty() || !file ||
        !file.write(reinterpret_cast<const char*>(png.data()),
                    static_cast<std::streamsize>(png.size()))) {
        std::fprintf(stderr, "[uishot] cannot write %s\n", io::PathToUtf8(options.out).c_str());
        return 3;
    }
    std::printf("[uishot] %s: %dx%d after %d frame(s) -> %s\n", options.panel.c_str(), w, h,
                frames, io::PathToUtf8(options.out).c_str());
    return 0;
}

} // namespace whiteout::flakes
