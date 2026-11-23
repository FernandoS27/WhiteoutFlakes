// Immortal layers of few particles as sprites on bones (D§12.4), and heads
// that draw nothing as bones alone (D§12.3).

#include "bake.h"

#include "head_read.h"
#include "stream_use.h"
#include "team_colour.h"

#include <cstdio>
#include <cstdlib>
#include <numeric>

namespace whiteout::flakes::corn_fit {

namespace {

// ---------------------------------------------------------------------------
// The bake (D§12.4): an immortal layer of few particles as quads on bones,
// keyed over a global loop, its children riding each particle.
// ---------------------------------------------------------------------------

/// Loops' periods nearer than this, in seconds, are one in the ledger.
constexpr f32 kSamePeriod = 1e-4f;
/// A layer born later than this, in seconds, is born late in the ledger.
constexpr f64 kBornLate = 0.1;

} // namespace

Vector3f BakeFramed(f64 x, f64 y, f64 z) {
    return Vector3f{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)};
}

DrawnFields DrawnBy(const corn_read::Renderer& renderer) {
    DrawnFields drawn;
    drawn.position = InputField(renderer, corn_read::kInputPosition);
    drawn.size = SizeField(renderer);
    drawn.color = InputField(renderer, 0, "Color");
    drawn.rotation = InputField(renderer, corn_read::kInputRotation);
    drawn.cell = InputField(renderer, 0, "TextureID");
    drawn.axis0 = corn_dag::AxisField(renderer, 0);
    drawn.axis1 = corn_dag::AxisField(renderer, 1);
    return drawn;
}

namespace {

/// The longest loop a baked stream may key, in frames: two minutes.
constexpr u64 kBakeLongest = 3600;

/// The frames a stream drawn from @p fields of particle @p i repeats every:
/// their loops' least common multiple (0: every one still).
u64 LoopOf(const corn_dag::BakeReading& reading, std::size_t i,
           std::initializer_list<const std::string*> fields) {
    u64 loop = 0;
    for (const std::string* name : fields)
        for (std::size_t f = 0; f < reading.fields.size(); ++f)
            if (!name->empty() && reading.fields[f] == *name) {
                const u64 own = reading.particles[i].loops[f];
                if (own != 0)
                    loop = loop == 0 ? own : std::lcm(loop, own);
            }
    return loop;
}

} // namespace

bool KeepsWorldAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                    const std::vector<std::string>& fields, const std::vector<std::string>& still) {
    if (!layer.init || !layer.evolve || fields.empty())
        return false;
    // A push toward the camera keeps the world's axes as the emitter turns,
    // which says nothing of the place it pushes from: read without it, as the
    // bake reads (one such field at most).
    std::string nudged;
    {
        corn_dag::Evaluator init(model, layer, *layer.init), evolve(model, layer, *layer.evolve);
        for (const std::vector<std::string>* from : {&fields, &still})
            for (const std::string& field : *from)
                if (((init.StoreDepends(field) | evolve.StoreDepends(field)) & corn_dag::kCamera) !=
                    0) {
                    if (!nudged.empty() && nudged != field)
                        return false;
                    nudged = field;
                }
    }
    // The emitter's turn about z where a run turns it, in radians.
    constexpr f64 kTurnRadians = 0.7;
    const f64 cosTurn = std::cos(kTurnRadians), sinTurn = std::sin(kTurnRadians);
    const auto stepLayer = [&](bool turned) -> std::optional<corn_dag::Fields> {
        // The few frames it is stepped.
        constexpr u32 kFramesStepped = 4;
        corn_dag::Evaluator init(model, layer, *layer.init), evolve(model, layer, *layer.evolve);
        corn_dag::Fields out;
        out["self.lifeRatio"] = corn_dag::Value{};
        corn_dag::Rng rng(kProbeSeed);
        corn_dag::Scene scene;
        scene.calm = true;
        scene.unnudged = nudged;
        if (turned)
            scene.emitter.r = {
                {{cosTurn, -sinTurn, 0.0}, {sinTurn, cosTurn, 0.0}, {0.0, 0.0, 1.0}}};
        if (!init.Run(out, scene, rng))
            return std::nullopt;
        for (u32 frame = 1; frame <= kFramesStepped; ++frame) {
            scene.dt = kFrame;
            scene.time = scene.effectAge = frame / kFramesPerSecond;
            if (!evolve.Run(out, scene, rng))
                return std::nullopt;
            // A place filed in a spatial layer, by the layer's name.
            for (const corn_dag::Evaluator::Filing& filing : evolve.Filed())
                out[filing.layer] = filing.place;
        }
        return out;
    };
    const std::optional<corn_dag::Fields> rest = stepLayer(false), turned = stepLayer(true);
    if (!rest || !turned)
        return false;
    const auto near = [](f64 a, f64 b) {
        // Two lanes are the same within this share of the larger, or of 1.
        constexpr f64 kSameShare = 1e-6;
        return std::abs(a - b) <= kSameShare * std::max({1.0, std::abs(a), std::abs(b)});
    };
    const auto stays = [&](const std::string& name, bool off) {
        // How far from the emitter's axis a place lies to be off it.
        constexpr f64 kOffAxis = 1e-3;
        const auto restAt = rest->find(name), turnedAt = turned->find(name);
        if (restAt == rest->end() || turnedAt == turned->end())
            return false;
        const corn_dag::Lanes& restValue = restAt->second.v;
        const corn_dag::Lanes& turnedValue = turnedAt->second.v;
        // Off the axis, so a turn would show.
        return (!off || std::hypot(restValue[0], restValue[1]) >= kOffAxis) &&
               near(turnedValue[0], restValue[0]) && near(turnedValue[1], restValue[1]) &&
               near(turnedValue[2], restValue[2]);
    };
    return std::all_of(fields.begin(), fields.end(),
                       [&](const std::string& f) { return stays(f, true); }) &&
           std::all_of(still.begin(), still.end(),
                       [&](const std::string& f) { return stays(f, false); });
}

