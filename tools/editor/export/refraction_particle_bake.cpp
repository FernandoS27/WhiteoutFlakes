#include "refraction_particle_bake.h"

#include "corn_bend_map.h"
#include "multitex_layers.h"
#include "texture_bakes.h"

#include <whiteout/models/cross/m2_wc3_emitters.h>
#include <whiteout/models/m2/structures/base.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

namespace tx = ::whiteout::textures;
namespace wem = ::whiteout::models::wem;
using Flag = ::whiteout::m2::ParticleFlag;
using layers::Frame;
using layers::Halton;
using layers::LifetimeTrack;

constexpr f32 kFullTurn = 2.0f * std::numbers::pi_v<f32>;
constexpr f32 kDegree = std::numbers::pi_v<f32> / 180.0f;
/// It turns by less than this over its life, or stands within this: no turn.
constexpr f32 kLeastSpin = 30.0f * kDegree;
constexpr f32 kLeastBase = 10.0f * kDegree;
constexpr f32 kLeastAngle = 3.0f * kDegree;

/// How far the client shifts the scene, as a share of the screen's height, for
/// a height that rises by one over a yard, a yard away: its two-pixel
/// difference (at 1080 lines) refracted at 1/1.33.
constexpr f32 kShiftOfSlope = 4.0f * (1.0f - 1.0f / 1.33f) / 1080.0f;
/// What the client's vertex colour leaves of a height.
constexpr f32 kHeightOfColour = 0.5f;
/// The distance it fades a height out over, in yards.
constexpr f32 kFadeYards = 100.0f;

/// Warcraft III's default camera, in yards.
constexpr f32 kReferenceFar = kDefaultCameraFar / 100.0f;

/// What a scroll must change of a mask, over half the life, to take frames.
constexpr f64 kStill = 0.1;
constexpr u32 kProbe = 16;
/// A bend is smooth: no frame is finer.
constexpr u32 kMaxBendSide = 128;
/// The texels of one model's distortions, and the least and most of one.
constexpr u64 kModelTexelBudget = 1u << 21;
constexpr u64 kMinParticleTexels = 1u << 16;
constexpr u64 kMaxParticleTexels = 1u << 19;

bool Has(u32 flags, Flag bit) {
    return (flags & static_cast<u32>(bit)) != 0;
}

/// A distortion the client draws as one: with the multi-texture flag as well it
/// draws the three textures instead.
bool Distorts(const wem::M2ParticleEmitterPayload& e) {
    return Has(e.flags, Flag::Refraction) && !Has(e.flags, Flag::MultiTexture);
}

/// What one variant draws of the client's random numbers.
struct Draw {
    Vector2f origin[2]{{0, 0}, {0, 0}};
    Vector2f rate[2]{{0, 0}, {0, 0}};
    u32 cell = 0; ///< Where the cells follow no curve.
    f32 angle = 0.0f;
};

struct Mask {
    const tx::Texture* map = nullptr;
    u32 columns = 1;
    u32 rows = 1;
    f32 scale[2]{1.0f, 1.0f};
    f32 life = 1.0f;

    /// The client's mask at @p corner of the quad (0..1, down), before the
    /// distance fades it; nothing past the quad's edge.
    f32 at(const Draw& draw, u32 cell, Vector2f corner, f32 age) const {
        if (corner.x < 0.0f || corner.x > 1.0f || corner.y < 0.0f || corner.y > 1.0f) {
            return 0.0f;
        }
        const f32 column = static_cast<f32>(cell % columns);
        const f32 row = static_cast<f32>(cell / columns);
        f32 mask = 4.0f * SampleBilinear(*map, {(column + corner.x) / static_cast<f32>(columns),
                                                (row + corner.y) / static_cast<f32>(rows)},
                                         true, true)[0];
        for (std::size_t l = 0; l < 2 && mask > 0.0f; ++l) {
            mask *= SampleBilinear(*map, {draw.origin[l].x + draw.rate[l].x * age + corner.x * scale[l],
                                          draw.origin[l].y + draw.rate[l].y * age + corner.y * scale[l]},
                                   true, true)[1 + l];
        }
        return mask;
    }
};

