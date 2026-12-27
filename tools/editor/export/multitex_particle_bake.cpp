#include "multitex_particle_bake.h"

#include "cfx_text.h"
#include "premultiplied_bake.h"
#include "texture_bakes.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/model.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
namespace m2 = ::whiteout::m2;
using wem::kInvalidIndex;
using Rgba = TexelLight;
using Flag = m2::ParticleFlag;

/// A flipbook steps through the life at about this rate (at
/// `FlipbookRate::Medium`), in a power of two of frames between the settings'
/// bounds...
constexpr f32 kFramesPerSecond = 12.0f;
constexpr u32 kMinFrames = 4;
constexpr u32 kMaxFrames = 32;
/// ...or as many as the particle's own cells take, up to this: a 64-cell sheet
/// keeps every cell.
constexpr u32 kMaxSheetFrames = 64;
/// A frame's side: the finest detail its maps put across the quad, a power of
/// two between these, and never finer than a few samples a texel average.
constexpr u32 kMinFrameSide = 16;
constexpr u32 kMaxFrameSide = 256;
constexpr u32 kMaxSupersample = 4;
/// Every multi-texture particle of one model shares about this many texels,
/// though none gets fewer than the first or more than the second. Particles
/// are small on screen; a 2x2 smoke sheet's cell is 64 texels.
constexpr u64 kModelTexelBudget = 1u << 22;
constexpr u64 kMinParticleTexels = 1u << 16;
constexpr u64 kMaxParticleTexels = 1u << 20;
/// Layers that move less than this over half the life (RMS of the product)
/// are held still.
constexpr f64 kStillDifference = 0.004;
/// The origin pairs a representative is chosen from.
constexpr u32 kCandidates = 32;
/// The smallest frame side a variant may take (its budget is the sheet's), and
/// the most variants a PopcornFX effect's sheet holds.
constexpr u32 kMinVariantSide = 32;
constexpr u32 kMaxCornVariants = 8;
/// The share of a sheet's lit texels a texel may not exceed before the vertex
/// colour takes the excess (`colorScale`).
constexpr f32 kHeadroomQuantile = 0.995f;
/// The most of a gain the vertex colour is asked to carry.
constexpr f32 kMaxHeadroom = 16.0f;
/// What a flat particle's first map may miss of the product (RMS, a share of
/// what is drawn), and the grid, origins and cells that is measured over.
constexpr f64 kFlatMiss = 0.05;
constexpr u32 kFlatGrid = 24;
constexpr u32 kFlatOrigins = 16;
constexpr u32 kFlatCells = 8;
/// The retail shader's alpha test, on the texture alpha after its gain.
constexpr f32 kAlphaKeyRef = 0.501960814f;
/// What a texel with less alpha than this is: nothing lit.
constexpr f32 kLit = 1.0f / 255.0f;

bool Has(u32 flags, Flag bit) {
    return (flags & static_cast<u32>(bit)) != 0;
}

u32 Pow2Ceil(f32 v) {
    u32 p = 1;
    while (static_cast<f32>(p) < v && p < (1u << 16)) {
        p <<= 1;
    }
    return p;
}

/// The power of two nearest @p frames, in ratio.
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

/// What draws a texel does with it: blend it over, add its colour times its
/// alpha, test its alpha, or add its colour as it stands, the alpha only
/// dimming what is behind (blend 7) or read by nothing (blend 3). `Restated` is
/// blend 7 for a target without it: its light, encoded for one of the first two.
enum class Target : u8 { Blend, Additive, AlphaKey, Premultiplied, ColourAdd, Restated };

/// With @p ownBlends the particle is drawn with its record's blend; otherwise
/// with the PRE2 filter the crossing picks (`FilterOf`), whose only add weighs
/// the colour by the alpha.
Target TargetOf(u32 blend, bool ownBlends) {
    switch (blend) {
    case 1:
        return Target::AlphaKey;
    case 3:
        return ownBlends ? Target::ColourAdd : Target::Additive;
    case 7:
        return ownBlends ? Target::Premultiplied : Target::Restated;
    case 4:
        return Target::Additive;
    default:
        return Target::Blend;
    }
}

/// The cell of the first map a run shows over the life.
struct CellCurve {
    ::whiteout::models::cross::M2CellReader cells;
    /// No curve and a random cell per particle: the whole sheet over the life,
    /// which is how the crossing plays one (PRE2 has no per-particle draw).
    bool sweep = false;
    u32 count = 1;

