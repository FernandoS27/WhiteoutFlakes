#pragma once

// A layer's births, read by stepping its spawners (D§7).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// What one instance of a spawner kicks of an event: at its birth, and on each
/// step after it until its own clock ends it.
struct SpawnerKicks {
    u32 atBirth = 0;
    std::vector<u32> frames; ///< One per step, from its birth.
    bool dies = false;
    std::string why;
    /// The share of its first frame the first spawn lives (`KickTimes`).
    f64 share = 1.0;
    /// How far apart the places its kicks hand lie: the diagonal of their
    /// box, 0 for a spawner that stands.
    f64 spread = 0.0;
};

/// @p layer's programs read the running index its spawner's kick hands it
/// (`corn_dag::Scene::spawnIndex`).
bool ReadsSpawnIndex(const corn_read::Layer& layer);

/// `StepSpawner`'s @p stop for an effect that runs on.
constexpr u32 kNeverStops = ~0u;

/// One instance of @p spawner born on frame @p born (30 Hz from the effect's
/// start), stepped as the runtime steps it up to frame @p last: its clock is
/// its `self.invLife`, advanced before each step, or its step's store to
/// `self.lifeRatio`; it steps once more on the frame it reaches 1, then dies.
/// Its first step is @p share of a frame, its clock's and its `scene.dt`
/// (the runtime's newborn share, B2). From frame @p stop on the effect is
/// stopped: not running, its age held. The emitter flies along x at
/// @p speed sim units a second from the effect's start. Its own spawner's
/// kick hands it @p index (`Scene::spawnIndex`). With @p ground, its rays hit
/// a plane at that height (`Scene::ground`); otherwise all miss.
SpawnerKicks StepSpawner(const corn_read::EffectModel& model, const corn_read::Layer& spawner,
                         const corn_read::EventSlot& slot, u32 born, u32 last,
                         u64 seed = kProbeSeed, f64 share = 1.0, u32 stop = kNeverStops,
                         f64 speed = 0.0, std::optional<f64> index = std::nullopt,
                         std::optional<f64> ground = std::nullopt);

/// What each particle of @p head kicks of @p slot's event a second as it
/// lives, its birth's and its death's kicks aside: StarCraft II's trail rate
/// (D§7.4), the mean of eight seeds over a ground at the emitter's height
/// (a head that hits it dies there, as StarCraft II's on the terrain, and a
/// falling one lays more a second the longer it falls). 0 where it kicks none
/// as it lives; where
/// the places its kicks hand lie within two Warcraft III units (a head that
/// stands lays them where it stands, as its children cross already); or
/// where over a ground at the emitter's height it kicks under half as many a
/// second (its hits, which a calm scene, every ray missing, reads as kicks
/// on every step).
f64 TrailRate(const corn_read::EffectModel& model, const corn_read::Layer& head,
              const corn_read::EventSlot& slot);

/// How many of @p layer are born on each of the effect's first @p frames
/// (30 Hz), whole, each spawner on its way stepped as the runtime steps it,
/// one that reads a running index handed its own (every Nth birth, D§7.1).
/// Empty, with @p why, where a spawner on the way cannot be read.
std::vector<u32> RunningBirths(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                               u32 frames, std::string& why);

/// A spawner on @p layer's way counts its births by the distance its emitter
/// moves or turns (a trail, P2.4): read with the emitter still, they are a
/// still host's.
bool BirthsFollowEmitter(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                         u32 depth = 0);

/// What a calm scene leaves out of a spawner's step on @p layer's way
/// (`corn_dag::Calmed`): its births are read without it.
std::string SpawnersCalmed(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                           u32 depth = 0);

/// Marks dead what @p model's root leaves alone with the attributes it holds:
/// the other effects of a file that packs several (`corn_effect_pack.h`).
void LeaveUnstarted(corn_read::EffectModel& model);

// What a spawner that kicks nothing is read as, standing and flying (a trail
// by distance is read both ways, D§7.4).
constexpr const char* kSpawnsNothingStill =
    "its spawner spawns nothing while its emitter stands still";
constexpr const char* kSpawnsNothingFlying = "its spawner spawns nothing as its emitter flies";
constexpr const char* kSpawnsNothingEither = "its spawner spawns nothing, still or flying";

} // namespace whiteout::flakes::corn_fit