/// The colour and half-extent (yards) the map is baked for: what the particle
/// has where it bends most.
struct Reference {
    f32 colour = 0.0f;
    f32 half = 0.0f;
    f32 aspect = 1.0f; ///< Its width over its height.
};

Reference ReferenceOf(const wem::M2ParticleEmitterPayload& m, bool square, f32 yard) {
    std::vector<std::vector<f32>> reds;
    std::vector<std::vector<f32>> alphas;
    std::vector<std::vector<f32>> scales;
    for (const Vector3f& c : m.colors) {
        reds.push_back({c.x});
    }
    for (const f32 a : m.alphas) {
        alphas.push_back({a});
    }
    for (const Vector2f& s : m.scales) {
        scales.push_back({std::fabs(s.x), std::fabs(s.y)});
    }
    const LifetimeTrack red(m.colorTimes, reds);
    const LifetimeTrack alpha(m.alphaTimes, alphas);
    const LifetimeTrack scale(m.scaleTimes, scales);
    const f32 size = 0.5f * (m.twinkleScale.x + m.twinkleScale.y) / yard;
    constexpr u32 kSteps = 64;
    f64 sum = 0.0;
    f64 squares = 0.0;
    f64 overHalf = 0.0;
    f64 widths = 0.0;
    f64 heights = 0.0;
    for (u32 k = 0; k < kSteps; ++k) {
        const f32 t = (static_cast<f32>(k) + 0.5f) / kSteps;
        const f32 colour =
            std::max(red.at(t, 0, 1.0f), 0.0f) * (M2BendSquares(m.blend) ? std::max(alpha.at(t, 0, 1.0f), 0.0f) : 1.0f);
        const f32 hx = scale.at(t, 0, 0.0f) * size;
        const f32 hy = scale.at(t, 1, 0.0f) * size;
        const f32 half = square ? std::max(hx, hy) : std::sqrt(hx * hy);
        if (half <= 0.0f) {
            continue;
        }
        const f64 weight = static_cast<f64>(colour) * colour;
        sum += colour;
        squares += weight;
        overHalf += weight / half;
        widths += weight * hx;
        heights += weight * hy;
    }
    Reference out;
    if (sum > 0.0 && overHalf > 0.0) {
        out.colour = static_cast<f32>(squares / sum);
        out.half = static_cast<f32>(squares / overHalf);
        out.aspect = heights > 0.0 && widths > 0.0 ? static_cast<f32>(widths / heights) : 1.0f;
    }
    return out;
}

/// Root mean square of @p mask at @p age, and of its change to @p later.
std::pair<f64, f64> Motion(const Mask& mask, const Draw& draw, u32 cell, f32 age, f32 later) {
    f64 whole = 0.0;
    f64 moved = 0.0;
    for (u32 y = 0; y < kProbe; ++y) {
        for (u32 x = 0; x < kProbe; ++x) {
            const Vector2f corner{(static_cast<f32>(x) + 0.5f) / kProbe, (static_cast<f32>(y) + 0.5f) / kProbe};
            const f64 a = mask.at(draw, cell, corner, age);
            const f64 b = mask.at(draw, cell, corner, later);
            whole += a * a;
            moved += (b - a) * (b - a);
        }
    }
    return {std::sqrt(whole / (kProbe * kProbe)), std::sqrt(moved / (kProbe * kProbe))};
}

/// The client's height remap: a height past the middle falls again.
f32 Fold(f32 height) {
    return height > 0.5f ? 0.5f / height : 2.0f * height;
}

} // namespace

