#include "features/d4_icons.h"

#include "io/d4/d4_texture.h"

#include <whiteout/sno/d4/game.h>
#include <whiteout/textures/texture.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace whiteout::flakes {

namespace {

constexpr usize kThreads = 3;

/// The w x h pixels at (x, y) of a row-major RGBA image as wide as @p stride,
/// averaged down so that neither edge passes @p maxEdge. Colour is weighted by
/// alpha: an empty texel's is not the icon's.
void CutInto(D4IconImage& out, std::span<const u8> src, i32 stride, i32 x, i32 y, i32 w, i32 h, i32 maxEdge) {
    const f32 scale = std::max(1.f, static_cast<f32>(std::max(w, h)) / static_cast<f32>(maxEdge));
    out.width = std::max(1, static_cast<i32>(std::lround(static_cast<f32>(w) / scale)));
    out.height = std::max(1, static_cast<i32>(std::lround(static_cast<f32>(h) / scale)));
    out.pixels.resize(static_cast<usize>(out.width) * out.height * 4);
    for (i32 dy = 0; dy < out.height; ++dy) {
        const i32 y0 = y + dy * h / out.height, y1 = std::max(y0 + 1, y + (dy + 1) * h / out.height);
        for (i32 dx = 0; dx < out.width; ++dx) {
            const i32 x0 = x + dx * w / out.width, x1 = std::max(x0 + 1, x + (dx + 1) * w / out.width);
            u32 sum[3] = {}, alpha = 0;
            for (i32 sy = y0; sy < y1; ++sy)
                for (i32 sx = x0; sx < x1; ++sx) {
                    const u8* p = &src[(static_cast<usize>(sy) * stride + sx) * 4];
                    for (i32 c = 0; c < 3; ++c)
                        sum[c] += static_cast<u32>(p[c]) * p[3];
                    alpha += p[3];
                }
            u8* d = &out.pixels[(static_cast<usize>(dy) * out.width + dx) * 4];
            const u32 count = static_cast<u32>((y1 - y0) * (x1 - x0));
            for (i32 c = 0; c < 3; ++c)
                d[c] = static_cast<u8>(alpha ? (sum[c] + alpha / 2) / alpha : 0);
            d[3] = static_cast<u8>((alpha + count / 2) / count);
        }
    }
}

} // namespace

std::vector<D4IconImage> CutD4Icons(const D4WardrobeCatalog& catalog, const D4WardrobeCatalog::ReadFn& read,
                                    const std::string& atlas, std::span<const u32> handles, i32 maxEdge) {
    std::vector<D4IconImage> out;
    for (const u32 h : handles)
        out.push_back({h});
    const auto tier = [&](std::string_view name) {
        const auto path = sno::d4::Game::path(sno::SnoGroup::Texture, atlas, name);
        auto bytes = path ? read(*path) : std::nullopt;
        return bytes ? std::move(*bytes) : std::vector<u8>{};
    };
    const std::vector<u8> meta = tier("meta");
    std::vector<u8> payload = tier("payload");
    if (payload.empty())
        payload = tier("paymed");
    if (meta.empty())
        return out;
    auto texture = io::D4DecodeTexture(io::D4BundleTexture(meta, payload, tier("paylow")));
    if (!texture)
        return out;
    texture->format(textures::PixelFormat::RGBA8);
    const i32 w = static_cast<i32>(texture->width()), h = static_cast<i32>(texture->height());
    const std::span<const u8> pixels = texture->mipData(0);
    if (w <= 0 || h <= 0 || pixels.size() < static_cast<usize>(w) * h * 4)
        return out;
    for (D4IconImage& icon : out) {
        const D4WardrobeCatalog::Frame* f = catalog.FrameOf(icon.handle);
        if (!f)
            continue;
        const auto at = [](f32 t, i32 size) {
            return std::clamp(static_cast<i32>(std::lround(t * static_cast<f32>(size))), 0, size);
        };
        const i32 x0 = at(f->u0, w), x1 = at(f->u1, w), y0 = at(f->v0, h), y1 = at(f->v1, h);
        if (x1 > x0 && y1 > y0)
            CutInto(icon, pixels, w, x0, y0, x1 - x0, y1 - y0, maxEdge);
    }
    return out;
}

D4IconReader::D4IconReader(std::shared_ptr<const D4WardrobeCatalog> catalog, D4WardrobeCatalog::ReadFn read,
                           i32 maxEdge)
    : catalog_(std::move(catalog)), read_(std::move(read)), maxEdge_(maxEdge) {
    for (usize t = 0; t < kThreads; ++t)
        threads_.emplace_back([this] { Work(); });
}

D4IconReader::~D4IconReader() {
    {
        std::lock_guard lock(m_);
        stop_ = true;
    }
    wake_.notify_all();
    for (std::thread& t : threads_)
        t.join();
}

void D4IconReader::Want(std::span<const u32> handles) {
    {
        std::lock_guard lock(m_);
        wanted_.assign(handles.begin(), handles.end());
        if (wanted_.empty())
            return;
    }
    wake_.notify_all();
}

std::vector<D4IconImage> D4IconReader::Take() {
    std::lock_guard lock(m_);
    return std::exchange(done_, {});
}

void D4IconReader::Work() {
    std::unique_lock lock(m_);
    for (;;) {
        // The first wanted atlas nobody is cutting, and every icon wanted of it.
        i32 atlas = -1;
        std::vector<u32> cut, left;
        for (const u32 h : wanted_) {
            const D4WardrobeCatalog::Frame* f = catalog_->FrameOf(h);
            if (!f) {
                done_.push_back({h});
                continue;
            }
            if (atlas < 0 && !busy_.contains(f->texture))
                atlas = f->texture;
            (f->texture == atlas ? cut : left).push_back(h);
        }
        wanted_ = std::move(left);
        if (stop_)
            return;
        if (atlas < 0) {
            wake_.wait(lock);
            continue;
        }
        busy_.insert(atlas);
        lock.unlock();
        std::vector<D4IconImage> icons = CutD4Icons(*catalog_, read_, catalog_->AtlasName(atlas), cut, maxEdge_);
        lock.lock();
        busy_.erase(atlas);
        std::move(icons.begin(), icons.end(), std::back_inserter(done_));
        // The screen may still ask for one of these: it learns of them first.
        std::erase_if(wanted_, [&](u32 h) { return std::find(cut.begin(), cut.end(), h) != cut.end(); });
    }
}

} // namespace whiteout::flakes
