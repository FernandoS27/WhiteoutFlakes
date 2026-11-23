// Heads born once together that lay a trail as they live (D§12.3, D§7.4,
// `PlanSlots`' timed plan): each slot a bone keyed per clip over its life,
// what it lays a rider laid from its birth to its death, and what it draws a
// record seated at the bone. Starfall's falling stars and their rings.

#include "effect_draft.h"

#include "bake.h"

#include <cmath>
#include <cstdio>

namespace whiteout::flakes::corn_fit {

namespace {

/// @p spec at its bone and nowhere else: no shape, launch, fall or turn of
/// its own, and local to the bone.
void Seat(cross::Sc2ParticleSpec& spec) {
    m3::ParticleEmitter& record = spec.record;
    for (auto* none : {&record.initialSpeed, &record.initialSpeedRandom, &record.outerRadius,
                       &record.innerRadius}) {
        none->initValue = 0.0f;
        none->animId = 0;
    }
    record.emitterShape = m3::EmitterShape::Point;
    record.gravity = 0.0f;
    record.additionalFlags &= ~m3::ParticleAdditionalFlag::WorldSpace;
    record.flags &= ~m3::ParticleFlag::SpawnTrailingParticles;
    spec.offset = {0.0f, 0.0f, 0.0f};
    spec.worldAxes = spec.coneTurns = false;
    spec.spin = 0.0f;
    spec.trailChild = -1;
}

/// A ledger line of a layer's own motion, which its bone now carries.
bool OfItsOwnWay(const LedgerLine& line) {
    for (const char* prefix : {"motion:", "shape:", "velocity:", "frame:"})
        if (line.what.rfind(prefix, 0) == 0)
            return true;
    return false;
}

} // namespace

void LiveHeads(EffectDraft& fx) {
    const corn_read::EffectModel& model = fx.model;
    for (std::size_t headIndex = 0; headIndex < model.layers.size(); ++headIndex) {
        if (!fx.bakes[headIndex] || !fx.bakes[headIndex]->timed)
            continue;
        const BakePlan& plan = *fx.bakes[headIndex];
        const corn_read::Layer& head = model.layers[headIndex];
        const corn_dag::BakeReading& reading = plan.reading;
        // Its place: the one its kicks hand, where its first quad draws.
        std::string place = plan.places.empty() ? std::string() : plan.places.front();
        for (const corn_read::Renderer& renderer : head.renderers)
            if (renderer.enabled && place.empty())
                place = DrawnBy(renderer).position;
        const std::size_t column = static_cast<std::size_t>(
            std::find(reading.fields.begin(), reading.fields.end(), place) -
            reading.fields.begin());
        if (column >= reading.fields.size())
            continue;
        // A bone a slot: its life from its birth, a place a step.
        LayerFit bones;
        bones.layer = head.name;
        f64 lives = 0.0;
        for (const corn_dag::BakeReading::Particle& slot : reading.particles) {
            const std::vector<corn_dag::Lanes>& path = slot.values[column];
            const std::size_t born = slot.reborn > 0 ? slot.reborn % path.size() : 0;
            LayerFit::Life life;
            life.step = reading.step;
            life.births.squirts = {{plan.late, 1u}};
            for (std::size_t k = 0; k < path.size(); ++k) {
                const corn_dag::Lanes& at = path[(born + k) % path.size()];
                life.places.push_back(plan.worldAxes ? BakeFramed(at[1], -at[0], at[2])
                                                     : BakeFramed(at[0], at[1], at[2]));
            }
            cross::Sc2BakedSprite sprite;
            sprite.draws = false;
            sprite.worldAxes = plan.worldAxes;
            sprite.position.keys = {life.places.front()};
            lives = std::max(lives, static_cast<f64>(path.size()) * reading.step);
            bones.sprites.push_back(std::move(sprite));
            bones.lives.push_back(std::move(life));
        }
        const std::size_t count = bones.sprites.size();
        if (count == 0)
            continue;
        // What rides them is laid from their birth to their death; a strip
        // only as its bone moves, a frame past its birth to a frame before
        // each clip's end, where the bone holds: on a still bone it lays its
        // points in a pile its noise fans out, and a clip that loops would
        // draw the bone's jump back to its start.
        for (EffectFit& fitted : fx.each)
            for (LayerFit& layerFit : fitted.layers)
                for (LayerFit::Ride& ride : layerFit.riding)
                    if (ride.layer == head.name)
                        for (std::vector<Births>* list : {&ride.births, &ride.strips})
                            for (Births& births : *list) {
                                const bool strip = list == &ride.strips;
                                births.delay = plan.late + (strip ? corn_dag::kFrame : 0.0);
                                births.beforeEnd = strip ? corn_dag::kFrame : 0.0;
                                births.lasts = lives;
                                births.squirts.clear();
                                births.first = false;
                            }
        // What it draws: its first record seated at each bone, born with it,
        // the heads shared out over the bones.
        std::vector<LedgerLine>& ledger = fx.each[headIndex].ledger;
        const bool draws = !fx.each[headIndex].layers.empty() &&
                           !fx.each[headIndex].layers.front().particles.empty();
        if (draws) {
            LayerFit& own = fx.each[headIndex].layers.front();
            own.particles.resize(1);
            for (auto* beside : {&own.fades})
                beside->resize(std::min<std::size_t>(beside->size(), 1));
            own.residuals.resize(std::min<std::size_t>(own.residuals.size(), 1));
            own.flipbooks.resize(std::min<std::size_t>(own.flipbooks.size(), 1));
            own.births.clear();
            own.trails.clear();
            Seat(own.particles.front());
            own.particles.front().record.maxParticles =
                static_cast<u32>(std::ceil(plan.alive / static_cast<f64>(count))) + kPoolSpare;
            for (std::size_t k = 0; k < count; ++k) {
                const auto upTo = [&](std::size_t n) {
                    return std::llround(plan.alive * static_cast<f64>(n) / static_cast<f64>(count));
                };
                Births births;
                births.squirts = {{plan.late, static_cast<u32>(upTo(k + 1) - upTo(k))}};
                own.riding.push_back({head.name, k, {std::move(births)}, {}});
            }
            std::erase_if(ledger, OfItsOwnWay);
        }
        char line[400];
        std::snprintf(line, sizeof line,
                      "lifetime: lives and dies%s and %s, %.0f born once together: %zu bone(s) "
                      "keyed per clip over a life of %.2f s from their birth, each %slaying %.2f "
                      "of a head's, its riders in the world (D§12.3)",
                      draws ? "" : ", drawing nothing,",
                      plan.turns ? "turns about the effect's z" : "goes one way every life",
                      plan.alive, count, lives, draws ? "a record at it and " : "",
                      plan.alive / static_cast<f64>(count));
        fx.livedLedger[headIndex].push_back({head.name, line});
        fx.livedLedger[headIndex].push_back(
            {head.name,
             plan.turns ? "frame: StarCraft II's trail link would lay its children in its "
                          "spinning bone's space, unturned: the bones' riders take its place"
                        : "spawn timing: StarCraft II's trail link would lay what a step births "
                          "in one place: the bones' riders are swept along its way"});
        fx.lived[headIndex] = std::move(bones);
    }
}

} // namespace whiteout::flakes::corn_fit
