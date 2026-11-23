// What a layer's motion loses in the reading, and the axes its record keeps as
// its host turns (fix plan F2).

#include "layer_draft.h"

#include "beam.h"
#include "shape_fit.h"
#include "stream_use.h"

#include <cstdio>

namespace whiteout::flakes::corn_fit {

bool PlanFrame(LayerDraft& d) {
    const Ledger& ledger = d.ledger;
    const bool follows = d.parents.follows;
    const corn_dag::LayerReading& reading = d.reading;
    const bool persist = d.lives.persist;
    const f64 lifeLo = d.lives.lifeLo;
    const f64 lifeHi = d.lives.lifeHi;
    const corn_dag::MotionReading::Drift& drift = d.reading.motion.drift;
    bool& worldAxes = d.frame.worldAxes;
    corn_dag::MotionReading& motion = d.frame.motion;
    if (!reading.motion.classified) {
        ledger("motion: " + reading.motion.why + ": not carried");
        return false;
    }
    // A drift read is the turbulence carried as noise (P2.7), below.
    std::string calmed = reading.motion.calmed;
    if (!drift.rms.empty())
        calmed = calmed.find("collision") != std::string::npos
                     ? "its collision with the scene (P3.6)"
                     : "";
    if (const corn_dag::MotionReading::Collision& collision = reading.motion.collision;
        !calmed.empty())
        ledger("motion: " + calmed + " is dropped" +
               (drift.why.empty() ? "" : " (" + drift.why + ")") +
               (collision.collides && !collision.read
                    ? (collision.why.empty() ? "" : " (" + collision.why + ")") +
                          std::string(": the particles pass through")
                    : ""));
    // A path off by under `kPathErrorSaid` of its travel is not said; one off
    // by over `kTau` has no law within Rule A.
    constexpr f64 kPathErrorSaid = 1e-3;
    if (!reading.motion.beam.axis.empty()) {
        SayBeam(reading.motion, ledger);
    } else if (const f64 pathError = reading.motion.pathError;
               reading.motion.pathRead && pathError > kPathErrorSaid) {
        char line[192];
        std::snprintf(line, sizeof(line),
                      "motion: no field moves the position: its path as a launch under a drag "
                      "and a gravity, off by %.3f of its travel%s",
                      pathError, pathError > kTau ? " (no law within Rule A): carried" : "");
        ledger(line);
    }
    if (reading.motion.nudged)
        ledger("position: the push toward the camera is dropped (D§9.7)");
    if (reading.motion.spatial && follows)
        ledger("position: finds its head in a spatial layer as it goes: on its head's place "
               "bone, moving with it (P3.3)");
    else if (reading.motion.spatial)
        ledger("position: the spatial-layer query is dropped (D§9.7)", Note::SpatialQueryDropped);
    if (reading.motion.positionFrame == corn_dag::FrameUse::Other ||
        reading.motion.velocityFrame == corn_dag::FrameUse::Other) {
        // A birth read off the parent's payload sits where its parent is
        // (P2.5, P3), which the reading has no parent for.
        const bool payload =
            ((reading.motion.birthPosition.depends | reading.motion.birthVelocity.depends) &
             corn_dag::kPayload) != 0;
        if (payload) {
            ledger("frame: born where its parent particle is: not carried");
            return false;
        }
        // Read in the emitter's frame: right while the host does not turn;
        // what follows its head is in its head's.
        if (!follows)
            ledger("frame: the birth neither turns with the emitter nor keeps the world's axes: "
                   "read in the emitter's, right while the host does not turn",
                   Note::FrameOfNeither);
    }
    // A follower stepped in the world's axes, or births drawn in them and
    // none that turn, keep the world's axes on a child keyed to undo the
    // host's turn (`Sc2ParticleSpec::worldAxes`). Not under a quad whose
    // axes turn with the node.
    {
        const corn_dag::MotionReading& asRead = reading.motion;
        const auto eitherFrameIs = [&](corn_dag::FrameUse frame) {
            return asRead.positionFrame == frame || asRead.velocityFrame == frame;
        };
        bool axesTurn = false;
        for (const corn_dag::StreamReading& stream : reading.streams)
            axesTurn = axesTurn || (stream.atRest && stream.form != Form::Unclassified);
        const bool worldStep =
            asRead.followsEmitter && asRead.stepFrame == corn_dag::FrameUse::World;
        const bool worldBirths =
            eitherFrameIs(corn_dag::FrameUse::World) && !eitherFrameIs(corn_dag::FrameUse::Turns) &&
            !(asRead.followsEmitter && asRead.stepFrame == corn_dag::FrameUse::Turns);
        // An orbit turns about the emitter's z: its bones spin in the
        // emitter's frame.
        worldAxes = !axesTurn && !eitherFrameIs(corn_dag::FrameUse::Other) &&
                    (worldStep || worldBirths) && asRead.orbits.empty();
        // A follower whose births fill a shape that turns with the host
        // keeps that turn where the shape outweighs what it travels in the
        // world's axes over a life (F2): its shape placed, its motion
        // turned with the host instead.
        if (worldAxes && worldStep && asRead.positionFrame == corn_dag::FrameUse::Turns &&
            !persist) {
            const f64 shape = BirthSpread(asRead);
            const f64 travel = WorldTravel(asRead, 0.5 * (lifeLo + lifeHi));
            if (shape > travel) {
                worldAxes = false;
                char line[256];
                std::snprintf(line, sizeof line,
                              "frame: steps in the world's axes as it follows the emitter: kept "
                              "in the emitter's, its births' shape (%.3f across) outweighing "
                              "what it travels (%.3f): its motion turns with the host",
                              shape, travel);
                ledger(line);
            }
        }
        if (worldAxes)
            ledger(std::string("frame: ") +
                   (worldStep ? "steps in the world's axes as it follows the emitter"
                              : "drawn in the world's axes") +
                   ": on a child keyed per clip to undo the host's turn");
        else if (eitherFrameIs(corn_dag::FrameUse::World))
            ledger("frame: drawn in the world's axes; right while the host does not turn");
        if (worldAxes && asRead.positionFrame == corn_dag::FrameUse::Turns)
            ledger("shape: turns with the host in the source; keeps the world's axes");
    }
    // A place a spatial layer hands is the world's, and what a birth that
    // reads no emitter adds to it keeps the world's axes, though its frame
    // reads as neither: turned as a velocity drawn in them is, or one along
    // its place (a burst closing on its head) would leave it.
    const bool placedInWorld =
        reading.motion.spatial && reading.motion.positionFrame == corn_dag::FrameUse::Other &&
        (reading.motion.birthPosition.depends & corn_dag::kEmitter) == 0;
    motion = TurnedBack(
        TurnedBack(reading.motion,
                   reading.motion.positionFrame == corn_dag::FrameUse::World || placedInWorld,
                   reading.motion.velocityFrame == corn_dag::FrameUse::World),
        true, true);
    return true;
}

} // namespace whiteout::flakes::corn_fit
