// A renderer's colour and alpha: as each particle shows them over life, then as
// StarCraft II's three keys and one random axis (P1.9, P1.10, D§10.6).

#include "look_draft.h"

#include "stream_use.h"
#include "team_colour.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

f64 ColourSamples::AlphaAt(f64 x) const {
    const auto it = std::lower_bound(at.begin(), at.end(), x);
    if (it == at.begin())
        return shownAlpha.front();
    if (it == at.end())
        return shownAlpha.back();
    const std::size_t i = static_cast<std::size_t>(it - at.begin());
    // The least two rows count as apart, for the share of the way between them.
    constexpr f64 kLeastGap = 1e-12;
    const f64 f = (x - at[i - 1]) / std::max(at[i] - at[i - 1], kLeastGap);
    return shownAlpha[i - 1] + (shownAlpha[i] - shownAlpha[i - 1]) * f;
}

void SampleColour(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    cross::Sc2ParticleSpec& spec = d.spec;
    std::string& colorField = d.colour.field;
    const corn_dag::StreamReading*& played = d.colour.played;
    std::vector<f64>& at = d.colour.at;
    std::vector<std::vector<Lanes>>& particles = d.colour.particles;
    std::vector<f64>& shownAlpha = d.colour.shownAlpha;
    std::vector<f64>& shownLight = d.colour.shownLight;
    const corn_read::EffectModel& model = d.l.fx.model;
    const FitOptions& options = d.l.fx.options;
    const corn_read::Layer& layer = d.l.layer;
    const Ledger& ledger = d.l.ledger;
    const corn_dag::ClassifyOptions& classify = d.l.classify;
    const corn_dag::LayerReading& reading = d.l.reading;
    const corn_dag::LifetimeReading& life = d.l.reading.lifetime;
    // Colour and alpha, as they show: sRGB-encoded RGB, the alpha as it
    // is. Each particle's colour over life, every form read so; their
    // mean is the keys, and the variation between them one random axis
    // (P1.10: StarCraft II lerps a node to its random key by one draw,
    // so the set is a segment, its ends the W2-optimal uniform's).
    colorField = InputField(*renderer, 0, "Color");
    played = colorField.empty() ? nullptr : StreamOf(reading, colorField);
    std::optional<corn_dag::StreamReading> team;
    if (played != nullptr && (played->depends & corn_dag::kAttribute) != 0) {
        std::array<f32, 4> playedTeam{1.0f, 1.0f, 1.0f, 1.0f};
        bool declared = false;
        for (const corn_read::Attribute& a : model.attributes)
            declared = declared || a.name == "Game.TeamColor";
        for (const auto& [name, value] : options.attributes)
            if (name == "Game.TeamColor")
                playedTeam = value;
        if (declared) {
            std::optional<std::pair<f64, f64>> window;
            if (life.windowed)
                window = std::pair{life.period, life.windowStart};
            TeamReading teamReading =
                TeamTimes(model, layer, classify, *played, playedTeam, window);
            team = std::move(teamReading.times);
            if (team) {
                spec.look.teamGlow = true;
                ledger(TeamLine(teamReading.off));
            } else if (teamReading.reads) {
                ledger("colour: reads the team colour other than as a factor: player "
                       "one's");
            }
        }
    }
    if (const corn_dag::StreamReading* stream = team ? &*team : played) {
        const auto scaled = [](std::vector<Lanes> rows, f64 f) {
            for (Lanes& c : rows)
                for (f64& x : c)
                    x *= f;
            return rows;
        };
        switch (stream->form) {
        case Form::Constant:
            at = {0.0, 1.0};
            particles = {{stream->lo, stream->lo}};
            break;
        case Form::LifeCurve:
            at = stream->at;
            particles = {stream->table};
            break;
        case Form::AffineRandom:
            at = {0.0, 1.0};
            for (const f64 draw : stream->draws) {
                Lanes c{};
                for (std::size_t k = 0; k < 4; ++k)
                    c[k] = stream->lo[k] + (stream->hi[k] - stream->lo[k]) * draw;
                particles.push_back({c, c});
            }
            break;
        case Form::LifeTimesRandom:
            at = stream->at;
            for (const f64 draw : stream->draws)
                particles.push_back(
                    scaled(stream->table, stream->lo[0] + (stream->hi[0] - stream->lo[0]) * draw));
            break;
        case Form::PerParticle:
            at = stream->at;
            particles = stream->rows;
            break;
        case Form::LinePerParticle:
            // Each particle's lanes, kept as rows: its lines hold lane 0 alone.
            if (!stream->rows.empty()) {
                at = stream->at;
                particles = stream->rows;
                break;
            }
            [[fallthrough]];
        default:
            // What the fit cannot follow, held at its mean, as a size is;
            // else white, as the ledger says.
            at = {0.0, 1.0};
            if (stream->form == Form::Unclassified && stream->held) {
                particles = {{*stream->held, *stream->held}};
                ledger("colour: " + stream->why + ": held at its mean");
                break;
            }
            particles = {{Lanes{1.0, 1.0, 1.0, 1.0}, Lanes{1.0, 1.0, 1.0, 1.0}}};
            ledger(std::string("colour: ") +
                   (stream->form == Form::Unclassified ? stream->why
                                                       : corn_dag::FormName(stream->form)) +
                   ": white");
            break;
        }
    }

    // Rule A weighs a size by the alpha it shows with (D§20.1): the
    // particles' mean alpha over life, as read.
    shownAlpha.assign(at.size(), 0.0);
    for (const auto& rows : particles)
        for (std::size_t row = 0; row < at.size() && row < rows.size(); ++row)
            shownAlpha[row] += std::max(rows[row][3], 0.0) / static_cast<f64>(particles.size());
    // What a particle shows over life, as drawn: an added layer's
    // brightest lane times its alpha, a blended one's alpha.
    shownLight.assign(at.size(), 0.0);
    for (const auto& rows : particles)
        for (std::size_t row = 0; row < at.size() && row < rows.size(); ++row) {
            const f64 alpha = std::max(rows[row][3], 0.0);
            const f64 rgb = EncodeSrgb(std::max({rows[row][0], rows[row][1], rows[row][2], 0.0}));
            shownLight[row] += (renderer->blend == corn_read::Blend::Add ? rgb * EncodeSrgb(alpha)
                                : renderer->blend == corn_read::Blend::NoAlphaAdd ? rgb
                                                                                  : alpha) /
                               static_cast<f64>(particles.size());
        }
}

