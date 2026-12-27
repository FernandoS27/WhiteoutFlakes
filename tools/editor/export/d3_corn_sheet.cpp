#include "d3_corn_sheet.h"

#include "texture_bakes.h"

#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace whiteout::flakes {

namespace {

namespace pd3 = ::whiteout::flakes::renderer::particle::d3;
namespace tx = ::whiteout::textures;
using Rgba = std::array<f32, 4>;

/// A cell's longer side, in texels; the sheet's, at most.
constexpr u32 kMaxCell = 128;
constexpr u32 kMinCell = 8;
constexpr u32 kMaxSheet = 2048;
/// The flip-book frames kept (a longer sheet is stepped through), the phase
/// samples of a moving stage at most, and the cells of both together.
constexpr u32 kMaxFrames = 64;
constexpr u32 kPhaseSamples = 16;
constexpr u32 kMaxCells = 256;
/// What the phases are chosen by: the motion at this many times, on a grid of
/// this many points a side; and the share of it a still may miss, or a fade's
/// contrast lose.
constexpr u32 kPhaseTimes = 64;
constexpr u32 kPhaseGrid = 24;
constexpr f32 kPhaseMiss = 0.05f;
constexpr f32 kTwoPi = 6.28318530717958647692f;

/// One positional uv set: the layer that states its transform, its texture,
/// and the base rectangle its coordinates are built over (stage 0's tile; the
/// unit square for any other set, `d3_quad_build.cpp`).
struct Set {
    const pd3::MaterialLayer* layer = nullptr;
    const tx::Texture* image = nullptr;
    f32 extU = 1.0f;
    f32 extV = 1.0f;
};

/// Does @p L move under mode 2?
bool Moves(const pd3::MaterialLayer& L) {
    return L.uv.mode == io::D3UvMode::ScaleRotateScroll &&
           (L.uv.scrollPerSec.x != 0.0f || L.uv.scrollPerSec.y != 0.0f || L.uv.rotatePerSec != 0.0f);
}

bool Flips(const pd3::MaterialLayer& L) {
    return L.uv.mode == io::D3UvMode::Anim2D && L.atlas && L.atlas->frames.size() >= 2;
}

/// The longest of a moving stage's periods, and whether the others divide it.
f32 PeriodOf(const pd3::MaterialLayer& L, bool& commensurate) {
    std::vector<f32> periods;
    if (L.uv.scrollPerSec.x != 0.0f)
        periods.push_back(1.0f / std::fabs(L.uv.scrollPerSec.x));
    if (L.uv.scrollPerSec.y != 0.0f)
        periods.push_back(1.0f / std::fabs(L.uv.scrollPerSec.y));
    if (L.uv.rotatePerSec != 0.0f)
        periods.push_back(kTwoPi / std::fabs(L.uv.rotatePerSec));
    const f32 longest = periods.empty() ? 0.0f : *std::max_element(periods.begin(), periods.end());
    commensurate = true;
    for (const f32 p : periods) {
        const f32 ratio = longest / p;
        commensurate = commensurate && std::fabs(ratio - std::round(ratio)) < 0.02f * ratio;
    }
    return longest;
}

/// The rate jitter of @p L's fastest motion, as a fraction of its rate.
f32 JitterOf(const pd3::MaterialLayer& L) {
    const f32 u = std::fabs(L.uv.scrollPerSec.x);
    const f32 v = std::fabs(L.uv.scrollPerSec.y);
    const f32 r = std::fabs(L.uv.rotatePerSec) / kTwoPi;
    if (u >= v && u >= r && u > 0.0f)
        return L.uv.scrollJitter.x / L.uv.scrollPerSec.x;
    if (v >= r && v > 0.0f)
        return L.uv.scrollJitter.y / L.uv.scrollPerSec.y;
    return r > 0.0f ? L.uv.rotateJitter / L.uv.rotatePerSec : 0.0f;
}

/// Set @p s's six affine coefficients for a cell: the flip-book frame @p frame
/// where it plays one, the phase @p phase (of @p period seconds) where it
/// moves, its initial state otherwise; the base rectangle folded in
/// (`LayerAffines`).
void SetAffine(const Set& set, bool isFlip, u32 frame, bool isPhase, f32 phase, f32 period, f32 (&a)[6]) {
    a[0] = 1.0f;
    a[1] = 0.0f;
    a[2] = 0.0f;
    a[3] = 0.0f;
    a[4] = 1.0f;
    a[5] = 0.0f;
    const pd3::MaterialLayer& L = *set.layer;
    if (L.uv.mode == io::D3UvMode::Anim2D) {
        if (L.atlas && !L.atlas->frames.empty()) {
            const auto& frames = L.atlas->frames;
            const i32 count = static_cast<i32>(frames.size());
            const i32 k = isFlip ? std::min(static_cast<i32>(frame), count - 1)
                                 : std::clamp(L.atlasFrameBase, 0, count - 1);
            a[2] = frames[static_cast<usize>(k)].x;
            a[5] = frames[static_cast<usize>(k)].y;
            if (L.uv.atlasScale) {
                a[0] = frames[0].z;
                a[4] = frames[0].w;
            }
        }
    } else {
        f32 u = L.uv.offset.x;
        f32 v = L.uv.offset.y;
        f32 rot = L.uv.rotate;
        if (isPhase) {
            // A random starting phase is the particle's to draw; the cells
            // start at 0 and its own phase picks among them.
            u = (L.uv.randomPhaseU ? 0.0f : u) + L.uv.scrollPerSec.x * phase * period;
            v = (L.uv.randomPhaseV ? 0.0f : v) + L.uv.scrollPerSec.y * phase * period;
            rot = io::D3WrapAngle(rot + L.uv.rotatePerSec * phase * period);
        }
        io::D3UvAffineAt(L.uv, u, v, rot, a);
    }
    a[0] *= set.extU;
    a[3] *= set.extU;
    a[1] *= set.extV;
    a[4] *= set.extV;
}

Rgba Sample(const Set& set, f32 u, f32 v) {
    if (set.image == nullptr || set.image->width() == 0 || set.image->height() == 0)
        return {1.0f, 1.0f, 1.0f, 1.0f};
    const u32 wrap = set.layer->wrapFlags;
    return SampleBilinear(*set.image, {u, v}, (wrap & 0x1u) != 0, (wrap & 0x2u) != 0);
}

u8 Byte(f32 v) {
    return static_cast<u8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

/// How the moving stage's cells follow its motion.
struct Phases {
    u32 count = 1;
    bool fade = false;
};

/// The fewest cells that, faded one into the next, miss the motion by no more
/// than @p stepped cells that are not, and keep its contrast; the stepped ones
/// where none do (two noises averaged are a duller one), a still where the
/// motion hardly shows. @p texelAt is a point's texel at a phase in [0, 1],
/// @p look what the pixel shows of a texel.
template <class TexelAt, class Look>
Phases PhasesFor(u32 stepped, const TexelAt& texelAt, const Look& look) {
    constexpr usize kPoints = static_cast<usize>(kPhaseGrid) * kPhaseGrid;
    using Points = std::array<Rgba, kPoints>;
    const auto texels = [&](f32 at) {
        Points all;
        for (usize i = 0; i < kPoints; ++i)
            all[i] = texelAt((static_cast<f32>(i % kPhaseGrid) + 0.5f) / static_cast<f32>(kPhaseGrid),
                             (static_cast<f32>(i / kPhaseGrid) + 0.5f) / static_cast<f32>(kPhaseGrid), at);
        return all;
    };
    // The spread of the points around their mean.
    const auto contrast = [](const Points& all) {
        f64 out = 0.0;
        for (usize n = 0; n < 4; ++n) {
            f64 sum = 0.0;
            f64 square = 0.0;
            for (const Rgba& c : all) {
                sum += c[n];
                square += static_cast<f64>(c[n]) * c[n];
            }
            out += square - sum * sum / static_cast<f64>(kPoints);
        }
        return out;
    };
    // Between the cells' own times, or stepping would look better than it is.
    const auto timeOf = [](u32 j) { return (static_cast<f32>(j) + 0.5f) / static_cast<f32>(kPhaseTimes); };
    std::vector<Points> truth;
    f64 signal = 0.0;
    f64 trueContrast = 0.0;
    for (u32 j = 0; j < kPhaseTimes; ++j) {
        Points& all = truth.emplace_back(texels(timeOf(j)));
        for (Rgba& c : all) {
            c = look(c);
            for (const f32 v : c)
                signal += static_cast<f64>(v) * v;
        }
        trueContrast += contrast(all);
    }
    struct Drawn {
        f64 miss = 0.0;
        f64 contrast = 0.0;
    };
    const auto drawn = [&](Phases phases) {
        std::vector<Points> cells;
        for (u32 k = 0; k <= phases.count; ++k)
            cells.push_back(texels(static_cast<f32>(k) / static_cast<f32>(phases.count)));
        Drawn out;
        Points all;
        for (u32 j = 0; j < kPhaseTimes; ++j) {
            const f32 at = timeOf(j) * static_cast<f32>(phases.count);
            const u32 k = std::min(static_cast<u32>(at), phases.count - 1);
            const f32 t = phases.fade ? at - static_cast<f32>(k) : 0.0f;
            for (usize i = 0; i < kPoints; ++i) {
                for (usize n = 0; n < 4; ++n)
                    all[i][n] = std::lerp(cells[k][i][n], cells[k + 1][i][n], t);
                all[i] = look(all[i]);
                for (usize n = 0; n < 4; ++n) {
                    const f64 d = all[i][n] - truth[j][i][n];
                    out.miss += d * d;
                }
            }
            out.contrast += contrast(all);
        }
        return out;
    };
    if (drawn({1, false}).miss <= signal * kPhaseMiss * kPhaseMiss)
        return {1, false};
    const f64 allowed = drawn({stepped, false}).miss;
    // A fade takes a cell more than its phases.
    for (u32 count = 2; count + 1 < stepped; ++count) {
        const Drawn d = drawn({count, true});
        if (d.miss <= allowed && d.contrast >= trueContrast * (1.0 - kPhaseMiss) * (1.0 - kPhaseMiss))
            return {count, true};
    }
    return {stepped, false};
}

} // namespace

void D3CornBlend(const pd3::MaterialDesc& m, D3CornSheet& s) {
    using io::D3ParticleProgram;
    constexpr u32 kOne = 2, kSrcAlpha = 5, kInvSrcAlpha = 6, kBlendFactor = 11;
    // A premultiplied pass (`pmaMode`) writes `C·a` and then the alpha its
    // destination factor reads: 1 is an over, 2 an add, 3 an over again.
    if (m.program == D3ParticleProgram::BlendAdd) {
        // Two premultiplied layers summed, the base's coverage in the alpha.
        s.colourTimesAlpha = true;
        s.blend = m.pmaMode == 2 || (m.blendSrc == kOne && m.blendDst == kOne) ? "AdditiveNoAlpha"
                                                                                 : "PremultipliedAlpha";
        return;
    }
    if (m.pmaMode == 1 || m.pmaMode == 3) {
        s.blend = "AlphaBlend";
        return;
    }
    if (m.pmaMode == 2) {
        s.blend = {};
        return;
    }
    if (!m.blendEnable) {
        s.blend = "AlphaBlend";
        s.notes.push_back("its unblended pass is drawn alpha blended");
        return;
    }
    if (m.blendSrc == kSrcAlpha && m.blendDst == kOne) {
        s.blend = {};
    } else if (m.blendSrc == kSrcAlpha && m.blendDst == kInvSrcAlpha) {
        s.blend = "AlphaBlend";
    } else if (m.blendSrc == kOne && m.blendDst == kInvSrcAlpha) {
        s.blend = "PremultipliedAlpha";
    } else if (m.blendSrc == kOne && m.blendDst == kOne) {
        s.blend = "AdditiveNoAlpha";
    } else if (m.blendSrc == kBlendFactor) {
        s.blend = m.blendDst == kOne ? std::string() : "AlphaBlend";
    } else {
        s.blend = "AlphaBlend";
        s.notes.push_back("its blend (" + std::to_string(m.blendSrc) + ", " + std::to_string(m.blendDst) +
                          ") is drawn alpha blended");
    }
}

D3CornSheetBake BakeD3CornSheet(const pd3::MaterialDesc& m, const D3CornTextureFetch& texture) {
    D3CornSheetBake out;
    D3CornSheet& s = out.sheet;
    D3CornBlend(m, s);
    s.distortion = m.distortion;
    // `saturate((sceneDepth - viewDepth) / 2)`, in the scene's units.
    s.softness = m.softFade ? 2.0f : 0.0f;

    // The flow maps distort the others' coordinates and draw nothing of their
    // own; the bake samples the others undistorted.
    const auto isFlow = [&](u32 i) {
        return m.flowFirst >= 0 && static_cast<i32>(i) >= m.flowFirst && static_cast<i32>(i) <= m.flowLast;
    };
    if (m.flowFirst >= 0)
        s.notes.push_back("its flow-map distortion is not written");
    s.erosion = m.erosion;
    s.erosionVertexFirst = m.alphaVcolFirst;

    std::array<Set, pd3::MaterialDesc::kMaxLayers> sets;
    for (u32 k = 0; k < pd3::MaterialDesc::kMaxLayers; ++k) {
        if (m.setLayer[k] < 0)
            continue;
        const pd3::MaterialLayer& L = m.layers[static_cast<usize>(m.setLayer[k])];
        sets[k].layer = &L;
        sets[k].image = L.textureSno >= 0 && texture ? texture(L.textureSno) : nullptr;
    }
    // The base rectangle and the quad's aspect: stage 0's tile, read off its
    // sheet whatever its uv mode.
    const Set& base = sets[0];
    if (base.layer != nullptr && base.layer->atlas && !base.layer->atlas->frames.empty()) {
        const Vector2f tile = base.layer->atlas->TileSize();
        sets[0].extU = tile.x;
        sets[0].extV = tile.y;
        const f32 wpx = tile.x * static_cast<f32>(base.layer->atlas->width);
        const f32 hpx = tile.y * static_cast<f32>(base.layer->atlas->height);
        if (wpx > 1e-6f && hpx > 1e-6f)
            s.aspect = hpx / wpx;
    }

    // The two dimensions: the first set that plays a flip-book, the first that
    // moves. Any other of either holds its first state.
    i32 flipSet = -1;
    i32 moveSet = -1;
    for (u32 k = 0; k < pd3::MaterialDesc::kMaxLayers; ++k) {
        if (sets[k].layer == nullptr || isFlow(static_cast<u32>(m.setLayer[k])))
            continue;
        if (Flips(*sets[k].layer)) {
            if (flipSet < 0)
                flipSet = static_cast<i32>(k);
            else
                s.notes.push_back("its second flip-book holds its first frame");
        } else if (Moves(*sets[k].layer)) {
            if (moveSet < 0)
                moveSet = static_cast<i32>(k);
            else
                s.notes.push_back("its second scrolling layer holds still");
        }
    }
    if (flipSet >= 0) {
        const pd3::MaterialLayer& L = *sets[static_cast<usize>(flipSet)].layer;
        s.flipCount = static_cast<u32>(L.atlas->frames.size());
        s.frameStep = (s.flipCount + kMaxFrames - 1) / kMaxFrames;
        s.frames = (s.flipCount + s.frameStep - 1) / s.frameStep;
        s.flipRate = L.atlasRate;
        s.flipRateJitter = L.atlasRateJitter;
        s.flipBase = L.atlasFrameBase;
        s.flipRange = L.atlasFrameRange;
        s.flipLoops = L.atlasLoops;
        if (s.frameStep > 1)
            s.notes.push_back("its flip-book of " + std::to_string(s.flipCount) + " frames keeps every " +
                              std::to_string(s.frameStep) + "th");
    }
    f32 period = 0.0f;
    if (moveSet >= 0) {
        const pd3::MaterialLayer& L = *sets[static_cast<usize>(moveSet)].layer;
        bool commensurate = true;
        period = PeriodOf(L, commensurate);
        if (!commensurate)
            s.notes.push_back("its scroll's two axes do not share a period; the faster is approximate");
        s.phasePeriod = period;
        s.phaseJitter = JitterOf(L);
        s.phaseRandom = L.uv.randomPhaseU || L.uv.randomPhaseV;
        s.phaseClamped = L.uv.clampUv;
    }

    // The chain, without the vertex colour (`psD3Particle`). The other two
    // programs return before it, gains and all.
    const bool chain = m.program == io::D3ParticleProgram::Chain;
    bool colourVertex = m.colorVcolFirst;
    bool alphaVertex = m.alphaVcolFirst;
    bool addAfterVertex = false;
    f32 colourGain = 1.0f;
    f32 alphaGain = 1.0f;
    // The most each channel can leave the chain with: past 1, only the
    // target's clamp holds it, which comes after a last vertex colour.
    f32 colourBound = 1.0f;
    f32 alphaBound = 1.0f;
    const auto bound = [](u8 op, f32 b, f32 gain, bool clamp) {
        b = (op == io::kD3StageAdd ? b + 1.0f : op == io::kD3StageReplace ? 1.0f : b) * gain;
        return clamp ? std::min(b, 1.0f) : b;
    };
    for (u32 i = 0; i < m.layerCount; ++i) {
        const pd3::MaterialLayer& L = m.layers[i];
        if (isFlow(i))
            continue;
        if (L.colorOp != io::kD3StageSkip) {
            colourGain *= L.colorGain;
            colourBound = bound(L.colorOp, colourBound, L.colorGain, L.colorClamp);
            addAfterVertex = addAfterVertex || (L.colorOp == io::kD3StageAdd && colourVertex);
            if (L.colorOp == io::kD3StageReplace)
                colourVertex = false;
        }
        if (L.alphaOp != io::kD3StageSkip) {
            alphaGain *= L.alphaGain;
            alphaBound = bound(L.alphaOp, alphaBound, L.alphaGain, L.alphaClamp);
            if (L.alphaOp == io::kD3StageReplace)
                alphaVertex = false;
        }
    }
    s.colourFromVertex = colourVertex || m.colorVcolLast;
    s.alphaFromVertex = alphaVertex || m.alphaVcolLast;
    if (m.program == io::D3ParticleProgram::WaterSim) {
        s.colourFromVertex = false;
        s.colourTimesAlpha = true;
    }
    if (addAfterVertex)
        s.notes.push_back("its colour adds a layer after the vertex colour, which is applied to the sum");
    // The sheet holds a gain, clamped, where no vertex colour comes before
    // the clamp: none at all, or a last one the chain cannot exceed 1 before
    // (the dissolve tail clamps the alpha too).
    const bool bakeColour = chain && !colourVertex && (!m.colorVcolLast || colourBound <= 1.0f);
    const bool bakeAlpha = chain && !alphaVertex && (!m.alphaVcolLast || m.erosion || alphaBound <= 1.0f);
    if (chain && !bakeColour) {
        s.colourGain = colourGain;
        if (colourGain > 1.0f)
            s.notes.push_back("its colour's gain of " + std::to_string(static_cast<int>(colourGain)) +
                              " is not clamped after the vertex colour");
    }
    if (chain && !bakeAlpha)
        s.alphaMapGain = alphaGain;

    // Each layer samples at its uv set's coordinates, through its own texture.
    std::array<Set, pd3::MaterialDesc::kMaxLayers> own;
    for (u32 i = 0; i < m.layerCount; ++i) {
        own[i].layer = &m.layers[i];
        own[i].image = m.layers[i].textureSno >= 0 && texture ? texture(m.layers[i].textureSno) : nullptr;
    }
    using Affines = std::array<std::array<f32, 6>, pd3::MaterialDesc::kMaxLayers>;
    const auto affinesAt = [&](u32 frame, f32 at) {
        Affines affine{};
        for (u32 k = 0; k < pd3::MaterialDesc::kMaxLayers; ++k) {
            if (sets[k].layer == nullptr)
                continue;
            f32 a[6];
            SetAffine(sets[k], static_cast<i32>(k) == flipSet, frame * s.frameStep, static_cast<i32>(k) == moveSet,
                      at, period, a);
            std::copy(std::begin(a), std::end(a), affine[k].begin());
        }
        return affine;
    };
    // The chain's colour at a point of the quad.
    const auto texel = [&](const Affines& affine, f32 u, f32 v) {
        std::array<Rgba, pd3::MaterialDesc::kMaxLayers> sample{};
        for (u32 i = 0; i < m.layerCount; ++i) {
            // A set no layer states is the identity rectangle.
            const u32 set = std::min<u32>(m.layers[i].uvSet, pd3::MaterialDesc::kMaxLayers - 1);
            const auto& a = sets[set].layer != nullptr ? affine[set] : std::array<f32, 6>{1, 0, 0, 0, 1, 0};
            sample[i] = Sample(own[i], a[0] * u + a[1] * v + a[2], a[3] * u + a[4] * v + a[5]);
        }
        Rgba c{1.0f, 1.0f, 1.0f, 1.0f};
        if (m.program == io::D3ParticleProgram::BlendAdd && m.layerCount >= 2) {
            for (int k = 0; k < 3; ++k)
                c[k] = sample[0][k] * sample[0][3] + sample[1][k] * sample[1][3];
            c[3] = sample[0][3];
        } else if (m.program == io::D3ParticleProgram::WaterSim) {
            c = sample[0];
        } else {
            for (u32 i = 0; i < m.layerCount; ++i) {
                if (isFlow(i))
                    continue;
                const pd3::MaterialLayer& L = m.layers[i];
                const auto apply = [](u8 op, f32 acc, f32 t) {
                    return op == io::kD3StageModulate ? acc * t
                           : op == io::kD3StageAdd    ? acc + t
                                                      : t;
                };
                if (L.colorOp != io::kD3StageSkip) {
                    for (int k = 0; k < 3; ++k) {
                        c[k] = apply(L.colorOp, c[k], sample[i][k]);
                        if (bakeColour)
                            c[k] = L.colorClamp ? std::min(c[k] * L.colorGain, 1.0f) : c[k] * L.colorGain;
                    }
                }
                if (L.alphaOp != io::kD3StageSkip) {
                    c[3] = apply(L.alphaOp, c[3], sample[i][3]);
                    if (bakeAlpha)
                        c[3] = L.alphaClamp ? std::min(c[3] * L.alphaGain, 1.0f) : c[3] * L.alphaGain;
                }
            }
        }
        for (f32& v : c)
            v = std::clamp(v, 0.0f, 1.0f);
        return c;
    };

    // A scroll that clamps fades into its end, one that wraps into its start.
    const f32 lastPhase = s.phaseClamped ? 1.0f : 0.0f;
    if (moveSet >= 0) {
        // An add covers nothing: its alpha shows in the colour alone.
        const bool coverage = s.blend == "AlphaBlend" || s.blend == "PremultipliedAlpha";
        const bool colourTimesAlpha = s.colourTimesAlpha || s.blend.empty() || s.blend == "AlphaBlend";
        const Phases phases = PhasesFor(
            std::min<u32>(kPhaseSamples, kMaxCells / s.frames),
            [&](f32 u, f32 v, f32 at) {
                // A flip-book's middle frame: its first is often all but empty.
                return texel(affinesAt(s.frames / 2, at < 1.0f ? at : lastPhase), u, v);
            },
            [&](Rgba c) {
                c[3] = std::min(c[3] * s.alphaMapGain, 1.0f);
                if (s.erosion)
                    c[3] = std::pow(c[3], 5.0f); // half dissolved, `pow(alpha, 10·ch6)`
                const f32 a = colourTimesAlpha ? c[3] : 1.0f;
                return Rgba{c[0] * a, c[1] * a, c[2] * a, coverage ? c[3] : 0.0f};
            });
        s.phases = phases.count;
        s.phaseFade = phases.fade;
        if (s.phases == 1)
            s.phasePeriod = 0.0f;
    }

    // The grid, and a cell the size of stage 0's tile, at most kMaxCell.
    const u32 cells = s.frames * s.PhaseCells();
    s.columns = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(cells))));
    s.rows = (cells + s.columns - 1) / s.columns;
    u32 cw = 32;
    u32 ch = 32;
    if (base.image != nullptr && base.image->width() > 0) {
        cw = static_cast<u32>(std::lround(static_cast<f32>(base.image->width()) * sets[0].extU));
        ch = static_cast<u32>(std::lround(static_cast<f32>(base.image->height()) * sets[0].extV));
    }
    const u32 longest = std::max<u32>(std::max(cw, ch), 1);
    const u32 cap = std::min<u32>(kMaxCell, kMaxSheet / std::max(s.columns, s.rows));
    if (longest > cap) {
        cw = std::max<u32>(1, cw * cap / longest);
        ch = std::max<u32>(1, ch * cap / longest);
    }
    const auto block = [](u32 v) { return std::max<u32>(kMinCell, (v + 3u) & ~3u); };
    cw = block(cw);
    ch = block(ch);

    const u32 width = cw * s.columns;
    const u32 height = ch * s.rows;
    tx::Texture sheet = tx::Texture::create2D(tx::PixelFormat::RGBA8, width, height, 1);
    const std::span<u8> px = sheet.data();
    std::fill(px.begin(), px.end(), u8{0});

    for (u32 cell = 0; cell < cells; ++cell) {
        const u32 phase = cell % s.PhaseCells();
        const f32 at = phase < s.phases ? static_cast<f32>(phase) / static_cast<f32>(s.phases) : lastPhase;
        const Affines affine = affinesAt(cell / s.PhaseCells(), at);
        const u32 ox = (cell % s.columns) * cw;
        const u32 oy = (cell / s.columns) * ch;
        for (u32 y = 0; y < ch; ++y) {
            for (u32 x = 0; x < cw; ++x) {
                const Rgba c = texel(affine, (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cw),
                                     (static_cast<f32>(y) + 0.5f) / static_cast<f32>(ch));
                u8* dst = px.data() + (static_cast<usize>(oy + y) * width + ox + x) * 4;
                for (int k = 0; k < 4; ++k)
                    dst[k] = Byte(c[static_cast<usize>(k)]);
            }
        }
    }
    sheet.setSrgb(false);
    out.pixels = std::move(sheet);
    return out;
}

