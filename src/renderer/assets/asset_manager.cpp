#include "renderer/assets/asset_manager.h"

#include "renderer/assets/env_cube_texture.h"
#include "renderer/assets/texture_asset_manager.h"
#include "renderer/assets/video_decoder.h"
#include "renderer/model/model_source_utils.h"
#include "renderer/model/model_template.h"
#include "whiteout/flakes/util/texture_image_usage.h"

#if WDX_ENABLE_D4
#include "io/d4/d4_texture.h"
#endif
#if WDX_ENABLE_OVERWATCH
#include "io/ow/ow_texture.h"
#endif

#include <cornflakes/interface/asset/effect_asset_model.hpp>
#include <cornflakes/interface/asset/pkb_reader.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>
#include <cornflakes/interface/service/service_types.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <unordered_set>

namespace whiteout::flakes::renderer::assets {

AssetManager::AssetManager(TextureAssetManager& textures) : textures_(textures) {
    link_->mgr = this;
}

AssetManager::~AssetManager() {
    // Cut every outstanding claim loose before the slot table dies.
    std::lock_guard<std::recursive_mutex> lk(link_->mu);
    link_->mgr = nullptr;
}

void AssetManager::SetGfxDevice(gfx::IGFXDevice* gfx) {
    std::lock_guard<std::mutex> lk(mu_);
    gfx_ = gfx;
}

void AssetManager::SetChildModelBuilder(ChildModelBuilder builder) {
    std::lock_guard<std::mutex> lk(mu_);
    childModelBuilder_ = std::move(builder);
}

void AssetManager::SetOnApplied(OnAppliedFn cb) {
    std::lock_guard<std::mutex> lk(mu_);
    onApplied_ = std::move(cb);
}

void AssetManager::AddDependency(SlotId parent, SlotId child) {
    if (parent == kInvalidSlot || child == kInvalidSlot) return;
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(parent);
    if (it == slots_.end()) return;
    it->second.dependencies.push_back(child);
}

std::string AssetManager::Normalize(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == '\\') c = '/';
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

ContentRef AssetManager::NormalizeRef(const ContentRef& in) {
    // A fileDataID has no case and no separators to fold; only paths do.
    if (!in.IsPath()) return in;
    return ContentRef::FromPath(Normalize(in.path));
}

AssetManager::SlotId AssetManager::AllocSlotId() noexcept {
    SlotId id = nextSlot_++;
    if (id == kInvalidSlot) id = nextSlot_++; // skip 0 on wrap
    return id;
}

AssetClaim AssetManager::Acquire(AssetKind kind, AssetSubKind subKind, const ContentRef& ref) {
    if (ref.Empty()) return {};
    const ContentRef norm = NormalizeRef(ref);

    std::lock_guard<std::mutex> lk(mu_);
    // Capture the colour-space policy of the mode active at acquire time (the
    // acquiring model's mode) so the async decode uses it, not the live mode.
    const bool gamma = gammaColorTexturesQuery_ && gammaColorTexturesQuery_();
    // And the art tier the acquiring scene reads through — the fetch must
    // later run under exactly this (see DrainNeedsEx).
    const Wc3ArtTier tier = artTierQuery_ ? artTierQuery_() : Wc3ArtTier::Classic;
    return AssetClaim(link_, AcquireLocked(kind, subKind, norm, gamma, tier, scopeQuery_ ? scopeQuery_() : 0u));
}

AssetManager::SlotId AssetManager::AcquireDependency(SlotId parent, AssetKind kind,
                                                     AssetSubKind subKind, const ContentRef& ref) {
    if (parent == kInvalidSlot || ref.Empty()) return kInvalidSlot;
    const ContentRef norm = NormalizeRef(ref);

    std::lock_guard<std::mutex> lk(mu_);
    const auto it = slots_.find(parent);
    if (it == slots_.end()) return kInvalidSlot;
    // Copied out first: the acquire below may rehash slots_.
    const bool gamma = it->second.acquireGamma;
    const Wc3ArtTier tier = it->second.acquireTier;
    const u32 scope = it->second.acquireScope;
    const SlotId child = AcquireLocked(kind, subKind, norm, gamma, tier, scope);
    slots_[parent].dependencies.push_back(child);
    return child;
}

AssetManager::SlotId AssetManager::AcquireLocked(AssetKind kind, AssetSubKind subKind,
                                                 const ContentRef& norm, bool gamma,
                                                 Wc3ArtTier tier, u32 scope) {
    ++statAcquires_;
    std::vector<SlotId>& ids = refToSlot_[norm];
    for (SlotId existing : ids) {
        Slot& s = slots_[existing];
        if (SlotServes(s, kind, subKind, gamma, tier)) {
            s.refCount++;
            return existing;
        }
    }

    const SlotId id = AllocSlotId();
    Slot s;
    s.kind     = kind;
    s.subKind  = subKind;
    s.ref      = norm;
    s.refCount = 1;
    s.acquireGamma = gamma;
    s.acquireTier = tier;
    s.acquireScope = scope;
    // Texture: bind the manager's shared "white" default until real
    // bytes arrive. Effect/Model: leave payload null — consumers
    // null-check the typed accessors.
    if (kind == AssetKind::Texture)
        s.texHandle = textures_.GetDefaults().White;
    slots_.emplace(id, std::move(s));
    ids.push_back(id);
    needs_.push_back(Need{kind, subKind, norm, tier, scope});
    return id;
}

void AssetManager::Release(SlotId slot) {
    if (slot == kInvalidSlot) return;
    gfx::TextureHandle toDestroy = gfx::TextureHandle::Invalid;
    std::vector<gfx::TextureHandle> videoFrames;
    std::vector<SlotId> dependencies;
    std::optional<Slot> freed; // its payload may hold claims: gone outside the lock
    {
        std::lock_guard<std::mutex> lk(mu_);
        ++statReleases_;
        auto it = slots_.find(slot);
        if (it == slots_.end()) return;
        if (it->second.refCount > 0)
            it->second.refCount--;
        if (it->second.refCount != 0) return;

        // Only destroy if it's a real, non-placeholder texture. The
        // shared placeholder lives on TextureAssetManager and outlives
        // every slot.
        if (it->second.kind == AssetKind::Texture &&
            it->second.texHandle != gfx::TextureHandle::Invalid &&
            it->second.texHandle != textures_.GetDefaults().White) {
            toDestroy = it->second.texHandle;
        }
        // A video's handle is one of its frames, all of which go.
        if (!it->second.videoFrames.empty()) {
            toDestroy = gfx::TextureHandle::Invalid;
            videoFrames = std::move(it->second.videoFrames);
            videoSlots_.erase(std::remove(videoSlots_.begin(), videoSlots_.end(), slot), videoSlots_.end());
        }

        dependencies = std::move(it->second.dependencies);
        if (auto rit = refToSlot_.find(it->second.ref); rit != refToSlot_.end()) {
            auto& ids = rit->second;
            ids.erase(std::remove(ids.begin(), ids.end(), slot), ids.end());
            if (ids.empty())
                refToSlot_.erase(rit);
        }
        freed.emplace(std::move(it->second));
        slots_.erase(it);
    }
    if (toDestroy != gfx::TextureHandle::Invalid && gfx_)
        gfx_->Destroy(toDestroy);
    if (gfx_)
        for (gfx::TextureHandle frame : videoFrames)
            gfx_->Destroy(frame);
    // Outside the lock — dependent releases recurse into Release(), which
    // takes mu_ itself.
    for (SlotId d : dependencies)
        Release(d);
}

AssetPreload AssetManager::Preload(AssetKind kind, AssetSubKind subKind,
                                   std::span<const ContentRef> refs) {
    AssetPreload out;
    out.link_ = link_;
    out.claims_.reserve(refs.size());
    out.refs_.reserve(refs.size());

    // One reference per distinct ref — a caller handing us a directory
    // listing that names the same texture twice shouldn't leak a ref.
    std::unordered_set<ContentRef> seen;
    seen.reserve(refs.size());
    for (const ContentRef& r : refs) {
        if (r.Empty()) continue;
        ContentRef norm = NormalizeRef(r);
        if (!seen.insert(norm).second) continue;
        AssetClaim claim = Acquire(kind, subKind, norm);
        if (!claim) continue;
        out.claims_.push_back(std::move(claim));
        out.refs_.push_back(std::move(norm));
    }
    return out;
}

std::size_t AssetPreload::LoadedCount() const {
    if (!link_) return 0;
    std::lock_guard<std::recursive_mutex> lk(link_->mu);
    if (!link_->mgr) return 0;
    std::size_t n = 0;
    for (const AssetClaim& claim : claims_)
        if (link_->mgr->Loaded(claim.Slot())) ++n;
    return n;
}

void AssetPreload::Release() {
    link_.reset();
    claims_.clear();
    refs_.clear();
}

void AssetClaim::Drop() {
    const auto link = std::move(link_);
    const u32 slot = std::exchange(slot_, 0u);
    if (!link || slot == AssetManager::kInvalidSlot) return;
    std::lock_guard<std::recursive_mutex> lk(link->mu);
    if (link->mgr)
        link->mgr->Release(slot);
}

bool AssetManager::Loaded(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    return it != slots_.end() && it->second.loaded;
}

bool AssetManager::IsTextureCached(std::string_view path) const {
    if (path.empty()) return false;
    const ContentRef norm = ContentRef::FromPath(Normalize(path));
    std::lock_guard<std::mutex> lk(mu_);
    auto it = refToSlot_.find(norm);
    if (it == refToSlot_.end()) return false;
    for (SlotId id : it->second) {
        auto slotIt = slots_.find(id);
        if (slotIt != slots_.end() && slotIt->second.kind == AssetKind::Texture &&
            slotIt->second.loaded)
            return true;
    }
    return false;
}

AssetManager::FetchState AssetManager::FetchStateOf(AssetKind kind, std::string_view path) const {
    return FetchStateOf(kind, ContentRef::FromPath(path));
}

AssetManager::FetchState AssetManager::FetchStateOf(AssetKind kind, const ContentRef& ref) const {
    if (ref.Empty()) return FetchState::Unrequested;
    const ContentRef norm = NormalizeRef(ref);
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = refToSlot_.find(norm);
    if (it == refToSlot_.end()) return FetchState::Unrequested;
    FetchState state = FetchState::Unrequested;
    for (SlotId id : it->second) {
        const auto slotIt = slots_.find(id);
        if (slotIt == slots_.end() || slotIt->second.kind != kind) continue;
        if (slotIt->second.loaded) return FetchState::Loaded;
        if (slotIt->second.missing)
            state = FetchState::Missing;
        else if (state == FetchState::Unrequested)
            state = FetchState::Pending;
    }
    return state;
}

AssetManager::FetchState AssetManager::FetchStateOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = slots_.find(slot);
    if (it == slots_.end()) return FetchState::Unrequested;
    return it->second.loaded    ? FetchState::Loaded
           : it->second.missing ? FetchState::Missing
                                : FetchState::Pending;
}

