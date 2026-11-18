// A colour that reads the team's, as a factor on it (P1.2).

#include "team_colour.h"

#include <cstdio>
#include <cstdlib>

namespace whiteout::flakes::corn_fit {

namespace {

/// A colour stream's value at life fraction @p x, at its low draw or its high
/// one; nothing for a form this does not compare.
std::optional<Lanes> ValueAt(const corn_dag::StreamReading& stream, f64 x, bool high) {
    switch (stream.form) {
    case Form::Constant:
        return stream.lo;
    case Form::AffineRandom:
        return high ? stream.hi : stream.lo;
    case Form::LifeCurve:
        return stream.At(x);
    case Form::LifeTimesRandom: {
        Lanes v = stream.At(x);
        for (f64& c : v)
            c *= high ? stream.hi[0] : stream.lo[0];
        return v;
    }
    default:
        return std::nullopt;
    }
}

/// @p r with lanes 1 and 2 of @p g and @p b: a colour read lane by lane, each
/// with the team that lane alone. None when their forms differ.
std::optional<corn_dag::StreamReading> MergeLanes(corn_dag::StreamReading r,
                                                  const corn_dag::StreamReading& g,
                                                  const corn_dag::StreamReading& b) {
    // Two random draws are one within this share of @p r's high one, and
    // this much more.
    constexpr f64 kSameShare = 1e-6;
    constexpr f64 kSameLeast = 1e-12;
    const bool lifeTimes = r.form == Form::LifeTimesRandom;
    if (r.form != Form::Constant && r.form != Form::AffineRandom && r.form != Form::LifeCurve &&
        !lifeTimes)
        return std::nullopt;
    for (const corn_dag::StreamReading* other : {&g, &b})
        if (other->form != r.form ||
            (lifeTimes &&
             (std::abs(other->lo[0] - r.lo[0]) > kSameShare * std::abs(r.hi[0]) + kSameLeast ||
              std::abs(other->hi[0] - r.hi[0]) > kSameShare * std::abs(r.hi[0]) + kSameLeast)))
            return std::nullopt;
    for (const auto& [other, k] : {std::pair{&g, 1}, std::pair{&b, 2}}) {
        if (!lifeTimes) {
            r.lo[k] = other->lo[k];
            r.hi[k] = other->hi[k];
        }
        for (std::size_t i = 0; i < r.table.size() && i < r.at.size(); ++i)
            r.table[i][k] = other->At(r.at[i])[k];
    }
    return r;
}

} // namespace

TeamReading TeamTimes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                      corn_dag::ClassifyOptions options, const corn_dag::StreamReading& played,
                      const std::array<f32, 4>& playedTeam,
                      std::optional<std::pair<f64, f64>> window) {
    const corn_read::Attribute* declared = nullptr;
    for (const corn_read::Attribute& a : model.attributes)
        if (a.name == "Game.TeamColor")
            declared = &a;
    TeamReading out;
    if (declared == nullptr || (played.depends & corn_dag::kAttribute) == 0)
        return out;
    // The colour alone; an immortal layer's in the window the played reading
    // found, which a reading of one field would find anew on that field.
    const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
    options.fields = {played.field};
    if (window)
        options.window = window;
    const auto readAs = [&](const std::array<f32, 4>& team,
                            const corn_dag::ClassifyOptions& readOptions)
        -> std::optional<corn_dag::StreamReading> {
        corn_read::EffectModel copy = model;
        for (corn_read::Attribute& a : copy.attributes)
            if (a.name == "Game.TeamColor")
                a.value = team;
        corn_dag::LayerReading reading = corn_dag::Classify(copy, copy.layers[index], readOptions);
        for (corn_dag::StreamReading& stream : reading.streams)
            if (stream.field == played.field)
                return std::move(stream);
        return std::nullopt;
    };
    std::optional<corn_dag::StreamReading> white = readAs(kTeamWhite, options);
    // Blue only checks the factor: fewer draws (the export-time budget).
    constexpr u32 kFewSeeds = 32;
    constexpr u32 kFewCorners = 16;
    corn_dag::ClassifyOptions few = options;
    few.seeds = std::min<u32>(options.seeds, kFewSeeds);
    few.corners = std::min<u32>(options.corners, kFewCorners);
    const std::optional<corn_dag::StreamReading> blue = readAs(kPlayerTwo, few);
    if (!white || !blue)
        return out;
    // The steps along a life the readings are compared at, and how far apart
    // white and blue read where the team reaches the colour.
    constexpr u32 kLifeSteps = 20;
    constexpr f64 kTeamReaches = 1e-6;
    // The team reaches the colour when white and blue read apart.
    for (u32 i = 0; i <= kLifeSteps && !out.reads; ++i)
        for (const bool high : {false, true}) {
            const auto w = ValueAt(*white, i / static_cast<f64>(kLifeSteps), high);
            const auto b = ValueAt(*blue, i / static_cast<f64>(kLifeSteps), high);
            for (std::size_t k = 0; k < 4 && w && b; ++k)
                out.reads = out.reads || std::abs((*w)[k] - (*b)[k]) > kTeamReaches;
        }
    out.reads = out.reads || white->form != blue->form;
    if (!out.reads || blue->form != played.form)
        return out;
    const auto miss = [&](const corn_dag::StreamReading& candidate) -> std::optional<TeamMiss> {
        if (candidate.form != played.form)
            return std::nullopt;
        TeamMiss teamMiss;
        for (u32 i = 0; i <= kLifeSteps; ++i)
            for (const bool high : {false, true}) {
                const auto w = ValueAt(candidate, i / static_cast<f64>(kLifeSteps), high);
                const auto one = ValueAt(played, i / static_cast<f64>(kLifeSteps), high);
                const auto two = ValueAt(*blue, i / static_cast<f64>(kLifeSteps), high);
                if (!w || !one || !two)
                    return std::nullopt;
                teamMiss.Add(*w, *one, *two, playedTeam);
            }
        return teamMiss;
    };
    std::optional<TeamMiss> best = miss(*white);
    std::optional<corn_dag::StreamReading> chosen = std::move(white);
    if (!best || !best->Exact()) {
        std::array<std::optional<corn_dag::StreamReading>, 3> lanes;
        for (std::size_t k = 0; k < 3; ++k)
            lanes[k] = readAs(kTeamLanes[k], options);
        std::optional<corn_dag::StreamReading> merged;
        if (lanes[0] && lanes[1] && lanes[2])
            merged = MergeLanes(*lanes[0], *lanes[1], *lanes[2]);
        if (const std::optional<TeamMiss> laneMiss = merged ? miss(*merged) : std::nullopt;
            laneMiss && (!best || laneMiss->off / laneMiss->peak < best->off / best->peak)) {
            best = laneMiss;
            chosen = std::move(merged);
        }
    }
    if (best && (best->Exact() || best->Near())) {
        out.times = std::move(chosen);
        out.off = best->Lost();
    }
    return out;
}

std::string TeamLine(f64 off) {
    if (off <= 0.0)
        return "colour: the team's, through the material's team layer (P1.2)";
    char line[160];
    std::snprintf(line, sizeof(line),
                  "colour: the team's times a colour of its own: off by %.2f of its peak, the "
                  "team read other than as a factor (P1.2)",
                  off);
    return line;
}

} // namespace whiteout::flakes::corn_fit
