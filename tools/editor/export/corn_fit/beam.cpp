// A quad standing on one end (a beam) as StarCraft II's Pinned quad (D§10.4).

#include "beam.h"

#include "orient.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

void SayBeam(const corn_dag::MotionReading& motion,
             const std::function<void(std::string)>& ledger) {
    const corn_dag::MotionReading::Beam& beam = motion.beam;
    // A far end off by under this of its length, or an end drifting under
    // that much of it, is not said.
    constexpr f64 kErrorSaid = 1e-3;
    constexpr f64 kDriftSaid = 0.02;
    char off[96] = "";
    if (beam.error > kErrorSaid)
        std::snprintf(off, sizeof off, ", off by %.3f of its length as it shows%s", beam.error,
                      beam.error > kTau ? " (no law within Rule A): carried" : "");
    ledger(std::string("motion: a beam standing on one end: its far end's path from there as a "
                       "launch under a drag and a gravity") +
           off);
    if (beam.drift > kDriftSaid) {
        char line[160];
        std::snprintf(line, sizeof line,
                      "motion: the end its beam stands on drifts %.2f of its length over a life: "
                      "held where it is born",
                      beam.drift);
        ledger(line);
    }
}

bool PinBeam(const corn_read::Renderer& r, const corn_dag::LayerReading& reading,
             cross::Sc2ParticleSpec& spec, const std::function<void(std::string)>& ledger) {
    const corn_dag::MotionReading& motion = reading.motion;
    if (motion.beam.axis.empty() || corn_dag::AxisField(r, 0) != motion.beam.axis)
        return false;
    m3::ParticleEmitter& record = spec.record;
    record.instanceType = m3::ParticleInstanceType::Pinned;
    // Its width where its particle is, of the width where it was born.
    record.instanceDistance = 1.0f;
    // A Pinned quad puts V = 0 at its particle, the far end: +Axis0's where
    // the beam stands on its other end.
    MirrorAxial(r.billboardMode, spec, motion.anchor > 0.0 ? 1.0 : -1.0, ledger);
    ledger("billboard: a beam pinned where it is born: StarCraft II keeps its width as the model "
           "is scaled");
    if (r.billboardMode == corn_read::kBillboardAxisCapsule)
        ledger("billboard: a capsule's caps: the quad's ends, the texture run over its whole "
               "length");
    return true;
}

} // namespace whiteout::flakes::corn_fit