u32 AssetManager::GenerationOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    return (it != slots_.end()) ? it->second.generation : 0u;
}

gfx::TextureHandle AssetManager::TextureOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    if (it == slots_.end() || it->second.kind != AssetKind::Texture)
        return textures_.GetDefaults().White;
    // One fetched again whose new file is missing still holds the old texture.
    return it->second.missing ? textures_.GetDefaults().White : it->second.texHandle;
}

i32 AssetManager::MipLevelsOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    if (it == slots_.end() || it->second.kind != AssetKind::Texture || !it->second.loaded)
        return 1;
    return (std::max)(1, it->second.texMipLevels);
}

namespace {

/// The frame of a video @p frames long at @p fps that shows at @p ms.
std::size_t VideoFrameAt(i32 ms, f32 fps, std::size_t frames) {
    if (frames == 0 || !(fps > 0.0f))
        return 0;
    const i64 index = static_cast<i64>(std::floor(static_cast<f64>(ms) * fps / 1000.0));
    const i64 n = static_cast<i64>(frames);
    return static_cast<std::size_t>(((index % n) + n) % n);
}

} // namespace

void AssetManager::SetVideoClock(i32 ms) {
    std::lock_guard<std::mutex> lk(mu_);
    videoClockMs_ = ms;
    for (SlotId id : videoSlots_) {
        auto it = slots_.find(id);
        if (it == slots_.end() || it->second.videoFrames.empty())
            continue;
        Slot& s = it->second;
        const i32 at = s.videoPausedAt.value_or(ms) - s.videoStartMs;
        s.texHandle = s.videoFrames[VideoFrameAt(at, s.videoFps, s.videoFrames.size())];
    }
}