void KeepAxes(const corn_read::EffectModel& model, const corn_read::Layer& layer, BakePlan& plan) {
    if (!plan.reading.followsEmitter)
        return;
    std::vector<std::string> placed, axes;
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled)
            continue;
        const DrawnFields drawnFields = DrawnBy(renderer);
        placed.push_back(drawnFields.position);
        if (renderer.billboardMode == corn_read::kBillboardAxisQuad ||
            renderer.billboardMode == corn_read::kBillboardAxisSpheroid ||
            renderer.billboardMode == corn_read::kBillboardPlaneAligned)
            for (const std::string* a : {&drawnFields.axis0, &drawnFields.axis1})
                if (!a->empty())
                    axes.push_back(*a);
    }
    if (KeepsWorldAxes(model, layer, placed)) {
        plan.worldAxes = KeepsWorldAxes(model, layer, placed, axes);
        plan.axesTurn = !plan.worldAxes;
    }
}

std::optional<BakePlan> PlanBake(const corn_read::EffectModel& model, const corn_read::Layer& layer,
                                 const std::array<f32, 4>& playedTeam, f64 speed,
                                 std::string* why) {
    const auto refuse = [&](std::string reason) -> std::optional<BakePlan> {
        if (why != nullptr)
            *why = std::move(reason);
        return std::nullopt;
    };
    std::vector<std::string> fields, angles;
    bool drawn = false;
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled)
            continue;
        // A capsule's caps are no quad.
        if (renderer.cls != corn_read::RendererClass::Billboard ||
            renderer.billboardMode == corn_read::kBillboardAxisCapsule ||
            renderer.billboardMode > corn_read::kBillboardPlaneAligned)
            return std::nullopt;
        drawn = true;
        const DrawnFields drawnFields = DrawnBy(renderer);
        if ((renderer.billboardMode == corn_read::kBillboardPlaneAligned &&
             (drawnFields.axis0.empty() || drawnFields.axis1.empty())) ||
            ((renderer.billboardMode == corn_read::kBillboardAxisQuad ||
              renderer.billboardMode == corn_read::kBillboardAxisSpheroid) &&
             drawnFields.axis0.empty()))
            return std::nullopt;
        for (const std::string* s :
             {&drawnFields.position, &drawnFields.size, &drawnFields.color, &drawnFields.rotation,
              &drawnFields.cell, &drawnFields.axis0, &drawnFields.axis1})
            if (!s->empty() && std::find(fields.begin(), fields.end(), *s) == fields.end())
                fields.push_back(*s);
        if (!drawnFields.rotation.empty())
            angles.push_back(drawnFields.rotation);
    }
    if ((!drawn && layer.Drawn()) || !corn_dag::Immortal(model, layer))
        return refuse("it dies");
    const SpawnReading spawn = ReadSpawn(model, layer);
    const u32 kept =
        spawn.stops > 0.0 ? spawn.started : (spawn.burst > 0 ? spawn.burst : spawn.started);
    if (!spawn.steady || (spawn.rate > 0.0 && spawn.stops <= 0.0))
        return refuse("it is born at a rate");
    if (kept == 0 || kept > kBakeMost)
        return refuse(std::to_string(kept) + " are born");
    BakePlan plan;
    plan.kept = kept;
    // Born when its spawner first hands it out: a squirt's time carries the
    // two frames a kick from a step shows late (B4).
    plan.late = spawn.squirts.empty() ? spawn.delay : spawn.squirts.front().first;
    plan.share = spawn.share;
    if (!drawn) {
        // Its own fields read leniently, to find what its kicks hand.
        std::vector<std::string> own;
        for (const corn_read::Field& f : layer.fields)
            if (f.name.rfind("self.", 0) != 0)
                own.push_back(f.name);
        // `ReadBake`'s own seed, given to reach `lenient`.
        constexpr u64 kBakeSeed = 0x5EEDC0DEull;
        const corn_dag::BakeReading wide = corn_dag::ReadBake(
            model, layer, kept, own, {}, plan.late, plan.share, speed, kBakeSeed, true);
        if (!wide.why.empty())
            return refuse(wide.why);
        for (const corn_dag::BakeReading::Particle& particle : wide.particles)
            for (const auto& [event, field] : particle.handsAt)
                if (std::find(plan.places.begin(), plan.places.end(), field) == plan.places.end())
                    plan.places.push_back(field);
        // Kicks that hand no place, only the key their spawn finds it by in
        // a spatial layer (P3.3, Definitive Lightning Shield's orbs): the
        // places it files there.
        if (plan.places.empty())
            plan.places = SpatialLayers(layer, "insert");
        if (plan.places.empty())
            return refuse("it hands no place");
        std::sort(plan.places.begin(), plan.places.end());
        // Read again for its places alone, which alone say its intro.
        plan.reading =
            corn_dag::ReadBake(model, layer, kept, plan.places, {}, plan.late, plan.share, speed);
        if (!plan.reading.why.empty())
            return refuse(plan.reading.why);
        plan.reading.followsEmitter = false;
        if (layer.evolve) {
            corn_dag::Evaluator evolve(model, layer, *layer.evolve);
            for (const std::string& place : plan.places)
                plan.reading.followsEmitter =
                    plan.reading.followsEmitter ||
                    (evolve.StoreDepends(place) & corn_dag::kEmitter) != 0;
        }
        plan.worldAxes = plan.reading.followsEmitter && KeepsWorldAxes(model, layer, plan.places);
        plan.carrier = true;
        return plan;
    }
    plan.reading =
        corn_dag::ReadBake(model, layer, kept, fields, angles, plan.late, plan.share, speed);
    if (!plan.reading.why.empty())
        return std::nullopt;
    // A stream two fields draw loops on both their loops.
    for (const corn_read::Renderer& renderer : layer.renderers) {
        if (!renderer.enabled)
            continue;
        const DrawnFields drawnFields = DrawnBy(renderer);
        for (std::size_t i = 0; i < plan.reading.particles.size(); ++i)
            for (const u64 loop :
                 {LoopOf(plan.reading, i, {&drawnFields.size, &drawnFields.axis1}),
                  LoopOf(plan.reading, i, {&drawnFields.axis0, &drawnFields.axis1})})
                if (loop > kBakeLongest)
                    return std::nullopt;
    }
    KeepAxes(model, layer, plan);
    // The team's colour, field by field (P1.2): read white and blue, a colour
    // is the team's times its own where each reading is the white one times
    // its team; otherwise read lane by lane, as `TeamTimes`.
    bool declared = false;
    for (const corn_read::Attribute& a : model.attributes)
        declared = declared || a.name == "Game.TeamColor";
    if (declared) {
        const std::size_t index = static_cast<std::size_t>(&layer - model.layers.data());
        const auto readAs = [&](const std::array<f32, 4>& team) {
            corn_read::EffectModel copy = model;
            for (corn_read::Attribute& a : copy.attributes)
                if (a.name == "Game.TeamColor")
                    a.value = team;
            return corn_dag::ReadBake(copy, copy.layers[index], kept, fields, angles, plan.late,
                                      plan.share, speed);
        };
        // Read as the played one is: its particles, and each field's values.
        const auto shaped = [&](const corn_dag::BakeReading& reading) {
            if (!reading.why.empty() || reading.particles.size() != plan.reading.particles.size())
                return false;
            for (std::size_t i = 0; i < reading.particles.size(); ++i)
                for (std::size_t f = 0; f < fields.size(); ++f)
                    if (reading.particles[i].values[f].size() !=
                        plan.reading.particles[i].values[f].size())
                        return false;
            return true;
        };
        const corn_dag::BakeReading white = readAs(kTeamWhite);
        const corn_dag::BakeReading blue = readAs(kPlayerTwo);
        std::optional<corn_dag::BakeReading> lanes;
        bool readLanes = false;
        // A field the team reaches that no renderer colours keeps any from it.
        bool other = false;
        std::vector<std::optional<f64>> taken(fields.size());
        corn_dag::BakeReading team = plan.reading;
        const bool readable = shaped(white) && shaped(blue);
        for (std::size_t fieldIndex = 0; fieldIndex < fields.size() && readable && !other;
             ++fieldIndex) {
            // The team reaches a field its white and blue readings differ in
            // by more than this.
            constexpr f64 kTeamReaches = 1e-6;
            bool colour = false, reads = false;
            for (const corn_read::Renderer& r : layer.renderers)
                colour = colour || (r.enabled && DrawnBy(r).color == fields[fieldIndex]);
            for (std::size_t i = 0; i < blue.particles.size(); ++i) {
                const auto& w = white.particles[i].values[fieldIndex];
                const auto& b = blue.particles[i].values[fieldIndex];
                for (std::size_t k = 0; k < w.size(); ++k)
                    for (std::size_t l = 0; l < 4; ++l)
                        reads = reads || std::abs(w[k][l] - b[k][l]) > kTeamReaches;
            }
            if (!reads)
                continue;
            if (!colour) {
                other = true;
                break;
            }
            const auto miss = [&](const corn_dag::BakeReading& candidate) {
                TeamMiss teamMiss;
                for (std::size_t i = 0; i < candidate.particles.size(); ++i) {
                    const auto& w = candidate.particles[i].values[fieldIndex];
                    for (std::size_t k = 0; k < w.size(); ++k)
                        teamMiss.Add(w[k], plan.reading.particles[i].values[fieldIndex][k],
                                     blue.particles[i].values[fieldIndex][k], playedTeam);
                }
                return teamMiss;
            };
            TeamMiss best = miss(white);
            const corn_dag::BakeReading* chosen = &white;
            if (!best.Exact()) {
                if (!readLanes) {
                    readLanes = true;
                    std::array<corn_dag::BakeReading, 3> byLane;
                    bool all = true;
                    for (std::size_t k = 0; k < 3 && all; ++k) {
                        byLane[k] = readAs(kTeamLanes[k]);
                        all = shaped(byLane[k]);
                    }
                    if (all) {
                        lanes = std::move(byLane[0]);
                        for (std::size_t i = 0; i < lanes->particles.size(); ++i)
                            for (std::size_t g = 0; g < fields.size(); ++g)
                                for (std::size_t k = 0; k < lanes->particles[i].values[g].size();
                                     ++k)
                                    for (std::size_t l = 1; l < 3; ++l)
                                        lanes->particles[i].values[g][k][l] =
                                            byLane[l].particles[i].values[g][k][l];
                    }
                }
                if (lanes)
                    if (const TeamMiss laneMiss = miss(*lanes);
                        laneMiss.off / laneMiss.peak < best.off / best.peak) {
                        best = laneMiss;
                        chosen = &*lanes;
                    }
            }
            if (!best.Exact() && !best.Near()) {
                plan.teamOther = true;
                continue;
            }
            taken[fieldIndex] = best.Lost();
            for (std::size_t i = 0; i < team.particles.size(); ++i) {
                team.particles[i].values[fieldIndex] = chosen->particles[i].values[fieldIndex];
                team.particles[i].loops[fieldIndex] = chosen->particles[i].loops[fieldIndex];
            }
        }
        if (other) {
            plan.teamOther = true;
        } else if (std::any_of(taken.begin(), taken.end(),
                               [](const std::optional<f64>& t) { return t.has_value(); })) {
            plan.team = std::move(team);
            plan.teamFields = std::move(taken);
        }
    }
    return plan;
}

