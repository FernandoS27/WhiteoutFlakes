#pragma once

// Immortal layers of few particles as sprites on bones (D§12.4), and heads
// that draw nothing as bones alone (D§12.3).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// A bake's reading in its frame bone's axes: the effect's frame, which that
/// bone is, as it is (a record's offset turns because its reading is turned
/// back, `TurnedBack`, which a bake's is not).
Vector3f BakeFramed(f64 x, f64 y, f64 z);

/// The fields one billboard renderer draws a particle with.
struct DrawnFields {
    std::string position, size, color, rotation, cell, axis0, axis1;
};

DrawnFields DrawnBy(const corn_read::Renderer& r);

/// What the bake reads of a layer it takes.
struct BakePlan {
    u32 kept = 0;
    corn_dag::BakeReading reading;
    /// The reading with each colour field the team's times one of its own
    /// (P1.2) as that colour, which the material's team layer takes.
    std::optional<corn_dag::BakeReading> team;
    /// Per field: the team's times its colour, and that colour's miss over
    /// its peak (`TeamMiss`, 0 within 2%); none where it is not the team's.
    std::vector<std::optional<f64>> teamFields;
    /// A colour field reads the team other than as a factor.
    bool teamOther = false;
    /// Its spawner is born this late (seconds), which the loop loses.
    f64 late = 0.0;
    /// Of that step, the share its births live (`SpawnReading::share`).
    f64 share = 1.0;
    /// A head that draws nothing (D§12.3): the fields its kicks hand as
    /// places, which alone the reading keeps; its sprites draw nothing.
    bool carrier = false;
    std::vector<std::string> places;
    /// Its places keep the world's axes as the emitter turns
    /// (`KeepsWorldAxes`); `axesTurn`: they do, but its quads' axes turn.
    bool worldAxes = false, axesTurn = false;
};

/// The bake of @p layer, when it takes it: every renderer a billboard facing
/// the camera or a plane, at most `kBakeMost` particles born once that never
/// die, and every field drawn repeating on a loop. What its particles kick
/// as they fly is read at @p speed sim units a second. A layer that draws
/// nothing is baked as a head (D§12.3): each field its kicks hand as a
/// place repeating on a loop. @p why: why it takes no head.
std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed,
                                 std::string* why = nullptr);

/// The sprites of a layer @p plan takes, one per particle and renderer.
LayerFit BakeSprites(const corn_read::Layer& layer,
                     const std::vector<const corn_read::Renderer*>& billboards,
                     const BakePlan& plan, const std::function<void(std::string)>& ledger);

/// A head's bake (D§12.3): a sprite that draws nothing per place it hands
/// and particle, place by place, as `BakeSprites` goes renderer by renderer.
LayerFit HeadSprites(const corn_read::Layer& layer, const BakePlan& plan,
                     const std::function<void(std::string)>& ledger);

} // namespace whiteout::flakes::corn_fit