BendStance M2BendStance(const wem::M2ParticleEmitterPayload& e) {
    // The client turns no particle without a spin, whatever its base.
    const bool spins = e.spin != 0.0f || e.spinVariation != 0.0f;
    const f32 turns = (std::fabs(e.spin) + std::fabs(e.spinVariation)) * std::max(e.lifespan, 0.0f);
    if (Has(e.flags, Flag::VelocityOrient) || turns > kLeastSpin) {
        return {BendTurn::Live};
    }
    if (spins && (std::fabs(e.baseSpinVariation) > kLeastBase ||
                  (Has(e.flags, Flag::NegateSpinRandom) && std::fabs(e.baseSpin) > kLeastBase))) {
        return {BendTurn::AtBirth};
    }
    if (Has(e.flags, Flag::XYQuad)) {
        return {BendTurn::Live};
    }
    const f32 angle = spins ? std::remainder(e.baseSpin + e.spin * e.lifespan * 0.5f, kFullTurn) : 0.0f;
    return {BendTurn::Fixed, std::fabs(angle) > kLeastAngle ? angle : 0.0f};
}

bool M2BendSquares(u32 blend) {
    return blend != 3 && blend != 7;
}

std::optional<BendMap> BakeBendMap(const wem::M2ParticleEmitterPayload& m, const tx::Texture& map,
                                   const BendMapSettings& settings, std::string& whyNot) {
    whyNot = "it bends the scene by nothing";
    if (map.width() == 0 || map.height() == 0) {
        return std::nullopt;
    }
    const BendStance stance = M2BendStance(m);
    const Reference reference = ReferenceOf(m, stance.turned(), settings.yard);
    if (reference.colour <= 0.0f) {
        return std::nullopt;
    }
    Mask mask;
    mask.map = &map;
    mask.columns = std::max<u32>(m.columns, 1);
    mask.rows = std::max<u32>(m.rows, 1);
    mask.scale[0] = m.texture2Scale;
    mask.scale[1] = m.texture3Scale;
    mask.life = std::max(m.lifespan, 1e-3f);
    const layers::CellCurve cells = layers::HeadCells(m);
    const f32 middle = ::whiteout::models::cross::M2EmitterMiddleTime(m);
    const auto cellAt = [&](const Draw& draw, f32 t) { return cells.sweep ? draw.cell : cells.at(t); };

    // One particle for all: of a spread of origins, the one whose mask weighs
    // what they do on average.
    const Vector2f mids[2] = {m.texture2ScrollMid, m.texture3ScrollMid};
    const Vector2f ranges[2] = {m.texture2ScrollRange, m.texture3ScrollRange};
    const auto drawn = [&](u32 k) {
        Draw draw;
        draw.origin[0] = {Halton(k, 2), Halton(k, 3)};
        draw.origin[1] = {Halton(k, 5), Halton(k, 7)};
        for (std::size_t l = 0; l < 2; ++l) {
            draw.rate[l] = layers::RepresentativeRate(mids[l], ranges[l]);
        }
        return draw;
    };
    std::vector<f64> weights;
    f64 mean = 0.0;
    for (u32 k = 1; k <= layers::kCandidates; ++k) {
        const Draw draw = drawn(k);
        weights.push_back(Motion(mask, draw, cellAt(draw, middle), middle * mask.life, middle * mask.life).first);
        mean += weights.back() / layers::kCandidates;
    }
    if (mean <= 0.0) {
        return std::nullopt;
    }
    const auto nearest = std::min_element(weights.begin(), weights.end(), [&](f64 a, f64 b) {
        return std::fabs(a - mean) < std::fabs(b - mean);
    });
    const Draw representative = drawn(static_cast<u32>(nearest - weights.begin()) + 1);

    // Frames as a multi-texture particle's: a step of the life where the
    // layers move, or the particle's own cells.
    const u32 visited = cells.sweep ? 1 : layers::CellsVisited(cells);
    const u32 cellFrames =
        visited > 1 ? layers::Pow2Ceil(static_cast<f32>(std::min(visited, layers::kMaxSheetFrames))) : 1;
    const auto [whole, moved] =
        Motion(mask, representative, cellAt(representative, middle), 0.25f * mask.life, 0.75f * mask.life);
    const bool frozen = !settings.flipbook || moved <= kStill * whole;
    u32 frames = cellFrames;
    if (!frozen) {
        frames = std::clamp(layers::NearestPow2(mask.life * settings.framesPerSecond), settings.minFrames,
                            std::max(settings.maxFrames, settings.minFrames));
        frames = std::min(std::max(frames, cellFrames), layers::kMaxSheetFrames);
    }

    u32 variants = std::max<u32>(settings.maxVariants, 1);
    while (variants > 1 && static_cast<u64>(variants) * frames * layers::kMinVariantSide * layers::kMinVariantSide >
                               settings.texels) {
        variants /= 2;
    }
    std::vector<Draw> draws(variants, representative);
    for (u32 v = 0; v < variants; ++v) {
        Draw& draw = draws[v];
        // A particle that turns as it lives turns one picture.
        if (stance.turn != BendTurn::Live && v > 0) {
            draw = drawn(layers::kCandidates + v);
            for (u32 l = 0; l < 2; ++l) {
                const f32 r = 2.0f * Halton(v, l == 0 ? 11 : 13) - 1.0f;
                draw.rate[l] = {mids[l].x + r * ranges[l].x, mids[l].y + r * ranges[l].y};
            }
            draw.cell = v % cells.count;
        }
        draw.angle = stance.turn == BendTurn::Fixed
                         ? stance.angle
                         : kFullTurn * static_cast<f32>(v) / static_cast<f32>(variants);
    }

    f32 detailW = static_cast<f32>(std::max<u32>(map.width() / mask.columns, 1));
    f32 detailH = static_cast<f32>(std::max<u32>(map.height() / mask.rows, 1));
    for (const f32 scale : mask.scale) {
        detailW = std::max(detailW, static_cast<f32>(map.width()) * scale);
        detailH = std::max(detailH, static_cast<f32>(map.height()) * scale);
    }
    if (stance.turned()) {
        detailW = detailH = std::max(detailW, detailH);
    }
    u32 width = std::clamp(layers::Pow2Ceil(detailW), layers::kMinFrameSide, kMaxBendSide);
    u32 height = std::clamp(layers::Pow2Ceil(detailH), layers::kMinFrameSide, kMaxBendSide);
    const u32 total = frames * variants;
    while (static_cast<u64>(total) * width * height > settings.texels &&
           std::max(width, height) > layers::kMinFrameSide) {
        (width >= height ? width : height) /= 2;
    }
    if (settings.halve) {
        width = std::max(width / 2, 8u);
        height = std::max(height / 2, 8u);
    }
    // The heights stand at the corners of a grid this much finer.
    const u32 fineX = detailW > static_cast<f32>(width) ? 2 : 1;
    const u32 fineY = detailH > static_cast<f32>(height) ? 2 : 1;
    const u32 columns = layers::SquarestColumns(total, width, height);
    const u32 sheetW = columns * width;
    const u32 sheetH = total / columns * height;

    // The quad: square where what it shows is turned, and as large as holds it.
    const bool square = stance.turned();
    const f32 across = square ? std::max(1.0f, 1.0f / reference.aspect) : 1.0f;
    const f32 down = square ? std::max(1.0f, reference.aspect) : 1.0f;
    const f32 stretch = square ? 1.0f : std::sqrt(reference.aspect);
    const f32 halfX = reference.half * stretch;
    const f32 halfY = reference.half / stretch;

    const bool squares = M2BendSquares(m.blend);
    const f32 fade = 1.0f - kReferenceFar / kFadeYards;
    const f32 reach = squares ? fade * fade : fade;
    const f32 level = kHeightOfColour * reference.colour * reach;
    // A height's rise over a texel, as a share of the most Warcraft III bends.
    const f32 ofSlope = kShiftOfSlope * kReferenceFar / kBendOfScreen;
    const f32 perRiseX = ofSlope * static_cast<f32>(width) / (2.0f * halfX) * kBendAcross;
    const f32 perRiseY = ofSlope * static_cast<f32>(height) / (2.0f * halfY);

    const std::vector<Frame> schedule = layers::Schedule(frames, middle);
    std::vector<Vector2f> bends(static_cast<std::size_t>(sheetW) * sheetH);
    const u32 pointsX = width * fineX + 1;
    const u32 pointsY = height * fineY + 1;
    std::vector<f32> heights(static_cast<std::size_t>(pointsX) * pointsY);
    f32 peak = 0.0f;
    f64 asked = 0.0;
    f64 lost = 0.0;
    for (u32 v = 0; v < variants; ++v) {
        const f32 c = std::cos(draws[v].angle);
        const f32 s = std::sin(draws[v].angle);
        for (u32 f = 0; f < frames; ++f) {
            const u32 cell = cellAt(draws[v], schedule[f].at);
            const f32 age = (frozen ? middle : schedule[f].at) * mask.life;
            for (u32 y = 0; y < pointsY; ++y) {
                for (u32 x = 0; x < pointsX; ++x) {
                    const f32 right = 2.0f * static_cast<f32>(x) / static_cast<f32>(pointsX - 1) - 1.0f;
                    const f32 up = 1.0f - 2.0f * static_cast<f32>(y) / static_cast<f32>(pointsY - 1);
                    const Vector2f corner{0.5f + 0.5f * across * (right * c + up * s),
                                          0.5f - 0.5f * down * (up * c - right * s)};
                    const f32 value = mask.at(draws[v], cell, corner, age);
                    heights[static_cast<std::size_t>(y) * pointsX + x] = Fold(level * (squares ? value * value : value));
                }
            }
            const u32 frame = v * frames + f;
            const u32 x0 = frame % columns * width;
            const u32 y0 = frame / columns * height;
            for (u32 y = 0; y < height; ++y) {
                for (u32 x = 0; x < width; ++x) {
                    const auto point = [&](u32 dx, u32 dy) {
                        return heights[static_cast<std::size_t>(y * fineY + dy) * pointsX + x * fineX + dx];
                    };
                    // The client bends nothing beside a height of none.
                    bool drawnHere = true;
                    for (u32 dy = 0; dy <= fineY; ++dy) {
                        for (u32 dx = 0; dx <= fineX; ++dx) {
                            drawnHere = drawnHere && point(dx, dy) > 0.0f;
                        }
                    }
                    if (!drawnHere) {
                        continue;
                    }
                    f32 riseX = 0.0f;
                    f32 riseY = 0.0f;
                    for (u32 dy = 0; dy <= fineY; ++dy) {
                        riseX += (point(fineX, dy) - point(0, dy)) / static_cast<f32>(fineY + 1);
                    }
                    for (u32 dx = 0; dx <= fineX; ++dx) {
                        riseY += (point(dx, fineY) - point(dx, 0)) / static_cast<f32>(fineX + 1);
                    }
                    const Vector2f bend{riseX * perRiseX, riseY * perRiseY};
                    const f32 length = std::hypot(bend.x, bend.y);
                    const f32 held = HeldBend(length);
                    const f32 keep = length > 0.0f ? held / length : 0.0f;
                    asked += length;
                    lost += length - held;
                    Vector2f& texel = bends[static_cast<std::size_t>(y0 + y) * sheetW + x0 + x];
                    texel = {bend.x * keep, bend.y * keep};
                    peak = std::max({peak, std::fabs(texel.x), std::fabs(texel.y)});
                }
            }
        }
    }
    if (peak < kLeastBend) {
        return std::nullopt;
    }

    BendMap out;
    out.held = lost > 0.1 * asked;
    out.gain = peak * reference.half / (kReferenceFar * reach * reference.colour);
    MultiTexParticleSheet& sheet = out.sheet;
    sheet.pixels = tx::Texture::create2D(tx::PixelFormat::RGBA8, sheetW, sheetH);
    u32 levelW = sheetW;
    u32 levelH = sheetH;
    for (u32 l = 0; l < sheet.pixels.mipCount(); ++l) {
        if (l > 0) {
            const u32 nextW = std::max(levelW / 2, 1u);
            const u32 nextH = std::max(levelH / 2, 1u);
            std::vector<Vector2f> next(static_cast<std::size_t>(nextW) * nextH);
            for (u32 y = 0; y < nextH; ++y) {
                for (u32 x = 0; x < nextW; ++x) {
                    Vector2f& texel = next[static_cast<std::size_t>(y) * nextW + x];
                    for (u32 k = 0; k < 4; ++k) {
                        const u32 sx = std::min(x * 2 + k % 2, levelW - 1);
                        const u32 sy = std::min(y * 2 + k / 2, levelH - 1);
                        const Vector2f& from = bends[static_cast<std::size_t>(sy) * levelW + sx];
                        texel = {texel.x + 0.25f * from.x, texel.y + 0.25f * from.y};
                    }
                }
            }
            bends = std::move(next);
            levelW = nextW;
            levelH = nextH;
        }
        const std::span<u8> dst = sheet.pixels.mipData(l);
        for (std::size_t at = 0; at < bends.size() && at * 4 < dst.size(); ++at) {
            dst[at * 4] = BendByte(bends[at].x, peak);
            dst[at * 4 + 1] = BendByte(bends[at].y, peak);
            dst[at * 4 + 2] = dst[at * 4 + 3] = 255;
        }
    }
    sheet.pixels.setSrgb(false);
    sheet.columns = columns;
    sheet.rows = total / columns;
    sheet.frames = frames;
    sheet.variants = variants;
    sheet.floatCurves = true;
    sheet.blend = m.blend;
    sheet.frameWidth = width;
    sheet.frameHeight = height;
    for (const Frame& frame : schedule) {
        sheet.frameStarts.push_back(frame.start);
    }
    whyNot.clear();
    return out;
}

