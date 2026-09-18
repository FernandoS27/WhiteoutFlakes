#include "harness/material_preview_check.h"

#include "app/viewer_app.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/material_edits.h"
#include "io/load_task.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"
#include "renderer/render_settings.h"
#include "ui/material_preview_pool.h"

#include "gfx/gfx.h"

#include <whiteout/models/wem/anim/channel.h>
#include <whiteout/models/wem/native/mdx_native.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <variant>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace wem = ::whiteout::models::wem;
namespace native = ::whiteout::models::wem::native;

// Consecutive frames with no asset activity before a cell is read back: its
// textures load behind the spawn.
constexpr i32 kQuietFrames = 10;
constexpr auto kSettleTimeout = std::chrono::seconds(120);
/// A multiple of the pool's 64-pixel step, so the target is exactly this.
constexpr int kPixels = 128;
/// What the main view has up while the pool renders (P5's "done when"): an
/// ORM view, the grid, and a background no cell clears to.
constexpr DebugView kMainView = DebugView::Roughness;
constexpr u8 kMainBackground[3] = {12, 34, 56};
/// A channel this far from another is a different colour, not noise.
constexpr int kChannelTolerance = 8;
/// "The sample draws": a sparse additive star covers a percent or two.
constexpr f64 kMinCoverage = 0.001;
/// Two pictures whose mean channel difference is under this are one picture.
constexpr f64 kSamePicture = 1.0;

using Pixels = std::vector<u8>;

bool SameFlags(const DisplayFlags& a, const DisplayFlags& b) {
    return a.showGrid == b.showGrid && a.showParticles == b.showParticles &&
           a.showRibbons == b.showRibbons && a.showCollisions == b.showCollisions &&
           a.showLights == b.showLights && a.showEvents == b.showEvents &&
           a.renderMode == b.renderMode;
}

int ChannelDistance(const u8* a, const u8* b) {
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}

/// The share of the image the sample covers, over a black clear colour.
f64 Coverage(const Pixels& rgba) {
    static constexpr u8 kBlack[3] = {0, 0, 0};
    usize covered = 0;
    for (usize i = 0; i + 3 < rgba.size(); i += 4)
        covered += ChannelDistance(&rgba[i], kBlack) > kChannelTolerance;
    return static_cast<f64>(covered) / static_cast<f64>(rgba.size() / 4);
}

f64 MeanDifference(const Pixels& a, const Pixels& b) {
    if (a.size() != b.size() || a.empty())
        return 255.0;
    f64 sum = 0.0;
    for (usize i = 0; i < a.size(); ++i)
        if (i % 4 != 3)
            sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
    return sum / static_cast<f64>(a.size() / 4 * 3);
}

/// The checker behind the sample (§9.3): the two peaks of the grey levels in
/// the image's outer frame, which only the backdrop reaches. Zero when there
/// are not two, or the frame is not grey.
struct Greys {
    int dark = 0;
    int light = 0;
};
Greys CheckerGreys(const Pixels& rgba) {
    constexpr int kFrame = kPixels / 8;
    // Bins of a tolerance each: the backdrop is lit, so a grey is a spread.
    constexpr int kBins = 256 / kChannelTolerance;
    std::array<u32, kBins> histogram{};
    u32 total = 0;
    for (int y = 0; y < kPixels; ++y)
        for (int x = 0; x < kPixels; ++x) {
            if (x >= kFrame && x < kPixels - kFrame && y >= kFrame && y < kPixels - kFrame)
                continue;
            const u8* p = &rgba[(static_cast<usize>(y) * kPixels + x) * 4];
            if (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > kChannelTolerance)
                return {};
            ++histogram[static_cast<usize>((p[0] + p[1] + p[2]) / 3 / kChannelTolerance)];
            ++total;
        }
    // The fullest bin, then the fullest one well clear of it.
    const auto first = static_cast<int>(std::max_element(histogram.begin(), histogram.end()) - histogram.begin());
    int second = -1;
    for (int bin = 0; bin < kBins; ++bin)
        if (std::abs(bin - first) > 4 &&
            (second < 0 || histogram[static_cast<usize>(bin)] > histogram[static_cast<usize>(second)]))
            second = bin;
    // Each a real share of the frame, not a lighting tail.
    if (second < 0 || histogram[static_cast<usize>(second)] * 10 < total)
        return {};
    return {std::min(first, second) * kChannelTolerance, std::max(first, second) * kChannelTolerance};
}

u32 BoundMaterial(const wem::Model& model, wem::ProfileId profile, u32 slot) {
    const wem::ProfileMaterialSet* set = model.setFor(profile);
    if (!set || slot >= set->slotBindings.size() || set->slotBindings[slot].byLook.empty())
        return wem::kInvalidIndex;
    return set->slotBindings[slot].byLook[0];
}