void AssetManager::ControlVideos(std::string_view file, VideoControl control) {
    std::lock_guard<std::mutex> lk(mu_);
    const auto named = [&](const Slot& s) {
        if (!s.ref.IsPath() || file.empty())
            return false;
        const std::string_view path = s.ref.path;
        const usize slash = path.find_last_of("/\\");
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        return name.size() == file.size() &&
               std::equal(name.begin(), name.end(), file.begin(), [](char a, char b) {
                   return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
               });
    };
    bool any = false;
    for (SlotId id : videoSlots_)
        if (auto it = slots_.find(id); it != slots_.end() && named(it->second))
            any = true;
    for (SlotId id : videoSlots_) {
        auto it = slots_.find(id);
        if (it == slots_.end() || (any && !named(it->second)))
            continue;
        Slot& s = it->second;
        switch (control) {
        case VideoControl::Pause:
            if (!s.videoPausedAt)
                s.videoPausedAt = videoClockMs_;
            break;
        case VideoControl::Play:
            if (s.videoPausedAt) {
                s.videoStartMs += videoClockMs_ - *s.videoPausedAt;
                s.videoPausedAt.reset();
            }
            break;
        case VideoControl::Restart:
            s.videoStartMs = videoClockMs_;
            if (s.videoPausedAt)
                s.videoPausedAt = videoClockMs_;
            break;
        }
        if (!s.videoFrames.empty()) {
            const i32 at = s.videoPausedAt.value_or(videoClockMs_) - s.videoStartMs;
            s.texHandle = s.videoFrames[VideoFrameAt(at, s.videoFps, s.videoFrames.size())];
        }
    }
}

const cornflakes::EffectAssetModel* AssetManager::ParticleAssetOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    if (it == slots_.end() || it->second.kind != AssetKind::Effect)
        return nullptr;
    return it->second.particleAsset.get();
}

std::shared_ptr<model::ModelTemplate> AssetManager::ChildModelOf(SlotId slot) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = slots_.find(slot);
    if (it == slots_.end() || it->second.kind != AssetKind::Model)
        return nullptr;
    return it->second.childTemplate;
}

void AssetManager::DrainNeeds(const NeededFn& cb) {
    if (!cb) {
        DrainNeedsEx(nullptr);
        return;
    }
    DrainNeedsEx([&cb](const NeedInfo& n) { cb(n.kind, n.subKind, n.ref); });
}

void AssetManager::DrainNeedsEx(const NeededExFn& cb) {
    std::deque<Need> batch;
    {
        std::lock_guard<std::mutex> lk(mu_);
        batch.swap(needs_);
    }
    if (!cb) return;
    for (const Need& n : batch)
        cb(NeedInfo{n.kind, n.subKind, n.ref, n.tier, n.scope});
}

