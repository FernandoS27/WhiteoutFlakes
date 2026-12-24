#include "capture/capture_controller.h"

#include "app/platform_window.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "localization.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "ui/ui_metrics.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace whiteout::flakes {

CaptureController::CaptureController(renderer::RenderService& service, PlatformWindow& window,
                                     DocumentManager& documents, PlaybackController& playback)
    : service_(service), window_(window), documents_(documents), playback_(playback) {}

void CaptureController::Request(ExportRecipe recipe) {
    pendingRecipe_ = std::move(recipe);
    pending_ = true;
}

bool CaptureController::RunPending() {
    if (!pending_)
        return false;
    pending_ = false;
    Run(pendingRecipe_);
    return true;
}

bool CaptureController::ConsumeFinished() {
    const bool was = finished_;
    finished_ = false;
    return was;
}

bool CaptureController::Scrub(const ExportRecipe& recipe, i32 frameIndex, bool applyCamera) {
    return PreviewExportFrame(recipe, MakeHost(), frameIndex, applyCamera);
}

// Everything the runner needs that belongs to the viewer, handed over as data
// and callbacks rather than the runner reaching back in.
ExportHost CaptureController::MakeHost() {
    const DocumentState& state = documents_.ActiveState();
    ExportHost host;
    host.service = &service_;
    host.scene = documents_.ActiveScene();
    host.target = window_.Target();
    host.hero = playback_.FocusActor();
    host.edgedFaces = edgedFaces_;
    host.vertexDots = vertexDots_;
    host.sequenceNames = state.sequenceNames;
    host.modelPath = state.modelPath;
    // An animated camera preset keeps tracking the sequence for every captured
    // frame, as normal playback does.
    host.applyCameraPreset = [this] { playback_.UpdateCameraPresetAnimator(); };
    host.activateCameraPreset = [this](i32 idx) { playback_.ActivateCameraPreset(idx); };
    host.currentCameraPreset = [this] { return playback_.ActiveCameraPreset().value_or(-1); };
    // The ImGui draw data RenderFrame composites: the live overlay when asked
    // for, otherwise an empty frame.
    host.buildUiFrame = [this] {
        window_.BeginImGuiFrame();
        if (buildUiFrame_)
            buildUiFrame_();
        ImGui::Render();
    };
    host.buildEmptyFrame = [this] {
        window_.BeginImGuiFrame();
        ImGui::Render();
    };
    host.reassertAnimTracks = [this] { playback_.ReassertTracks(); };
    if (window_.Visible())
        host.buildProgressFrame = [this](i32 frame, i32 total, bool cover) { BuildProgress(frame, total, cover); };
    host.onProgress = [this](i32 frame, i32 total) {
        if (!window_.Handle())
            return;
        char title[128];
        std::snprintf(title, sizeof(title), "%s - exporting %d/%d (%d%%)", ui::kWindowTitle, frame, total,
                      total > 0 ? (frame * 100) / total : 0);
        window_.SetTitle(title);
    };
    host.pollCancel = [this] { return window_.PollEscape() || cancel_; };
    return host;
}

void CaptureController::BuildProgress(i32 frame, i32 total, bool cover) {
    window_.BeginImGuiFrame();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 end(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    if (cover)
        ImGui::GetBackgroundDrawList()->AddRectFilled(vp->Pos, end, ImGui::GetColorU32(ImGuiCol_WindowBg));
    // Its size and place are the same on every frame, so nothing moves but the bar.
    const f32 width = std::min(f32{ui::Dp(420.0f)}, vp->WorkSize.x);
    ImGui::SetNextWindowPos(ImVec2(vp->GetCenter().x, end.y - ui::Dp(32.0f)), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin((std::string(i18n::tr("dialog.export.title")) + "###exporting").c_str(), nullptr, kFlags)) {
        const f32 share = total > 0 ? static_cast<f32>(frame) / static_cast<f32>(total) : 0.0f;
        ImGui::ProgressBar(share, ImVec2(-1.0f, 0.0f), i18n::Formatted("dialog.export.running", frame, total).c_str());
        if (ImGui::Button(i18n::tr("app.cancel")))
            cancel_ = true;
    }
    ImGui::End();
    ImGui::Render();
    // An export at a size of its own draws into a picture that size, shown
    // stretched over the window; the clip boxes have to follow.
    const renderer::RenderPipeline& pipeline = service_.Pipeline();
    if (vp->Size.x > 0.0f && vp->Size.y > 0.0f)
        ImGui::GetDrawData()->FramebufferScale = ImVec2(static_cast<f32>(pipeline.Width()) / vp->Size.x,
                                                        static_cast<f32>(pipeline.Height()) / vp->Size.y);
}

void CaptureController::Run(const ExportRecipe& recipe) {
    const ExportHost host = MakeHost();
    if (!host.hero) {
        lastReport_ = {};
        lastReport_.error = "no animated model loaded";
        finished_ = true;
        std::fprintf(stderr, "[viewer] Export: no animated model loaded\n");
        return;
    }

    running_ = true;
    cancel_ = false;
    lastReport_ = RunExport(recipe, host);
    running_ = false;
    finished_ = true;
    const ExportReport& r = lastReport_;

    window_.SetTitle(ui::kWindowTitle);

    if (r.ok) {
        std::fprintf(stderr, "[viewer] Exported %d frame(s) in %.1fs (%s) to %s\n", r.framesCaptured, r.elapsedSec,
                     r.files.empty() ? "" : io::PathToUtf8(r.files.front().filename()).c_str(),
                     io::PathToUtf8(r.folder).c_str());
    } else if (r.cancelled) {
        std::fprintf(stderr, "[viewer] Export cancelled after %d frame(s)\n", r.framesCaptured);
    } else {
        std::fprintf(stderr, "[viewer] Export failed: %s\n", r.error.empty() ? "unknown error" : r.error.c_str());
    }
}

} // namespace whiteout::flakes
