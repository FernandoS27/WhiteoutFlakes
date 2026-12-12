#include "ui/services/material_preview_pool.h"

#include "io/wem/wem_import.h"
#include "renderer/camera.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "renderer/viewport.h"

#include "whiteout/flakes/content_provider.h"

#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace whiteout::flakes {

namespace wem = ::whiteout::models::wem;

namespace {

/// §9.6's budget for a rebuild that is catching up to an edit. A start, not a
/// measurement: past it, the preview follows on release instead (§9.6).
constexpr f32 kRebuildBudgetMs = 8.0f;
/// The large preview's camera distance, for a sample of kPreviewRadius at the
/// default field of view.
constexpr f32 kPreviewDistance = 230.0f;
/// Cells kept: the large one and a screenful of row stills per document.
constexpr usize kCellCap = 48;
/// A target's longest side: the preview's own window may be made as large as
/// the screen.
constexpr int kLargestTarget = 2048;

void Append(std::vector<u8>& key, const void* data, usize size) {
    const auto* bytes = static_cast<const u8*>(data);
    key.insert(key.end(), bytes, bytes + size);
}

} // namespace

struct MaterialPreviewPool::Cell {
    renderer::SceneId documentScene = 0;
    bool large = false;
    u32 slot = 0;

    renderer::SceneId scene = 0;
    RenderTargetId target = 0;
    int width = 0;
    int height = 0;
    gfx::Format fmt = gfx::Format::Unknown;

    /// What the spawn was built from, compared by value (§9.6): the material,
    /// the textures it can name, the options. Anything else — a node, another
    /// material — leaves it alone.
    std::vector<u8> key;
    /// Built in the UI frame, where the document is known to be alive, and
    /// spawned after it.
    std::optional<wem::Document> pending;
    Request request;
    u32 actor = 0;
    bool asked = false;
    bool dirty = true; ///< A still that has not been rendered since it changed.
    bool hasImage = false;
    u64 lastAsked = 0;
};

MaterialPreviewPool::MaterialPreviewPool(renderer::RenderService& service) : service_(service) {}

MaterialPreviewPool::~MaterialPreviewPool() {
    Clear();
}

void MaterialPreviewPool::BeginFrame(u64 frame) {
    frame_ = frame;
    for (auto& cell : cells_)
        cell->asked = false;
}

MaterialPreviewPool::Cell* MaterialPreviewPool::Find(renderer::SceneId documentScene, bool large,
                                                     u32 slot) {
    for (auto& cell : cells_)
        if (cell->documentScene == documentScene && cell->large == large && (large || cell->slot == slot))
            return cell.get();
    return nullptr;
}

MaterialPreviewPool::Cell& MaterialPreviewPool::Acquire(const Request& request, bool large, int width,
                                                        int height) {
    Cell* cell = Find(request.documentScene, large, request.slot);
    if (!cell) {
        if (cells_.size() >= kCellCap) {
            // Recycle the still asked for least recently; never the large one.
            auto oldest = std::min_element(cells_.begin(), cells_.end(), [](const auto& a, const auto& b) {
                return (a->large ? ~0ull : a->lastAsked) < (b->large ? ~0ull : b->lastAsked);
            });
            if (auto* gfx = service_.Pipeline().Gfx())
                gfx->WaitIdle();
            Destroy(**oldest);
            cells_.erase(oldest);
        }
        cells_.push_back(std::make_unique<Cell>());
        cell = cells_.back().get();
        cell->documentScene = request.documentScene;
        cell->large = large;
    }
    cell->asked = true;
    cell->lastAsked = frame_;
    cell->slot = request.slot;

    // The key: the material and the textures by value, and the options.
    std::vector<u8> key;
    if (request.document && request.model < request.document->models.size()) {
        if (const wem::Material* material =
                wem::Resolve(request.document->models[request.model], request.slot, request.profile))
            key = wem::ReflectBytes(*material);
        const std::vector<u8> textures = wem::ReflectBytes(request.document->textures);
        key.insert(key.end(), textures.begin(), textures.end());
        // A channel on the slot, or a clip, is part of what an animated
        // preview shows.
        if (request.options.animate) {
            const std::vector<u8> channels = wem::ReflectBytes(request.document->models[request.model].animChannels);
            key.insert(key.end(), channels.begin(), channels.end());
        }
    }
    Append(key, &request.profile, sizeof(request.profile));
    Append(key, &request.slot, sizeof(request.slot));
    Append(key, &request.options.shape, sizeof(request.options.shape));
    Append(key, &request.options.backdrop, sizeof(request.options.backdrop));
    Append(key, &request.options.tiling, sizeof(request.options.tiling));
    Append(key, &request.options.animate, sizeof(request.options.animate));

    // Held in release-only mode, the large preview waits for the release.
    const bool waiting = large && releaseOnly_ && gestureHeld_;
    if (key != cell->key && !waiting && request.document) {
        cell->key = std::move(key);
        cell->pending = edit::BuildMaterialPreviewDocument(*request.document, request.model,
                                                           request.profile, request.slot,
                                                           request.options);
        cell->dirty = true;
    }
    // The rest follows without a rebuild: they are the actor's and the render's.
    cell->request.teamColor = request.teamColor;
    cell->request.sequence = request.sequence;
    cell->request.options.view = request.options.view;
    cell->request.options.animate = request.options.animate;
    if (cell->pending) {
        cell->request = request;
        cell->request.document = nullptr; // never read after the frame
    }
    EnsureTarget(*cell, width, height);
    return *cell;
}

