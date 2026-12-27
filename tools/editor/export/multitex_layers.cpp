#include "multitex_layers.h"

#include <whiteout/models/m2/structures/base.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace whiteout::flakes::layers {

namespace wem = ::whiteout::models::wem;

u32 Pow2Ceil(f32 v) {
    u32 p = 1;
    while (static_cast<f32>(p) < v && p < (1u << 16)) {
        p <<= 1;
    }
    return p;
}

u32 NearestPow2(f32 frames) {
    return 1u << static_cast<u32>(std::max(0.0f, std::round(std::log2(std::max(frames, 1.0f)))));
}

f32 RateFactor(FlipbookRate rate) {
    switch (rate) {
    case FlipbookRate::Low:
        return 0.5f;
    case FlipbookRate::High:
        return 2.0f;
    default:
        return 1.0f;
    }
}

f32 Halton(u32 index, u32 base) {
    f32 f = 1.0f;
    f32 r = 0.0f;
    while (index > 0) {
        f /= static_cast<f32>(base);
        r += f * static_cast<f32>(index % base);
        index /= base;
    }
    return r;
}

u32 CellCurve::at(f32 t) const {
    if (sweep) {
        return std::min(static_cast<u32>(std::max(t, 0.0f) * static_cast<f32>(count)), count - 1);
    }
    if (cells.empty()) {
        return 0;
    }
    // Through the reader the client picks for the emitter: rounded between
    // keys on the general path, so `0 4 12 30 63` sweeps a whole 8x8 sheet
    // rather than holding five cells; truncated on the simple one.
    const u32 cell = static_cast<u32>(cells.at(t));
    return (count & (count - 1)) == 0 ? cell & (count - 1) : cell % count;
}

CellCurve HeadCells(const wem::M2ParticleEmitterPayload& m) {
    const u32 count = std::max<u32>(m.columns, 1) * std::max<u32>(m.rows, 1);
    const bool random = (m.flags & static_cast<u32>(::whiteout::m2::ParticleFlag::ChooseRandomTexture)) != 0;
    return {::whiteout::models::cross::M2CellReader::Head(m), m.headCells.empty() && count > 1 && random, count};
}

u32 CellsVisited(const CellCurve& curve) {
    constexpr u32 kSteps = 256;
    std::set<u32> seen;
    for (u32 k = 0; k < kSteps; ++k) {
        seen.insert(curve.at((static_cast<f32>(k) + 0.5f) / kSteps));
    }
    return static_cast<u32>(seen.size());
}

std::vector<Frame> Schedule(u32 frames, f32 middle) {
    if (frames <= 1) {
        return {Frame{0.0f, middle}};
    }
    const u32 first = std::clamp(static_cast<u32>(std::lround(middle * static_cast<f32>(frames))),
                                 1u, frames - 1);
    const u32 second = frames - first;
    std::vector<Frame> out;
    for (u32 i = 0; i < first; ++i) {
        const f32 k = static_cast<f32>(i);
        out.push_back({middle * k / first, middle * (k + 0.5f) / first});
    }
    for (u32 j = 0; j < second; ++j) {
        const f32 k = static_cast<f32>(j);
        out.push_back({middle + (1.0f - middle) * k / second,
                       middle + (1.0f - middle) * (k + 0.5f) / second});
    }
    return out;
}

u32 SquarestColumns(u32 total, u32 width, u32 height) {
    u32 columns = 1;
    for (u32 c = 1; c <= total; c *= 2) {
        const u64 across = static_cast<u64>(c) * width;
        const u64 down = static_cast<u64>(total / c) * height;
        const u64 bestAcross = static_cast<u64>(columns) * width;
        const u64 bestDown = static_cast<u64>(total / columns) * height;
        if (std::max(across, down) < std::max(bestAcross, bestDown)) {
            columns = c;
        }
    }
    return columns;
}

Vector2f RepresentativeRate(Vector2f mid, Vector2f range) {
    const f32 r = std::hypot(range.x, range.y) > std::hypot(mid.x, mid.y) ? 0.5f : 0.0f;
    return {mid.x + r * range.x, mid.y + r * range.y};
}

LifetimeTrack::LifetimeTrack(const std::vector<f32>& times, const std::vector<std::vector<f32>>& values) {
    if (!values.empty()) {
        keys_ = CfxLifetimeKeys(times, values);
    }
}

f32 LifetimeTrack::at(f32 t, u32 c, f32 fallback) const {
    if (keys_.empty()) {
        return fallback;
    }
    if (t <= keys_.front().time) {
        return keys_.front().values[c];
    }
    for (std::size_t k = 1; k < keys_.size(); ++k) {
        if (t <= keys_[k].time) {
            const f32 span = keys_[k].time - keys_[k - 1].time;
            const f32 f = span > 0.0f ? (t - keys_[k - 1].time) / span : 1.0f;
            return keys_[k - 1].values[c] + (keys_[k].values[c] - keys_[k - 1].values[c]) * f;
        }
    }
    return keys_.back().values[c];
}

bool LifetimeTrack::varies() const {
    return std::any_of(keys_.begin(), keys_.end(),
                       [&](const CfxCurveKey& k) { return k.values[0] != keys_[0].values[0]; });
}

void BakeKeyText::Put(f32 value) {
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    text_ += std::to_string(bits) + ',';
}

void BakeKeyText::Put(u32 value) {
    text_ += std::to_string(value) + ',';
}

void BakeKeyText::Put(const std::vector<f32>& values) {
    text_ += '|';
    for (const f32 v : values) {
        Put(v);
    }
}

void BakeKeyText::Put(const std::vector<u32>& values) {
    text_ += '|';
    for (const u32 v : values) {
        Put(v);
    }
}

} // namespace whiteout::flakes::layers