    u32 at(f32 t) const {
        if (sweep) {
            return std::min(static_cast<u32>(std::max(t, 0.0f) * static_cast<f32>(count)),
                            count - 1);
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
};

bool SameCells(const CellCurve& a, const CellCurve& b) {
    constexpr u32 kSteps = 256;
    for (u32 k = 0; k <= kSteps; ++k) {
        const f32 t = static_cast<f32>(k) / kSteps;
        if (a.at(t) != b.at(t)) {
            return false;
        }
    }
    return true;
}

u32 CellsVisited(const CellCurve& curve) {
    constexpr u32 kSteps = 256;
    std::set<u32> seen;
    for (u32 k = 0; k < kSteps; ++k) {
        seen.insert(curve.at((static_cast<f32>(k) + 0.5f) / kSteps));
    }
    return static_cast<u32>(seen.size());
}

/// A run's frames over the life: as many over the crossing's first segment as
/// its share of the life, the rest over the second, each evenly. PRE2 spreads
/// a segment's cells evenly, so a frame never straddles the two.
struct Frame {
    f32 start = 0.0f;
    f32 at = 0.0f; ///< Where it is sampled: its middle.
};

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

struct Layer {
    const tx::Texture* image = nullptr;
    Rgba mean{};
    f32 scale = 0.0f;
    Vector2f rate{0, 0};
};

struct Particle {
    const tx::Texture* sheet = nullptr;
    u32 columns = 1;
    u32 rows = 1;
    Layer layers[2];
    bool threeColors = false;
    bool modx4 = false;
    /// The blend takes the colour whole, whatever the alpha.
    bool colourWhole = false;
    f32 lifespan = 1.0f;
    /// EXPT/EXP2 `colorMult`, the combiner's colour gain.
    f32 colorMult = 1.0f;
};

/// The EXP2 alpha cutoff at life fraction @p t, keyed as the client's key
/// finder reads a lifetime track (`CfxLifetimeKeys`); 0 without a track.
struct Cutoff {
    std::vector<CfxCurveKey> keys;

    explicit Cutoff(const wem::M2ParticleEmitterPayload& m) {
        std::vector<std::vector<f32>> values;
        for (const f32 v : m.alphaCutoffs) {
            values.push_back({v});
        }
        if (!values.empty()) {
            keys = CfxLifetimeKeys(m.alphaCutoffTimes, values);
        }
    }
    f32 at(f32 t) const {
        if (keys.empty()) {
            return 0.0f;
        }
        if (t <= keys.front().time) {
            return keys.front().values[0];
        }
        for (std::size_t k = 1; k < keys.size(); ++k) {
            if (t <= keys[k].time) {
                const f32 span = keys[k].time - keys[k - 1].time;
                const f32 f = span > 0.0f ? (t - keys[k - 1].time) / span : 1.0f;
                return keys[k - 1].values[0] + (keys[k].values[0] - keys[k - 1].values[0]) * f;
            }
        }
        return keys.back().values[0];
    }
    /// Whether it changes over the life, so that frames must follow it.
    bool varies() const {
        return std::any_of(keys.begin(), keys.end(),
                           [&](const CfxCurveKey& k) { return k.values[0] != keys[0].values[0]; });
    }
};

/// Where the two scrolling layers start.
struct Origins {
    Vector2f layer[2]{{0, 0}, {0, 0}};
};

Rgba MeanOf(const tx::Texture& image) {
    const std::span<const u8> px = image.mipData(0);
    const std::size_t texels = px.size() / 4;
    f64 sum[4] = {0, 0, 0, 0};
    for (std::size_t p = 0; p < texels; ++p) {
        for (int c = 0; c < 4; ++c) {
            sum[c] += px[p * 4 + static_cast<std::size_t>(c)];
        }
    }
    Rgba mean{};
    for (int c = 0; c < 4; ++c) {
        mean[c] = texels > 0 ? static_cast<f32>(sum[c] / (255.0 * static_cast<f64>(texels))) : 0.0f;
    }
    return mean;
}

/// A layer's scroll for the representative: the middle of its range, or,
/// where the range outreaches the middle (a scroll either way), halfway out
/// along it — the speed a random draw averages to.
Vector2f RepresentativeRate(Vector2f mid, Vector2f range) {
    const f32 r = std::hypot(range.x, range.y) > std::hypot(mid.x, mid.y) ? 0.5f : 0.0f;
    return {mid.x + r * range.x, mid.y + r * range.y};
}

Particle ParticleOf(const wem::M2ParticleEmitterPayload& m,
                    const std::array<const tx::Texture*, 3>& maps, Target target) {
    Particle p;
    p.sheet = maps[0];
    p.columns = std::max<u32>(m.columns, 1);
    p.rows = std::max<u32>(m.rows, 1);
    p.threeColors = Has(m.flags, Flag::MultitexUse3Colors);
    p.modx4 = Has(m.flags, Flag::MultitexUseModx4);
    p.colourWhole = target == Target::Premultiplied || target == Target::ColourAdd ||
                    target == Target::Restated;
    p.lifespan = std::max(m.lifespan, 1e-3f);
    p.colorMult = m.colorMult;
    const f32 scales[2] = {m.texture2Scale, m.texture3Scale};
    const Vector2f rates[2] = {RepresentativeRate(m.texture2ScrollMid, m.texture2ScrollRange),
                               RepresentativeRate(m.texture3ScrollMid, m.texture3ScrollRange)};
    for (int l = 0; l < 2; ++l) {
        p.layers[l].image = maps[1 + l];
        p.layers[l].mean = MeanOf(*maps[1 + l]);
        p.layers[l].scale = scales[l];
        p.layers[l].rate = rates[l];
    }
    return p;
}

CellCurve HeadCells(const wem::M2ParticleEmitterPayload& m) {
    const u32 count = std::max<u32>(m.columns, 1) * std::max<u32>(m.rows, 1);
    return {::whiteout::models::cross::M2CellReader::Head(m),
            m.headCells.empty() && count > 1 && Has(m.flags, Flag::ChooseRandomTexture), count};
}

CellCurve TailCells(const wem::M2ParticleEmitterPayload& m) {
    return {::whiteout::models::cross::M2CellReader::Tail(m), false,
            std::max<u32>(m.columns, 1) * std::max<u32>(m.rows, 1)};
}

/// The client's texColor and texAlpha (`particle_multitex.slang`) at quad
/// point @p corner (0..1 across the cell) of cell @p cell, the layers
/// scrolled @p age seconds from @p origins; unclamped. With @p ensemble the
/// layers are their means, which is what a random origin averages to. A
/// point whose alpha product is below @p cutoff draws nothing (the retail
/// shader's mask, on the product before its gain).
Rgba Shade(const Particle& p, u32 cell, Vector2f corner, f32 age, const Origins& origins,
           bool ensemble, f32 cutoff = 0.0f) {
    const f32 column = static_cast<f32>(cell % p.columns);
    const f32 row = static_cast<f32>(cell / p.columns);
    const Rgba s0 = SampleBilinear(*p.sheet,
                                   {(column + corner.x) / static_cast<f32>(p.columns),
                                    (row + corner.y) / static_cast<f32>(p.rows)},
                                   true, true);
    Rgba s[2];
    for (int l = 0; l < 2; ++l) {
        const Layer& layer = p.layers[l];
        if (ensemble) {
            s[l] = layer.mean;
            continue;
        }
        const Vector2f uv{origins.layer[l].x + layer.rate.x * age + corner.x * layer.scale,
                          origins.layer[l].y + layer.rate.y * age + corner.y * layer.scale};
        s[l] = SampleBilinear(*layer.image, uv, true, true);
    }
    Rgba two{};
    Rgba three{};
    for (int c = 0; c < 4; ++c) {
        two[c] = s0[c] * s[0][c];
        three[c] = two[c] * s[1][c];
    }
    if (three[3] < cutoff) {
        return Rgba{0.0f, 0.0f, 0.0f, 0.0f};
    }
    // One bit picks the colour chain AND its gain; the other the alpha's gain.
    // colorMult rides the colour (the client's c7.x).
    const f32 colorGain = (p.threeColors ? 4.0f : 2.0f) * p.colorMult;
    Rgba out{};
    for (int c = 0; c < 3; ++c) {
        out[c] = (p.threeColors ? three[c] : two[c]) * colorGain;
    }
    out[3] = three[3] * (p.modx4 ? 4.0f : 2.0f);
    return out;
}

/// The share of a texel's colour its blend draws.
f32 ColourWeight(const Particle& p, f32 alpha) {
    return p.colourWhole ? 1.0f : alpha;
}

f32 LightOf(const Particle& p, const Rgba& v) {
    return (v[0] + v[1] + v[2]) / 3.0f * ColourWeight(p, v[3]);
}

/// How much light a particle shows at each of @p frames, on a coarse grid.
std::vector<f64> Light(const Particle& p, const CellCurve& cells, const std::vector<Frame>& frames,
                       const Origins& origins, bool ensemble) {
    constexpr u32 kProbe = 16;
    std::vector<f64> light;
    for (const Frame& frame : frames) {
        const u32 cell = cells.at(frame.at);
        const f32 age = frame.at * p.lifespan;
        f64 sum = 0.0;
        for (u32 y = 0; y < kProbe; ++y) {
            for (u32 x = 0; x < kProbe; ++x) {
                const Vector2f corner{(static_cast<f32>(x) + 0.5f) / kProbe,
                                      (static_cast<f32>(y) + 0.5f) / kProbe};
                sum += LightOf(p, Shade(p, cell, corner, age, origins, ensemble));
            }
        }
        light.push_back(sum);
    }
    return light;
}

/// RMS change of the product between a quarter and three quarters of the
/// life with the first map held: how much the layers move it.
f64 LayerMotion(const Particle& p, u32 cell, const Origins& origins) {
    constexpr u32 kProbe = 16;
    f64 sum = 0.0;
    for (u32 y = 0; y < kProbe; ++y) {
        for (u32 x = 0; x < kProbe; ++x) {
            const Vector2f corner{(static_cast<f32>(x) + 0.5f) / kProbe,
                                  (static_cast<f32>(y) + 0.5f) / kProbe};
            const Rgba a = Shade(p, cell, corner, 0.25f * p.lifespan, origins, false);
            const Rgba b = Shade(p, cell, corner, 0.75f * p.lifespan, origins, false);
            for (int c = 0; c < 3; ++c) {
                const f64 d = std::min(a[c], 1.0f) * ColourWeight(p, std::min(a[3], 1.0f)) -
                              std::min(b[c], 1.0f) * ColourWeight(p, std::min(b[3], 1.0f));
                sum += d * d;
            }
            const f64 d = std::min(a[3], 1.0f) - std::min(b[3], 1.0f);
            sum += d * d;
        }
    }
    return std::sqrt(sum / (kProbe * kProbe * 4.0));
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

/// The value @p quantile of the way up @p values; 0 when there are none.
f32 Quantile(std::vector<f32> values, f32 quantile) {
    if (values.empty()) {
        return 0.0f;
    }
    const std::size_t at = std::min(
        values.size() - 1, static_cast<std::size_t>(quantile * static_cast<f32>(values.size())));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at),
                     values.end());
    return values[at];
}

Rgba CurveMax(const std::vector<Vector3f>& colors) {
    const f32 none = colors.empty() ? 1.0f : 0.0f;
    Rgba top{none, none, none, 1.0f};
    for (const Vector3f& c : colors) {
        top = {std::max(top[0], c.x), std::max(top[1], c.y), std::max(top[2], c.z), 1.0f};
    }
    return top;
}

f32 CurveMax(const std::vector<f32>& values) {
    f32 top = values.empty() ? 1.0f : 0.0f;
    for (const f32 v : values) {
        top = std::max(top, v);
    }
    return top;
}

/// How far a gain past one can ride the vertex colour: as far as the texels
/// need, while the curve stays inside one.
f32 Headroom(f32 texelTop, f32 curveTop) {
    if (texelTop <= 1.0f || curveTop <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(std::min(texelTop, 1.0f / curveTop), 1.0f, kMaxHeadroom);
}

u8 Byte(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

std::optional<MultiTexParticleSheet> BakeMultiTexParticle(
    const wem::M2ParticleEmitterPayload& m, const std::array<const tx::Texture*, 3>& maps,
    const MultiTexParticleBakeSettings& settings, std::string& whyNot) {
    for (const tx::Texture* map : maps) {
        if (map == nullptr || map->width() == 0 || map->height() == 0) {
            whyNot = "one of its three textures did not decode";
            return std::nullopt;
        }
    }

    const Target target = TargetOf(m.blend, settings.ownBlends);
    const Particle p = ParticleOf(m, maps, target);
    const Cutoff cutoff(m);
    const CellCurve head = HeadCells(m);
    const CellCurve tail = TailCells(m);
    const bool tailRun = Has(m.flags, Flag::TailStyle) && !SameCells(head, tail);
    const f32 middle = ::whiteout::models::cross::M2EmitterMiddleTime(m);

    // The representative: of a spread of origin pairs, the one whose light
    // follows, at every age, the light every origin shows on average. One
    // matched over the whole life only could be bright at one age and dark at
    // another, and PRE2 shows every particle of that age alike: Dimensius'
    // orbs came and went together.
    const std::vector<Frame> probeFrames = Schedule(16, middle);
    const std::vector<f64> wanted = Light(p, head, probeFrames, Origins{}, true);
    Origins origins;
    f64 best = -1.0;
    for (u32 k = 1; k <= kCandidates; ++k) {
        Origins candidate;
        candidate.layer[0] = {Halton(k, 2), Halton(k, 3)};
        candidate.layer[1] = {Halton(k, 5), Halton(k, 7)};
        const std::vector<f64> light = Light(p, head, probeFrames, candidate, false);
        f64 miss = 0.0;
        for (std::size_t f = 0; f < light.size(); ++f) {
            miss += std::abs(light[f] - wanted[f]);
        }
        if (best < 0.0 || miss < best) {
            best = miss;
            origins = candidate;
        }
    }

    // Frames: a step of the life at the rate asked, or the particle's own
    // cells where the layers barely move (or a flipbook was not asked for).
    u32 visited = CellsVisited(head);
    if (tailRun) {
        visited = std::max(visited, CellsVisited(tail));
    }
    const u32 cellFrames =
        visited > 1 ? Pow2Ceil(static_cast<f32>(std::min(visited, kMaxSheetFrames))) : 1;
    // A cutoff that changes over the life needs the frames to follow it even
    // where the layers hold still.
    const bool moves = LayerMotion(p, head.at(middle), origins) > kStillDifference || cutoff.varies();
    const bool frozen = !settings.flipbook || !moves;
    u32 frames = cellFrames;
    if (!frozen) {
        frames = std::clamp(NearestPow2(p.lifespan * settings.framesPerSecond), settings.minFrames,
                            std::max(settings.maxFrames, settings.minFrames));
        frames = std::min(std::max(frames, cellFrames), kMaxSheetFrames);
    }
    const u32 runs = tailRun ? 2 : 1;
    const u32 perVariant = frames * runs;

    // Variants: the representative, then draws of the layers the way the
    // client draws them (`Emitter2::SeedMultiTex`: each origin's u and v, then
    // one draw scaling both rate components), spread evenly rather than at
    // random. As many as the budget holds at a variant's smallest side.
    u32 variants = std::max<u32>(settings.maxVariants, 1);
    while (variants > 1 &&
           static_cast<u64>(variants) * perVariant * kMinVariantSide * kMinVariantSide > settings.texels) {
        variants /= 2;
    }
    const u32 total = perVariant * variants;
    std::vector<Particle> drawn(variants, p);
    std::vector<Origins> placed(variants, origins);
    const Vector2f mids[2] = {m.texture2ScrollMid, m.texture3ScrollMid};
    const Vector2f ranges[2] = {m.texture2ScrollRange, m.texture3ScrollRange};
    for (u32 v = 1; v < variants; ++v) {
        const u32 k = kCandidates + v;
        placed[v].layer[0] = {Halton(k, 2), Halton(k, 3)};
        placed[v].layer[1] = {Halton(k, 5), Halton(k, 7)};
        for (int l = 0; l < 2; ++l) {
            const f32 r = 2.0f * Halton(v, l == 0 ? 11 : 13) - 1.0f;
            drawn[v].layers[l].rate = {mids[l].x + r * ranges[l].x, mids[l].y + r * ranges[l].y};
        }
    }

    // A frame's side: the finest detail the maps put across the quad, inside
    // the budget.
    f32 detailW = static_cast<f32>(std::max<u32>(p.sheet->width() / p.columns, 1));
    f32 detailH = static_cast<f32>(std::max<u32>(p.sheet->height() / p.rows, 1));
    for (const Layer& layer : p.layers) {
        if (settings.flatLayers) {
            break;
        }
        detailW = std::max(detailW, static_cast<f32>(layer.image->width()) * layer.scale);
        detailH = std::max(detailH, static_cast<f32>(layer.image->height()) * layer.scale);
    }
    u32 width = std::clamp(Pow2Ceil(detailW), kMinFrameSide, kMaxFrameSide);
    u32 height = std::clamp(Pow2Ceil(detailH), kMinFrameSide, kMaxFrameSide);
    while (static_cast<u64>(total) * width * height > settings.texels &&
           std::max(width, height) > kMinFrameSide) {
        (width >= height ? width : height) /= 2;
    }
    if (settings.halve) {
        width = std::max(width / 2, 8u);
        height = std::max(height / 2, 8u);
    }
    const u32 ssX = std::clamp(static_cast<u32>(std::ceil(detailW / static_cast<f32>(width))), 1u,
                               kMaxSupersample);
    const u32 ssY = std::clamp(static_cast<u32>(std::ceil(detailH / static_cast<f32>(height))), 1u,
                               kMaxSupersample);

    // The squarest grid of powers of two.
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
    const u32 rows = total / columns;

    // The product, unclamped, frames in their grid: the colour's mean over the
    // sub-samples weighed as the blend weighs it, the plain mean where nothing
    // is lit.
    const std::vector<Frame> schedule = Schedule(frames, middle);
    const u32 sheetW = columns * width;
    const u32 sheetH = rows * height;
    std::vector<Rgba> product(static_cast<std::size_t>(sheetW) * sheetH);
    for (u32 slot = 0; slot < variants * runs; ++slot) {
        const u32 variant = slot / runs;
        const u32 run = slot % runs;
        const CellCurve& curve = run == 0 ? head : tail;
        for (u32 f = 0; f < frames; ++f) {
            const u32 cell = curve.at(schedule[f].at);
            const f32 when = frozen ? middle : schedule[f].at;
            const f32 age = when * p.lifespan;
            // 12.1 masks the alpha, and the colour too under blend 7 alone.
            const f32 cut = target == Target::ColourAdd ? 0.0f : cutoff.at(when);
            const u32 frame = variant * perVariant + run * frames + f;
            const u32 x0 = (frame % columns) * width;
            const u32 y0 = (frame / columns) * height;
            for (u32 y = 0; y < height; ++y) {
                for (u32 x = 0; x < width; ++x) {
                    f32 lit[3] = {0, 0, 0};
                    f32 plain[3] = {0, 0, 0};
                    f32 weight = 0.0f;
                    f32 alpha = 0.0f;
                    for (u32 sy = 0; sy < ssY; ++sy) {
                        for (u32 sx = 0; sx < ssX; ++sx) {
                            const Vector2f corner{
                                (static_cast<f32>(x) + (static_cast<f32>(sx) + 0.5f) / ssX) / width,
                                (static_cast<f32>(y) + (static_cast<f32>(sy) + 0.5f) / ssY) /
                                    height};
                            const Rgba v =
                                Shade(drawn[variant], cell, corner, age, placed[variant], false, cut);
                            const f32 w = ColourWeight(p, v[3]);
                            for (int c = 0; c < 3; ++c) {
                                lit[c] += v[c] * w;
                                plain[c] += v[c];
                            }
                            weight += w;
                            alpha += v[3];
                        }
                    }
                    const f32 n = static_cast<f32>(ssX * ssY);
                    Rgba& texel = product[static_cast<std::size_t>(y0 + y) * sheetW + x0 + x];
                    for (int c = 0; c < 3; ++c) {
                        texel[c] = weight > 1e-6f ? lit[c] / weight : plain[c] / n;
                    }
                    texel[3] = alpha / n;
                }
            }
        }
    }

    MultiTexParticleSheet sheet;
    sheet.blend = m.blend;
    bool adds = target == Target::Additive;
    if (target == Target::Restated) {
        const Rgba tint = MeanVertexColour(m);
        BlendVote vote;
        for (const Rgba& v : product) {
            vote.count({v[0] * tint[0], v[1] * tint[1], v[2] * tint[2], std::min(v[3], 1.0f) * tint[3]});
        }
        adds = vote.adds();
        sheet.blend = StraightBlend(adds);
    }

    // The gains past one, onto the vertex colour where its curve has room.
    std::array<std::vector<f32>, 3> colorTops;
    std::vector<f32> alphaTops;
    for (const Rgba& v : product) {
        const f32 top = std::max({v[0], v[1], v[2]});
        if ((p.colourWhole ? std::max(top, v[3]) : v[3]) < kLit) {
            continue;
        }
        if (target == Target::Additive) {
            alphaTops.push_back(top * v[3]); // what an add draws is the product
        } else if (target == Target::Restated) {
            alphaTops.push_back(adds ? top : std::max(top, v[3]));
        } else {
            for (std::size_t c = 0; c < 3; ++c) {
                colorTops[c].push_back(v[c]);
            }
            alphaTops.push_back(v[3]);
        }
    }
    // A float curve takes a gain whole; otherwise only as far as it stays
    // inside one.
    const auto room = [&](f32 texelTop, f32 curveTop, bool floats) {
        return floats ? std::clamp(texelTop, 1.0f, kMaxHeadroom) : Headroom(texelTop, curveTop);
    };
    // Never float where the light is added, whatever the curves can hold: an
    // add's alpha, and a colour added whole, reach a target that does not cap
    // them, so a gain past one draws brighter than WoW does — G2's Dimensius
    // at 2.4x.
    if (target == Target::Restated && adds) {
        // Its alpha curve goes (`DrawStraight`), so the colour's takes the gain.
        const Rgba curve = CurveMax(m.colors);
        const f32 gain = Headroom(Quantile(alphaTops, kHeadroomQuantile), Brightest(curve));
        sheet.colorScale = {gain, gain, gain};
    } else if (target != Target::Additive && target != Target::Restated) {
        const Rgba curve = CurveMax(m.colors);
        const auto channel = [&](std::size_t c) {
            return room(Quantile(std::move(colorTops[c]), kHeadroomQuantile), curve[c],
                        settings.floatCurves && !p.colourWhole);
        };
        sheet.colorScale = {channel(0), channel(1), channel(2)};
    }
    if (target != Target::AlphaKey && !(target == Target::Restated && adds)) {
        sheet.alphaScale = Headroom(Quantile(alphaTops, kHeadroomQuantile), CurveMax(m.alphas));
    }
    const f32 scale[3] = {sheet.colorScale.x, sheet.colorScale.y, sheet.colorScale.z};
    const auto encode = [&](const Rgba& v, u8* out) {
        if (target == Target::Additive) {
            // An add draws colour times alpha: the alpha carries the strength,
            // the colour its hue at full brightness.
            f32 added[3];
            for (int c = 0; c < 3; ++c) {
                added[c] = v[c] * v[3] / sheet.alphaScale;
            }
            const f32 a = std::min(std::max({added[0], added[1], added[2]}), 1.0f);
            for (int c = 0; c < 3; ++c) {
                out[c] = Byte(a > 0.0f ? added[c] / a : 0.0f);
            }
            out[3] = Byte(a);
        } else if (target == Target::Restated) {
            // The same split, of a colour the alpha never weighed.
            const f32 strength = adds ? Brightest(v) : std::max(v[3], Brightest(v));
            for (int c = 0; c < 3; ++c) {
                out[c] = Byte(strength > 0.0f ? v[c] / strength : 0.0f);
            }
            out[3] = Byte(strength / (sheet.colorScale.x * sheet.alphaScale));
        } else {
            for (int c = 0; c < 3; ++c) {
                out[c] = Byte(v[c] / scale[c]);
            }
            out[3] = target == Target::AlphaKey ? (v[3] >= kAlphaKeyRef ? 255 : 0)
                                                : Byte(v[3] / sheet.alphaScale);
        }
    };

    // Every level averaged from the unclamped product, then clamped. The
    // client multiplies maps its sampler has already filtered, so a small,
    // far particle averages the ×4 gains BEFORE its output clamps; a chain
    // rebuilt from clamped texels lost most of that light (Dimensius' orbs).
    sheet.pixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, sheetW, sheetH);
    u32 levelW = sheetW;
    u32 levelH = sheetH;
    for (u32 level = 0; level < sheet.pixels.mipCount(); ++level) {
        if (level > 0) {
            const u32 nextW = std::max(levelW / 2, 1u);
            const u32 nextH = std::max(levelH / 2, 1u);
            std::vector<Rgba> next(static_cast<std::size_t>(nextW) * nextH);
            for (u32 y = 0; y < nextH; ++y) {
                for (u32 x = 0; x < nextW; ++x) {
                    f32 lit[3] = {0, 0, 0};
                    f32 plain[3] = {0, 0, 0};
                    f32 weight = 0.0f;
                    f32 alpha = 0.0f;
                    u32 n = 0;
                    for (u32 dy = 0; dy < 2; ++dy) {
                        for (u32 dx = 0; dx < 2; ++dx) {
                            const u32 sx = std::min(x * 2 + dx, levelW - 1);
                            const u32 sy = std::min(y * 2 + dy, levelH - 1);
                            const Rgba& v = product[static_cast<std::size_t>(sy) * levelW + sx];
                            const f32 w = ColourWeight(p, v[3]);
                            for (int c = 0; c < 3; ++c) {
                                lit[c] += v[c] * w;
                                plain[c] += v[c];
                            }
                            weight += w;
                            alpha += v[3];
                            ++n;
                        }
                    }
                    Rgba& texel = next[static_cast<std::size_t>(y) * nextW + x];
                    for (int c = 0; c < 3; ++c) {
                        texel[c] = weight > 1e-6f ? lit[c] / weight : plain[c] / static_cast<f32>(n);
                    }
                    texel[3] = alpha / static_cast<f32>(n);
                }
            }
            product = std::move(next);
            levelW = nextW;
            levelH = nextH;
        }
        const std::span<u8> dst = sheet.pixels.mipData(level);
        for (std::size_t at = 0; at < product.size() && at * 4 < dst.size(); ++at) {
            encode(product[at], &dst[at * 4]);
        }
    }

    sheet.rows = rows;
    sheet.columns = columns;
    sheet.frames = frames;
    sheet.tailRun = tailRun;
    sheet.variants = variants;
    sheet.floatCurves = settings.floatCurves;
    sheet.frameWidth = width;
    sheet.frameHeight = height;
    for (const Frame& frame : schedule) {
        sheet.frameStarts.push_back(frame.start);
    }
    return sheet;
}

namespace {

/// @p e without its two layers: what they read is in the texels or the curves
/// by now (and the single-texture shader reads none of it).
void DropLayers(wem::M2ParticleEmitterPayload& e) {
    e.texture2 = kInvalidIndex;
    e.texture3 = kInvalidIndex;
    e.alphaCutoffTimes.clear();
    e.alphaCutoffs.clear();
    e.colorMult = 1.0f;
    e.texture2Scale = 0.0f;
    e.texture3Scale = 0.0f;
    e.texture2ScrollMid = {0, 0};
    e.texture3ScrollMid = {0, 0};
    e.texture2ScrollRange = {0, 0};
    e.texture3ScrollRange = {0, 0};
}

} // namespace

std::optional<FlatLayers> FlatMultiTexLayers(
    const wem::M2ParticleEmitterPayload& m, const std::array<const tx::Texture*, 3>& maps) {
    const Target target = TargetOf(m.blend, true);
    const bool cuts = std::any_of(m.alphaCutoffs.begin(), m.alphaCutoffs.end(),
                                  [](f32 c) { return c > 0.0f; });
    if (target == Target::AlphaKey || cuts || m.colors.empty() || m.alphas.empty()) {
        return std::nullopt;
    }
    for (const tx::Texture* map : maps) {
        if (map == nullptr || map->width() == 0 || map->height() == 0) {
            return std::nullopt;
        }
    }
    const Particle p = ParticleOf(m, maps, target);
    // What the layers average to over the origins, with the combiner's gains.
    const Rgba& two = p.layers[0].mean;
    const Rgba& three = p.layers[1].mean;
    Rgba flat{};
    for (int c = 0; c < 3; ++c) {
        flat[c] = two[c] * (p.threeColors ? three[c] * 4.0f : 2.0f) * p.colorMult;
    }
    flat[3] = two[3] * three[3] * (p.modx4 ? 4.0f : 2.0f);

    Rgba top{};
    const std::span<const u8> px = p.sheet->mipData(0);
    for (std::size_t at = 0; at + 3 < px.size(); at += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            top[c] = std::max(top[c], static_cast<f32>(px[at + c]) / 255.0f);
        }
    }
    // A blended colour may pass one, as a sheet's may: `floatCurves`.
    const Rgba curve = CurveMax(m.colors);
    bool insideOne = target == Target::ColourAdd || top[3] * flat[3] * CurveMax(m.alphas) <= 1.0f;
    for (std::size_t c = 0; target != Target::Blend && c < 3; ++c) {
        insideOne = insideOne && top[c] * flat[c] * curve[c] <= 1.0f;
    }

    // The cells it can show, or that many of them.
    std::set<u32> shown;
    const u32 count = p.columns * p.rows;
    if (Has(m.flags, Flag::ChooseRandomTexture) || Has(m.flags, Flag::RandFlipbookStart)) {
        for (u32 cell = 0; cell < count; ++cell) {
            shown.insert(cell);
        }
    } else {
        for (const CellCurve& cells : {HeadCells(m), TailCells(m)}) {
            for (u32 k = 0; k < 256; ++k) {
                shown.insert(cells.at((static_cast<f32>(k) + 0.5f) / 256.0f));
            }
        }
    }
    const std::vector<u32> cells(shown.begin(), shown.end());
    const std::size_t looked = std::min<std::size_t>(cells.size(), kFlatCells);

    // What reaches the target: the colour as the blend weighs it, and the
    // alpha where it dims what is behind.
    const auto drawn = [&](Rgba v) {
        v[3] = std::min(v[3], 1.0f);
        const f32 weight = ColourWeight(p, v[3]);
        return Rgba{v[0] * weight, v[1] * weight, v[2] * weight,
                    target == Target::Blend || target == Target::Premultiplied ? v[3] : 0.0f};
    };
    f64 miss = 0.0;
    f64 light = 0.0;
    for (std::size_t n = 0; n < looked; ++n) {
        const u32 cell = cells[n * cells.size() / looked];
        for (u32 y = 0; y < kFlatGrid; ++y) {
            for (u32 x = 0; x < kFlatGrid; ++x) {
                const Vector2f corner{(static_cast<f32>(x) + 0.5f) / kFlatGrid,
                                      (static_cast<f32>(y) + 0.5f) / kFlatGrid};
                Rgba one = SampleBilinear(
                    *p.sheet,
                    {(static_cast<f32>(cell % p.columns) + corner.x) / static_cast<f32>(p.columns),
                     (static_cast<f32>(cell / p.columns) + corner.y) / static_cast<f32>(p.rows)},
                    true, true);
                for (int c = 0; c < 4; ++c) {
                    one[c] *= flat[c];
                }
                const Rgba kept = drawn(one);
                for (u32 k = 1; k <= kFlatOrigins; ++k) {
                    Origins origins;
                    origins.layer[0] = {Halton(k, 2), Halton(k, 3)};
                    origins.layer[1] = {Halton(k, 5), Halton(k, 7)};
                    const Rgba real = drawn(Shade(p, cell, corner, 0.0f, origins, false));
                    for (int c = 0; c < 4; ++c) {
                        const f64 d = real[c] - kept[c];
                        miss += d * d;
                        light += static_cast<f64>(real[c]) * real[c];
                    }
                }
            }
        }
    }
    if (light <= 0.0 || miss > kFlatMiss * kFlatMiss * light) {
        return std::nullopt;
    }
    return FlatLayers{flat, insideOne};
}

void PlayFirstMap(wem::M2ParticleEmitterPayload& e, const std::array<f32, 4>& gain) {
    const u32 cleared = static_cast<u32>(Flag::MultiTexture) |
                        static_cast<u32>(Flag::MultitexUseModx4) |
                        static_cast<u32>(Flag::MultitexUse3Colors);
    e.flags = (e.flags & ~cleared) | static_cast<u32>(Flag::Unlit);
    for (Vector3f& c : e.colors) {
        c = {c.x * gain[0], c.y * gain[1], c.z * gain[2]};
    }
    for (f32& a : e.alphas) {
        a *= gain[3];
    }
    DropLayers(e);
}

void PlayMultiTexSheet(wem::M2ParticleEmitterPayload& e, const MultiTexParticleSheet& sheet,
                       u32 texture) {
    e.texture = texture;
    // One map, its cells walked by the curve; the forced unlit stays.
    const u32 cleared =
        static_cast<u32>(Flag::MultiTexture) | static_cast<u32>(Flag::MultitexUseModx4) |
        static_cast<u32>(Flag::MultitexUse3Colors) | static_cast<u32>(Flag::ChooseRandomTexture) |
        static_cast<u32>(Flag::RandFlipbookStart);
    e.flags = (e.flags & ~cleared) | static_cast<u32>(Flag::Unlit);
    e.rows = sheet.rows;
    e.columns = sheet.columns;
    // A staircase: cell k keyed at its frame's start and again one file tick
    // (1/32767) short of the next, and the last cell at the end of the life.
    // The client rounds between keys, so a single key per frame would show the
    // next cell from the middle of each frame on; flat steps read the same
    // interpolated or held, and the crossing's runs fall on the frames.
    constexpr f32 kTick = 1.0f / 32767.0f;
    const auto ramp = [&](std::vector<f32>& times, std::vector<u32>& cells, u32 first) {
        times.clear();
        cells.clear();
        const std::vector<f32>& starts = sheet.frameStarts;
        for (u32 f = 0; f < starts.size(); ++f) {
            const f32 end = f + 1 < starts.size() ? starts[f + 1] - kTick : 1.0f;
            times.push_back(starts[f]);
            cells.push_back(first + f);
            times.push_back(std::max(end, starts[f]));
            cells.push_back(first + f);
        }
    };
    ramp(e.headCellTimes, e.headCells, 0);
    ramp(e.tailCellTimes, e.tailCells, sheet.tailRun ? sheet.frames : 0);
    if (sheet.blend != e.blend) {
        DrawStraight(e, sheet.blend == StraightBlend(true));
    }
    const f32 ceiling = sheet.floatCurves ? std::numeric_limits<f32>::max() : 1.0f;
    for (Vector3f& c : e.colors) {
        c = {std::min(c.x * sheet.colorScale.x, ceiling), std::min(c.y * sheet.colorScale.y, ceiling),
             std::min(c.z * sheet.colorScale.z, ceiling)};
    }
    for (f32& a : e.alphas) {
        a = std::min(a * sheet.alphaScale, ceiling);
    }
    // The cutoff is baked at each frame's time, colorMult in the colour.
    DropLayers(e);
}

namespace {

/// Everything a bake reads, so emitters that would bake the same sheet share one.
std::string BakeKey(const wem::M2ParticleEmitterPayload& m) {
    std::string key;
    const auto put = [&](f32 v) {
        u32 bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        key += std::to_string(bits) + ',';
    };
    const auto putU = [&](u32 v) { key += std::to_string(v) + ','; };
    const u32 read =
        static_cast<u32>(Flag::MultitexUseModx4) | static_cast<u32>(Flag::MultitexUse3Colors) |
        static_cast<u32>(Flag::ChooseRandomTexture) | static_cast<u32>(Flag::TailStyle);
    for (const u32 v :
         {m.texture, m.texture2, m.texture3, m.flags & read, m.blend, m.rows, m.columns}) {
        putU(v);
    }
    for (const f32 v : {m.lifespan, m.texture2Scale, m.texture3Scale, m.texture2ScrollMid.x,
                        m.texture2ScrollMid.y, m.texture3ScrollMid.x, m.texture3ScrollMid.y,
                        m.texture2ScrollRange.x, m.texture2ScrollRange.y, m.texture3ScrollRange.x,
                        m.texture3ScrollRange.y, ::whiteout::models::cross::M2EmitterMiddleTime(m),
                        CurveMax(m.alphas), m.colorMult}) {
        put(v);
    }
    for (const f32 v : CurveMax(m.colors)) {
        put(v);
    }
    if (m.blend == 7) {
        for (const f32 v : MeanVertexColour(m)) {
            put(v);
        }
    }
    for (const std::vector<f32>* times : {&m.headCellTimes, &m.tailCellTimes, &m.alphaCutoffTimes,
                                          &m.alphaCutoffs}) {
        key += '|';
        for (const f32 t : *times) {
            put(t);
        }
    }
    for (const std::vector<u32>* cells : {&m.headCells, &m.tailCells}) {
        key += '|';
        for (const u32 c : *cells) {
            putU(c);
        }
    }
    return key;
}

/// The key of a still that particles with flat layers share: whatever their
/// layers are, @p gain is all of them that it holds.
std::string FlatKey(wem::M2ParticleEmitterPayload m, const std::array<f32, 4>& gain) {
    DropLayers(m);
    m.flags &= ~(static_cast<u32>(Flag::MultitexUseModx4) |
                 static_cast<u32>(Flag::MultitexUse3Colors));
    m.lifespan = 1.0f;
    std::string key = "flat:";
    for (const f32 v : gain) {
        key += std::to_string(std::lround(v * 100.0f)) + ',';
    }
    return key + BakeKey(m);
}

} // namespace

void BakeMultiTexParticles(wem::Document& document, io::IContentProvider* provider,
                           const MdxExportOptions& options, std::map<u32, BakedTexture>& baked,
                           wem::Diagnostics& diagnostics, bool forCorn) {
    if (provider == nullptr || options.effectCards == EffectCardBake::Off) {
        return;
    }
    const auto multiTexture = [](const wem::Node& node) {
        return node.kind == wem::NodeKind::M2ParticleEmitter && !node.removed &&
               Has(std::get<wem::M2ParticleEmitterPayload>(node.payload).flags, Flag::MultiTexture);
    };
    u64 particles = 0;
    for (const wem::Model& model : document.models) {
        for (const wem::Node& node : model.nodes.nodes) {
            particles += multiTexture(node);
        }
    }
    if (particles == 0) {
        return;
    }

    const f32 rate = RateFactor(options.flipbookRate);
    const auto rated = [&](u64 texels) {
        return static_cast<u64>(static_cast<f64>(texels) * rate);
    };
    MultiTexParticleBakeSettings settings;
    settings.flipbook = options.effectCards == EffectCardBake::Flipbook;
    settings.framesPerSecond = kFramesPerSecond * rate;
    settings.minFrames = std::max(static_cast<u32>(static_cast<f32>(kMinFrames) * rate), 2u);
    settings.maxFrames = static_cast<u32>(static_cast<f32>(kMaxFrames) * rate);
    settings.texels = std::clamp(rated(kModelTexelBudget) / particles, rated(kMinParticleTexels),
                                 rated(kMaxParticleTexels));
    settings.halve = options.bakeQuality == BakeQuality::Low;
    if (forCorn) {
        settings.maxVariants = kMaxCornVariants;
        // A CORN effect's `Color` is a float, so the x2/x4 gain the three maps
        // multiply can ride the colour curve whole instead of clamping in the
        // 8-bit sheet. It has to: the client clamps AFTER its colour multiply
        // and the sheet clamps before, which is light WoW draws and the export
        // does not — the void elemental's plume measured 80% of native's level
        // at the same particle count and the same lit area. PRE2 keeps the
        // clamp, having nowhere to put a value past one.
        settings.floatCurves = true;
        settings.ownBlends = true;
    }
    // Flat layers have nothing to move, to vary or to add detail with.
    MultiTexParticleBakeSettings still = settings;
    still.flipbook = false;
    still.maxVariants = 1;
    still.flatLayers = true;
    const std::string stem = document.name.empty() ? std::string("particle") : document.name;

    std::map<u32, std::optional<tx::Texture>> decoded;
    const auto map = [&](u32 index) -> const tx::Texture* {
        if (index >= document.textures.size()) {
            return nullptr;
        }
        auto [it, fresh] = decoded.try_emplace(index);
        if (fresh) {
            it->second = DecodeRgba8(*provider, document.textures[index]);
        }
        return it->second ? &*it->second : nullptr;
    };

    struct Made {
        u32 texture = kInvalidIndex;
        MultiTexParticleSheet sheet;
        std::string first;
        u32 sharing = 0;
    };
    std::map<std::string, Made> made;
    std::vector<std::string> order;
    std::string flat;
    u32 flatCount = 0;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            if (!multiTexture(node)) {
                continue;
            }
            auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            const std::array<const tx::Texture*, 3> maps{map(emitter.texture), map(emitter.texture2),
                                                         map(emitter.texture3)};
            const std::optional<FlatLayers> layers =
                forCorn ? FlatMultiTexLayers(emitter, maps) : std::nullopt;
            if (layers && layers->insideOne) {
                PlayFirstMap(emitter, layers->gain);
                flat = flatCount++ == 0 ? node.name : flat;
                continue;
            }
            const std::string key = layers ? FlatKey(emitter, layers->gain) : BakeKey(emitter);
            auto hit = made.find(key);
            if (hit == made.end()) {
                std::string whyNot;
                std::optional<MultiTexParticleSheet> sheet =
                    BakeMultiTexParticle(emitter, maps, layers ? still : settings, whyNot);
                if (!sheet) {
                    diagnostics.info(
                        wem::DiagCode::LossyKindConversion,
                        "particle emitter '" + node.name +
                            "' multiplies three textures; it was not baked: " + whyNot);
                    continue;
                }
                Made entry;
                entry.first = node.name;
                // Stored as the client multiplies them, with the chain the
                // bake averaged before its clamp.
                entry.texture =
                    AddBakedTexture(document, baked, stem + "_" + node.name,
                                    BakedTexture::WithAuthoredChain(std::move(sheet->pixels),
                                                                    tx::PixelFormat::BC3));
                entry.sheet = std::move(*sheet);
                hit = made.emplace(key, std::move(entry)).first;
                order.push_back(key);
            } else {
                ++hit->second.sharing;
            }
            PlayMultiTexSheet(emitter, hit->second.sheet, hit->second.texture);
            const MultiTexParticleSheet& sheet = hit->second.sheet;
            if (sheet.variants > 1) {
                node.native.set(kM2CornVariantsNative, sheet.variants);
                node.native.set(kM2CornVariantStrideNative, sheet.frames * (sheet.tailRun ? 2 : 1));
            }
            // An alpha-keyed sheet's texels are the key's 0 or 1 already.
            if (forCorn && emitter.blend == 1) {
                node.native.set(kM2CornAlphaKeyedNative, 1);
            }
        }
    }

    if (flatCount > 0) {
        std::string what = "particle emitter '" + flat + "'";
        if (flatCount > 1) {
            what += " (and " + std::to_string(flatCount - 1) + " more)";
        }
        what += ": its two scrolling textures come to one colour, so it draws its first texture and "
                "needs no baked one";
        diagnostics.info(wem::DiagCode::LossyKindConversion, what);
    }
    for (const std::string& key : order) {
        const Made& entry = made.at(key);
        const MultiTexParticleSheet& sheet = entry.sheet;
        std::string what = "particle emitter '" + entry.first + "'";
        if (entry.sharing > 0) {
            what += " (and " + std::to_string(entry.sharing) + " more like it)";
        }
        what += ": its three textures baked into ";
        const u32 runFrames = sheet.frames;
        if (runFrames > 1) {
            what += std::to_string(runFrames) + " frames";
        } else {
            what += "one still";
        }
        what += " of " + std::to_string(sheet.frameWidth) + "x" + std::to_string(sheet.frameHeight);
        if (sheet.tailRun) {
            what += ", and as many again for its tail's cells";
        }
        if (sheet.variants > 1) {
            what += ", in " + std::to_string(sheet.variants) + " variants of its layers";
        }
        const f32 colour = std::max({sheet.colorScale.x, sheet.colorScale.y, sheet.colorScale.z});
        if (colour > 1.0f || sheet.alphaScale > 1.0f) {
            char gain[64];
            std::snprintf(gain, sizeof(gain), "; x%.2f colour and x%.2f alpha ride its curves", colour,
                          sheet.alphaScale);
            what += gain;
        }
        diagnostics.info(wem::DiagCode::LossyKindConversion, what);
    }
}