std::optional<f32> D3CornSheetGain(const tx::Texture& have, const tx::Texture& want) {
    if (have.width() != want.width() || have.height() != want.height())
        return std::nullopt;
    const std::span<const u8> a = have.data();
    const std::span<const u8> b = want.data();
    if (a.size() != b.size())
        return std::nullopt;
    // The least-squares gain, then whether it holds everywhere.
    f64 both = 0.0;
    f64 square = 0.0;
    for (usize i = 0; i < a.size(); ++i) {
        if (i % 4 == 3) {
            if (std::abs(static_cast<i32>(a[i]) - static_cast<i32>(b[i])) > 1)
                return std::nullopt;
            continue;
        }
        both += static_cast<f64>(a[i]) * b[i];
        square += static_cast<f64>(a[i]) * a[i];
    }
    const f64 gain = square > 0.0 ? both / square : 1.0;
    if (gain > 1.001)
        return std::nullopt;
    for (usize i = 0; i < a.size(); ++i)
        if (i % 4 != 3 && std::fabs(gain * a[i] - b[i]) > 1.0)
            return std::nullopt;
    // Alike but for rounding: the same sheet, and the same effect.
    return gain > 0.999 ? 1.0f : static_cast<f32>(gain);
}

} // namespace whiteout::flakes