gfx::TextureHandle MaterialPreviewPool::Large(const Request& request, int pixels) {
    Cell& cell = Acquire(request, true, pixels, pixels);
    return cell.hasImage ? service_.Pipeline().GetTargetColorTexture(cell.target)
                         : gfx::TextureHandle::Invalid;
}

MaterialPreviewPool::Framed MaterialPreviewPool::LargeBox(const Request& request, int width, int height) {
    Cell& cell = Acquire(request, true, width, height);
    Framed framed;
    if (!cell.hasImage)
        return framed;
    framed.texture = service_.Pipeline().GetTargetColorTexture(cell.target);
    framed.u = 0.5f * (1.0f - static_cast<f32>(std::min(width, cell.width)) / static_cast<f32>(cell.width));
    framed.v = 0.5f * (1.0f - static_cast<f32>(std::min(height, cell.height)) / static_cast<f32>(cell.height));
    return framed;
}

gfx::TextureHandle MaterialPreviewPool::Thumbnail(const Request& request, int pixels) {
    Cell& cell = Acquire(request, false, pixels, pixels);
    return cell.hasImage ? service_.Pipeline().GetTargetColorTexture(cell.target)
                         : gfx::TextureHandle::Invalid;
}

void MaterialPreviewPool::EnsureTarget(Cell& cell, int width, int height) {
    // Rounded up to a 64 px step so a resize does not recreate the target
    // every pixel.
    const auto step = [](int pixels) { return std::clamp(((std::max(pixels, 64) + 63) / 64) * 64, 64, kLargestTarget); };
    const int w = step(width);
    const int h = step(height);
    if (cell.target != 0 && cell.width == w && cell.height == h)
        return;
    if (cell.target) {
        if (auto* gfx = service_.Pipeline().Gfx())
            gfx->WaitIdle();
        service_.Pipeline().DestroyTarget(cell.target);
    }
    cell.fmt = service_.Pipeline().CompositeColorFormat();
    cell.target = service_.Pipeline().CreateOffscreenTarget(w, h, cell.fmt);
    cell.width = w;
    cell.height = h;
    cell.dirty = true;
    cell.hasImage = false;
}

void MaterialPreviewPool::SetupScene(Cell& cell, const Request& request) {
    cell.scene = service_.CreateScene();
    renderer::SceneManager& scene = service_.SceneAt(cell.scene);
    // The document scene's provider, so every path resolves as it does for the
    // model — and so a cell never builds a provider of its own, which would
    // open storage and IO threads per cell (§9.4).
    scene.SetContentProvider(request.provider);
    // The Warcraft III rig and probes are realised by nothing but a spawn or
    // this; per scene, because the rig is. A StarCraft preview loads none.
    service_.SetActiveScene(cell.scene);
    if (wem::IsWc3(request.profile))
        service_.EnsureWc3GameData();
}

