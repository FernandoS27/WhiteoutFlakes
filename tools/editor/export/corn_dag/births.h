#pragma once

// A particle as its layer's init leaves it, and what its spawners hand it.

#include "../corn_dag.h"

namespace whiteout::flakes::corn_dag {

struct Particle {
    Fields fields;
    f64 life = 0.0; ///< seconds; infinity when immortal, 0 when its first step ends it
};

/// One particle born: the init program run with seed @p seed; the @p index-th
/// of @p handed's places where its spawner hands one.
bool Birth(const corn_read::EffectModel& model, const corn_read::Layer& layer, Evaluator* init,
           Rng rng, Particle& particle, const Scene& scene, const HandedPlaces& handed = {},
           std::size_t index = 0);

} // namespace whiteout::flakes::corn_dag