tx::Texture KeyAlphaChain(const tx::Texture& source) {
    // Each level box-filtered from the unkeyed one above it, then keyed: what
    // the client's filtered sample would test.
    tx::Texture out = tx::Texture::create2D(tx::PixelFormat::RGBA8, source.width(), source.height());
    std::vector<u8> level(source.mipData(0).begin(), source.mipData(0).end());
    u32 w = source.width();
    u32 h = source.height();
    for (u32 l = 0; l < out.mipCount(); ++l) {
        if (l > 0) {
            const u32 nw = std::max(w / 2, 1u);
            const u32 nh = std::max(h / 2, 1u);
            std::vector<u8> next(static_cast<std::size_t>(nw) * nh * 4);
            for (u32 y = 0; y < nh; ++y) {
                for (u32 x = 0; x < nw; ++x) {
                    for (int c = 0; c < 4; ++c) {
                        u32 sum = 0;
                        for (u32 dy = 0; dy < 2; ++dy) {
                            for (u32 dx = 0; dx < 2; ++dx) {
                                const u32 sx = std::min(x * 2 + dx, w - 1);
                                const u32 sy = std::min(y * 2 + dy, h - 1);
                                sum += level[(static_cast<std::size_t>(sy) * w + sx) * 4 + static_cast<std::size_t>(c)];
                            }
                        }
                        next[(static_cast<std::size_t>(y) * nw + x) * 4 + static_cast<std::size_t>(c)] =
                            static_cast<u8>((sum + 2) / 4);
                    }
                }
            }
            level = std::move(next);
            w = nw;
            h = nh;
        }
        const std::span<u8> dst = out.mipData(l);
        for (std::size_t p = 0; p * 4 < dst.size() && p * 4 < level.size(); ++p) {
            for (int c = 0; c < 3; ++c) {
                dst[p * 4 + static_cast<std::size_t>(c)] = level[p * 4 + static_cast<std::size_t>(c)];
            }
            dst[p * 4 + 3] = static_cast<f32>(level[p * 4 + 3]) / 255.0f >= kAlphaKeyRef ? 255 : 0;
        }
    }
    return out;
}

