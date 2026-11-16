#include "renderer/effect_record/recording.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace whiteout::flakes::effect_record {

const char* StreamName(Stream s) {
    switch (s) {
    case Stream::Position: return "Position";
    case Stream::Size: return "Size";
    case Stream::Size2: return "Size2";
    case Stream::Color: return "Color";
    case Stream::Rotation: return "Rotation";
    case Stream::TextureID: return "TextureID";
    case Stream::Axis0: return "Axis0";
    case Stream::Axis1: return "Axis1";
    case Stream::Orientation: return "Orientation";
    case Stream::TextureU: return "TextureU";
    case Stream::Count: break;
    }
    return "?";
}

std::vector<u32> Recording::BirthsPerFrame(std::size_t layer) const {
    std::vector<u32> out;
    out.reserve(frames.size());
    for (const Frame& f : frames)
        out.push_back(layer < f.layers.size() ? f.layers[layer].births : 0u);
    return out;
}

u64 Recording::Births(std::size_t layer) const {
    u64 n = 0;
    for (const u32 b : BirthsPerFrame(layer))
        n += b;
    return n;
}

std::size_t Recording::PeakAlive(std::size_t layer) const {
    std::size_t peak = 0;
    for (const Frame& f : frames)
        if (layer < f.layers.size())
            peak = std::max(peak, f.layers[layer].particles.size());
    return peak;
}

std::vector<u8> Recording::Bytes() const {
    std::vector<u8> out;
    const auto put = [&](const void* p, std::size_t n) {
        const u8* b = static_cast<const u8*>(p);
        out.insert(out.end(), b, b + n);
    };
    put(&seed, sizeof seed);
    put(&dt, sizeof dt);
    for (const Frame& f : frames) {
        put(&f.time, sizeof f.time);
        put(f.emitter.data(), sizeof f.emitter);
        for (const LayerFrame& l : f.layers) {
            put(&l.births, sizeof l.births);
            for (const u64 d : l.deaths)
                put(&d, sizeof d);
            for (const Particle& p : l.particles) {
                put(&p.id, sizeof p.id);
                put(&p.parent, sizeof p.parent);
                put(&p.lifeRatio, sizeof p.lifeRatio);
                put(&p.life, sizeof p.life);
                put(&p.has, sizeof p.has);
                put(p.v.data(), sizeof p.v);
            }
        }
    }
    return out;
}

std::vector<Particle> FirstSeen(const Recording& r, std::size_t layer) {
    std::vector<Particle> out;
    std::unordered_set<u64> seen;
    for (const Frame& f : r.frames) {
        if (layer >= f.layers.size())
            continue;
        for (const Particle& p : f.layers[layer].particles)
            if (seen.insert(p.id).second)
                out.push_back(p);
    }
    return out;
}

std::vector<const Particle*> AllSeen(const Recording& r, std::size_t layer) {
    std::vector<const Particle*> out;
    for (const Frame& f : r.frames)
        if (layer < f.layers.size())
            for (const Particle& p : f.layers[layer].particles)
                out.push_back(&p);
    return out;
}

} // namespace whiteout::flakes::effect_record
