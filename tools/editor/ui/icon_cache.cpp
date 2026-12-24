#include "ui/icon_cache.h"

#include "gfx/gfx.h"
#include "renderer/render_pipeline.h"
#include "renderer/render_service.h"

#include <algorithm>

namespace whiteout::flakes::ui {

namespace {

constexpr usize kMostKept = 480;
constexpr i32 kUploadsPerFrame = 12;
/// Past the frames the device may still be drawing.
constexpr u64 kFramesUntouched = 8;

/// The next level down. A texel counts by its alpha, so the colour behind the
/// clear parts does not bleed into the edges.
std::vector<u8> Halve(const std::vector<u8>& from, i32 w, i32 h, i32& nw, i32& nh) {
    nw = std::max(1, w / 2);
    nh = std::max(1, h / 2);
    std::vector<u8> to(static_cast<usize>(nw) * nh * 4);
    for (i32 y = 0; y < nh; ++y)
        for (i32 x = 0; x < nw; ++x) {
            u32 sum[3] = {}, alpha = 0;
            for (const i32 dy : {0, 1})
                for (const i32 dx : {0, 1}) {
                    const u8* p = &from[(static_cast<usize>(std::min(2 * y + dy, h - 1)) * w +
                                         std::min(2 * x + dx, w - 1)) * 4];
                    for (i32 c = 0; c < 3; ++c)
                        sum[c] += p[c] * p[3];
                    alpha += p[3];
                }
            u8* t = &to[(static_cast<usize>(y) * nw + x) * 4];
            for (i32 c = 0; c < 3; ++c)
                t[c] = static_cast<u8>(alpha > 0 ? (sum[c] + alpha / 2) / alpha : 0);
            t[3] = static_cast<u8>((alpha + 2) / 4);
        }
    return to;
}

} // namespace

GridPicture IconCache::Find(u32 number) {
    if (number == 0)
        return {};
    Entry& e = entries_[number];
    if (!e.here && e.drawn != frame_ + 1)
        asked_.push_back(number);
    e.drawn = frame_ + 1;
    return e.picture;
}

void IconCache::Put(u32 number, i32 width, i32 height, std::vector<u8> pixels) {
    pending_.push_back({number, width, height, std::move(pixels)});
}

const std::vector<u32>& IconCache::EndFrame() {
    ++frame_;
    for (i32 i = 0; i < kUploadsPerFrame && !pending_.empty(); ++i) {
        Upload(pending_.front());
        pending_.pop_front();
    }
    Trim();
    missed_ = std::move(asked_);
    asked_.clear();
    std::erase_if(missed_, [&](u32 number) { return entries_[number].here; });
    return missed_;
}

void IconCache::Upload(Pending& p) {
    Entry& e = entries_[p.number];
    if (e.here)
        return;
    e.here = true;
    gfx::IGFXDevice* gfx = service_.Pipeline().Gfx();
    if (!gfx || p.width <= 0 || p.height <= 0 || p.pixels.size() < static_cast<usize>(p.width) * p.height * 4)
        return;
    std::vector<u8> chain = p.pixels, level = std::move(p.pixels);
    gfx::TextureDesc desc;
    desc.width = p.width;
    desc.height = p.height;
    desc.mipLevels = 1;
    for (i32 w = p.width, h = p.height; w > 1 || h > 1; ++desc.mipLevels) {
        level = Halve(level, w, h, w, h);
        chain.insert(chain.end(), level.begin(), level.end());
    }
    desc.format = gfx::Format::R8G8B8A8_UNORM_SRGB;
    desc.usage = gfx::TextureUsage::ShaderResource;
    const gfx::TextureHandle texture = gfx->CreateTexture(desc, chain.data());
    if (texture != gfx::TextureHandle::Invalid)
        e.picture = {texture, p.width, p.height};
}

void IconCache::Trim() {
    if (entries_.size() <= kMostKept)
        return;
    std::vector<std::pair<u64, u32>> old;
    for (const auto& [number, e] : entries_)
        if (e.drawn + kFramesUntouched < frame_)
            old.emplace_back(e.drawn, number);
    std::sort(old.begin(), old.end());
    old.resize(std::min(old.size(), entries_.size() - kMostKept));
    gfx::IGFXDevice* gfx = service_.Pipeline().Gfx();
    for (const auto& [drawn, number] : old) {
        const auto it = entries_.find(number);
        if (gfx && it->second.picture.width > 0)
            gfx->Destroy(it->second.picture.texture);
        entries_.erase(it);
    }
}

void IconCache::Release() {
    gfx::IGFXDevice* gfx = service_.Pipeline().Gfx();
    if (gfx && !entries_.empty()) {
        gfx->WaitIdle();
        for (const auto& [number, e] : entries_)
            if (e.picture.width > 0)
                gfx->Destroy(e.picture.texture);
    }
    entries_.clear();
    pending_.clear();
    asked_.clear();
    missed_.clear();
}

} // namespace whiteout::flakes::ui