void FitColour(LookDraft& d) {
    const corn_read::Renderer* const renderer = d.renderer;
    cross::Sc2ParticleSpec& spec = d.spec;
    m3::ParticleEmitter& record = d.spec.record;
    const std::vector<f64>& at = d.colour.at;
    std::vector<std::vector<Lanes>>& particles = d.colour.particles;
    const auto area = [&](f64 x) { return d.size.Area(x); };
    const f64 thick = d.trail.thick;
    const Ledger& ledger = d.l.ledger;
    if (!particles.empty() && !at.empty()) {
        // An additive layer shows only the product rgb·α, so its alpha
        // is encoded too (D§10.6); a NoAlphaAdd one never reads alpha.
        // A peak above what a byte holds goes to the material's gain
        // (P1.9), exact for one layer over black.
        const bool additive = renderer->blend == corn_read::Blend::Add;
        const bool inert = renderer->blend == corn_read::Blend::NoAlphaAdd;
        f64 peakRgb = 1.0, peakAlpha = 1.0;
        bool clamped = false;
        // An alpha this far above 1 or less is 1 as read, and not said to be clamped.
        constexpr f64 kAlphaSlack = 1e-6;
        // A thinned trail's particle shows `thick` times as much: as
        // drawn, an added layer's light, a blended one's coverage as
        // that many over each other.
        for (auto& rows : particles)
            for (Lanes& colour : rows) {
                for (std::size_t k = 0; k < 3; ++k) {
                    colour[k] = EncodeSrgb(colour[k]) * (inert ? thick : 1.0);
                    peakRgb = std::max(peakRgb, colour[k]);
                }
                if (inert) {
                    colour[3] = 1.0;
                } else if (additive) {
                    colour[3] = EncodeSrgb(colour[3]) * thick;
                    peakAlpha = std::max(peakAlpha, colour[3]);
                } else {
                    clamped = clamped || colour[3] > 1.0 + kAlphaSlack;
                    colour[3] = 1.0 - std::pow(1.0 - std::clamp(colour[3], 0.0, 1.0), thick);
                }
            }
        for (auto& rows : particles)
            for (Lanes& c : rows) {
                for (std::size_t k = 0; k < 3; ++k)
                    c[k] /= peakRgb;
                c[3] /= peakAlpha;
            }
        spec.look.gain = static_cast<f32>(peakRgb * peakAlpha);
        if (clamped)
            ledger("alpha: above 1 on a blended layer, clamped");
        const f64 n = static_cast<f64>(particles.size());
        std::vector<Lanes> mean(at.size(), Lanes{});
        for (const auto& rows : particles)
            for (std::size_t row = 0; row < at.size() && row < rows.size(); ++row)
                for (std::size_t k = 0; k < 4; ++k)
                    mean[row][k] += rows[row][k] / n;
        std::vector<Lanes> alpha;
        for (const Lanes& c : mean)
            alpha.push_back({c[3], 0, 0, 0});
        // Each fitted for what of it shows (Rule A, D§20.1): the
        // colour as far as alpha lets it, and an additive layer's
        // alpha as far as its colour does; a blended layer's alpha
        // is drawn as it is.
        std::vector<f64> byAlpha, byColour;
        for (const Lanes& c : mean) {
            byAlpha.push_back(std::max(c[3], 0.0));
            byColour.push_back(std::max({c[0], c[1], c[2], 0.0}));
        }
        for (std::vector<f64>* w : {&byAlpha, &byColour}) {
            const f64 top = *std::max_element(w->begin(), w->end());
            for (f64& x : *w)
                x = top > 0.0 ? x / top : 1.0;
        }
        // Each colour lane over the brightest lane's peak, as Rule A
        // judges it: a lane near black does not show.
        Lanes level{}, perLevel{};
        for (const Lanes& c : mean)
            for (std::size_t k = 0; k < 4; ++k)
                level[k] = std::max(level[k], c[k]);
        const f64 rgbLevel = std::max({level[0], level[1], level[2]});
        for (std::size_t k = 0; k < 3; ++k)
            perLevel[k] = rgbLevel > 0.0 ? 1.0 / rgbLevel : 0.0;
        Keys3 colourKeys = FitKeys3(at, mean, 3, false, &byAlpha, perLevel);
        const Keys3 alphaKeys =
            additive ? FitKeys3(at, alpha, 1, false, &byColour) : FitKeys3(at, alpha, 1);
        ColourKeys& keys = d.keys;
        keys.alpha = alphaKeys;
        // An additive layer draws rgb·α·area, judged on the brightest
        // lane's peak: the colour fitted to that, given the alpha and
        // the size as fitted, where they show it.
        if (additive) {
            keys.added = true;
            keys.drawn.assign(at.size(), Lanes{});
            keys.target.assign(at.size(), Lanes{});
            keys.under.assign(at.size(), 0.0);
            f64 top = 0.0;
            for (std::size_t i = 0; i < at.size(); ++i) {
                const auto [source, fitted] = area(at[i]);
                for (const auto& rows : particles)
                    for (std::size_t k = 0; k < 3 && i < rows.size(); ++k)
                        keys.drawn[i][k] += rows[i][k] * rows[i][3] * source / n;
                keys.under[i] = std::max(alphaKeys.At(at[i])[0], 0.0) * fitted;
                top = std::max(top, keys.under[i]);
                for (std::size_t k = 0; k < 3; ++k)
                    keys.peak = std::max(keys.peak, keys.drawn[i][k]);
            }
            // The alpha and the size under this share of their most show no colour.
            constexpr f64 kUnseenShare = 1e-6;
            if (top > 0.0) {
                for (std::size_t i = 0; i < at.size(); ++i) {
                    keys.weights.push_back(keys.under[i] / top);
                    for (std::size_t k = 0; k < 3; ++k)
                        keys.target[i][k] =
                            keys.under[i] > kUnseenShare * top
                                ? std::clamp(keys.drawn[i][k] / keys.under[i], 0.0, 1.0)
                                : mean[i][k];
                }
                for (std::size_t k = 0; k < 3; ++k)
                    keys.cost[k] = keys.peak > 0.0 ? top / keys.peak : 0.0;
                const Keys3 shown = FitKeys3(at, keys.target, 3, false, &keys.weights, keys.cost);
                if (ShownError(keys, at, {shown}) < ShownError(keys, at, {colourKeys}))
                    colourKeys = shown;
            }
            keys.error = ShownError(keys, at, {colourKeys});
        }
        keys.colour = colourKeys;
        keys.mean = mean;
        keys.byAlpha = byAlpha;
        keys.level = level;
        // Each particle's offset from the mean over its life, and the
        // axis they spread along most (power iteration).
        std::vector<Lanes> offsets;
        for (const auto& rows : particles) {
            Lanes offset{};
            for (std::size_t row = 0; row < at.size() && row < rows.size(); ++row)
                for (std::size_t k = 0; k < 4; ++k)
                    offset[k] += (rows[row][k] - mean[row][k]) / static_cast<f64>(at.size());
            offsets.push_back(offset);
        }
        std::array<std::array<f64, 4>, 4> covariance{};
        for (const Lanes& offset : offsets)
            for (std::size_t i = 0; i < 4; ++i)
                for (std::size_t j = 0; j < 4; ++j)
                    covariance[i][j] += offset[i] * offset[j] / n;
        // The iteration's rounds, and the length under which it has no axis to go on.
        constexpr int kPowerRounds = 32;
        constexpr f64 kNoLength = 1e-12;
        Lanes& axis = keys.axis;
        axis = {0.5, 0.5, 0.5, 0.5};
        for (int it = 0; it < kPowerRounds; ++it) {
            Lanes next{};
            for (std::size_t i = 0; i < 4; ++i)
                for (std::size_t j = 0; j < 4; ++j)
                    next[i] += covariance[i][j] * axis[j];
            const f64 length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] +
                                         next[3] * next[3]);
            if (!(length > kNoLength))
                break;
            for (std::size_t i = 0; i < 4; ++i)
                axis[i] = next[i] / length;
        }
        f64 mu = 0.0, var = 0.0, total = 0.0;
        for (const Lanes& offset : offsets) {
            const f64 u = offset[0] * axis[0] + offset[1] * axis[1] + offset[2] * axis[2] +
                          offset[3] * axis[3];
            mu += u / n;
            var += u * u / n;
            total += (offset[0] * offset[0] + offset[1] * offset[1] + offset[2] * offset[2] +
                      offset[3] * offset[3]) /
                     n;
        }
        var -= mu * mu;
        const f64 sigma = std::sqrt(std::max(0.0, var));
        // A spread under half a byte is no spread.
        constexpr f64 kHalfByte = 0.5 / 255.0;
        keys.spread = sigma > kHalfByte;
        keys.lo = keys.spread ? mu - std::sqrt(3.0) * sigma : 0.0;
        keys.hi = keys.spread ? mu + std::sqrt(3.0) * sigma : 0.0;
        // StarCraft II holds a colour in three keys; a curve with
        // more shape loses it, over the brightest lane's peak (an added
        // one's as it shows, said by `SumColour`).
        const f64 alphaError = additive || level[3] <= 0.0 ? 0.0 : alphaKeys.error / level[3];
        if (!additive && (colourKeys.error > kTau || alphaError > kTau)) {
            char line[120];
            std::snprintf(line, sizeof(line),
                          "colour: its curve in three keys, off by %.2f (colour) "
                          "and %.2f (alpha) of its peak",
                          colourKeys.error, alphaError);
            ledger(line, Note::ColourMissed);
        }
        keys.kept = total > 0.0 ? var / total : 1.0;
        WriteColour(record, keys, colourKeys);
    }
}