namespace {

/// What the ledger says of how long a bake of @p plan lives: @p still, no
/// stream of it moves; else on loops of @p loops.
void SayLifetime(const BakePlan& plan, bool still, const std::string& loops, bool flies,
                 const std::function<void(std::string)>& ledger) {
    const corn_dag::BakeReading& reading = plan.reading;
    if (plan.lives > 0.0) {
        SayLives(plan, ledger);
        return;
    }
    if (plan.rated > 0.0) {
        SayRates(plan, loops, ledger);
        return;
    }
    if (plan.slots)
        SaySlots(plan, loops, flies, ledger);
    else
        ledger("lifetime: lives until killed: " + std::to_string(plan.kept) +
               (still ? std::string(" baked as still quads on bones (D§12.4)")
                                : " baked as quads on bones, keyed over global loops of " + loops +
                                      " (D§12.4)"));
    bool intro = false, killed = false;
    for (const corn_dag::BakeReading::Particle& particle : reading.particles) {
        intro = intro || (particle.intro && !plan.slots);
        killed = killed || particle.killedOnStop;
    }
    if (intro)
        ledger("lifetime: its first seconds are not its loop: they are lost, the loop plays from "
               "the start");
    ledger(killed ? "lifetime: killed at the stop: hidden in the clips the guide has the effect "
                    "off in, its fade lost"
                  : "lifetime: never killed in the source: hidden in the clips the guide has the "
                    "effect off in");
    if (plan.late > kBornLate)
        ledger("spawn timing: born late in the source: the bake shows it from the start");
}

} // namespace

