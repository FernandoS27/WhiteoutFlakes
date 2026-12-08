// A layer's life, and the pool an immortal one keeps (D§8.1, D§12.4).

#include "layer_draft.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

bool PlanLife(LayerDraft& d) {
    const LayerRole& as = d.as;
    const Ledger& ledger = d.ledger;
    const corn_dag::LayerReading& reading = d.reading;
    const SpawnReading& spawn = d.births.spawn;
    const corn_dag::LifetimeReading& life = d.reading.lifetime;
    bool& persist = d.lives.persist;
    u32& kept = d.lives.kept;
    f64& lifeLo = d.lives.lifeLo;
    f64& lifeHi = d.lives.lifeHi;
    if (!life.classified) {
        ledger("lifetime: " + life.why + ": not carried");
        return false;
    }
    // A life of no length (`self.invLife = inf`) shows the end of its curves
    // for a frame at most.
    if (!life.infinite && !(life.hi > 0.0)) {
        ledger("lifetime: its first step ends it: not carried");
        return false;
    }
    // Two spawners may hand lives apart: a record draws its life and the
    // rest each on its own.
    if (life.handed)
        ledger(d.layer.parentEvents.size() > 1
                   ? "lifetime: what its spawners hand it, each birth its own spawn's; lost: "
                     "which spawner handed it, and what else that one hands with it"
                   : "lifetime: what its spawner hands it, each birth its own spawn's");
    // An immortal particle born at the start (D§12.4, the persist rung).
    // StarCraft II's particles are mortal, so the record keeps N alive:
    // its pool holds N, and a rate that asks for a birth every frame
    // refills a slot the frame it frees, from the first frame on and
    // through every clip, with no clip event to miss. Each lives one
    // period of its streams, read as its life.
    persist = life.infinite;
    if (persist && !as.Persists()) {
        ledger("lifetime: lives until killed: as a trail child, not carried");
        return false;
    }
    kept = spawn.stops > 0.0 ? spawn.started : (spawn.burst > 0 ? spawn.burst : spawn.started);
    constexpr f64 kForever = 3600.0;
    if (persist) {
        std::string why = life.windowed ? std::string() : life.periodWhy;
        if (why.empty() && spawn.rate > 0.0 && spawn.stops <= 0.0)
            why = "more are born at a steady rate";
        if (why.empty() && kept == 0)
            why = "none is born at the start";
        if (!why.empty()) {
            ledger("lifetime: the particle lives until killed, and " + why + ": not carried");
            return false;
        }
        char line[200];
        std::snprintf(line, sizeof(line),
                      "lifetime: lives until killed: %u kept alive, each living %s %.2f s; "
                      "lost: the intro and the phase (D§12.4)",
                      kept, life.period > 0.0 ? "one period of its streams," : "",
                      life.period > 0.0 ? life.period : kForever);
        ledger(line);
    }
    lifeLo = persist ? (life.period > 0.0 ? life.period : kForever) : life.lo;
    lifeHi = persist ? lifeLo : life.hi;
    for (const corn_dag::StreamReading& stream : reading.streams)
        if (!stream.loss.empty())
            ledger(stream.field + ": " + stream.loss);
    return true;
}

} // namespace whiteout::flakes::corn_fit
