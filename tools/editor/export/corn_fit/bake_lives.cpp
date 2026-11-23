// A drawn layer no record carries, of few particles born at set times that
// live and die, baked life by life (D§12.4): each a quad on bones as an
// immortal one's is, its streams one life long and keyed per clip from each
// birth. Resurrection's runes, which circle up a helix no law of motion draws.

#include "effect_draft.h"

#include "bake.h"
#include "spawn_read.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// Two readings of a life are one where every field holds within this of its
/// peak over the life, frame by frame.
constexpr f64 kSameLife = 1e-3;
/// A field's peak is read as this at the least.
constexpr f64 kLeastPeak = 1e-9;
/// Seconds two lives may overlap by and still be apart (`FollowHeads`').
constexpr f64 kApartTolerance = 1e-6;

/// @p a and @p b hold the same lives, particle by particle: no draw tells
/// one birth of the layer from the next.
bool SameLives(const corn_dag::BakeReading& a, const corn_dag::BakeReading& b) {
    if (a.particles.size() != b.particles.size())
        return false;
    for (std::size_t i = 0; i < a.particles.size(); ++i)
        for (std::size_t f = 0; f < a.fields.size(); ++f) {
            const std::vector<corn_dag::Lanes>& mine = a.particles[i].values[f];
            const std::vector<corn_dag::Lanes>& other = b.particles[i].values[f];
            if (mine.size() != other.size())
                return false;
            f64 peak = kLeastPeak;
            for (const corn_dag::Lanes& lanes : mine)
                for (const f64 lane : lanes)
                    peak = std::max(peak, std::abs(lane));
            for (std::size_t k = 0; k < mine.size(); ++k)
                for (std::size_t l = 0; l < mine[k].size(); ++l)
                    if (std::abs(mine[k][l] - other[k][l]) > kSameLife * peak)
                        return false;
        }
    return true;
}

/// The frames a life of @p reading runs: its longest stream's (0: none moves).
u32 FramesOf(const corn_dag::BakeReading& reading) {
    u32 frames = 0;
    for (const corn_dag::BakeReading::Particle& particle : reading.particles)
        for (const u32 loop : particle.loops)
            frames = std::max(frames, loop);
    return frames;
}

} // namespace

std::optional<BakePlan> PlanLives(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed, std::string* why) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    if (!layer.Drawn() || corn_dag::Immortal(model, layer))
        return refuse("it draws nothing, or never dies");
    const std::vector<std::string> quads = QuadFields(model, layer);
    if (quads.empty())
        return refuse("it draws other than as quads the bake draws");
    const SpawnReading spawn = ReadSpawn(model, layer);
    if (!spawn.steady || spawn.rate > 0.0 || spawn.burst == 0)
        return refuse("it is not born at set times");
    // A quad keys one life from one place: a place its spawner hands is each
    // birth's own.
    if (!corn_dag::HandedDown(model, layer).at.empty())
        return refuse("its spawner hands each birth a place");
    BakePlan plan;
    plan.births.squirts = spawn.squirts;
    if (plan.births.squirts.empty())
        plan.births.squirts = {{spawn.delay, spawn.burst}};
    plan.births.period = spawn.period;
    // As many quads as one burst births, each burst the same ones again.
    plan.kept = plan.births.squirts.front().second;
    for (const auto& [at, count] : plan.births.squirts)
        if (count != plan.kept)
            return refuse("its bursts differ in size");
    if (plan.kept == 0 || plan.kept > kBakeMost)
        return refuse(std::to_string(plan.kept) + " are born at once");
    plan.late = plan.births.squirts.front().first;
    plan.share = spawn.share;
    plan.reading = corn_dag::ReadSlots(model, layer, plan.kept, quads, 0.0, plan.late, plan.share,
                                       speed, kProbeSeed);
    if (!plan.reading.why.empty())
        return refuse(plan.reading.why);
    // A quad keys one life: every birth must live it.
    if (!SameLives(plan.reading, corn_dag::ReadSlots(model, layer, plan.kept, quads, 0.0, plan.late,
                                                     plan.share, speed, kProbeSeed + 1)))
        return refuse("each birth draws a life of its own");
    const u32 frames = FramesOf(plan.reading);
    if (frames == 0)
        return refuse("nothing of it changes over its life");
    plan.lives = static_cast<f64>(frames) * plan.reading.step;
    bool apart = plan.births.period <= 0.0 || plan.births.period >= plan.lives - kApartTolerance;
    for (std::size_t q = 1; q < plan.births.squirts.size(); ++q)
        apart = apart && plan.births.squirts[q].first - plan.births.squirts[q - 1].first >=
                             plan.lives - kApartTolerance;
    if (!apart)
        return refuse("its lives overlap");
    // A slot's loop starts on the effect's clock; a life starts at its birth.
    for (corn_dag::BakeReading::Particle& particle : plan.reading.particles) {
        for (std::vector<corn_dag::Lanes>& values : particle.values)
            if (particle.reborn > 0 && values.size() > 1)
                std::rotate(values.begin(),
                            values.begin() + static_cast<std::ptrdiff_t>(
                                                 static_cast<std::size_t>(particle.reborn) %
                                                 values.size()),
                            values.end());
        particle.reborn = 0;
    }
    KeepAxes(model, layer, plan);
    return plan;
}

void SayLives(const BakePlan& plan, const std::function<void(std::string)>& ledger) {
    char line[256];
    std::snprintf(line, sizeof line,
                  "lifetime: lives and dies, born at set times: %u baked as quads on bones, each "
                  "stream keyed per clip over a life of %.2f s from each birth, shown while it "
                  "lives (D§12.4)",
                  plan.kept, plan.lives);
    ledger(line);
    if (plan.births.squirts.size() > 1 || plan.births.period > 0.0)
        ledger("lifetime: every birth lives the first's life: what a later one reads of the "
               "effect's age is lost");
}

void BakeLives(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    std::vector<std::size_t> left;
    for (const std::size_t layerIndex : fx.drawn)
        if (fx.each[layerIndex].layers.empty())
            left.push_back(layerIndex);
    fx.OnEach(left, [&](std::size_t layerIndex) {
        const corn_read::Layer& layer = model.layers[layerIndex];
        const std::optional<BakePlan> plan =
            PlanLives(model, layer, fx.options.trail.nominal / kWc3Units);
        if (!plan)
            return;
        std::vector<const corn_read::Renderer*> billboards;
        for (const corn_read::Renderer& renderer : layer.renderers)
            if (renderer.enabled)
                billboards.push_back(&renderer);
        EffectFit& own = fx.each[layerIndex];
        // What kept a record from carrying it stays said, as why it is baked.
        for (LedgerLine& line : own.ledger)
            if (const std::size_t at = line.what.find(": not carried"); at != std::string::npos)
                line.what = line.what.substr(0, at) + ": no record carries it, baked life by life";
        LayerFit baked = BakeSprites(layer, billboards, *plan, [&](std::string what) {
            own.ledger.push_back({layer.name, std::move(what)});
        });
        LayerFit::Life life;
        life.step = plan->reading.step;
        life.births = plan->births;
        for (cross::Sc2BakedSprite& sprite : baked.sprites)
            sprite.life = static_cast<f32>(plan->lives);
        baked.lives.assign(baked.sprites.size(), life);
        own.layers.push_back(std::move(baked));
        // What it spawns rides its quads (`RideLives`).
        fx.bakes[layerIndex] = *plan;
    });
}

} // namespace whiteout::flakes::corn_fit