const char* ProfileName(wem::ProfileId profile) {
    return profile == wem::ProfileId::Wc3Reforged ? "Reforged" : "Classic";
}

class Check {
public:
    Check(ViewerApp& app, MaterialPreviewPool& pool, renderer::SceneId scene)
        : app_(app), pool_(pool), scene_(scene) {}

    /// Render @p request's large cell until nothing is loading, with @p view as
    /// the main view's debug view, and read it back. False when it never
    /// settled or left no image.
    bool Render(const MaterialPreviewPool::Request& request, DebugView view, Pixels& rgba) {
        renderer::RenderService& service = app_.Service();
        renderer::RenderSettings& settings = service.Settings();
        const auto deadline = std::chrono::steady_clock::now() + kSettleTimeout;
        u64 lastActivity = ~0ull;
        i32 quiet = 0;
        bool first = true;
        while (quiet < kQuietFrames && std::chrono::steady_clock::now() < deadline) {
            pool_.BeginFrame(++frame_);
            pool_.Large(request, kPixels);
            // The main view's state, as its menus would leave it, set here
            // because the host's frame may write it between renders.
            DisplayFlags flags = settings.GetDisplayFlags();
            flags.showGrid = true;
            settings.SetDisplayFlags(flags);
            settings.SetDebugView(view);
            settings.SetBackgroundColor(kMainBackground[0], kMainBackground[1], kMainBackground[2]);
            const u32 background = settings.BackgroundColorRaw();

            const bool touched = pool_.Render(0.0f);
            guardKept_ = guardKept_ && settings.GetDebugView() == view &&
                         SameFlags(settings.GetDisplayFlags(), flags) &&
                         settings.BackgroundColorRaw() == background;
            // Every rebuild after the first replaces a spawn, which is the
            // catching-up case §9.6 budgets.
            if (first && rebuilt_ && pool_.LastRebuildMs() != lastRebuildMs_) {
                lastRebuildMs_ = pool_.LastRebuildMs();
                rebuilds_.push_back(lastRebuildMs_);
            }
            rebuilt_ = rebuilt_ || touched;
            first = false;
            if (touched)
                service.SetActiveScene(scene_);

            app_.Tick(0.0f);
            const u64 activity = service.AssetActivityCounter();
            quiet = (activity == lastActivity && !app_.Tasks().Busy()) ? quiet + 1 : 0;
            lastActivity = activity;
        }
        if (quiet < kQuietFrames)
            return false;

        // Asked for once more, so the texture is the settled render's.
        pool_.BeginFrame(++frame_);
        const gfx::TextureHandle texture = pool_.Large(request, kPixels);
        gfx::IGFXDevice* gfx = service.Pipeline().Gfx();
        if (texture == gfx::TextureHandle::Invalid || !gfx)
            return false;
        gfx->WaitIdle();
        return gfx->ReadbackTexture(texture, kPixels, kPixels, rgba) &&
               rgba.size() >= static_cast<usize>(kPixels) * kPixels * 4u;
    }

    bool GuardKept() const {
        return guardKept_;
    }
    const std::vector<f32>& Rebuilds() const {
        return rebuilds_;
    }

private:
    ViewerApp& app_;
    MaterialPreviewPool& pool_;
    renderer::SceneId scene_;
    u64 frame_ = 0;
    bool guardKept_ = true;
    bool rebuilt_ = false;
    f32 lastRebuildMs_ = 0.0f;
    std::vector<f32> rebuilds_;
};

/// @p document with every layer of @p slot's material in @p mode, written the
/// way the form writes it.
bool WithFilterMode(wem::Document& document, u32 model, wem::ProfileId profile, u32 slot,
                    native::MdxFilterMode mode) {
    const u32 material = BoundMaterial(document.models[model], profile, slot);
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return false;
    const auto* found = std::get_if<native::MdxMaterial>(&set->materials[material].Native());
    if (!found)
        return false;
    // Every layer, not just the first: an opaque layer over the first would
    // hide the change at the centre.
    native::MdxMaterial block = *found;
    for (native::MdxLayer& layer : block.layers)
        layer.filterMode = mode;
    return edit::ApplyMaterialBlock(document, model, profile, material, block);
}