f64 ShownError(const ColourKeys& keys, const std::vector<f64>& at,
               const std::vector<Keys3>& summed) {
    f64 worst = 0.0;
    if (!(keys.peak > 0.0))
        return worst;
    for (std::size_t i = 0; i < at.size() && i < keys.under.size(); ++i)
        for (std::size_t k = 0; k < 3; ++k) {
            f64 sum = 0.0;
            for (const Keys3& colour : summed)
                sum += colour.At(at[i])[k];
            worst = std::max(worst, std::abs(sum * keys.under[i] - keys.drawn[i][k]) / keys.peak);
        }
    return worst;
}

void WriteColour(m3::ParticleEmitter& record, const ColourKeys& keys, const Keys3& colour,
                 f64 share) {
    const Keys3& alpha = keys.alpha;
    const auto alongAxis = [&](const Lanes& c, f64 a, f64 u) {
        u *= share;
        return m3::ColorBGRA{Byte(c[2] + keys.axis[2] * u), Byte(c[1] + keys.axis[1] * u),
                             Byte(c[0] + keys.axis[0] * u), Byte(a + keys.axis[3] * u)};
    };
    record.colorStart.initValue = alongAxis(colour.start, alpha.start[0], keys.lo);
    record.colorMid.initValue = alongAxis(colour.mid, alpha.mid[0], keys.lo);
    record.colorEnd.initValue = alongAxis(colour.end, alpha.end[0], keys.lo);
    if (keys.spread) {
        record.colorRandomEnable = 1;
        record.colorStartRandom.initValue = alongAxis(colour.start, alpha.start[0], keys.hi);
        record.colorMidRandom.initValue = alongAxis(colour.mid, alpha.mid[0], keys.hi);
        record.colorEndRandom.initValue = alongAxis(colour.end, alpha.end[0], keys.hi);
    }
    record.colorMidTime = static_cast<f32>(colour.midTime);
    record.alphaMidTime = static_cast<f32>(alpha.midTime);
    // Colour and alpha share their interpolation; each its hold.
    record.colorMidHoldTime = static_cast<f32>(colour.hold);
    record.alphaMidHoldTime = static_cast<f32>(alpha.hold);
    record.colorSmoothing = colour.hold > 0.0 || alpha.hold > 0.0
                                ? m3::InterpolationMode::LinearWithHold
                                : m3::InterpolationMode::Linear;
}

} // namespace whiteout::flakes::corn_fit
