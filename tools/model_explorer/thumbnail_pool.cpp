#include "thumbnail_pool.h"
#include "string_util.h"
#include "texture_thumbnail_cache.h"

#include "io/storage/storage_paths.h"
#include "renderer/model/corn_effect_source.h"
#include "thumbnail_framing.h"

#include "renderer/camera.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/model/model_loader.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_settings.h"
#include "renderer/scene_manager.h"
#include "renderer/viewport.h"

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/util/path_utf8.h"
#if WDX_ENABLE_D4
#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_player.h"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>

namespace whiteout::flakes::tools {

using renderer::Camera;
using renderer::SceneId;

ThumbnailPool::ThumbnailPool(renderer::RenderService& svc,
                             std::shared_ptr<io::IContentProvider> provider, int cap,
                             int resolution)
    : svc_(svc), provider_(std::move(provider)), cap_(cap), res_(resolution) {}

ThumbnailPool::~ThumbnailPool() {
    Clear();
}

void ThumbnailPool::BeginFrame(std::uint64_t) {
    for (auto& c : cells_)
        c->visible = false;
}

void ThumbnailPool::SetCap(int cap) {
    cap = (std::max)(1, cap);
    if (cap == cap_)
        return;
    cap_ = cap;
    if (static_cast<int>(cells_.size()) <= cap_)
        return;
    // Most-recently-visible first, so what survives the trim is what the user
    // was just looking at. The cells themselves don't move, only the owning
    // pointers, so byKey_ stays valid.
    std::sort(cells_.begin(), cells_.end(),
              [](const auto& a, const auto& b) { return a->lastVisibleFrame > b->lastVisibleFrame; });
    if (auto* gfx = svc_.Pipeline().Gfx())
        gfx->WaitIdle();
    for (std::size_t i = static_cast<std::size_t>(cap_); i < cells_.size(); ++i) {
        byKey_.erase(cells_[i]->key);
        DestroyCell(*cells_[i]);
    }
    cells_.resize(static_cast<std::size_t>(cap_));
}

void ThumbnailPool::SetupScene(SceneId scene, const std::shared_ptr<io::IContentProvider>& from) {
    auto& sm = svc_.SceneAt(scene);
    // The cell scenes of one build read files through one shared provider.
    sm.SetContentProvider(from ? from : provider_);
    // Cell render state is the SCENE's, set once here — no global flipping
    // per rendered cell, and no save/restore in the host. SD-HDR is pinned on
    // so SD additive / team-color geosets (water foam, banners, propeller
    // blur) accumulate in float and roll off through the tonemap instead of
    // clipping to opaque white, while keeping authentic SD shading. The mode
    // starts at the host's browse arm (which overlay the first read resolves
    // through); the loader trues it up from the parsed model.
    sm.SetSceneHdrInSdOverride(true);
    sm.SetRenderMode(defaultCellMode_);
    // Stand the lighting up now rather than letting a model load do it.
    // EnsureWc3GameData is what realises the day/night rig (per scene) and the
    // IBL probes, and its only other caller is the Warcraft III model spawn —
    // so a cell drew with the fixed studio fallback until its own model
    // finished loading, and an effect cell, which spawns through
    // SpawnUnitFromSource and never reaches that call, never got a rig at all.
    // Per scene, because the rig is: this is where a cell scene is made.
    //
    // Only for Warcraft III content. It is that game's rig, that game's
    // probes and that game's tables, and asking for them on a World of
    // Warcraft browse is an install opened to serve reads that all miss.
    // Neutral is a loose folder, which is the one other thing that can hold an
    // `.mdx` — the same product the spawn would settle on.
    if (product_ == ProductId::Wc3 || product_ == ProductId::Neutral) {
        svc_.SetActiveScene(scene);
        svc_.EnsureWc3GameData();
        svc_.SetActiveScene(svc_.DefaultSceneId());
    }
    auto& cam = sm.Camera();
    cam.SetOrbitalMode();
    cam.SetYaw(Camera::kDefaultYaw - 0.785398f);
    cam.SetPitch(0.6f);
    cam.SetDistance(150.0f);
    cam.SetFovDiagonal(Camera::kDefaultFovDiagonal);
    cam.SetClip(Camera::kDefaultNearZ, Camera::kDefaultFarZ);
}

ThumbnailPool::Cell* ThumbnailPool::AcquireSlot(const std::string& path, bool isEffect, std::uint64_t frameId,
                                                const std::shared_ptr<io::IContentProvider>& from) {
    std::string key = ThumbnailKey(path, from.get());
    if (auto it = byKey_.find(key); it != byKey_.end()) {
        it->second->visible = true;
        it->second->lastVisibleFrame = frameId;
        return it->second;
    }

    // Need a new cell. Reuse a free slot under the cap, else recycle the
    // least-recently-visible cell that isn't visible this frame.
    Cell* slot = nullptr;
    if (static_cast<int>(cells_.size()) < cap_) {
        cells_.push_back(std::make_unique<Cell>());
        slot = cells_.back().get();
        slot->scene = svc_.CreateScene();
        // No target yet: EnsureCellTargetSize creates it at the size the caller
        // is about to display it at, so a small cell never allocates a large one
        // just to throw it away on the same Acquire.
        SetupScene(slot->scene, from);
    } else {
        std::uint64_t oldest = ~0ull;
        for (auto& c : cells_) {
            if (!c->visible && c->lastVisibleFrame < oldest) {
                oldest = c->lastVisibleFrame;
                slot = c.get();
            }
        }
        if (!slot)
            return nullptr; // every cell is visible — caller draws a placeholder
        // Recycle: drop the old model by recreating the scene (full reset of
        // its actors + effect emitters); keep the target. Wait for the GPU to
        // finish with the old scene first (its target was sampled last frame).
        if (auto* gfx = svc_.Pipeline().Gfx())
            gfx->WaitIdle();
        byKey_.erase(slot->key);
        svc_.DestroyScene(slot->scene);
        slot->scene = svc_.CreateScene();
        SetupScene(slot->scene, from);
    }

    slot->path = path;
    slot->key = std::move(key);
    slot->isEffect = isEffect;
    slot->actor = 0;
    slot->loaded = false;
    slot->effectWarmup = -1;
    slot->visible = true;
    slot->lastVisibleFrame = frameId;
    byKey_[slot->key] = slot;
    return slot;
}

void ThumbnailPool::LoadCell(Cell& cell) {
    svc_.SetActiveScene(cell.scene);
    auto& sm = svc_.SceneAt(cell.scene);

    const std::size_t end = cell.path.find('\n');
    const std::string path = cell.path.substr(0, end);
    [[maybe_unused]] const std::string outfit = end == std::string::npos ? std::string() : cell.path.substr(end + 1);

    // PE1 child resolution searches relative to the model's archive folder.
    std::filesystem::path archivePath(path);
    sm.SetPE1BasePath(archivePath.parent_path());

    renderer::model::Actor* hero = nullptr;
    if (cell.isEffect) {
        // A standalone effect has no material layers to probe, so derive its
        // tier from its archive location: an `_hd.w3mod` or `_de.w3mod` .pkb
        // references that tier's particle textures and must load + render in
        // HD, exactly as it would when attached to an HD model. The loader has
        // no template to settle the scene from on this path, so settle it here
        // — before the spawn, so the effect's texture acquires latch the
        // right tier (and ResetEffect's respawns inherit it from the scene).
        const Wc3ArtTier effTier = io::Wc3TierOfPath(cell.path).value_or(Wc3ArtTier::Classic);
        cell.isHd = effTier != Wc3ArtTier::Classic;
        sm.SetRenderMode(cell.isHd ? renderer::RenderMode::HD : renderer::RenderMode::SD);
        sm.SetArtTier(effTier);
        // A Diablo II Resurrected effect is lit as its game is, as the viewer
        // opens it; a model's spawn settles that, an effect's does not.
        if (io::GetLowerExtension(cell.path) == ".particles")
            sm.SetProduct(ProductId::D2r);
        auto src = std::make_shared<renderer::model::CornEffectSource>(cell.path);
        hero = svc_.Loader().SpawnUnitFromSource(src);
        cell.effectWarmup = 0; // frame once particles develop
    } else {
        // The overlay the path names, BEFORE the spawn. SpawnUnit stages the
        // actor, and staging is what acquires the slots for everything the
        // model pulls in — its `.pkb` effects, its attachment models, its
        // textures — each stamped with the scene's tier at that moment. A
        // `_de` model spawned while the cell scene still sat on the browse
        // default (Reforged) therefore fetched `_hd`'s copy of every path the
        // two tiers share, which is 812 of the install's `.pkb` files. Only an
        // overlay path raises it: a chain-less one keeps the browse default,
        // which is where base-chain HD cinematics resolve.
        if (const auto pathTier = io::Wc3TierOfPath(cell.path);
            pathTier && *pathTier != Wc3ArtTier::Classic)
            sm.SetArtTier(*pathTier);
        std::shared_ptr<const io::D4PlayerDesc> dressed;
#if WDX_ENABLE_D4
        if (const auto* game = outfit.empty() ? nullptr : svc_.Loader().D4Cache().Game())
            dressed = io::D4PlayerDesc::ParseFor(*game, path, outfit);
#endif
        hero = svc_.Loader().SpawnUnit(path, Matrix44f::identity(), dressed.get(), /*d4RestOnly=*/true);
        if (hero) {
            cell.isHd = tools::IsHdModel(hero);
            // The layers and the path together say which tier's files its
            // children and textures come from.
            sm.SetArtTier(io::Wc3TierForModel(cell.path, cell.isHd));
            // Play the stand animation (or the first if there's no stand).
            const int idx = tools::PickStandSequenceIndex(hero);
            if (idx >= 0)
                hero->animation.SetActiveSequenceIndex(idx);
            // A "portrait" model with an embedded camera frames the face the way
            // the artist intended — use it. Everything else auto-frames to what
            // the active animation covers, in a square cell.
            const bool isPortrait = tools::ContainsIgnoreCase(cell.path, "portrait");
            if (!isPortrait || !tools::ApplyModelCamera(sm.Camera(), hero))
                tools::FrameCameraToModel(sm.Camera(), hero, 1.0f);
        }
    }
    cell.actor = hero ? hero->handle : 0;
    cell.loaded = true;
    svc_.SetActiveScene(svc_.DefaultSceneId());
}

void ThumbnailPool::ResetEffect(Cell& cell) {
    // Most standalone .pkb effects are one-shot bursts (a fireball, an impact)
    // that develop, peak, then die — leaving a dead thumbnail. Re-spawn the
    // emitter periodically so the cell keeps replaying. DestroyActor releases
    // the old corn/particle state; the camera stays where the first warm-up
    // framed it (effectWarmup left at -1) so the loop doesn't visibly re-pan.
    svc_.SetActiveScene(cell.scene);
    if (cell.actor)
        svc_.Loader().DestroyActor(cell.actor);
    auto src = std::make_shared<renderer::model::CornEffectSource>(cell.path);
    auto* hero = svc_.Loader().SpawnUnitFromSource(src);
    cell.actor = hero ? hero->handle : 0;
    svc_.SetActiveScene(svc_.DefaultSceneId());
}

void ThumbnailPool::DestroyCell(Cell& cell) {
    if (cell.target)
        svc_.Pipeline().DestroyTarget(cell.target);
    if (cell.scene)
        svc_.DestroyScene(cell.scene);
    cell.target = 0;
    cell.scene = 0;
}

void ThumbnailPool::EnsureCellTargetSize(Cell& cell, int wantPx) {
    // Match the on-screen cell size so the texture isn't up-/down-scaled by ImGui
    // (an upscaled small thumbnail looks blurry; a static blur on an animating
    // model reads as "scaling"). Round up to a 64px step so a drag-resize doesn't
    // recreate the target every pixel, and clamp: never above kMaxRes (HD cells
    // carry a full G-buffer + GTAO + bloom set, so the cap bounds memory), never
    // below kMinRes — a zoomed-out grid of 64px icons rendered 1:1 is all
    // aliasing, and at kMinRes it is supersampled and still a quarter of the
    // pixel work a 256² cell costs, which is what makes a screenful affordable.
    constexpr int kStep = 64;
    constexpr int kMinRes = 128;
    constexpr int kMaxRes = 768;
    const int want = std::clamp(((wantPx + kStep - 1) / kStep) * kStep, kMinRes, kMaxRes);
    if (cell.target != 0 && cell.res == want)
        return;
    if (cell.target) {
        // The old target may still be referenced by last frame's GPU work.
        if (auto* gfx = svc_.Pipeline().Gfx())
            gfx->WaitIdle();
        svc_.Pipeline().DestroyTarget(cell.target);
    }
    cell.target = svc_.Pipeline().CreateOffscreenTarget(want, want, cell.fmt);
    cell.res = want;
}

void ThumbnailPool::EnsureCellTargetFormat(Cell& cell) {
    // A tonemapped frame writes LINEAR and leaves the linear->sRGB encode to
    // the RTV; a gamma frame writes display bytes that must not be encoded
    // again — so the target's format has to match the frame that draws into
    // it. (How the finished texture then DISPLAYS is no longer this choice's
    // problem: the ImGui renderer normalises each sampled texture's colour
    // space to its RTV per draw.) Which way a cell goes is its profile's
    // answer, not the render mode's: a StarCraft II cell always tonemaps, a
    // World of Warcraft one never does, and the Warcraft III SD frame follows
    // the scene's pinned SD-HDR opt-in (SetupScene). Hence here, per cell,
    // after its model has settled the scene's product and mode.
    const gfx::Format want = svc_.Pipeline().CompositeColorFormat();
    if (cell.fmt == want && cell.target != 0)
        return;
    cell.fmt = want;
    const int res = cell.res;
    if (cell.target) {
        if (auto* gfx = svc_.Pipeline().Gfx())
            gfx->WaitIdle();
        svc_.Pipeline().DestroyTarget(cell.target);
        cell.target = 0;
        cell.res = 0;
    }
    if (res > 0)
        EnsureCellTargetSize(cell, res);
}

gfx::TextureHandle ThumbnailPool::Acquire(const std::string& path, bool isEffect, std::uint64_t frameId,
                                          int pixelSize, const std::shared_ptr<io::IContentProvider>& from) {
    Cell* cell = AcquireSlot(path, isEffect, frameId, from);
    if (!cell)
        return gfx::TextureHandle::Invalid;
    EnsureCellTargetSize(*cell, pixelSize > 0 ? pixelSize : res_);
    if (!cell->loaded)
        return gfx::TextureHandle::Invalid; // loaded + first render happen in RenderVisible
    return svc_.Pipeline().GetTargetColorTexture(cell->target);
}

bool ThumbnailPool::Loading() const {
    return std::any_of(cells_.begin(), cells_.end(), [](const auto& c) { return c->visible && !c->loaded; });
}

bool ThumbnailPool::AnyShown() const {
    return std::any_of(cells_.begin(), cells_.end(), [](const auto& c) { return c->visible; });
}

void ThumbnailPool::RenderVisible(float dt) {
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds kLoadBudget{30};
    Clock::duration spent{};
    constexpr int kEffectWarmupTicks = 12;
    constexpr int kEffectMaxTicks = 90;
    constexpr float kEffectResetSeconds = 2.5f;
    for (auto& cptr : cells_) {
        Cell& cell = *cptr;
        if (!cell.visible)
            continue;
        if (!cell.loaded) {
            if (spent >= kLoadBudget)
                continue;
            const auto begun = Clock::now();
            LoadCell(cell);
            spent += Clock::now() - begun;
        }

        // Each cell renders in its own NATURAL shading mode: HD Reforged
        // models / HD effects through the HD pipeline, classic SD models
        // through the SD pipeline. That is now carried entirely by the CELL
        // SCENE's own state — mode settled by the loader (or LoadCell for
        // effects), SD-HDR pinned in SetupScene — which RenderViewport reads
        // when it activates the scene. Nothing global is flipped here, so
        // there is nothing for the host to save and restore.

        // Loop standalone effects: re-spawn every few seconds so one-shot
        // bursts keep replaying instead of developing once and dying. The
        // respawn resolves its textures under the cell scene's own mode
        // (imposed by the SetActiveScene inside ResetEffect).
        if (cell.isEffect && cell.loaded) {
            cell.effectAge += dt;
            if (cell.effectAge >= kEffectResetSeconds) {
                cell.effectAge = 0.0f;
                ResetEffect(cell);
            }
        }

        // The cell's scene decides its profile, and the profile decides the
        // colour space its target has to be in. Both are settled now — the
        // model is loaded and the scene carries its own mode + SD-HDR — and
        // this is still before the target is drawn into. A cell that is
        // already in the right format pays a compare.
        svc_.SetActiveScene(cell.scene);
        EnsureCellTargetFormat(cell);
        svc_.SetActiveScene(svc_.DefaultSceneId());

        auto& sm = svc_.SceneAt(cell.scene);
        sm.Update(dt); // advance the scene clock so the stand animation actually plays
        svc_.Ticker().Tick(sm, dt);

        // Deferred effect framing once the particle cloud develops.
        if (cell.effectWarmup >= 0) {
            ++cell.effectWarmup;
            if (cell.effectWarmup >= kEffectWarmupTicks) {
                svc_.SetActiveScene(cell.scene);
                bool framed = tools::FrameCameraToEffect(svc_, sm.Camera(), cell.actor);
                svc_.SetActiveScene(svc_.DefaultSceneId());
                if (framed || cell.effectWarmup >= kEffectMaxTicks)
                    cell.effectWarmup = -1;
            }
        }

        renderer::Viewport vp;
        vp.scene = cell.scene;
        vp.target = cell.target;
        vp.camera = &sm.Camera();
        vp.drawImGui = false; // a thumbnail must NOT redraw the host UI on top of itself
        svc_.Pipeline().RenderViewport(vp);
        // Present the offscreen target so its work is submitted to the GPU. For
        // a headless target this is just SubmitFrame (no swap-chain present);
        // without it the deferred-submit backends (Vulkan/WebGPU) never flush
        // the cell's render, so the main ImGui pass samples an empty texture.
        svc_.Pipeline().Present(cell.target);
    }
}

void ThumbnailPool::Clear() {
    if (cells_.empty())
        return;
    // The cells' targets/scenes may still be referenced by GPU work submitted
    // for the last frame — wait before freeing them.
    if (auto* gfx = svc_.Pipeline().Gfx())
        gfx->WaitIdle();
    for (auto& c : cells_)
        DestroyCell(*c);
    cells_.clear();
    byKey_.clear();
}

} // namespace whiteout::flakes::tools