void BakeAlphaKeyParticles(wem::Document& document, io::IContentProvider* provider,
                           std::map<u32, BakedTexture>& baked, wem::Diagnostics& diagnostics) {
    if (provider == nullptr) {
        return;
    }
    const std::string stem = document.name.empty() ? std::string("particle") : document.name;
    std::map<u32, std::optional<u32>> keyed; // source texture -> its keyed copy
    u32 made = 0;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            if (node.kind != wem::NodeKind::M2ParticleEmitter || node.removed) {
                continue;
            }
            auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            if (emitter.blend != 1 || Has(emitter.flags, Flag::MultiTexture) ||
                emitter.texture >= document.textures.size()) {
                continue;
            }
            auto [it, fresh] = keyed.try_emplace(emitter.texture);
            if (fresh) {
                const std::optional<tx::Texture> source = DecodeRgba8(*provider, document.textures[emitter.texture]);
                if (source) {
                    it->second = AddBakedTexture(
                        document, baked, stem + "_" + node.name + "_key",
                        BakedTexture::WithAuthoredChain(KeyAlphaChain(*source), tx::PixelFormat::BC3));
                    ++made;
                } else {
                    diagnostics.info(wem::DiagCode::LossyKindConversion,
                                     "particle emitter '" + node.name +
                                         "' keys its alpha; its texture did not decode, so it draws blended");
                }
            }
            if (it->second) {
                emitter.texture = *it->second;
                node.native.set(kM2CornAlphaKeyedNative, 1);
            }
        }
    }
    if (made > 0) {
        diagnostics.info(wem::DiagCode::LossyKindConversion,
                         std::to_string(made) + " alpha-keyed particle texture(s) keyed at 128/255 for "
                                                "their PopcornFX effects");
    }
}

} // namespace whiteout::flakes