void MaterialPreviewPool::PlaceCamera(Cell& cell) {
    renderer::Camera& camera = service_.SceneAt(cell.scene).Camera();
    camera.SetOrbitalMode();
    camera.SetTarget(Vector3f{0, 0, 0});
    const bool orbit = cell.large;
    camera.SetYaw(renderer::Camera::kDefaultYaw + edit::kPreviewYawOffset + (orbit ? yaw_ : 0.0f));
    camera.SetPitch(edit::kPreviewPitch + (orbit ? pitch_ : 0.0f));
    camera.SetDistance(kPreviewDistance * (orbit ? std::exp(distance_) : 1.0f));
    camera.SetFovDiagonal(renderer::Camera::kDefaultFovDiagonal);
    // A target that is not square keeps its short side at a square's field of
    // view, so the sample is as large in it as in the square pane.
    if (cell.width != cell.height && cell.height > 0) {
        const f32 aspect = static_cast<f32>(cell.width) / static_cast<f32>(cell.height);
        const f32 side = camera.VerticalFovAt(1.0f);
        camera.SetFovVertical(aspect >= 1.0f ? side : 2.0f * std::atan(std::tan(0.5f * side) / aspect));
    }
    camera.SetClip(renderer::Camera::kDefaultNearZ, renderer::Camera::kDefaultFarZ);
}

void MaterialPreviewPool::Rebuild(Cell& cell) {
    const auto started = std::chrono::steady_clock::now();
    const bool catchingUp = cell.actor != 0;
    const Request& request = cell.request;
    if (!cell.scene)
        SetupScene(cell, request);
    renderer::SceneManager& scene = service_.SceneAt(cell.scene);
    // The render mode is settled here, by the host: the viewer runs with
    // FollowModelRenderMode off, so the loader's own true-up never runs
    // (reference: WC3 art tiers). Art tier and SD-HDR are the document scene's.
    const renderer::SceneManager& document = service_.SceneAt(request.documentScene);
    const bool hd = wem::IsWc3Hd(request.profile);
    scene.SetRenderMode(hd ? RenderMode::HD : RenderMode::SD);
    scene.SetArtTier(document.EffectiveArtTier());
    if (const std::optional<bool> sdHdr = document.SceneHdrInSdOverride())
        scene.SetSceneHdrInSdOverride(*sdHdr);

    service_.SetActiveScene(cell.scene);
    service_.Loader().RequestClearAll();
    cell.actor = 0;
    if (cell.pending) {
        io::WemDocument staged;
        staged.document = std::move(*cell.pending);
        staged.name = "material preview";
        cell.pending.reset();
        if (renderer::model::Actor* actor = service_.Loader().SpawnWemDocument(staged, request.profile))
            cell.actor = actor->handle;
    }
    PlaceCamera(cell);
    cell.dirty = true;

    const f32 ms = std::chrono::duration_cast<std::chrono::duration<f32, std::milli>>(
                       std::chrono::steady_clock::now() - started)
                       .count();
    if (cell.large && catchingUp) {
        lastRebuildMs_ = ms;
        if (ms > kRebuildBudgetMs && !releaseOnly_) {
            releaseOnly_ = true;
            std::fprintf(stderr,
                         "[materials] preview rebuild took %.1f ms, past the %.0f ms budget - it "
                         "follows on release from now on\n",
                         static_cast<double>(ms), static_cast<double>(kRebuildBudgetMs));
        }
    }
}