/// Whether @p slot's material draws anything by its static values: a layer at
/// alpha 0 that nothing keys is authored invisible, and a preview of it is
/// right to be empty.
bool DrawsAtRest(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    const u32 material = BoundMaterial(document.models[model], profile, slot);
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return true;
    const auto* block = std::get_if<native::MdxMaterial>(&set->materials[material].Native());
    if (!block)
        return true;
    const std::vector<edit::LayerAnimation> keyed = edit::AnimationOfSlot(document, model, profile, slot);
    for (usize i = 0; i < block->layers.size(); ++i)
        if (block->layers[i].alpha > 0.0f || (i < keyed.size() && keyed[i].alpha != 0))
            return true;
    return false;
}

/// What a red row needs looked at: each layer's filter, alpha, colour map and
/// how many clips key its alpha.
void DescribeLayers(const wem::Document& document, u32 model, wem::ProfileId profile, u32 slot) {
    const u32 material = BoundMaterial(document.models[model], profile, slot);
    const wem::ProfileMaterialSet* set = document.models[model].setFor(profile);
    if (!set || material >= set->materials.size())
        return;
    const auto* block = std::get_if<native::MdxMaterial>(&set->materials[material].Native());
    if (!block)
        return;
    const std::vector<edit::LayerAnimation> keyed = edit::AnimationOfSlot(document, model, profile, slot);
    for (usize i = 0; i < block->layers.size(); ++i) {
        const native::MdxLayer& layer = block->layers[i];
        const u32 texture = edit::ColourMapOfLayer(layer);
        const char* path = "?";
        u32 replaceable = 0;
        if (texture < document.textures.size()) {
            path = document.textures[texture].path.c_str();
            replaceable = document.textures[texture].replaceableId;
        }
        std::printf("[matcheck]     layer %zu: filter %u, alpha %.2f (keyed by %u clip(s)), texture %u "
                    "'%s' replaceable %u\n",
                    i, static_cast<u32>(layer.filterMode), static_cast<double>(layer.alpha),
                    i < keyed.size() ? keyed[i].alpha : 0u, texture, path, replaceable);
    }
}

} // namespace

