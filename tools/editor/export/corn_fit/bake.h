#pragma once

// Immortal layers of few particles as sprites on bones (D§12.4), and heads
// that draw nothing as bones alone (D§12.3).

#include "fit_common.h"

namespace whiteout::flakes::corn_fit {

/// The most particles a layer may keep to be baked, and the most slots a
/// head that lives and dies is kept as.
constexpr u32 kBakeMost = 8;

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
    /// A head that lives and dies, born at a rate: `kept` slots, each born
    /// again where it dies (`PlanSlots`), for the `alive` the source keeps
    /// at once; each slot's kicks are its share of theirs.
    bool slots = false;
    f64 alive = 0.0;
};

/// @p fields of @p layer keep the world's axes as its emitter turns: born and
/// stepped a few frames with the emitter turned about z, each is where it is
/// with the emitter at rest, not turned with it (as `Classify` tells a
/// birth's frame, in a calm scene). @p still: fields that must not turn
/// either, which may lie on the axis (a plane's axes).
bool KeepsWorldAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                    const std::vector<std::string>& fields,
                    const std::vector<std::string>& still = {});

/// The bake of @p layer, when it takes it: every renderer a billboard facing
/// the camera or a plane, at most `kBakeMost` particles born once that never
/// die, and every field drawn repeating on a loop. What its particles kick
/// as they fly is read at @p speed sim units a second. A layer that draws
/// nothing is baked as a head (D§12.3): each field its kicks hand as a
/// place repeating on a loop. @p why: why it takes no head.
std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed,
                                 std::string* why = nullptr);

/// A head that draws nothing, lives and dies, born at a steady rate, and
/// turns about the effect's z as it lays what it kicks (D§12.3): kept as a
/// few slots, a bone each keyed over one life, that its children ride in the
/// world. StarCraft II's trail link hands a child its head's place in the
/// head's own space, so a head on a spinning bone lays it unturned. Its
/// kicks are read moving at @p speed too, as `PlanBake`'s. @p why: why it
/// takes none.
std::optional<BakePlan> PlanSlots(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed,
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