bool MaterialPreviewPool::Render(f32 dt) {
    bool any = false;
    for (const auto& cell : cells_)
        any |= cell->asked;
    if (!any)
        return false;

    // The guard (§9.4): the debug view, the display flags and the background
    // are global, so they are set for the cells and put back for the main view.
    renderer::RenderSettings& settings = service_.Settings();
    const DebugView savedView = settings.GetDebugView();
    const DisplayFlags savedFlags = settings.GetDisplayFlags();
    const u32 savedBackground = settings.BackgroundColorRaw();
    DisplayFlags flags = savedFlags;
    flags.showGrid = false;
    settings.SetDisplayFlags(flags);

    bool touched = false;
    for (auto& owned : cells_) {
        Cell& cell = *owned;
        if (!cell.asked)
            continue;
        if (cell.pending) {
            Rebuild(cell);
            touched = true;
        }
        if (!cell.actor || !cell.target)
            continue;
        // A still is rendered once per change and drawn from its target after.
        if (!cell.large && !cell.dirty)
            continue;

        const edit::MaterialPreviewOptions& options = cell.request.options;
        switch (options.backdrop) {
        case edit::PreviewBackdrop::Black:
            settings.SetBackgroundColor(0, 0, 0);
            break;
        case edit::PreviewBackdrop::White:
            settings.SetBackgroundColor(255, 255, 255);
            break;
        default:
            settings.SetBackgroundColor(static_cast<u8>(savedBackground & 0xFF),
                                        static_cast<u8>((savedBackground >> 8) & 0xFF),
                                        static_cast<u8>((savedBackground >> 16) & 0xFF));
            break;
        }
        settings.SetDebugView(cell.large ? options.view : DebugView::Off);

        service_.SetActiveScene(cell.scene);
        renderer::SceneManager& scene = service_.SceneAt(cell.scene);
        if (renderer::model::Actor* actor = scene.Actors().Find(cell.actor)) {
            actor->SetTeamColor(static_cast<u8>(cell.request.teamColor & 0xFF),
                                static_cast<u8>((cell.request.teamColor >> 8) & 0xFF),
                                static_cast<u8>((cell.request.teamColor >> 16) & 0xFF));
            // Animate off pins the sample at rest with its clock stopped: it
            // shows the static values the form edits (§9.5).
            const bool animate = cell.large && options.animate;
            actor->restPose = !animate;
            if (animate && actor->animation.ActiveSequenceIndex() != cell.request.sequence)
                actor->animation.SetActiveSequenceIndex(cell.request.sequence);
        }
        if (cell.large)
            PlaceCamera(cell);
        // The composite format follows the frame the cell draws, which its
        // mode just settled.
        if (cell.fmt != service_.Pipeline().CompositeColorFormat()) {
            const int width = cell.width;
            const int height = cell.height;
            cell.width = cell.height = 0;
            EnsureTarget(cell, width, height);
        }
        const f32 step = cell.large && options.animate ? dt : 0.0f;
        scene.Update(step);
        service_.Ticker().Tick(scene, step);

        renderer::Viewport viewport;
        viewport.scene = cell.scene;
        viewport.target = cell.target;
        viewport.camera = &scene.Camera();
        viewport.drawImGui = false; // a cell must not redraw the host UI on itself
        service_.Pipeline().RenderViewport(viewport);
        // Submitted now: the deferred-submit backends would otherwise leave the
        // main pass sampling an empty texture.
        service_.Pipeline().Present(cell.target);
        cell.dirty = false;
        cell.hasImage = true;
        touched = true;
    }

    settings.SetDebugView(savedView);
    settings.SetDisplayFlags(savedFlags);
    settings.SetBackgroundColor(static_cast<u8>(savedBackground & 0xFF),
                                static_cast<u8>((savedBackground >> 8) & 0xFF),
                                static_cast<u8>((savedBackground >> 16) & 0xFF));
    return touched;
}

void MaterialPreviewPool::Destroy(Cell& cell) {
    if (cell.target)
        service_.Pipeline().DestroyTarget(cell.target);
    // DestroyScene and nothing else: it is what unregisters the scene's actors
    // from the global replaceable-texture manager.
    if (cell.scene)
        service_.DestroyScene(cell.scene);
    cell.target = 0;
    cell.scene = 0;
    cell.actor = 0;
}

void MaterialPreviewPool::DropDocument(renderer::SceneId documentScene) {
    std::vector<renderer::SceneId> live;
    for (const auto& cell : cells_)
        if (cell->documentScene != documentScene &&
            std::find(live.begin(), live.end(), cell->documentScene) == live.end())
            live.push_back(cell->documentScene);
    KeepOnly(live);
}

void MaterialPreviewPool::KeepOnly(const std::vector<renderer::SceneId>& live) {
    bool waited = false;
    for (auto it = cells_.begin(); it != cells_.end();) {
        if (std::find(live.begin(), live.end(), (*it)->documentScene) != live.end()) {
            ++it;
            continue;
        }
        if (!waited) {
            if (auto* gfx = service_.Pipeline().Gfx())
                gfx->WaitIdle();
            waited = true;
        }
        Destroy(**it);
        it = cells_.erase(it);
    }
}

void MaterialPreviewPool::Clear() {
    if (cells_.empty())
        return;
    if (auto* gfx = service_.Pipeline().Gfx())
        gfx->WaitIdle();
    for (auto& cell : cells_)
        Destroy(*cell);
    cells_.clear();
}

void MaterialPreviewPool::Orbit(f32 dx, f32 dy) {
    yaw_ -= dx * 0.01f;
    pitch_ = std::clamp(pitch_ + dy * 0.01f, -1.4f - edit::kPreviewPitch, 1.4f - edit::kPreviewPitch);
}

void MaterialPreviewPool::Zoom(f32 wheel) {
    distance_ = std::clamp(distance_ - wheel * 0.1f, -1.0f, 1.5f);
}

void MaterialPreviewPool::ResetCamera() {
    yaw_ = pitch_ = distance_ = 0.0f;
}

} // namespace whiteout::flakes