namespace {

/// Everything `BakeBendMap` reads.
std::string BendKey(const wem::M2ParticleEmitterPayload& m) {
    layers::BakeKeyText key;
    const u32 read = static_cast<u32>(Flag::VelocityOrient) | static_cast<u32>(Flag::NegateSpinRandom) |
                     static_cast<u32>(Flag::XYQuad) | static_cast<u32>(Flag::ChooseRandomTexture);
    for (const u32 v : {m.texture, m.flags & read, m.blend, m.rows, m.columns}) {
        key.Put(v);
    }
    for (const f32 v :
         {m.lifespan, m.texture2Scale, m.texture3Scale, m.texture2ScrollMid.x, m.texture2ScrollMid.y,
          m.texture3ScrollMid.x, m.texture3ScrollMid.y, m.texture2ScrollRange.x, m.texture2ScrollRange.y,
          m.texture3ScrollRange.x, m.texture3ScrollRange.y, m.baseSpin, m.baseSpinVariation, m.spin, m.spinVariation,
          m.twinkleScale.x, m.twinkleScale.y, ::whiteout::models::cross::M2EmitterMiddleTime(m)}) {
        key.Put(v);
    }
    std::vector<f32> values;
    for (const Vector3f& c : m.colors) {
        values.push_back(c.x);
    }
    for (const Vector2f& s : m.scales) {
        values.push_back(s.x);
        values.push_back(s.y);
    }
    key.Put(values);
    for (const std::vector<f32>* track : {&m.colorTimes, &m.alphaTimes, &m.alphas, &m.scaleTimes, &m.headCellTimes}) {
        key.Put(*track);
    }
    key.Put(m.headCells);
    return key.Text();
}

} // namespace

