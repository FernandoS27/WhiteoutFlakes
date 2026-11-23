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
    /// Its slots turn about the effect's z; otherwise every life goes one way.
    bool turns = false;
    /// The lives a looping slot goes through, one after another, each on
    /// draws of its own: its loop is that many lives long (`PlanSlots`).
    u32 loopLives = 1;
    /// Its heads are born once, together, `late` in: each slot one life
    /// keyed per clip from then, not a loop, and a head that draws a record
    /// at its bone, not a quad (`LiveHeads`).
    bool timed = false;
    /// Its heads are born together, and again every `cycle` seconds (0: not
    /// so): each slot one life of `cycleLives` frames on a loop that long,
    /// held where it dies the rest (`CycleSlots`).
    f64 cycle = 0.0;
    std::vector<u32> cycleLives;
    /// A drawn layer that lives and dies, born at set times (`PlanLives`):
    /// the seconds each lives (0: not one), and its births. Its reading is
    /// one life from its birth, which its sprites key per clip.
    f64 lives = 0.0;
    Births births;
    /// A drawn layer that lives and dies, born at a steady rate (`PlanRates`):
    /// its births a second (0: not one). Its reading is `kept` sampled lives,
    /// each on the one loop they share from a birth of its own, a birth
    /// apart, and nothing where it is dead.
    f64 rated = 0.0;
};

/// @p fields of @p layer keep the world's axes as its emitter turns: born and
/// stepped a few frames with the emitter turned about z, each is where it is
/// with the emitter at rest, not turned with it (as `Classify` tells a
/// birth's frame, in a calm scene). @p still: fields that must not turn
/// either, which may lie on the axis (a plane's axes).
bool KeepsWorldAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                    const std::vector<std::string>& fields,
                    const std::vector<std::string>& still = {});

/// Whether a drawn bake's places keep the world's axes (`BakePlan::
/// worldAxes`), as a head's (P3.3): a plane's or an axis's axes must keep
/// them too, or the quad would stop turning with its host (`axesTurn`).
void KeepAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer, BakePlan& plan);

/// The bake of @p layer, when it takes it: every renderer a billboard facing
/// the camera or a plane, at most `kBakeMost` particles born once that never
/// die, and every field drawn repeating on a loop. What its particles kick
/// as they fly is read at @p speed sim units a second. A layer that draws
/// nothing is baked as a head (D§12.3): each field its kicks hand as a
/// place repeating on a loop. @p why: why it takes no head.
std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed,
                                 std::string* why = nullptr);

/// A head that lives and dies, born at a steady rate, and turns about the
/// effect's z as it lays what it kicks, or goes one way every life (D§12.3):
/// kept as a few slots, a bone each keyed over one life, that its children
/// ride in the world. StarCraft II's trail link hands a child its head's
/// place in the head's own space, so a head on a spinning bone lays it
/// unturned, and what one step births it lays in one place. A head that
/// draws is its slots' quads (`BakeSprites`), where the bake draws them. Its
/// kicks are read moving at @p speed too, as `PlanBake`'s. @p why: why it
/// takes none.
std::optional<BakePlan> PlanSlots(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed,
                                  std::string* why = nullptr);

/// The fields @p layer's renderers draw with, where each is a quad the bake
/// draws (`PlanBake`'s) in a colour that is not the team's; none otherwise.
std::vector<std::string> QuadFields(const corn_read::EffectModel& model,
                                    const corn_read::Layer& layer);

/// A drawn layer of at most `kBakeMost` particles born at set times that
/// live and die, every birth the same life (no draw of its own), its lives
/// apart (D§12.4): read over one life from its birth as `PlanSlots` reads a
/// slot's, for `BakeSprites` to draw as an immortal one's quads, each stream
/// one life long. `BakeLives` offers it what no record carries. @p why: why
/// it takes none.
std::optional<BakePlan> PlanLives(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, f64 speed,
                                  std::string* why = nullptr);

/// What the ledger says of how long a bake of lives (@p plan) lives.
void SayLives(const BakePlan& plan, const std::function<void(std::string)>& ledger);

/// A drawn layer born at a steady rate whose particles live and die, none
/// handed a place and none spawning another (D§12.4): as many quads as are
/// born over a loop its longest sampled life fits in, each one sampled life
/// from its own birth on that loop, for `BakeSprites` to draw as an immortal
/// one's. `BakeRates` offers it what no record carries. @p why: why it takes
/// none.
std::optional<BakePlan> PlanRates(const corn_read::EffectModel& model,
                                  const corn_read::Layer& layer, std::string* why = nullptr);

/// What the ledger says of how long a bake of a rate's births (@p plan)
/// lives, on its loop of @p loops.
void SayRates(const BakePlan& plan, const std::string& loops,
              const std::function<void(std::string)>& ledger);

/// Where a slot's riders lay over the loop of its place, field @p column
/// (`Sc2BakedSprite::lays`): not as its bone flies back from where it dies
/// to where it is born, at each of the @p lives its loop holds. Empty where
/// it dies near there, or never.
cross::Sc2Loop<f32> SlotLays(const corn_dag::BakeReading& reading,
                             const corn_dag::BakeReading::Particle& slot, std::size_t column,
                             u32 lives);

/// How often @p layer is born again: its births read over two minutes, each
/// spawner on its way handed its own running index, three or more at one
/// period, as many each time, on to the reading's end. 0 where they are not.
f64 RebornEvery(const corn_read::EffectModel& model, const corn_read::Layer& layer);

/// @p plan's slots, each read as one life from its birth, born again every
/// @p cycle seconds (`RebornEvery`): each field's loop the cycle, held where
/// it dies until its next birth. False, and nothing changed, where a life
/// fills the cycle.
bool CycleSlots(BakePlan& plan, f64 cycle);

/// Where slot @p slot of @p plan's cycle lays its riders
/// (`Sc2BakedSprite::lays`): as it lives, but over the step its bone flies
/// from where it died to its birth.
cross::Sc2Loop<f32> CycleLays(const BakePlan& plan, std::size_t slot);

/// What the ledger says of a head kept as slots (@p plan), on loops of
/// @p loops; @p flies: its riders lay nothing as a bone flies back.
void SaySlots(const BakePlan& plan, const std::string& loops, bool flies,
              const std::function<void(std::string)>& ledger);

/// The sprites of a layer @p plan takes, one per particle and renderer.
LayerFit BakeSprites(const corn_read::Layer& layer,
                     const std::vector<const corn_read::Renderer*>& billboards,
                     const BakePlan& plan, const std::function<void(std::string)>& ledger);

/// A head's bake (D§12.3): a sprite that draws nothing per place it hands
/// and particle, place by place, as `BakeSprites` goes renderer by renderer.
LayerFit HeadSprites(const corn_read::Layer& layer, const BakePlan& plan,
                     const std::function<void(std::string)>& ledger);

} // namespace whiteout::flakes::corn_fit
