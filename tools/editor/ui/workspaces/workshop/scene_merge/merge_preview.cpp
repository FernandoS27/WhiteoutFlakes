#include "ui/workspaces/workshop/scene_merge/merge_preview.h"

#include "edit/drawn_file.h"
#include "edit/edit_space.h"
#include "edit/node_shapes.h"
#include "io/wem/wem_import.h"
#include "renderer/camera.h"
#include "renderer/core/mesh_overlay.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "renderer/scene_overlay.h"
#include "renderer/viewport.h"
#include "thumbnail_framing.h"

#include <whiteout/models/wem/converters.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

MergePreview::MergePreview(renderer::RenderService& service) : service_(service) {}

MergePreview::~MergePreview() {
    Clear();
}

gfx::TextureHandle MergePreview::Want(Request request, int pixels) {
    asked_ = true;
    request_ = std::move(request);
    // Rounded up to a 64 px step so a resize does not recreate the target
    // every pixel.
    const int want = std::clamp(((std::max(pixels, 64) + 63) / 64) * 64, 64, 768);
    if (target_ == 0 || res_ != want) {
        if (target_) {
            if (auto* gfx = service_.Pipeline().Gfx())
                gfx->WaitIdle();
            service_.Pipeline().DestroyTarget(target_);
        }
        fmt_ = service_.Pipeline().CompositeColorFormat();
        target_ = service_.Pipeline().CreateOffscreenTarget(want, want, fmt_);
        res_ = want;
        hasImage_ = false;
    }
    return hasImage_ ? service_.Pipeline().GetTargetColorTexture(target_) : gfx::TextureHandle::Invalid;
}

