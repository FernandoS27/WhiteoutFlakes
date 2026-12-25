#include "features/icon_reader.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace whiteout::flakes {

namespace {

constexpr usize kThreads = 3;

} // namespace

// Colour is weighted by alpha: an empty texel's is not the icon's.
void CutIcon(IconImage& out, std::span<const u8> src, i32 stride, i32 x, i32 y, i32 w, i32 h, i32 maxEdge) {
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

IconReader::IconReader(SheetOf sheetOf, Cut cut) : sheetOf_(std::move(sheetOf)), cut_(std::move(cut)) {
    for (usize t = 0; t < kThreads; ++t)
        threads_.emplace_back([this] { Work(); });
}

IconReader::~IconReader() {
    {
        std::lock_guard lock(m_);
        stop_ = true;
    }
    wake_.notify_all();
    for (std::thread& t : threads_)
        t.join();
}

void IconReader::Want(std::span<const u32> handles) {
    {
        std::lock_guard lock(m_);
        wanted_.assign(handles.begin(), handles.end());
        if (wanted_.empty())
            return;
    }
    wake_.notify_all();
}

std::vector<IconImage> IconReader::Take() {
    std::lock_guard lock(m_);
    return std::exchange(done_, {});
}

void IconReader::Work() {
    std::unique_lock lock(m_);
    for (;;) {
        // The first wanted image nobody is cutting, and every icon wanted of it.
        i32 sheet = -1;
        std::vector<u32> cut, left;
        for (const u32 h : wanted_) {
            const i32 of = sheetOf_(h);
            if (of < 0) {
                done_.push_back({h});
                continue;
            }
            if (sheet < 0 && !busy_.contains(of))
                sheet = of;
            (of == sheet ? cut : left).push_back(h);
        }
        wanted_ = std::move(left);
        if (stop_)
            return;
        if (sheet < 0) {
            wake_.wait(lock);
            continue;
        }
        busy_.insert(sheet);
        lock.unlock();
        std::vector<IconImage> icons = cut_(sheet, cut);
        lock.lock();
        busy_.erase(sheet);
        std::move(icons.begin(), icons.end(), std::back_inserter(done_));
        // The screen may still ask for one of these: it learns of them first.
        std::erase_if(wanted_, [&](u32 h) { return std::find(cut.begin(), cut.end(), h) != cut.end(); });
    }
}

} // namespace whiteout::flakes