LayerFit BakeSprites(const corn_read::Layer& layer,
                     const std::vector<const corn_read::Renderer*>& billboards,
                     const BakePlan& plan, const std::function<void(std::string)>& ledger) {
    LayerFit fit;
    fit.layer = layer.name;
    const corn_dag::BakeReading& reading = plan.team ? *plan.team : plan.reading;
    const auto column = [&](const std::string& field) -> i32 {
        for (std::size_t f = 0; f < reading.fields.size(); ++f)
            if (!field.empty() && reading.fields[f] == field)
                return static_cast<i32>(f);
        return -1;
    };
    // In the world's axes, brought into the effect's frame as a head's is.
    const auto framed = [&](f64 x, f64 y, f64 z) {
        return plan.worldAxes ? BakeFramed(y, -x, z) : BakeFramed(x, y, z);
    };
    using V = std::array<f64, 3>;
    const auto cross3 = [](const V& a, const V& b) {
        return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const auto length = [](const V& a) {
        return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    };
    const auto unit = [&](const V& a) {
        // A vector no longer than this has no direction.
        constexpr f64 kNoLength = 1e-12;
        const f64 l = length(a);
        return l > kNoLength ? V{a[0] / l, a[1] / l, a[2] / l} : V{0.0, 0.0, 0.0};
    };
    // The rotation whose columns are @p x, @p y and @p z.
    const auto fromAxes = [](const Vector3f& x, const Vector3f& y, const Vector3f& z) {
        const f32 m00 = x.x, m10 = x.y, m20 = x.z, m01 = y.x, m11 = y.y, m21 = y.z, m02 = z.x,
                  m12 = z.y, m22 = z.z;
        const f32 trace = m00 + m11 + m22;
        Quaternion q{0.0f, 0.0f, 0.0f, 1.0f};
        if (trace > 0.0f) {
            const f32 s = 0.5f / std::sqrt(trace + 1.0f);
            q = {(m21 - m12) * s, (m02 - m20) * s, (m10 - m01) * s, 0.25f / s};
        } else if (m00 > m11 && m00 > m22) {
            const f32 s = 2.0f * std::sqrt(1.0f + m00 - m11 - m22);
            q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
        } else if (m11 > m22) {
            const f32 s = 2.0f * std::sqrt(1.0f + m11 - m00 - m22);
            q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
        } else {
            const f32 s = 2.0f * std::sqrt(1.0f + m22 - m00 - m11);
            q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
        }
        return q;
    };
    std::vector<f32> periods;
    f64 hueOff = 0.0;
    bool cellMoves = false, clamped = false, flies = false;
    for (const corn_read::Renderer* renderer : billboards) {
        const DrawnFields drawnFields = DrawnBy(*renderer);
        const i32 position = column(drawnFields.position), size = column(drawnFields.size),
                  color = column(drawnFields.color), rotation = column(drawnFields.rotation),
                  cell = column(drawnFields.cell), axis0 = column(drawnFields.axis0),
                  axis1 = column(drawnFields.axis1);
        const bool plane = renderer->billboardMode == corn_read::kBillboardPlaneAligned;
        // An axis quad or a spheroid: its height along Axis0, turned about it
        // to the eye (a bone billboard of type 5).
        const bool axial = renderer->billboardMode == corn_read::kBillboardAxisQuad ||
                           renderer->billboardMode == corn_read::kBillboardAxisSpheroid;
        const bool additive = renderer->blend == corn_read::Blend::Add;
        const bool inert = renderer->blend == corn_read::Blend::NoAlphaAdd;
        for (std::size_t i = 0; i < reading.particles.size(); ++i) {
            const corn_dag::BakeReading::Particle& particle = reading.particles[i];
            const auto at = [&](i32 c, u64 frame) -> corn_dag::Lanes {
                return c < 0 ? corn_dag::Lanes{} : particle.At(static_cast<std::size_t>(c), frame);
            };
            // Each stream over its own loop: the frames its fields repeat on.
            const auto keyed = [&](std::initializer_list<const std::string*> from, auto& loop,
                                   auto value) {
                const u64 frames = LoopOf(reading, i, from);
                loop.period = static_cast<f32>(static_cast<f64>(frames) * reading.step);
                if (frames > 0)
                    periods.push_back(loop.period);
                for (u64 k = 0; k < std::max<u64>(frames, 1); ++k)
                    loop.keys.push_back(value(k));
            };
            cross::Sc2BakedSprite sprite;
            sprite.worldAxes = plan.worldAxes;
            sprite.facing = plane   ? cross::Sc2BakedSprite::Facing::Plane
                            : axial ? cross::Sc2BakedSprite::Facing::Axis
                            : renderer->billboardMode == corn_read::kBillboardViewposAligned
                                ? cross::Sc2BakedSprite::Facing::Eye
                                : cross::Sc2BakedSprite::Facing::View;
            keyed({&drawnFields.position}, sprite.position, [&](u64 k) {
                const corn_dag::Lanes x = at(position, k);
                return framed(x[0], x[1], x[2]);
            });
            if (position >= 0 && static_cast<std::size_t>(position) < particle.orbit.size() &&
                particle.orbit[static_cast<std::size_t>(position)] != 0.0) {
                const std::size_t c = static_cast<std::size_t>(position);
                sprite.orbit = static_cast<f32>(particle.orbit[c]);
                sprite.arm = framed(particle.arm[c][0], particle.arm[c][1], 0.0);
            }
            // A plane: its width normalize(Axis0 × Axis1), its height Axis1 ×
            // width at |Axis1| times the size, turned the other way
            // (`CPlanarBillboarderQuad::Align`).
            const auto planeAxes = [&](u64 k, V& width, V& height, f64& tall) {
                // Axis1 lies along z past this share of its length.
                constexpr f64 kAlongZ = 0.9;
                const corn_dag::Lanes l0 = at(axis0, k), l1 = at(axis1, k);
                const V v0{l0[0], l0[1], l0[2]}, v1{l1[0], l1[1], l1[2]};
                width = unit(cross3(v0, v1));
                if (length(width) < 0.5) {
                    const bool fromX = std::abs(v1[2]) > kAlongZ * length(v1);
                    width = unit(cross3(v1, fromX ? V{1.0, 0.0, 0.0} : V{0.0, 0.0, 1.0}));
                }
                height = unit(cross3(v1, width));
                tall = length(v1);
            };
            const bool two = size >= 0 && reading.widths[static_cast<std::size_t>(size)] >= 2;
            keyed({&drawnFields.size, plane   ? &drawnFields.axis1
                                      : axial ? &drawnFields.axis0
                                              : &drawnFields.size},
                  sprite.size, [&](u64 k) {
                      const corn_dag::Lanes sizes = at(size, k);
                      f64 sizeY = std::max(two ? sizes[1] : sizes[0], 0.0);
                      if (axial) {
                          // Half of Axis0, and a spheroid's caps a size beyond.
                          const corn_dag::Lanes a = at(axis0, k);
                          const f64 half = 0.5 * length(V{a[0], a[1], a[2]});
                          return Vector2f{
                              static_cast<f32>(std::max(sizes[0], 0.0)),
                              static_cast<f32>(half + (renderer->billboardMode ==
                                                               corn_read::kBillboardAxisSpheroid
                                                           ? std::max(sizes[0], 0.0)
                                                           : 0.0))};
                      }
                      if (plane) {
                          V width, height;
                          f64 tall = 1.0;
                          planeAxes(k, width, height, tall);
                          sizeY *= tall;
                      }
                      return Vector2f{static_cast<f32>(std::max(sizes[0], 0.0)),
                                      static_cast<f32>(sizeY)};
                  });
            // The axial billboarders read no rotation.
            keyed({axial ? &drawnFields.size : &drawnFields.rotation}, sprite.rotation, [&](u64 k) {
                const f64 turn = rotation >= 0 && !axial ? at(rotation, k)[0] : 0.0;
                return static_cast<f32>(plane ? -turn : turn);
            });
            if (axial)
                keyed({&drawnFields.axis0}, sprite.turn, [&](u64 k) {
                    // A w under this: the half turn, taken about z.
                    constexpr f32 kHalfTurnW = 1e-6f;
                    // The bone's x onto minus the axis: type 5 lays the quad's
                    // height along minus the bone's x.
                    const corn_dag::Lanes a = at(axis0, k);
                    const Vector3f axis = framed(a[0], a[1], a[2]);
                    const V minusAxis = unit(V{-axis.x, -axis.y, -axis.z});
                    Quaternion q{0.0f, static_cast<f32>(-minusAxis[2]),
                                 static_cast<f32>(minusAxis[1]),
                                 static_cast<f32>(1.0 + minusAxis[0])};
                    if (q.w < kHalfTurnW)
                        q = Quaternion{0.0f, 0.0f, 1.0f, 0.0f};
                    const f32 l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
                    return Quaternion{q.x / l, q.y / l, q.z / l, q.w / l};
                });
            if (plane)
                keyed({&drawnFields.axis0, &drawnFields.axis1}, sprite.turn, [&](u64 k) {
                    V width, height;
                    f64 tall = 1.0;
                    planeAxes(k, width, height, tall);
                    const V n = cross3(width, height);
                    return fromAxes(framed(n[0], n[1], n[2]), framed(width[0], width[1], width[2]),
                                    framed(height[0], height[1], height[2]));
                });
            // The colour as it shows: sRGB-encoded, an additive layer's alpha
            // too (D§10.6), a blended one's clamped; then the hue it keeps,
            // weighed by what shows, and its brightness along it.
            std::vector<V> shown;
            std::vector<f64> alpha;
            {
                cross::Sc2Loop<f32> frames;
                keyed({&drawnFields.color}, frames, [&](u64 k) {
                    // How far above 1 an alpha is for the ledger to say so.
                    constexpr f64 kOverOne = 1e-6;
                    const corn_dag::Lanes rgba =
                        color >= 0 ? at(color, k) : corn_dag::Lanes{1, 1, 1, 1};
                    shown.push_back(
                        {EncodeSrgb(rgba[0]), EncodeSrgb(rgba[1]), EncodeSrgb(rgba[2])});
                    alpha.push_back(inert      ? 1.0
                                    : additive ? EncodeSrgb(rgba[3])
                                               : std::clamp(rgba[3], 0.0, 1.0));
                    clamped = clamped || (!inert && !additive && rgba[3] > 1.0 + kOverOne);
                    return 0.0f;
                });
                sprite.brightness.period = sprite.alpha.period = frames.period;
            }
            V hue{0.0, 0.0, 0.0};
            for (std::size_t k = 0; k < shown.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    hue[l] += shown[k][l] * std::max(alpha[k], 0.0);
            const f64 top = std::max({hue[0], hue[1], hue[2]});
            hue = top > 0.0 ? V{hue[0] / top, hue[1] / top, hue[2] / top} : V{1.0, 1.0, 1.0};
            const f64 hueSquared = hue[0] * hue[0] + hue[1] * hue[1] + hue[2] * hue[2];
            // The least its peak is taken as.
            constexpr f64 kLeastPeak = 1e-9;
            f64 peak = kLeastPeak;
            for (std::size_t k = 0; k < shown.size(); ++k)
                for (std::size_t l = 0; l < 3; ++l)
                    peak = std::max(peak, shown[k][l] * alpha[k]);
            for (std::size_t k = 0; k < shown.size(); ++k) {
                const f64 brightness = std::max(
                    0.0, (shown[k][0] * hue[0] + shown[k][1] * hue[1] + shown[k][2] * hue[2]) /
                             hueSquared);
                for (std::size_t l = 0; l < 3; ++l)
                    hueOff = std::max(hueOff, std::abs(shown[k][l] - brightness * hue[l]) *
                                                  alpha[k] / peak);
                sprite.brightness.keys.push_back(static_cast<f32>(brightness));
                sprite.alpha.keys.push_back(static_cast<f32>(alpha[k]));
            }
            sprite.color = {static_cast<f32>(hue[0]), static_cast<f32>(hue[1]),
                            static_cast<f32>(hue[2])};
            // The atlas cell: one held over its loop, or its first.
            if (renderer->atlas && renderer->atlasX > 0 && renderer->atlasY > 0 && cell >= 0) {
                const u32 cells = renderer->atlasX * renderer->atlasY;
                const auto index = [&](u64 k) {
                    const f64 v = std::abs(at(cell, k)[0]);
                    return static_cast<u32>(std::clamp(std::floor(v), 0.0, cells - 1.0));
                };
                const u32 firstCell = index(0);
                for (u64 k = 1; k < particle.loops[static_cast<std::size_t>(cell)]; ++k)
                    cellMoves = cellMoves || index(k) != firstCell;
                const f32 du = 1.0f / static_cast<f32>(renderer->atlasX),
                          dv = 1.0f / static_cast<f32>(renderer->atlasY);
                const f32 u0 = static_cast<f32>(firstCell % renderer->atlasX) * du,
                          v0 = static_cast<f32>(firstCell / renderer->atlasX) * dv;
                sprite.cell = {u0, v0, u0 + du, v0 + dv};
            }
            // Type 5 runs U across axis x the eye's direction, as a
            // SingleAxis does: the source's way per `AxialTiling`.
            if (axial &&
                AxialTiling(renderer->billboardMode, m3::ParticleInstanceType::SingleAxis, 1.0).x <
                    0.0f)
                std::swap(sprite.cell.x, sprite.cell.z);
            // The look, as a record's (`FitEffect`).
            sprite.look.texture = renderer->diffuse;
            switch (renderer->blend) {
            case corn_read::Blend::Add:
                sprite.look.blend = m3::BlendMode::AlphaAdd;
                break;
            case corn_read::Blend::NoAlphaAdd:
                sprite.look.blend = m3::BlendMode::Add;
                break;
            case corn_read::Blend::Blend:
            case corn_read::Blend::BlendAdd:
                sprite.look.blend = m3::BlendMode::AlphaBlend;
                break;
            default:
                sprite.look.blend = m3::BlendMode::Opaque;
                break;
            }
            sprite.look.priority = renderer->drawOrder;
            sprite.look.softness =
                renderer->softParticles ? std::max(renderer->softDistance, 0.0f) : 0.0f;
            sprite.look.teamGlow = plan.team && color >= 0 &&
                                   plan.teamFields[static_cast<std::size_t>(color)].has_value();
            if (plan.slots && position >= 0)
                sprite.lays = SlotLays(reading, particle, static_cast<std::size_t>(position),
                                       plan.loopLives);
            flies = flies || !sprite.lays.keys.empty();
            fit.sprites.push_back(std::move(sprite));
        }
    }
    std::sort(periods.begin(), periods.end());
    periods.erase(std::unique(periods.begin(), periods.end(),
                              [](f32 a, f32 b) { return std::abs(a - b) < kSamePeriod; }),
                  periods.end());
    std::string loops;
    for (const f32 period : periods) {
        char one[24];
        std::snprintf(one, sizeof(one), "%s%.2f s", loops.empty() ? "" : ", ", period);
        loops += one;
    }
    for (const corn_read::Renderer* renderer : billboards)
        if (renderer->billboardMode == corn_read::kBillboardAxisSpheroid) {
            ledger("billboard: a spheroid baked about its axis: seen down it, the quad is edge on, "
                   "the "
                   "source's a disc");
            break;
        }
    SayLifetime(plan, periods.empty(), loops, flies, ledger);
    if (!reading.followsEmitter)
        ledger("position: the source's stay where they are born; the bake follows its host");
    if (plan.worldAxes)
        ledger("frame: its quads keep the world's axes: on a child keyed per clip to undo the "
               "host's turn, right while the host itself does not turn");
    if (plan.axesTurn)
        ledger("frame: its places keep the world's axes and its quads' axes turn: both turn with "
               "the host");
    if (plan.team) {
        f64 off = 0.0;
        for (const std::optional<f64>& t : plan.teamFields)
            off = std::max(off, t.value_or(0.0));
        ledger(TeamLine(off));
    }
    if (plan.teamOther)
        ledger("colour: reads the team colour other than as a factor: player one's");
    // A hue further off than this share of its peak is in the ledger.
    constexpr f64 kHueOffSaid = 0.02;
    if (hueOff > kHueOffSaid) {
        char line[128];
        std::snprintf(line, sizeof(line),
                      "colour: its hue changes over the loop: one hue, off by %.2f of its peak",
                      hueOff);
        ledger(line);
    }
    if (clamped)
        ledger("alpha: above 1 on a blended layer, clamped");
    if (cellMoves)
        ledger("atlas: the cell changes over the loop: its first");
    return fit;
}

LayerFit HeadSprites(const corn_read::Layer& layer, const BakePlan& plan,
                     const std::function<void(std::string)>& ledger) {
    LayerFit fit;
    fit.layer = layer.name;
    const corn_dag::BakeReading& reading = plan.reading;
    // A place in the world's axes is brought into the effect's frame, the
    // world's turned +90° (as `TurnedBack` brings a record's).
    const auto framed = [&](f64 x, f64 y, f64 z) {
        return plan.worldAxes ? BakeFramed(y, -x, z) : BakeFramed(x, y, z);
    };
    std::vector<f32> periods;
    bool intro = false, flies = false;
    for (std::size_t column = 0; column < reading.fields.size(); ++column)
        for (const corn_dag::BakeReading::Particle& particle : reading.particles) {
            cross::Sc2BakedSprite sprite;
            sprite.draws = false;
            sprite.worldAxes = plan.worldAxes;
            const u32 frames = particle.loops[column];
            sprite.position.period = static_cast<f32>(static_cast<f64>(frames) * reading.step);
            if (frames > 0)
                periods.push_back(sprite.position.period);
            for (u32 k = 0; k < std::max<u32>(frames, 1); ++k) {
                const corn_dag::Lanes& x = particle.values[column][k];
                sprite.position.keys.push_back(framed(x[0], x[1], x[2]));
            }
            if (particle.orbit[column] != 0.0) {
                sprite.orbit = static_cast<f32>(particle.orbit[column]);
                sprite.arm = framed(particle.arm[column][0], particle.arm[column][1], 0.0);
            }
            intro = intro || particle.intro;
            if (plan.cycle > 0.0)
                sprite.lays = CycleLays(
                    plan, static_cast<std::size_t>(&particle - reading.particles.data()));
            else if (plan.slots)
                sprite.lays = SlotLays(reading, particle, column, plan.loopLives);
            flies = flies || (plan.cycle <= 0.0 && !sprite.lays.keys.empty());
            fit.sprites.push_back(std::move(sprite));
        }
    std::sort(periods.begin(), periods.end());
    periods.erase(std::unique(periods.begin(), periods.end(),
                              [](f32 a, f32 b) { return std::abs(a - b) < kSamePeriod; }),
                  periods.end());
    std::string loops;
    for (const f32 period : periods) {
        char one[24];
        std::snprintf(one, sizeof(one), "%s%.2f s", loops.empty() ? "" : ", ", period);
        loops += one;
    }
    if (plan.slots) {
        SaySlots(plan, loops, flies, ledger);
    } else {
        ledger("lifetime: lives until killed, drawing nothing: " + std::to_string(plan.kept) +
               " head(s) keyed as bones its riders ride" +
               (periods.empty() ? std::string(", still") : ", over global loops of " + loops) +
               " (D§12.3)");
    }
    if (intro && !plan.slots)
        ledger("lifetime: its first seconds are not its loop: they are lost, the loop plays from "
               "the start");
    if (plan.late > kBornLate)
        ledger("spawn timing: born late in the source: the bake shows it from the start");
    if (!reading.followsEmitter)
        ledger("position: the source's stay where they are born; the bake follows its host");
    if (plan.worldAxes)
        ledger("frame: its place keeps the world's axes: on a child keyed per clip to undo the "
               "host's turn, right while the host itself does not turn");
    return fit;
}

} // namespace whiteout::flakes::corn_fit