bool MergePreview::Render(f32 dt) {
    if (!asked_)
        return false;
    asked_ = false;
    if (!request_.document || request_.model >= request_.document->models.size() || !target_)
        return false;

    renderer::RenderSettings& settings = service_.Settings();
    const DebugView savedView = settings.GetDebugView();
    const DisplayFlags savedFlags = settings.GetDisplayFlags();
    DisplayFlags flags = savedFlags;
    flags.showGrid = false;
    settings.SetDisplayFlags(flags);
    settings.SetDebugView(DebugView::Off);

    const wem::Document& document = *request_.document;
    if (!scene_) {
        scene_ = service_.CreateScene();
        renderer::SceneManager& scene = service_.SceneAt(scene_);
        // The document scene's provider: every path resolves as it does for the
        // model, and the cell opens no storage of its own.
        scene.SetContentProvider(request_.provider);
        service_.SetActiveScene(scene_);
        if (wem::IsWc3(request_.profile))
            service_.EnsureWc3GameData();
    }
    renderer::SceneManager& scene = service_.SceneAt(scene_);
    service_.SetActiveScene(scene_);
    if (request_.key != builtKey_ || actor_ == 0) {
        const renderer::SceneManager& owner = service_.SceneAt(request_.documentScene);
        if (wem::IsWc3(request_.profile))
            scene.SetRenderMode(wem::IsWc3Hd(request_.profile) ? RenderMode::HD : RenderMode::SD);
        scene.SetArtTier(owner.EffectiveArtTier());
        service_.Loader().RequestClearAll();
        actor_ = 0;
        io::WemDocument staged;
        staged.document = document;
        staged.name = "merge preview";
        if (renderer::model::Actor* actor = service_.Loader().SpawnWemDocument(staged, request_.profile))
            actor_ = actor->handle;
        builtKey_ = request_.key;
        drawn_.Map(document, request_.model, request_.profile, actor_ ? scene.Actors().Find(actor_) : nullptr);
        frame_ = true;
    }
    // What is marked and played, through the preview's own drawn file.
    renderer::model::Actor* actor = actor_ ? scene.Actors().Find(actor_) : nullptr;
    std::vector<renderer::core::GeosetMark> marks;
    for (const u32 mesh : request_.meshes)
        if (mesh < drawn_.Parts().size())
            for (const u32 geoset : drawn_.Parts()[mesh])
                marks.push_back({static_cast<i32>(geoset), renderer::core::kMeshElementSelected});
    const i32 sequence = drawn_.Sequence(document, request_.model, request_.profile, request_.clip);
    renderer::Camera& camera = scene.Camera();
    if (actor) {
        service_.SetGeosetMarks(actor_, marks);
        actor->restPose = sequence < 0;
        if (sequence >= 0 && actor->animation.ActiveSequenceIndex() != sequence)
            actor->animation.SetActiveSequenceIndex(sequence);
        if (frame_) {
            tools::FrameOptions options;
            options.fit = tools::FrameFit::Turntable;
            tools::FrameCameraToModel(camera, actor, 1.0f, options);
            baseYaw_ = camera.GetYaw();
            basePitch_ = camera.GetPitch();
            baseDistance_ = camera.GetDistance();
            yaw_ = pitch_ = distance_ = 0.0f;
            frame_ = false;
        }
    }
    camera.SetYaw(baseYaw_ + yaw_);
    camera.SetPitch(std::clamp(basePitch_ + pitch_, -1.5f, 1.5f));
    camera.SetDistance(baseDistance_ * std::exp(distance_));
    tools::FitOrbitClip(camera);

    // The node, at its rest, in the selection's colour: a cross at its pivot
    // and the line up to its parent.
    renderer::SceneOverlay& overlay = scene.Overlay();
    overlay.Clear();
    const wem::NodeTree& tree = document.models[request_.model].nodes;
    if (actor && request_.node < tree.size()) {
        const Matrix44f toRender = edit::DocumentToRender(actor->worldTransform, actor->worldScale, document.space);
        const auto place = [&](u32 node) { return transform_point(tree.worldBind(node).translation, toRender); };
        const u32 ink = edit::SelectedRgba();
        const Vector4f colour{static_cast<f32>(ink & 0xFF) / 255.0f, static_cast<f32>((ink >> 8) & 0xFF) / 255.0f,
                              static_cast<f32>((ink >> 16) & 0xFF) / 255.0f, 1.0f};
        const Vector3f at = place(request_.node);
        const f32 arm = std::max(baseDistance_ * 0.03f, 0.5f);
        for (const Vector3f axis : {Vector3f{arm, 0, 0}, Vector3f{0, arm, 0}, Vector3f{0, 0, arm}})
            overlay.AddLine(at - axis, at + axis, colour, renderer::OverlayDepth::Always);
        const u32 parent = tree.nodes[request_.node].parent;
        if (parent < tree.size() && parent != request_.node)
            overlay.AddLine(place(parent), at, colour, renderer::OverlayDepth::Always);
    }

    if (fmt_ != service_.Pipeline().CompositeColorFormat()) {
        if (auto* gfx = service_.Pipeline().Gfx())
            gfx->WaitIdle();
        service_.Pipeline().DestroyTarget(target_);
        fmt_ = service_.Pipeline().CompositeColorFormat();
        target_ = service_.Pipeline().CreateOffscreenTarget(res_, res_, fmt_);
    }
    const f32 step = playing ? dt : 0.0f;
    scene.Update(step);
    service_.Ticker().Tick(scene, step);
    renderer::Viewport viewport;
    viewport.scene = scene_;
    viewport.target = target_;
    viewport.camera = &camera;
    viewport.drawImGui = false; // a cell must not redraw the host UI on itself
    service_.Pipeline().RenderViewport(viewport);
    // Submitted now: the deferred-submit backends would otherwise leave the
    // main pass sampling an empty texture.
    service_.Pipeline().Present(target_);
    hasImage_ = true;

    settings.SetDebugView(savedView);
    settings.SetDisplayFlags(savedFlags);
    return true;
}

void MergePreview::Destroy() {
    if (target_)
        service_.Pipeline().DestroyTarget(target_);
    // DestroyScene and nothing else: it is what unregisters the scene's actors
    // from the global replaceable-texture manager.
    if (scene_)
        service_.DestroyScene(scene_);
    target_ = 0;
    scene_ = 0;
    actor_ = 0;
    builtKey_ = 0;
    hasImage_ = false;
}

void MergePreview::Clear() {
    if (!target_ && !scene_)
        return;
    if (auto* gfx = service_.Pipeline().Gfx())
        gfx->WaitIdle();
    Destroy();
}

void MergePreview::Orbit(f32 dx, f32 dy) {
    yaw_ -= dx * 0.01f;
    pitch_ += dy * 0.01f;
}

void MergePreview::Zoom(f32 wheel) {
    distance_ = std::clamp(distance_ - wheel * 0.1f, -2.0f, 2.0f);
}

void MergePreview::Reframe() {
    frame_ = true;
}

} // namespace whiteout::flakes