std::size_t AssetManager::RetryUnloaded() {
    std::lock_guard<std::mutex> lk(mu_);
    std::size_t n = 0;
    for (auto& [id, s] : slots_) {
        if (s.loaded)
            continue;
        // A duplicate already in needs_ (a slot Acquired but not yet drained
        // this frame) is harmless — DrainNeeds just re-fetches, and a re-Apply
        // of the same ref is idempotent.
        needs_.push_back(Need{s.kind, s.subKind, s.ref, s.acquireTier, s.acquireScope});
        s.missing = false;
        ++n;
    }
    return n;
}

std::size_t AssetManager::RefetchTextures(const std::function<bool(const ContentRef&)>& pred) {
    std::vector<std::pair<SlotId, ContentRef>> textures;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& [id, s] : slots_)
            if (s.kind == AssetKind::Texture)
                textures.emplace_back(id, s.ref);
    }
    // Outside the lock: the answer may come out of an install.
    std::erase_if(textures, [&](const auto& t) { return !pred(t.second); });
    std::lock_guard<std::mutex> lk(mu_);
    std::size_t n = 0;
    for (const auto& [id, ref] : textures) {
        const auto it = slots_.find(id);
        if (it == slots_.end())
            continue;
        Slot& s = it->second;
        s.loaded = s.missing = false;
        needs_.push_back(Need{s.kind, s.subKind, s.ref, s.acquireTier, s.acquireScope});
        ++n;
    }
    return n;
}

void AssetManager::MarkMissing(AssetKind kind, AssetSubKind subKind, const ContentRef& ref,
                               std::optional<Wc3ArtTier> tier) {
    const ContentRef norm = NormalizeRef(ref);
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = refToSlot_.find(norm);
    if (it == refToSlot_.end()) return;
    for (SlotId id : it->second) {
        const auto slotIt = slots_.find(id);
        if (slotIt == slots_.end()) continue;
        Slot& s = slotIt->second;
        if (s.kind == kind && s.subKind == subKind && (!tier || s.acquireTier == *tier) && !s.loaded)
            s.missing = true;
    }
}

std::size_t AssetManager::PendingNeedsCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return needs_.size();
}

std::atomic<VideoDecodeFn> gVideoDecoder{nullptr};

void SetVideoDecoder(VideoDecodeFn decode) {
    gVideoDecoder.store(decode);
}

VideoDecodeFn GetVideoDecoder() {
    return gVideoDecoder.load();
}