void BakeDistortionParticles(wem::Document& document, io::IContentProvider* provider,
                             const MdxExportOptions& options, std::map<u32, BakedTexture>& baked,
                             wem::Diagnostics& diagnostics) {
    if (provider == nullptr || options.effectCards == EffectCardBake::Off) {
        return;
    }
    const auto distorts = [](const wem::Node& node) {
        return node.kind == wem::NodeKind::M2ParticleEmitter && !node.removed &&
               Distorts(std::get<wem::M2ParticleEmitterPayload>(node.payload));
    };
    u64 particles = 0;
    for (const wem::Model& model : document.models) {
        for (const wem::Node& node : model.nodes.nodes) {
            particles += distorts(node);
        }
    }
    if (particles == 0) {
        return;
    }
    const f32 rate = layers::RateFactor(options.flipbookRate);
    const auto rated = [&](u64 texels) { return static_cast<u64>(static_cast<f64>(texels) * rate); };
    BendMapSettings settings;
    settings.flipbook = options.effectCards == EffectCardBake::Flipbook;
    settings.framesPerSecond *= rate;
    settings.minFrames = std::max(static_cast<u32>(static_cast<f32>(settings.minFrames) * rate), 2u);
    settings.maxFrames = static_cast<u32>(static_cast<f32>(settings.maxFrames) * rate);
    settings.texels = std::clamp(rated(kModelTexelBudget) / particles, rated(kMinParticleTexels),
                                 rated(kMaxParticleTexels));
    settings.halve = options.bakeQuality == BakeQuality::Low;
    settings.yard = wem::RescaleFactorBetween(wem::ProfileId::Wow, document.defaultProfile);
    const std::string stem = document.name.empty() ? std::string("particle") : document.name;

    std::map<u32, std::optional<tx::Texture>> decoded;
    struct Made {
        u32 texture = wem::kInvalidIndex;
        BendMap bend;
        std::string first;
        u32 sharing = 0;
    };
    std::map<std::string, Made> made;
    std::vector<std::string> order;
    for (wem::Model& model : document.models) {
        for (wem::Node& node : model.nodes.nodes) {
            if (!distorts(node)) {
                continue;
            }
            auto& emitter = std::get<wem::M2ParticleEmitterPayload>(node.payload);
            const std::string key = BendKey(emitter);
            auto hit = made.find(key);
            if (hit == made.end()) {
                auto [map, fresh] = decoded.try_emplace(emitter.texture);
                if (fresh && emitter.texture < document.textures.size()) {
                    map->second = DecodeRgba8(*provider, document.textures[emitter.texture]);
                }
                const std::string who = "distortion particle emitter '" + node.name + "'";
                if (!map->second) {
                    diagnostics.info(wem::DiagCode::LossyKindConversion,
                                     who + " was not baked: its texture did not decode");
                    continue;
                }
                std::string whyNot;
                std::optional<BendMap> bend = BakeBendMap(emitter, *map->second, settings, whyNot);
                if (!bend) {
                    diagnostics.info(wem::DiagCode::LossyKindConversion, who + ": " + whyNot);
                    node.flags |= wem::NodeFlags::Hidden;
                    continue;
                }
                Made entry;
                entry.first = node.name;
                entry.texture = AddBakedTexture(
                    document, baked, stem + "_" + node.name + "_bend",
                    BakedTexture::WithAuthoredChain(std::move(bend->sheet.pixels), tx::PixelFormat::BC5));
                entry.bend = std::move(*bend);
                hit = made.emplace(key, std::move(entry)).first;
                order.push_back(key);
            } else {
                ++hit->second.sharing;
            }
            const MultiTexParticleSheet& sheet = hit->second.bend.sheet;
            PlayMultiTexSheet(emitter, sheet, hit->second.texture);
            node.native.set(kM2CornBendNative, std::bit_cast<u32>(hit->second.bend.gain));
            if (sheet.variants > 1) {
                node.native.set(kM2CornVariantsNative, sheet.variants);
                node.native.set(kM2CornVariantStrideNative, sheet.frames);
            }
        }
    }
    for (const std::string& key : order) {
        const Made& entry = made.at(key);
        const MultiTexParticleSheet& sheet = entry.bend.sheet;
        std::string what = "distortion particle emitter '" + entry.first + "'";
        if (entry.sharing > 0) {
            what += " (and " + std::to_string(entry.sharing) + " more like it)";
        }
        what += ": how it bends the scene baked into " +
                (sheet.frames > 1 ? std::to_string(sheet.frames) + " frames" : std::string("one still")) + " of " +
                std::to_string(sheet.frameWidth) + "x" + std::to_string(sheet.frameHeight);
        if (sheet.variants > 1) {
            what += ", in " + std::to_string(sheet.variants) + " variants";
        }
        if (entry.bend.held) {
            what += "; it is stronger than Warcraft III's gets, and held to that";
        }
        diagnostics.info(wem::DiagCode::LossyKindConversion, what);
    }
}

} // namespace whiteout::flakes