i32 RunMaterialPreviewCheck(ViewerApp& app) {
    if (!app.Edit().Enter()) {
        std::fprintf(stderr, "[matcheck] the model cannot enter Edit Mode\n");
        return 2;
    }
    const edit::EditSession* session = app.Edit().Session();
    const Document* doc = app.Documents().Active();
    if (!session || !doc) {
        std::fprintf(stderr, "[matcheck] no document\n");
        return 2;
    }
    const wem::Document& source = session->Document();
    const u32 modelIndex = session->ModelIndex();
    const wem::Model& model = source.models[modelIndex];

    MaterialPreviewPool pool(app.Service());
    Check check(app, pool, doc->scene);
    const renderer::model::Actor* actor = app.Playback().FocusActor();

    i32 checked = 0;
    i32 failed = 0;
    for (const wem::ProfileId profile : {wem::ProfileId::Wc3Classic, wem::ProfileId::Wc3Reforged}) {
        if (!model.setFor(profile))
            continue;
        bool checkered = false;
        for (u32 slot = 0; slot < model.materialSlots.size(); ++slot) {
            if (!edit::SlotBound(model, slot, profile))
                continue;
            ++checked;
            MaterialPreviewPool::Request request;
            request.documentScene = doc->scene;
            request.provider = doc->provider;
            request.document = &source;
            request.model = modelIndex;
            request.profile = profile;
            request.slot = slot;
            request.options.backdrop = edit::PreviewBackdrop::Black;
            request.teamColor = actor ? actor->teamColor : 0x000000FFu;
            request.sequence = app.Playback().ActiveSequence();

            // The sample under an ORM main view, and under none: one picture.
            Pixels shaded;
            Pixels plain;
            bool rendered = check.Render(request, kMainView, shaded);
            rendered = check.Render(request, DebugView::Off, plain) && rendered;
            const f64 coverage = rendered ? Coverage(shaded) : 0.0;
            const f64 viewDrift = rendered ? MeanDifference(shaded, plain) : 255.0;

            // Opaque, then Additive, over white: different pictures.
            wem::Document opaqueDoc = source;
            wem::Document additiveDoc = source;
            const bool written =
                WithFilterMode(opaqueDoc, modelIndex, profile, slot, native::MdxFilterMode::None) &&
                WithFilterMode(additiveDoc, modelIndex, profile, slot, native::MdxFilterMode::Additive);
            Pixels opaque;
            Pixels additive;
            MaterialPreviewPool::Request white = request;
            white.options.backdrop = edit::PreviewBackdrop::White;
            white.document = &opaqueDoc;
            bool blended = written && check.Render(white, kMainView, opaque);
            white.document = &additiveDoc;
            blended = blended && check.Render(white, kMainView, additive);
            // The whole picture, not one pixel: a sparse additive star is white
            // at its centre, where Opaque and Additive over white agree.
            const f64 blendChange = blended ? MeanDifference(opaque, additive) : 0.0;

            // A keyed material at rest shows its static values (§9.5): the same
            // picture as the material with its channels dropped, which is the
            // static value and nothing else. Playing is printed, not judged:
            // whether a key differs from the static value is the model's say.
            const std::vector<edit::LayerAnimation> keyed =
                edit::AnimationOfSlot(source, modelIndex, profile, slot);
            const bool isKeyed = std::any_of(keyed.begin(), keyed.end(),
                                             [](const edit::LayerAnimation& layer) { return layer.any(); });
            f64 restDrift = 0.0;
            f64 playDrift = 0.0;
            if (isKeyed) {
                wem::Document still = source;
                std::erase_if(still.models[modelIndex].animChannels.channels, [&](const wem::AnimChannel& c) {
                    return wem::IsMaterialTarget(c.target.kind) && c.target.material.profile == profile &&
                           c.target.material.slot == slot;
                });
                MaterialPreviewPool::Request rest = request;
                rest.document = &still;
                Pixels statics;
                Pixels played;
                MaterialPreviewPool::Request playing = request;
                playing.options.animate = true;
                const bool keyedRendered =
                    check.Render(rest, kMainView, statics) && check.Render(playing, kMainView, played);
                restDrift = keyedRendered ? MeanDifference(shaded, statics) : 255.0;
                playDrift = keyedRendered ? MeanDifference(statics, played) : 0.0;
            }

            // A material authored invisible — every layer at alpha 0, nothing
            // keying one — is right to draw nothing, and so to blend nothing.
            const bool draws = DrawsAtRest(source, modelIndex, profile, slot);
            const bool covers = !draws || coverage >= kMinCoverage;
            const bool independent = viewDrift < kSamePicture;
            const bool blends = !draws || blendChange >= kSamePicture;
            const bool rests = restDrift < kSamePicture;
            const bool ok = rendered && covers && independent && blends && rests;
            failed += !ok;
            std::printf("[matcheck] %-8s slot %2u %-24s %s  coverage %5.1f%%  main-view drift %.2f  "
                        "opaque->additive %5.1f",
                        ProfileName(profile), slot, model.materialSlots[slot].c_str(), ok ? "ok  " : "FAIL",
                        coverage * 100.0, viewDrift, blendChange);
            if (isKeyed)
                std::printf("  keyed: rest vs static %.2f, playing vs static %.2f", restDrift, playDrift);
            if (!draws)
                std::printf("  (invisible by its alpha)");
            std::printf("%s\n", !rendered ? "  (never settled)" : (!written ? "  (block not written)" : ""));
            if (!ok)
                DescribeLayers(source, modelIndex, profile, slot);

            // The checker (§9.3), once a profile: two greys behind the sample.
            if (!checkered) {
                checkered = true;
                MaterialPreviewPool::Request behind = request;
                behind.options.backdrop = edit::PreviewBackdrop::Checker;
                Pixels backdrop;
                const Greys greys = check.Render(behind, kMainView, backdrop) ? CheckerGreys(backdrop) : Greys{};
                const bool twoGreys = greys.light > greys.dark;
                failed += !twoGreys;
                std::printf("[matcheck] %-8s checker backdrop %s  greys %d and %d\n", ProfileName(profile),
                            twoGreys ? "ok  " : "FAIL", greys.dark, greys.light);
            }
        }
    }

    const bool guardKept = check.GuardKept();
    std::printf("[matcheck] main view's debug view, display flags and background %s\n",
                guardKept ? "kept" : "NOT KEPT");
    const std::vector<f32>& rebuilds = check.Rebuilds();
    if (!rebuilds.empty()) {
        const f32 total = std::accumulate(rebuilds.begin(), rebuilds.end(), 0.0f);
        std::printf("[matcheck] %zu catching-up rebuild(s): min %.2f ms, mean %.2f ms, max %.2f ms "
                    "(budget 8 ms)\n",
                    rebuilds.size(), static_cast<double>(*std::min_element(rebuilds.begin(), rebuilds.end())),
                    static_cast<double>(total / static_cast<f32>(rebuilds.size())),
                    static_cast<double>(*std::max_element(rebuilds.begin(), rebuilds.end())));
    }
    if (checked == 0) {
        std::fprintf(stderr, "[matcheck] no Warcraft III material to check\n");
        return 2;
    }
    std::printf("[matcheck] %d material(s), %d failed\n", checked, failed);
    pool.Clear();
    return failed == 0 && guardKept ? 0 : 1;
}

} // namespace whiteout::flakes