namespace {
/// @p rgba (one RGBA8 level, @p w by @p h) followed by every smaller level,
/// each a 2x2 mean of the one before; returns how many levels.
i32 AppendMipChain(std::vector<u8>& rgba, i32 w, i32 h) {
    i32 levels = 1;
    std::size_t from = 0;
    while (w > 1 || h > 1) {
        const i32 nw = (std::max)(1, w / 2), nh = (std::max)(1, h / 2);
        const std::size_t to = rgba.size();
        rgba.resize(to + static_cast<std::size_t>(nw) * nh * 4);
        for (i32 y = 0; y < nh; ++y)
            for (i32 x = 0; x < nw; ++x)
                for (i32 c = 0; c < 4; ++c) {
                    u32 sum = 0;
                    for (i32 k = 0; k < 4; ++k) {
                        const i32 sx = (std::min)(w - 1, 2 * x + (k & 1));
                        const i32 sy = (std::min)(h - 1, 2 * y + (k >> 1));
                        sum += rgba[from + (static_cast<std::size_t>(sy) * w + sx) * 4 + c];
                    }
                    rgba[to + (static_cast<std::size_t>(y) * nw + x) * 4 + c] = static_cast<u8>((sum + 2) / 4);
                }
        from = to;
        w = nw;
        h = nh;
        ++levels;
    }
    return levels;
}

// Decode a texture file into the format the GPU will sample. Keeps
// the source's native PixelFormat (BLP1 / BC1 / BC3 / etc.) when the
// gfx backend speaks it — that preserves compression AND lets us
// upload the full mip chain straight from the file with no recompress
// step. Only falls through to RGBA8 when the source format isn't a
// supported gfx::Format. The output `outBytes` holds every mip
// concatenated tightly: mip0, mip1, mip2, … `outMipLevels` is the
// count; the gfx layer slices the buffer using rowPitch/levelSize
// math derived from format + (w, h).
bool DecodeTexture(std::span<const u8> bytes, const std::string& ext,
                   const std::string& pathForSrgb, bool supportsBlockCompression,
                   bool gammaColorPipeline, bool wantCube, bool forceLinear,
                   std::vector<u8>& outBytes, i32& outW, i32& outH, i32& outMipLevels,
                   i32& outArraySize, bool& outIsCube, gfx::Format& outFormat) {
    // The binding said "linear data" (kTextureLinearSubKind), which outranks
    // anything the filename suggests. Otherwise fall back to the path guess,
    // which is all a format that does not declare its slots gives us.
    // A format that declares its colour space per file samples as declared.
    bool declared = false;
    const auto srgbPolicy = [&](gfx::Format raw) {
        using ::whiteout::flakes::ImageUsage;
        if (declared)
            return raw;
        if (forceLinear)
            return ::whiteout::flakes::ApplySrgbPolicy(raw, ImageUsage::NormalMap,
                                                       gammaColorPipeline);
        return ::whiteout::flakes::ApplyTextureSrgbPolicy(raw, pathForSrgb, gammaColorPipeline);
    };
    std::optional<whiteout::textures::Texture> result;
#if WDX_ENABLE_D4
    // A Diablo IV texture arrives as its three files in one buffer (the pump
    // reads them; io/d4/d4_texture.h), whatever the path's extension says.
    // Its eTexFormat says sRGB or not, and the game samples it so: albedo,
    // emissive and mask slots each hold both kinds.
    if (io::D4UnbundleTexture(bytes)) {
        result = io::D4DecodeTexture(bytes);
        declared = true;
    } else
#endif
#if WDX_ENABLE_OVERWATCH
    // The same for an Overwatch texture, whose format says sRGB or not.
    if (io::OwIsTextureBundle(bytes)) {
        result = io::OwDecodeTexture(bytes);
        declared = true;
    } else
#endif
        result = model::DispatchTextureParser(ext, [&](auto& parser) { return parser.parse(bytes); });
    if (!result)
        return false;
    outArraySize = 1;
    outIsCube = false;

    // Pick the most faithful gfx::Format. If WhiteoutLib's PixelFormat
    // maps to something the backend supports, use it directly (keeps
    // BC compression and the mip chain intact). Otherwise re-encode
    // the decoded data to RGBA8 — drops compression but salvages
    // the texture.
    gfx::Format fmt = model::WhiteoutFormatToGfx(result->format(), result->isSrgb());
    // Backends that can't sample BCn (some WebGPU adapters) decompress
    // here. Texture::format(RGBA8) routes BC1/2/3/7 through their native
    // decoder and preserves the mip chain — the upload path downstream
    // is identical to a source-uncompressed texture.
    if (!supportsBlockCompression && fmt != gfx::Format::Unknown && gfx::IsBlockCompressed(fmt)) {
        result->format(whiteout::textures::PixelFormat::RGBA8);
        fmt = result->isSrgb() ? gfx::Format::R8G8B8A8_UNORM_SRGB
                                : gfx::Format::R8G8B8A8_UNORM;
    }
    if (fmt == gfx::Format::Unknown) {
        result->format(whiteout::textures::PixelFormat::RGBA8);
        fmt = result->isSrgb() ? gfx::Format::R8G8B8A8_UNORM_SRGB
                                : gfx::Format::R8G8B8A8_UNORM;
    }
    outFormat = srgbPolicy(fmt);
#if WDX_ENABLE_OVERWATCH
    if (io::OwIsNumbersBundle(bytes))
        outFormat = gfx::Format::R8G8B8A8_UINT;
#endif

    if (wantCube) {
        using TT = whiteout::textures::TextureType;
        const bool sourceIsCube =
            result->type() == TT::TextureCube || result->type() == TT::TextureCubeArray;
        if (sourceIsCube) {
            // Straight through: faces are layers, in DDS order, and the file
            // already carries the mip chain. Layer-major / mip-minor, which is
            // the order CreateTexture walks (env_probe.cpp packs the same way).
            const u32 layers = result->layerCount();
            const u32 mips = std::max(1u, result->mipCount());
            if (layers < 6 || layers % 6 != 0)
                return false;
            std::size_t total = 0;
            for (u32 l = 0; l < layers; ++l)
                for (u32 m = 0; m < mips; ++m)
                    total += result->mipData(m, l).size();
            outBytes.resize(total);
            u8* cursor = outBytes.data();
            for (u32 l = 0; l < layers; ++l) {
                for (u32 m = 0; m < mips; ++m) {
                    auto src = result->mipData(m, l);
                    std::memcpy(cursor, src.data(), src.size());
                    cursor += src.size();
                }
            }
            outW = static_cast<i32>(result->width());
            outH = static_cast<i32>(result->height());
            outMipLevels = static_cast<i32>(mips);
            outArraySize = static_cast<i32>(layers);
            outIsCube = true;
            return outW > 0 && !outBytes.empty();
        }
        // A flat map behind one of the Spherical envio mappings. Project it,
        // which needs the pixels uncompressed whatever the backend can sample.
        result->format(whiteout::textures::PixelFormat::RGBA8);
        const i32 srcW = static_cast<i32>(result->width());
        const i32 srcH = static_cast<i32>(result->height());
        const i32 face = SphereMapCubeFaceSize(srcW, srcH);
        if (!BuildCubeFromSphereMap(result->mipData(0), srcW, srcH, face, outBytes,
                                            outMipLevels))
            return false;
        outW = face;
        outH = face;
        outArraySize = 6;
        outIsCube = true;
        outFormat = srgbPolicy(result->isSrgb() ? gfx::Format::R8G8B8A8_UNORM_SRGB
                                                : gfx::Format::R8G8B8A8_UNORM);
        return !outBytes.empty();
    }

    outW = static_cast<i32>(result->width());
    outH = static_cast<i32>(result->height());
    outMipLevels = static_cast<i32>(result->mipCount());
    if (outMipLevels < 1) outMipLevels = 1;
    // Only a stack is asked for as an array; of any other the first layer is drawn.
    u32 layers = 1;
#if WDX_ENABLE_OVERWATCH
    if (io::OwIsStackBundle(bytes))
        layers = result->layerCount();
#endif
    outArraySize = static_cast<i32>(layers);

    // Concatenate every mip into a single buffer so the upload path
    // sees the chain inline. The gfx backend walks the levels based
    // on TextureDesc.mipLevels + format-derived per-level sizes.
    std::size_t total = 0;
    for (u32 l = 0; l < layers; ++l)
        for (u32 m = 0; m < result->mipCount(); ++m)
            total += result->mipData(m, l).size();
    outBytes.resize(total);
    u8* cursor = outBytes.data();
    for (u32 l = 0; l < layers; ++l)
        for (u32 m = 0; m < result->mipCount(); ++m) {
            auto src = result->mipData(m, l);
            std::memcpy(cursor, src.data(), src.size());
            cursor += src.size();
        }
    return outW > 0 && outH > 0 && !outBytes.empty();
}
} // namespace

