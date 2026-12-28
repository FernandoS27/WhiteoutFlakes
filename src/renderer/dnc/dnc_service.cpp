#include "renderer/dnc/dnc_service.h"

#include "dnc_asset.h"
#include "dnc_cache.h"
#include "dnc_catalog.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace whiteout::flakes::renderer::dnc {

using namespace ::whiteout::flakes::io;

namespace {

f32 WrapTod(f32 tod, f32 hoursPerDay) {
    if (hoursPerDay <= 0.0f)
        return 0.0f;
    f32 w = std::fmod(tod, hoursPerDay);
    if (w < 0.0f)
        w += hoursPerDay;
    return w;
}
} // namespace

DncService::DncService(IContentProvider* contentProvider)
    : contentProvider_(contentProvider), cache_(std::make_unique<DncCache>(contentProvider)) {
    // Nothing is read here. The rig is a Warcraft III file, so the first
    // acquire waits for RealiseAsset — see its declaration.
}

void DncService::RealiseAsset() {
    wanted_ = true;
    if (dirty_)
        AcquireNow();
}

void DncService::RetryAsset() {
    if (wanted_ && dirty_)
        AcquireNow();
}

void DncService::ReacquireAsset() {
    dirty_ = true;
    // Before the first RealiseAsset there is nothing to re-acquire and no
    // reason to start: this session has not shown itself to be a Warcraft III
    // one. After it, a changed path or HD preference is loaded immediately —
    // the install is open by then, so there is nothing left to defer.
    if (wanted_)
        AcquireNow();
}

void DncService::AcquireNow() {
    dirty_ = false;
    if (unitAsset_) {
        cache_->Release(unitAsset_);
        unitAsset_ = nullptr;
    }
    // An already-pinned path (the host picked SD or HD explicitly) is honoured
    // as-is; an unpinned one is pinned to this scene's preference so it never
    // depends on a shared provider's global HD flag.
    std::string resolved = RigPath();
    if (DncVariantOf(resolved) == DncVariant::Auto)
        resolved = DncPathForVariant(resolved, DncVariantForTier(tierPreference_));
    unitAsset_ = cache_->Acquire(resolved);
    if (!unitAsset_ || !unitAsset_->HasLight()) {
        // Stay dirty, so the next RealiseAsset tries again. A rig read before
        // its storage could serve it — a scene realised the moment it is
        // created, a provider still opening — would otherwise leave this scene
        // unlit for good, since RealiseAsset only acquires while dirty. Say so
        // once per run of failures: retrying is now the point, and a line per
        // attempt would bury the one that matters.
        dirty_ = true;
        if (!warnedMissing_) {
            warnedMissing_ = true;
            std::fprintf(stderr, "[dnc] WARN: unit MDL failed to acquire a usable light: %s\n",
                         resolved.c_str());
        }
        return;
    }
    warnedMissing_ = false;
}

void DncService::SetArtTierPreference(Wc3ArtTier tier) {
    if (tier == tierPreference_)
        return;
    tierPreference_ = tier;
    // Only an unpinned path changes meaning; a pinned one already names its layer.
    if (DncVariantOf(unitPath_) == DncVariant::Auto)
        ReacquireAsset();
}

void DncService::SetContentProvider(io::IContentProvider* contentProvider) {
    if (contentProvider == contentProvider_)
        return;
    if (unitAsset_) {
        cache_->Release(unitAsset_);
        unitAsset_ = nullptr;
    }
    contentProvider_ = contentProvider;
    cache_->SetContentProvider(contentProvider);
    ReacquireAsset();
}


DncService::~DncService() {
    if (unitAsset_) {
        cache_->Release(unitAsset_);
        unitAsset_ = nullptr;
    }
}

void DncService::SetUnitMdl(const std::string& path) {
    if (path == unitPath_)
        return;
    unitPath_ = path;
    ReacquireAsset();
}

std::string DncService::RigPath() const {
    if (!DncFollowsTileset(unitPath_))
        return unitPath_;
    return DncPathForVariant(DncPathForTileset(tileset_, DncRole::Unit), DncVariantOf(unitPath_));
}

void DncService::SetTileset(char letter) {
    if (letter == tileset_)
        return;
    const std::string before = RigPath();
    tileset_ = letter;
    if (RigPath() != before)
        ReacquireAsset();
}

bool DncService::HasAsset() const {
    return unitAsset_ != nullptr && unitAsset_->HasLight();
}

void DncService::SetTimeOfDay(f32 hours) {
    tod_.store(WrapTod(hours, hoursPerDay_), std::memory_order_relaxed);
}

void DncService::Advance(f32 dtSec) {
    if (suspended_ || todScale_ <= 0.0f || dtSec <= 0.0f)
        return;
    if (secondsPerDay_ <= 0.0f)
        return;

    const f32 deltaHours = dtSec * todScale_ * hoursPerDay_ / secondsPerDay_;
    const f32 current = tod_.load(std::memory_order_relaxed);
    tod_.store(WrapTod(current + deltaHours, hoursPerDay_), std::memory_order_relaxed);
}

DncSample DncService::SampleNow() const {
    if (!unitAsset_)
        return DncSample{};
    return Sample(*unitAsset_, tod_.load(std::memory_order_relaxed), hoursPerDay_);
}

DncSample DncService::SampleAt(f32 todHours) const {
    if (!unitAsset_)
        return DncSample{};
    return Sample(*unitAsset_, todHours, hoursPerDay_);
}

DncService::EnvMapBlend DncService::ComputeEnvMapBlend() const {

    const f32 currentTod = tod_.load(std::memory_order_relaxed);
    const f32 window = hoursPerDay_ * 0.1f;
    EnvMapBlend out;

    if (currentTod < dawnHours_) {
        const f32 t = std::clamp((dawnHours_ - currentTod) / window, 0.0f, 1.0f);
        out.transitionT = 1.0f - t;
        out.isDaytime = false;
    } else if (currentTod < duskHours_) {
        const f32 t = std::clamp((duskHours_ - currentTod) / window, 0.0f, 1.0f);
        out.transitionT = 1.0f - t;
        out.isDaytime = true;
    } else {
        out.transitionT = 0.0f;
        out.isDaytime = false;
    }
    return out;
}

} // namespace whiteout::flakes::renderer::dnc