bool AssetManager::ApplyPrepared(AssetKind kind, AssetSubKind subKind, const ContentRef& ref,
                                 std::span<const u8> bytes, std::string_view foundExt) {
    return ApplyPreparedImpl(kind, subKind, ref, nullptr, bytes, foundExt);
}

bool AssetManager::ApplyPreparedFor(AssetKind kind, AssetSubKind subKind, const ContentRef& ref,
                                    Wc3ArtTier tier, std::span<const u8> bytes,
                                    std::string_view foundExt) {
    return ApplyPreparedImpl(kind, subKind, ref, &tier, bytes, foundExt);
}

bool AssetManager::ApplyPreparedImpl(AssetKind kind, AssetSubKind subKind, const ContentRef& ref,
                                     const Wc3ArtTier* tierFilter, std::span<const u8> bytes,
                                     std::string_view foundExt) {
    if (ref.Empty() || bytes.empty()) {
        std::lock_guard<std::mutex> lk(mu_);
        ++statApplyMisses_;
        return false;
    }
    const ContentRef norm = NormalizeRef(ref);
    // Everything below that wants a *name* — the sRGB-policy heuristic, the
    // extension fallback, cornflakes' BakedSource, the parse-failure log —
    // gets the path when there is one and an empty string when there is not.
    // An id-addressed asset genuinely has no name; the formats that use ids
    // carry the kind in the reference that produced the id instead.
    const std::string pathish = norm.IsPath() ? norm.path : std::string{};

    // Locate the target slots up front. If nothing is waiting on this
    // ref, drop the bytes — happens when consumers Release before the
    // host's fetch resolved. Stats count it as a miss. A Texture ref can
    // match more than one slot: the colour-space latch is part of a Texture
    // slot's identity, so one fetched file may owe both a gamma and a linear
    // decode of the same path.
    struct Target {
        SlotId slot;
        bool gamma;
        u32 scope;
    };
    std::vector<Target> targets;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (auto it = refToSlot_.find(norm); it != refToSlot_.end()) {
            for (SlotId id : it->second) {
                const Slot& s = slots_[id];
                // Bytes fetched under a specific overlay serve only the slots
                // acquired under it — the other variant is a different file.
                if (tierFilter && s.acquireTier != *tierFilter)
                    continue;
                if (s.kind == kind && s.subKind == subKind)
                    targets.push_back({id, s.acquireGamma, s.acquireScope});
            }
        }
        if (targets.empty()) {
            ++statApplyMisses_;
            return false;
        }
    }

    Prepared prep;
    prep.slot = targets.front().slot;
    prep.kind = kind;
    prep.subKind = subKind;

    if (kind == AssetKind::Texture) {
        std::string ext(foundExt);
        if (ext.empty()) {
            // Fall back to the requested-path extension. Keeps Apply
            // usable without the host having to thread foundExt through.
            ext = model::ExtensionLower(std::filesystem::path(pathish));
        }
        if (ext.empty()) {
            // Neither a found extension nor a path to take one from: an
            // id-addressed asset has no name at all, and the root manifest a
            // fileDataID resolves in stores none. The container magic is what
            // is left, and every format here but TGA has one.
            ext = model::SniffTextureExtension(bytes);
        }
        // A video (a StarCraft II layer's `.ogv`): every frame a texture of
        // its own, which SetVideoClock steps through.
        if (ext == ".ogv" || (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0)) {
            const VideoDecodeFn decode = GetVideoDecoder();
            DecodedVideo video;
            if (decode == nullptr || !decode(bytes, video) || video.frames.empty() || video.width <= 0 ||
                video.height <= 0) {
                std::lock_guard<std::mutex> lk(mu_);
                ++statApplyMisses_;
                return false;
            }
            i32 levels = 1;
            for (std::vector<u8>& frame : video.frames)
                levels = AppendMipChain(frame, video.width, video.height);
            for (const Target& t : targets) {
                Prepared texPrep;
                texPrep.slot = t.slot;
                texPrep.kind = kind;
                texPrep.subKind = subKind;
                texPrep.width = video.width;
                texPrep.height = video.height;
                texPrep.mipLevels = levels;
                texPrep.format = subKind == kTextureLinearSubKind
                                     ? gfx::Format::R8G8B8A8_UNORM
                                     : ::whiteout::flakes::ApplyTextureSrgbPolicy(gfx::Format::R8G8B8A8_UNORM_SRGB,
                                                                                 pathish, t.gamma);
                texPrep.pixels = video.frames.front();
                texPrep.videoFrames.assign(video.frames.begin() + 1, video.frames.end());
                texPrep.videoFps = video.fps;
                std::lock_guard<std::mutex> lk(mu_);
                ++statApplies_;
                prepared_.emplace_back(std::move(texPrep));
            }
            return true;
        }
        // Decode under the mode captured at Acquire (the model's mode), not the
        // live mode — the decode is async and the active mode may have moved
        // on. Once per matching slot, because each slot carries its own latch.
        bool any = false;
        for (const Target& t : targets) {
            Prepared texPrep;
            texPrep.slot = t.slot;
            texPrep.kind = kind;
            texPrep.subKind = subKind;
            if (!DecodeTexture(bytes, ext, pathish, textures_.SupportsBlockCompression(), t.gamma,
                               subKind == kTextureCubeSubKind, subKind == kTextureLinearSubKind,
                               texPrep.pixels, texPrep.width, texPrep.height, texPrep.mipLevels,
                               texPrep.arraySize, texPrep.isCube, texPrep.format))
                continue;
            std::lock_guard<std::mutex> lk(mu_);
            ++statApplies_;
            prepared_.emplace_back(std::move(texPrep));
            any = true;
        }
        if (!any) {
            std::lock_guard<std::mutex> lk(mu_);
            ++statApplyMisses_;
        }
        return any;
    } else if (kind == AssetKind::Effect) {
        // .pkb / .pkfx — parse into a FRESH per-slot arena. PkbReader
        // keeps spans into both the source buffer and the arena, so
        // both have to outlive the slot — and FREE when the slot dies
        // so memory reclaims on model unload. Pinning the bytes +
        // owning the arena per-slot gives us that automatically (the
        // unique_ptr + shared_ptr destructors release the chunks).
        auto pinned = std::make_shared<std::vector<std::byte>>();
        pinned->resize(bytes.size());
        std::memcpy(pinned->data(), bytes.data(), bytes.size());
        auto arena = std::make_unique<::whiteout::cornflakes::ExpandingArena>(64 * 1024);
        ::whiteout::cornflakes::BakedSource src;
        src.path  = pathish;
        src.bytes = std::span<const std::byte>(pinned->data(), pinned->size());
        ::whiteout::cornflakes::IssueBag issues;
        // PkbReader handles both .pkb and .pkfx. One a call: several effects
        // are parsed side by side.
        ::whiteout::cornflakes::SerializerPriorityDispatcher reader;
        reader.addReader(std::make_unique<::whiteout::cornflakes::PkbReader>());
        const std::optional<::whiteout::cornflakes::EffectAssetModel> parsed = reader.read(src, *arena, issues);
        if (!parsed.has_value() || issues.hasFatal()) {
            std::string detail;
            for (const auto& iss : issues.view()) {
                if (!detail.empty()) detail += " | ";
                detail.append(iss.message.data(), iss.message.size());
            }
            std::fprintf(stderr, "[pkb] parse REJECTED %s: %s\n",
                         norm.Describe().c_str(),
                         detail.empty() ? "<no issues recorded>" : detail.c_str());
            std::lock_guard<std::mutex> lk(mu_);
            ++statApplyMisses_;
            return false;
        }
        prep.particleAsset =
            std::make_shared<::whiteout::cornflakes::EffectAssetModel>(*parsed);
        prep.particleBytes = std::move(pinned);
        prep.particleArena = std::move(arena);
    } else if (kind == AssetKind::Model) {
        // MDX child template — defer to the host-provided builder. The
        // builder wraps ModelTemplateManager's parse path so AssetManager
        // doesn't need to drag MDX-parser headers into its translation
        // unit. Builder runs without the manager mutex held (parses can
        // be expensive — texture-cache lookups, adapter construction,
        // etc.) so other Acquires/Releases can proceed in parallel.
        ChildModelBuilder builder;
        {
            std::lock_guard<std::mutex> lk(mu_);
            builder = childModelBuilder_;
        }
        if (!builder) {
            std::lock_guard<std::mutex> lk(mu_);
            ++statApplyMisses_;
            return false;
        }
        auto tmpl = builder(norm, targets.front().scope, bytes, foundExt);
        if (!tmpl) {
            std::lock_guard<std::mutex> lk(mu_);
            ++statApplyMisses_;
            return false;
        }
        prep.childTemplate = std::move(tmpl);
    } else {
        std::lock_guard<std::mutex> lk(mu_);
        ++statApplyMisses_;
        return false;
    }

    std::lock_guard<std::mutex> lk(mu_);
    ++statApplies_;
    prepared_.emplace_back(std::move(prep));
    return true;
}

void AssetManager::CommitPrepared() {
    std::deque<Prepared> batch;
    {
        std::lock_guard<std::mutex> lk(mu_);
        batch.swap(prepared_);
    }
    if (batch.empty() || !gfx_)
        return;
    // In the order they were asked for, whichever thread finished first: what
    // an applied asset acquires next then never depends on timing.
    std::stable_sort(batch.begin(), batch.end(), [](const Prepared& a, const Prepared& b) { return a.slot < b.slot; });

    const gfx::TextureHandle placeholder = textures_.GetDefaults().White;

    // Slots that completed this Commit. Their OnApplied callback fires
    // OUTSIDE the manager mutex below — the callback typically Acquires
    // dependent slots which would otherwise deadlock against mu_.
    std::vector<std::pair<SlotId, AssetKind>> applied;
    applied.reserve(batch.size());

    for (auto& p : batch) {
        if (p.kind == AssetKind::Texture) {
            // Build the GPU texture outside the lock — CreateTexture
            // can be expensive and we don't want to block
            // Acquire/Release callers. `p.pixels` holds every mip
            // level concatenated; the backend slices it using
            // (format, w, h, mipLevels).
            const gfx::TextureDesc desc{
                .width     = p.width,
                .height    = p.height,
                .mipLevels = (std::max)(1, p.mipLevels),
                .arraySize = (std::max)(1, p.arraySize),
                .format    = p.format,
                .usage     = gfx::TextureUsage::ShaderResource,
                .isCube    = p.isCube,
            };
            const gfx::TextureHandle freshHandle = gfx_->CreateTexture(desc, p.pixels.data());
            // A video's other frames, in order after the first.
            std::vector<gfx::TextureHandle> frames;
            if (!p.videoFrames.empty()) {
                frames.reserve(p.videoFrames.size() + 1);
                frames.push_back(freshHandle);
                for (const std::vector<u8>& frame : p.videoFrames)
                    frames.push_back(gfx_->CreateTexture(desc, frame.data()));
            }

            std::vector<gfx::TextureHandle> toDestroy;
            bool slotApplied = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                auto it = slots_.find(p.slot);
                if (it == slots_.end()) {
                    toDestroy = frames.empty() ? std::vector<gfx::TextureHandle>{freshHandle} : std::move(frames);
                } else {
                    Slot& s = it->second;
                    // Don't destroy the shared placeholder — every other
                    // unloaded slot still holds it.
                    if (!s.videoFrames.empty()) {
                        toDestroy = std::move(s.videoFrames);
                    } else if (s.texHandle != gfx::TextureHandle::Invalid &&
                               s.texHandle != placeholder) {
                        toDestroy.push_back(s.texHandle);
                    }
                    s.texHandle = freshHandle;
                    s.texMipLevels = desc.mipLevels;
                    s.videoFrames = std::move(frames);
                    s.videoFps = p.videoFps;
                    const bool listed =
                        std::find(videoSlots_.begin(), videoSlots_.end(), p.slot) != videoSlots_.end();
                    if (!s.videoFrames.empty()) {
                        if (!listed)
                            videoSlots_.push_back(p.slot);
                        s.texHandle = s.videoFrames[VideoFrameAt(videoClockMs_ - s.videoStartMs, s.videoFps,
                                                                 s.videoFrames.size())];
                    } else if (listed) {
                        videoSlots_.erase(std::remove(videoSlots_.begin(), videoSlots_.end(), p.slot),
                                          videoSlots_.end());
                    }
                    s.loaded    = true;
                    s.missing   = false;
                    s.generation++;
                    slotApplied = true;
                }
            }
            for (gfx::TextureHandle handle : toDestroy)
                gfx_->Destroy(handle);
            if (slotApplied) applied.emplace_back(p.slot, p.kind);
        } else if (p.kind == AssetKind::Effect) {
            // Particle slot — swap in the parsed model and adopt the
            // per-slot arena + source bytes that back its spans. The
            // arena's unique_ptr lives on the slot, so when the slot
            // is Released-to-zero the arena destructs and reclaims
            // every chunk it allocated. No GPU work; consumers
            // (CornEffectsEmitter::TrySpawn) notice via generation
            // bump on their next tick.
            bool slotApplied = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                auto it = slots_.find(p.slot);
                if (it != slots_.end()) {
                    Slot& s = it->second;
                    s.particleAsset = std::move(p.particleAsset);
                    s.particleBytes = std::move(p.particleBytes);
                    s.particleArena = std::move(p.particleArena);
                    s.loaded        = true;
                    s.generation++;
                    slotApplied = true;
                }
            }
            if (slotApplied) applied.emplace_back(p.slot, p.kind);
        } else if (p.kind == AssetKind::Model) {
            // ChildModel slot — assign the parsed template. The
            // template's GPU geosets get uploaded lazily by
            // ModelLoader::uploadTemplateGpu when the first actor
            // referencing it hits its UploadStagedGeosets pass.
            bool slotApplied = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                auto it = slots_.find(p.slot);
                if (it != slots_.end()) {
                    Slot& s = it->second;
                    s.childTemplate = std::move(p.childTemplate);
                    s.loaded        = true;
                    s.generation++;
                    slotApplied = true;
                }
            }
            if (slotApplied) applied.emplace_back(p.slot, p.kind);
        }
    }

    // Fire the OnApplied hook outside the manager mutex so callbacks can
    // Acquire dependent slots (e.g. corn-fx textures referenced by a
    // freshly-parsed .pkb) without deadlocking.
    OnAppliedFn cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cb = onApplied_;
    }
    if (cb) {
        for (const auto& [id, kind] : applied)
            cb(id, kind);
    }
}

AssetManager::Stats AssetManager::GetStats() const {
    std::lock_guard<std::mutex> lk(mu_);
    Stats s;
    s.liveSlots        = slots_.size();
    s.totalAcquires    = statAcquires_;
    s.totalReleases    = statReleases_;
    s.totalApplies     = statApplies_;
    s.totalApplyMisses = statApplyMisses_;
    for (const auto& [_, slot] : slots_) {
        if (slot.loaded) ++s.loadedSlots;
    }
    return s;
}

} // namespace whiteout::flakes::renderer::assets
