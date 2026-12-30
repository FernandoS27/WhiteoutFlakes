// The StarCraft II crossing's writer against our PopcornFX runtime
// (SC2_CORN_EXPORT_DESIGN.md §13, G1): a hand-made `PAR_` written as a bundle,
// built with CornSyrup and stepped in corn_sim, its particles read back and
// held to the viewer's own kernels.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "corn_sim.h"
#include "sc2_corn_made.h"

#include "export/corn_lanes.h"
#include "export/mdx_export.h"
#include "export/sc2_corn_build.h"
#include "export/sc2_corn_gains.h"
#include "export/sc2_corn_lanes.h"
#include "export/sc2_corn_sheet.h"
#include "export/sc2_corn_surface.h"
#include "export/sc2_corn_writer.h"
#include "export/sc2_ribbon_writer.h"

#include "io/file_content_provider.h"
#include "io/m3/m3_billboard.h"
#include "io/m3/m3_model_adapter.h"
#include "io/mdx_model_adapter.h"
#include "io/wem/wem_export.h"
#include "whiteout/flakes/pose_request.h"
#include "renderer/particle/base/emit_mesh.h"
#include "renderer/particle/base/emitter_desc.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/sc2/sc2_kernels_build.h"
#include "renderer/particle/sc2/sc2_kernels_emit.h"
#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/particle/sc2/sc2_kernels_spawn.h"
#include "renderer/ribbon/ribbon_desc.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_stages_sc2.h"
#include "renderer/sc2/sc2_element_math.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <whiteout/models/m3/structures/base.h>
#include <whiteout/models/mdx/parser.h>
#include <whiteout/models/wem/nodes/emitters.h>
#include <whiteout/models/wem/retarget.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace whiteout::flakes;
using namespace whiteout::flakes::corn_sim;
using namespace whiteout::flakes::sc2corn_test;
namespace wem = ::whiteout::models::wem;
namespace psc2 = ::whiteout::flakes::renderer::particle::sc2;
using PF = ::whiteout::m3::ParticleFlag;

} // namespace

TEST_CASE("SC2 CORN: a rate keeps rate times life alive", "[corn][sc2corn]") {
    const Made made;
    auto effect = Build(made.Emitter(), "rate");
    effect->Run(120, 1.0f / 60.0f);
    RequireClean(*effect);
    CHECK(effect->Alive(kEmitter) == 1);
    const std::size_t alive = effect->Alive(kPart);
    CHECK(alive >= 17);
    CHECK(alive <= 23);
}

TEST_CASE("SC2 CORN: the closed form matches the shader's", "[corn][sc2corn]") {
    Made made;
    made.config.drag = 0.5f;
    made.config.mass = 0.25f;
    auto effect = Build(made.Emitter(), "flight");
    effect->SetEmitterPosition(1.0f, 2.0f, 3.0f);
    effect->Run(40, 1.0f / 60.0f);
    RequireClean(*effect);
    const auto position = effect->Field(kPart, "Position");
    const auto p0 = effect->Field(kPart, "w_qp0");
    const auto v0 = effect->Field(kPart, "w_qv0");
    const auto age = effect->Field(kPart, "w_qage");
    REQUIRE(!position.empty());
    REQUIRE(position.size() == p0.size());
    for (std::size_t i = 0; i < position.size(); ++i) {
        // `CalculateDisplacementAndVelocity` with the floored drag, the shader's
        // negated gravity lane.
        const psc2::DragLanes drag = psc2::ComputeDragLanes(0.5f);
        const auto r = renderer::sc2::vs::CalculateDisplacementAndVelocity(
            age[i][0], {v0[i][0], v0[i][1], v0[i][2]}, 0.25f, 4.0f, drag.drag, drag.invDrag, 1.0f);
        INFO("particle " << i << " age " << age[i][0]);
        CHECK_THAT(position[i][0], Catch::Matchers::WithinAbs(p0[i][0] + r.displacement.x, 1e-4));
        CHECK_THAT(position[i][1], Catch::Matchers::WithinAbs(p0[i][1] + r.displacement.y, 1e-4));
        CHECK_THAT(position[i][2], Catch::Matchers::WithinAbs(p0[i][2] + r.displacement.z, 1e-4));
    }
}

// --- start and stop (SC2_CORN_EXPORT_FIX_PLAN.md phase 2) --------------------

namespace {

constexpr f32 kFrame = 1.0f / 60.0f;

/// A property that rides @p lane.
void Laned(Made& made, P p, CornLane lane, f32 rest) {
    made.Set(p, {rest});
    Sc2CornRead& read = made.lanes.reads[Sub(p)];
    read.animated = true;
    read.lanes[0] = lane;
}

void SetLane(Effect& effect, CornLane lane, f32 value) {
    effect.SetAttribute(lane == CornLane::Speed ? "Game.SpeedMultiplier" : "Game.EmissionRateMultiplier",
                        {value, 0.0f, 0.0f, 0.0f});
}

/// The squirt staircase as the plan lays it: @p bursts so far, @p way through.
f32 Stair(f32 bursts, f32 way) {
    return bursts + 0.3f + 0.45f * way;
}

} // namespace

// `PlanSpawnBatch`: a full pool makes nothing until one of it dies, and what
// was owed meanwhile is gone.
TEST_CASE("SC2 CORN: a full pool makes only what it loses", "[corn][sc2corn]") {
    struct Case {
        f32 rate;
        f32 life;
        bool preRoll;
    };
    for (const Case& c : {Case{100.0f, 1.0f, false}, Case{400.0f, 0.5f, false}, Case{100.0f, 1.0f, true}}) {
        INFO("rate " << c.rate << (c.preRoll ? " pre-rolled" : ""));
        constexpr f32 kPool = 30.0f;
        Made made;
        made.config.maxParticles = 30;
        made.Set(P::EmissionRate, {c.rate});
        made.Set(P::Lifetime, {c.life});
        if (c.preRoll)
            made.config.flags |= static_cast<u32>(PF::SimulateInit);
        Sc2CornEmitter e = made.Emitter();
        e.pool = kPool;
        e.poolLife = c.life;
        if (c.preRoll)
            e.preRoll = c.life;
        auto effect = Build(e, "pool");
        std::vector<f32> deaths;
        std::size_t made_ = 0;
        f32 owed = 0.0f;
        f32 now = 0.0f;
        std::size_t most = 0;
        f64 alive = 0.0;
        f64 wanted = 0.0;
        for (u32 frame = 0; frame < 300; ++frame) {
            effect->Tick(kFrame);
            most = std::max(most, effect->Alive(kPart));
            now += kFrame;
            std::erase_if(deaths, [&](f32 d) { return d <= now; });
            owed += c.rate * kFrame;
            const f32 whole = std::floor(owed);
            owed -= whole;
            for (f32 n = 0.0f; n < whole && deaths.size() < 30; n += 1.0f, ++made_)
                deaths.push_back(now + c.life);
            if (frame >= 60) {
                alive += static_cast<f64>(effect->Alive(kPart));
                wanted += static_cast<f64>(deaths.size());
            }
        }
        RequireClean(*effect);
        INFO("most " << most << ", spawned " << effect->Spawned(kPart) << " for " << made_ << ", alive "
                     << alive / 240.0 << " for " << wanted / 240.0);
        // Each is seen once past its death, a frame's worth beside the rest.
        CHECK(static_cast<f32>(most) <= kPool + c.rate * kFrame + 1.0f);
        CHECK(std::abs(alive - wanted) < 0.1 * wanted);
        if (!c.preRoll)
            CHECK(std::abs(static_cast<f64>(effect->Spawned(kPart)) - static_cast<f64>(made_)) <
                  0.12 * static_cast<f64>(made_));
    }
}

// SC2 emits its pre-roll blocks and then skips the frame's own emission.
TEST_CASE("SC2 CORN: a pre-roll is its blocks and nothing more", "[corn][sc2corn]") {
    for (const bool squirt : {false, true}) {
        INFO((squirt ? "a squirt" : "a rate"));
        Made made;
        made.config.flags = static_cast<u32>(PF::SimulateInit);
        made.Set(P::Lifetime, {10.0f});
        made.Set(P::EmissionRate, {squirt ? 0.0f : 100.0f});
        if (squirt)
            Laned(made, P::SquirtAmount, CornLane::Speed, 0.25f);
        Sc2CornEmitter e = made.Emitter();
        e.preRoll = 1.0f;
        const psc2::PreRollPlan plan = psc2::PlanPreRoll(1.0f, 0xFFFFFFFFu);
        const f32 want = static_cast<f32>(plan.blocks) * (squirt ? 3.0f : 100.0f * 0.033f);
        auto effect = Build(e, "preroll");
        // The burst of three a play begins with.
        SetLane(*effect, CornLane::Speed, 3.26f);
        u32 frames = 0;
        while (effect->Spawned(kPart) == 0 && frames < 5) {
            effect->Tick(kFrame);
            ++frames;
        }
        RequireClean(*effect);
        CHECK(std::abs(static_cast<f32>(effect->Spawned(kPart)) - want) <= 1.0f);
        // Laid out over the budget, the oldest first.
        const auto age = effect->Field(kPart, "w_qage");
        f32 oldest = 0.0f;
        for (const Lanes& a : age)
            oldest = std::max(oldest, a[0]);
        CHECK(oldest > 0.9f);
        const u64 laid = effect->Spawned(kPart);
        effect->Run(30, kFrame);
        CHECK(std::abs(static_cast<f32>(effect->Spawned(kPart) - laid) - (squirt ? 0.0f : 50.0f)) <= 2.0f);
    }
}

// Each pre-rolled particle was born at its own time on the emitter's wave
// clock, which the blocks ran through.
TEST_CASE("SC2 CORN: a pre-rolled particle's wave is its own", "[corn][sc2corn]") {
    Made made;
    made.config.flags = static_cast<u32>(PF::SimulateInit);
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.config.overlayType[2] = 1; // the speed, by a sine
    made.Set(P::Lifetime, {10.0f});
    made.Set(P::SpeedAmplitude, {1.0f});
    made.Set(P::SpeedFrequency, {5.0f});
    Sc2CornEmitter e = made.Emitter();
    e.preRoll = 1.0f;
    const auto worst = [&](const Broken& broken) {
        auto effect = Build(e, "prewave", broken);
        effect->Run(3, kFrame);
        RequireClean(*effect);
        const auto clock = effect->Field(kEmitter, "w_evt");
        const auto age = effect->Field(kPart, "w_qage");
        const auto v0 = effect->Field(kPart, "w_qv0");
        REQUIRE(age.size() >= 15);
        f32 off = 0.0f;
        for (std::size_t i = 0; i < age.size(); ++i) {
            const f32 born = clock.at(0)[0] - age[i][0];
            const f32 speed = 2.0f + renderer::sc2::SampleWave(1, 5.0f * born, 1.0f);
            const f32 got = std::sqrt(v0[i][0] * v0[i][0] + v0[i][1] * v0[i][1] + v0[i][2] * v0[i][2]);
            off = std::max(off, std::abs(got - speed));
        }
        return off;
    };
    // The newborns of a frame share its clock, a frame's wave at most.
    CHECK(worst({}) < 0.17f);
    CHECK(worst({"w_vt - w_pra, w_vt, 1)", "w_vt, w_vt, 1)"}) > 0.5f);
}

// An effect the game starts in the middle of a sequence does not owe what the
// sequence fired before it was there.
TEST_CASE("SC2 CORN: a squirt fires once, and only what the effect was there for", "[corn][sc2corn]") {
    Made made;
    made.Set(P::Lifetime, {10.0f});
    made.Set(P::EmissionRate, {0.0f});
    Laned(made, P::SquirtAmount, CornLane::Speed, 0.25f);
    const Sc2CornEmitter e = made.Emitter();
    const auto run = [](Effect& effect, f32 lane, u32 frames) {
        const u64 before = effect.Spawned(kPart);
        SetLane(effect, CornLane::Speed, lane);
        effect.Run(frames, kFrame);
        RequireClean(effect);
        return effect.Spawned(kPart) - before;
    };
    {
        INFO("from the start of the lap");
        auto effect = Build(e, "squirt");
        CHECK(run(*effect, 5.25f, 3) == 5);
        CHECK(run(*effect, Stair(5.0f, 0.4f), 3) == 0);
        CHECK(run(*effect, Stair(7.0f, 0.5f), 3) == 2);
        // Another lap, its first burst again.
        CHECK(run(*effect, 5.25f, 3) == 5);
    }
    {
        INFO("from the middle of it");
        auto effect = Build(e, "squirtmid");
        CHECK(run(*effect, Stair(5.0f, 0.4f), 3) == 0);
        CHECK(run(*effect, Stair(7.0f, 0.5f), 3) == 2);
    }
}

// The game's first update runs on the file's defaults: what a rate emits on it
// is made up on the second, at that one's rate.
TEST_CASE("SC2 CORN: a rate's first update is not lost", "[corn][sc2corn]") {
    Made made;
    made.Set(P::Lifetime, {10.0f});
    Laned(made, P::EmissionRate, CornLane::EmissionRate, 0.0f);
    auto effect = Build(made.Emitter(), "flash");
    effect->StartOnDefaults();
    SetLane(*effect, CornLane::EmissionRate, 600.0f);
    effect->Run(2, kFrame);
    SetLane(*effect, CornLane::EmissionRate, 0.0f);
    effect->Run(5, kFrame);
    RequireClean(*effect);
    CHECK(effect->Spawned(kPart) == 20);
}

// `PushParentVelocity`'s ring of eight: a particle born after the emitter
// stopped inherits what is left in it, and nothing eight steps on.
TEST_CASE("SC2 CORN: inherited velocity is the last eight steps'", "[corn][sc2corn]") {
    Made made;
    made.config.flags = static_cast<u32>(PF::InheritParentVelocity);
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.Set(P::Lifetime, {10.0f});
    made.Set(P::InitialSpeed, {0.0f});
    made.Set(P::EmissionRate, {30.0f});
    made.Set(P::ParticleVelocity, {1.0f});
    const f32 dt = 1.0f / 30.0f;
    const auto worst = [&](const Broken& broken) {
        auto effect = Build(made.Emitter(), "ring", broken);
        psc2::VelocityRing ring;
        f32 x = 0.0f;
        f32 off = 0.0f;
        f32 fastest = 0.0f;
        u64 seen = 0;
        for (u32 frame = 0; frame < 40; ++frame) {
            // Speeding up, then stopped dead.
            const f32 step = frame > 2 && frame < 20 ? 0.02f * static_cast<f32>(frame) : 0.0f;
            x += step;
            effect->SetEmitterPosition(x, 0.0f, 0.0f);
            effect->Tick(dt);
            if (frame > 1)
                psc2::PushParentVelocity(ring, {step, 0.0f, 0.0f}, dt);
            const auto ids = effect->Ids(kPart);
            const auto v0 = effect->Field(kPart, "w_qv0");
            REQUIRE(ids.size() == v0.size());
            u64 newest = seen;
            for (std::size_t i = 0; i < ids.size(); ++i) {
                if (ids[i].first <= seen)
                    continue; // not this frame's
                newest = std::max(newest, ids[i].first);
                off = std::max(off, std::abs(v0[i][0] - ring.velocity.x));
                fastest = std::max(fastest, v0[i][0]);
            }
            seen = newest;
        }
        RequireClean(*effect);
        CHECK(fastest > 5.0f);
        return off;
    };
    CHECK(worst({}) < 0.02f);
    CHECK(worst({"select(w_rtap, lw_er1, lw_er2)", "select(w_rtap, lw_er2, lw_er2)"}) > 0.1f);
}

// StarCraft II draws an emitter's particles by their depth, by their height or
// the oldest first, and each of them the other way round; the game draws the
// lowest SortKey first, and by the depth where a renderer sorts by none.
TEST_CASE("SC2 CORN: particles are drawn in StarCraft II's order", "[corn][sc2corn]") {
    enum class By { Depth, Height, Birth };
    const auto check = [](u32 flags, By by, bool reverse) {
        INFO("flags " << flags);
        Made made;
        made.config.flags = flags;
        made.config.emitShape = static_cast<u8>(psc2::SpawnShape::Box);
        made.Set(P::ShapeOuter, {4.0f, 4.0f, 4.0f});
        auto effect = Build(made.Emitter(), "order");
        effect->LookAt({3.0f, -8.0f, 5.0f}, {0.0f, 0.0f, 0.0f});
        effect->Run(50, 1.0f / 60.0f);
        RequireClean(*effect);
        std::string field;
        for (const Effect::Input& in : effect->Inputs(kPart))
            if (in.semantic == 3 && in.additional.empty())
                field = in.field;
        if (by == By::Depth && !reverse) {
            CHECK(field.empty());
            return;
        }
        REQUIRE(!field.empty());
        const auto key = effect->Field(kPart, field);
        const auto at = effect->Field(kPart, "Position");
        const auto age = effect->Field(kPart, "w_qage");
        REQUIRE(key.size() > 8);
        REQUIRE(at.size() == key.size());
        REQUIRE(age.size() == key.size());
        std::size_t apart = 0;
        for (std::size_t i = 0; i < key.size(); ++i)
            for (std::size_t j = 0; j < key.size(); ++j) {
                // Which of the two StarCraft II draws first.
                const auto rank = [&](std::size_t k) {
                    if (by == By::Height)
                        return at[k][2];
                    if (by == By::Birth)
                        return age[k][0];
                    return -3.0f * at[k][0] + 8.0f * at[k][1] - 5.0f * at[k][2];
                };
                const f32 ahead = (rank(i) - rank(j)) * (reverse ? -1.0f : 1.0f);
                if (ahead < 1e-3f)
                    continue;
                ++apart;
                if (key[i][0] >= key[j][0])
                    FAIL_CHECK("particle " << i << " is not drawn before " << j);
            }
        CHECK(apart > 20);
    };
    const u32 sort = static_cast<u32>(PF::Sort), height = static_cast<u32>(PF::SortHeight),
              reversed = static_cast<u32>(PF::SortReverse);
    check(sort, By::Depth, false);
    check(sort | reversed, By::Depth, true);
    check(sort | height, By::Height, false);
    check(sort | height | reversed, By::Height, true);
    check(0, By::Birth, false);
    check(reversed, By::Birth, true);

    // What adds takes any order.
    Made made;
    Sc2CornEmitter adds = made.Emitter();
    adds.sheet.transparentType = "Additive";
    for (const auto& [file, body] : WriteSc2CornBundle(adds).files)
        CHECK(body.find("SortKey") == std::string::npos);
}

// StarCraft II retires a particle at the step after its death, so even one
// that lives less than a frame is drawn once, at the end of its keys.
TEST_CASE("SC2 CORN: a particle is drawn once past its death", "[corn][sc2corn]") {
    Made made;
    made.Set(P::EmissionRate, {90.0f});
    made.Set(P::Lifetime, {0.001f});
    made.Set(P::ColorEnd, {1.0f, 0.5f, 0.25f, 0.75f});
    auto effect = Build(made.Emitter(), "brief");
    std::size_t shown = 0;
    for (u32 frame = 0; frame < 30; ++frame) {
        effect->Tick(kFrame);
        const auto size = effect->Field(kPart, "w_size2");
        const auto age = effect->Field(kPart, "w_qage");
        const auto colour = effect->Field(kPart, "Color");
        for (std::size_t i = 0; i < size.size(); ++i) {
            // One born at the frame's very end is drawn young first.
            if (size[i][0] <= 0.0f || age[i][0] < 0.001f)
                continue;
            ++shown;
            CHECK(std::abs(colour[i][3] - 0.75f) < 0.01f);
        }
    }
    RequireClean(*effect);
    CHECK(shown + 2 >= effect->Spawned(kPart));
    CHECK(shown <= effect->Spawned(kPart));
    CHECK(effect->Alive(kPart) <= 2);
}

namespace {

/// A document with one emitter under a bone, a two-second sequence and a
/// one-second global loop, whose channels a case keys.
struct MadeDocument {
    wem::Document doc;
    static constexpr u32 kBone = 0;
    static constexpr u32 kNode = 1;
    static constexpr u32 kSequence = 0;
    static constexpr u32 kLoop = 1;

    explicit MadeDocument(wem::NodePayload payload) {
        wem::Model model;
        wem::Node bone;
        bone.kind = wem::NodeKind::Bone;
        bone.name = "bone";
        model.nodes.add(bone);
        wem::Node node;
        node.kind = std::holds_alternative<wem::Sc2RibbonEmitterPayload>(payload) ? wem::NodeKind::Sc2RibbonEmitter
                                                                                 : wem::NodeKind::Sc2ParticleEmitter;
        node.name = "fx";
        node.parent = kBone;
        node.payload = std::move(payload);
        model.nodes.add(node);
        doc.models.push_back(std::move(model));
        for (const bool loop : {false, true}) {
            wem::Clip clip;
            clip.name = loop ? "loop" : "Stand";
            clip.model = 0;
            clip.duration = loop ? 1.0f : 2.0f;
            clip.looping = true;
            if (loop)
                clip.flags = wem::ClipFlags::AutoPlay | wem::ClipFlags::WorldClocked;
            clip.containers.emplace_back();
            doc.clips.push_back(std::move(clip));
        }
    }

    /// Keys @p channel of @p node in @p clip, stepped.
    void Key(u32 node, wem::Channel channel, u32 sub, u32 clip, const std::vector<f32>& times,
             const std::vector<f32>& values) {
        wem::AnimChannel c;
        c.id = doc.models[0].animChannels.nextFreeId();
        c.target.kind = wem::TrackTarget::Kind::Node;
        c.target.node = node;
        c.target.channel = channel;
        c.target.sub = sub;
        c.valueType = wem::geom::AttrType::F32;
        const f32 one = 1.0f;
        c.initValue.resize(sizeof one);
        std::memcpy(c.initValue.data(), &one, sizeof one);
        std::vector<std::vector<f32>> keys;
        for (const f32 v : values)
            keys.push_back({v});
        doc.clips[clip].containers[0].subTracks.push_back(
            CornSubTrack(c.id, wem::Interpolation::Step, times, keys));
        doc.models[0].animChannels.add(c);
    }
    void Hide(u32 node, u32 clip, f32 from, f32 to) {
        Key(node, wem::Channel::Visibility, 0, clip, {0.0f, from, to}, {1.0f, 0.0f, 1.0f});
    }
};

/// What @p property reads at @p t of @p clip off the lanes of @p plan.
f32 LaneValue(const Sc2CornLanePlan& plan, u32 property, u32 clip, f32 t) {
    const Sc2CornRead* read = plan.find(property);
    REQUIRE(read != nullptr);
    if (!read->animated)
        return read->value[0];
    REQUIRE(!read->clocked);
    for (const Sc2CornLaneKeys& lane : plan.channels) {
        for (std::size_t c = 0; c < lane.lanes.size(); ++c) {
            if (lane.lanes[c] != read->lanes[0])
                continue;
            for (const Sc2CornLaneClip& keys : lane.clips) {
                if (keys.clip != clip)
                    continue;
                f32 value = keys.values.front()[c];
                for (std::size_t k = 0; k < keys.times.size() && keys.times[k] <= t; ++k)
                    value = keys.values[k][c];
                return value;
            }
        }
    }
    FAIL("its lane has no keys in that clip");
    return 0.0f;
}

} // namespace

// A child model's file is told from an export of that model, and a name shared
// with the parent is not written twice over.
TEST_CASE("SC2 CORN: a child model's file names the export once", "[corn][sc2corn]") {
    CHECK(Sc2ChildModelStem("Impact", "Fan") == "Impact_fan");
    CHECK(Sc2ChildModelStem("Impact", "Impact_Fan") == "Impact_fx_fan");
    CHECK(Sc2ChildModelStem("Impact", "Impactor") == "Impact_impactor");
}

// What a child keys rides the lanes its parent leaves, on the parent's node, and
// holds at its average where none is left (§5.5).
TEST_CASE("SC2 CORN: a child's values take the lanes that are left", "[corn][sc2corn][ground]") {
    wem::Sc2ParticleEmitterPayload e;
    e.emissionRate.initValue = 10.0f;
    e.lifetime.initValue = 1.0f;
    e.trailLink = 2;
    e.flags = static_cast<u32>(::whiteout::m3::ParticleFlag::SpawnTrailingParticles);
    wem::Sc2ParticleEmitterPayload smoke;
    smoke.emissionRate.initValue = 0.0f;
    smoke.lifetime.initValue = 0.25f;
    const auto document = [&](u32 clip) {
        MadeDocument made{wem::NodePayload(e)};
        wem::Node child;
        child.kind = wem::NodeKind::Sc2ParticleEmitter;
        child.name = "smoke";
        child.parent = MadeDocument::kBone;
        child.payload = smoke;
        made.doc.models[0].nodes.add(child);
        made.Key(2, wem::Channel::EmitterProperty, Sub(P::Lifetime), clip, {0.0f, 0.5f}, {0.5f, 1.5f});
        return made;
    };
    Sc2CornLaneInputs inputs;
    inputs.children = {2};
    {
        const MadeDocument made = document(MadeDocument::kSequence);
        const Sc2CornLanePlan plan = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, inputs);
        CHECK(plan.notes.empty());
        CHECK(plan.find(Sub(P::Lifetime))->value[0] == 1.0f);
        CHECK(plan.find(Sub(P::EmissionRate))->value[0] == 10.0f);
        Sc2CornLanePlan own = plan.ofChild(0);
        CHECK(own.find(Sub(P::EmissionRate)) == nullptr);
        CHECK(own.find(Sub(P::InitialSpeed)) != nullptr);
        REQUIRE(own.find(Sub(P::Lifetime))->animated);
        own.channels = plan.channels;
        CHECK(LaneValue(own, Sub(P::Lifetime), MadeDocument::kSequence, 0.25f) == 0.5f);
        CHECK(LaneValue(own, Sub(P::Lifetime), MadeDocument::kSequence, 1.0f) == 1.5f);
    }

    // Seven floats of its parent's on the sequence and six on the loop leave it none.
    e.pitch.type = e.yaw.type = e.speed.type = static_cast<wem::Sc2WaveCurve>(1);
    MadeDocument full = document(MadeDocument::kLoop);
    for (const P p : {P::InitialSpeed, P::InitialYaw, P::InitialPitch, P::InitialHorizontal, P::InitialVertical,
                      P::Lifetime, P::EmissionRate})
        full.Key(MadeDocument::kNode, wem::Channel::EmitterProperty, Sub(p), MadeDocument::kSequence, {0.0f, 1.0f},
                 {1.0f, 2.0f});
    for (const P p : {P::PitchAmplitude, P::PitchFrequency, P::YawAmplitude, P::YawFrequency, P::SpeedAmplitude,
                      P::SpeedFrequency})
        full.Key(MadeDocument::kNode, wem::Channel::EmitterProperty, Sub(p), MadeDocument::kLoop, {0.0f, 0.5f},
                 {1.0f, 2.0f});
    const Sc2CornLanePlan plan = PlanSc2CornLanes(full.doc, 0, MadeDocument::kNode, inputs);
    CHECK_FALSE(plan.overflow);
    const Sc2CornLanePlan own = plan.ofChild(0);
    REQUIRE(own.find(Sub(P::Lifetime)) != nullptr);
    CHECK_FALSE(own.find(Sub(P::Lifetime))->animated);
    CHECK(std::fabs(own.find(Sub(P::Lifetime))->value[0] - 1.0f) < 1e-4f);
    CHECK(plan.find(Sub(P::SpeedFrequency))->animated);
    CHECK(std::any_of(plan.notes.begin(), plan.notes.end(),
                      [](const std::string& note) { return note.find("holds at its average") != std::string::npos; }));
}

// A bone's frame is sampled many times a second; its curve keeps the keys that
// say something, and strays no further than it may.
TEST_CASE("SC2 CORN: a baked curve drops the keys between a line's ends", "[corn][sc2corn]") {
    wem::Sc2ParticleEmitterPayload e;
    e.emissionRate.initValue = 10.0f;
    MadeDocument made{wem::NodePayload(e)};
    const auto at = [](f32 t) { return std::vector<f32>{t < 0.25f ? t : 0.25f, 3.0f, 0.25f * t * t}; };
    for (const f32 slack : {0.0f, kSc2CornFrameSlack}) {
        Sc2CornLaneInputs inputs;
        inputs.forceClock = true;
        Sc2CornMadeSource& value = inputs.made.emplace_back();
        value.property = Sc2CornMadeProperty(kSc2CornSurfaceMade);
        value.components = 3;
        value.rest = at(0.0f);
        value.at = [&](u32, f32 t) { return at(t); };
        value.times = [](u32, std::vector<f32>& times) {
            for (int k = 0; k <= 400; ++k)
                times.push_back(static_cast<f32>(k) / 200.0f);
        };
        value.slack = slack;
        const Sc2CornLanePlan plan = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, inputs);
        const Sc2CornRead* read = plan.find(value.property);
        REQUIRE(read != nullptr);
        REQUIRE(read->clocked);
        const std::vector<CfxCurveKey>& keys = plan.curves[read->curve].keys;
        INFO(keys.size() << " keys");
        CHECK((slack == 0.0f ? keys.size() > 400 : keys.size() < 60));
        f32 worst = 0.0f;
        for (std::size_t k = 1; k < keys.size(); ++k)
            for (const f32 u : {0.25f, 0.5f, 0.75f}) {
                const f32 x = std::lerp(keys[k - 1].time, keys[k].time, u);
                const std::vector<f32> want = at(2.0f * x); // The sequence is two seconds.
                for (std::size_t c = 0; c < 3; ++c)
                    worst = std::max(worst, std::fabs(std::lerp(keys[k - 1].values[c], keys[k].values[c], u) - want[c]));
            }
        CHECK(worst < (slack == 0.0f ? 1e-5f : slack + 1e-5f));
    }
}

// SC2 hides an emitter by its bones, whichever timeline each is keyed on. The
// rate's lane carries the ones on its own; another timeline's needs a lane.
TEST_CASE("SC2 CORN: a bone hidden on another timeline still gates its emitter", "[corn][sc2corn]") {
    wem::Sc2ParticleEmitterPayload e;
    e.emissionRate.initValue = 10.0f;
    e.lifetime.initValue = 1.0f;
    const u32 rate = Sub(P::EmissionRate);
    {
        INFO("a constant rate rides the visibility's loop");
        MadeDocument made{wem::NodePayload(e)};
        made.Hide(MadeDocument::kBone, MadeDocument::kLoop, 0.25f, 0.5f);
        const Sc2CornLanePlan plan = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, {});
        CHECK(plan.gates.empty());
        CHECK(LaneValue(plan, rate, MadeDocument::kLoop, 0.1f) == 10.0f);
        CHECK(LaneValue(plan, rate, MadeDocument::kLoop, 0.3f) == 0.0f);
        CHECK(LaneValue(plan, rate, MadeDocument::kLoop, 0.7f) == 10.0f);
    }
    MadeDocument made{wem::NodePayload(e)};
    made.Key(MadeDocument::kNode, wem::Channel::EmitterProperty, rate, MadeDocument::kSequence, {0.0f, 1.0f},
             {10.0f, 20.0f});
    made.Hide(MadeDocument::kBone, MadeDocument::kLoop, 0.25f, 0.5f);
    // Its own visibility, on the rate's timeline.
    made.Hide(MadeDocument::kNode, MadeDocument::kSequence, 1.5f, 1.75f);
    {
        INFO("a keyed rate, and the bone's loop on a lane of its own");
        const Sc2CornLanePlan plan = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, {});
        REQUIRE(plan.gates.size() == 1);
        CHECK(LaneValue(plan, rate, MadeDocument::kSequence, 1.2f) == 20.0f);
        CHECK(LaneValue(plan, rate, MadeDocument::kSequence, 1.6f) == 0.0f);
        CHECK(LaneValue(plan, plan.gates[0], MadeDocument::kLoop, 0.3f) == 0.0f);
        CHECK(LaneValue(plan, plan.gates[0], MadeDocument::kLoop, 0.7f) == 1.0f);
    }
    {
        INFO("and in the effect");
        Made fx;
        fx.lanes = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, {});
        Made plain;
        for (const auto& [property, read] : plain.lanes.reads)
            if (property != rate)
                fx.lanes.reads[property] = read;
        auto effect = Build(fx.Emitter(), "gated");
        const auto lanes = [&](f32 r, f32 shown) {
            const auto set = [&](u32 property, f32 v) {
                const CornLane lane = fx.lanes.find(property)->lanes[0];
                const char* name = lane == CornLane::Lifespan        ? "Game.LifespanMultiplier"
                                   : lane == CornLane::Speed         ? "Game.SpeedMultiplier"
                                   : lane == CornLane::EmissionRate  ? "Game.EmissionRateMultiplier"
                                                                     : nullptr;
                REQUIRE(name != nullptr);
                effect->SetAttribute(name, {v, 0.0f, 0.0f, 0.0f});
            };
            set(rate, r);
            set(fx.lanes.gates[0], shown);
        };
        lanes(60.0f, 1.0f);
        effect->Run(30, kFrame);
        const u64 emitted = effect->Spawned(kPart);
        CHECK(emitted >= 28);
        lanes(60.0f, 0.0f);
        effect->Run(30, kFrame);
        CHECK(effect->Spawned(kPart) == emitted);
        RequireClean(*effect);
    }
    {
        INFO("no lane left: held visible, never refused");
        const auto key = [&](P p, std::vector<f32> values) {
            made.Key(MadeDocument::kNode, wem::Channel::EmitterProperty, Sub(p), MadeDocument::kSequence,
                     {0.0f, 1.0f}, values);
        };
        key(P::Lifetime, {1.0f, 2.0f});
        key(P::InitialSpeed, {100.0f, 200.0f});
        key(P::InitialYaw, {0.0f, 10.0f});
        key(P::InitialPitch, {0.0f, 20.0f});
        key(P::InitialHorizontal, {0.0f, 1.0f});
        key(P::InitialVertical, {0.0f, 1.0f});
        const Sc2CornLanePlan plan = PlanSc2CornLanes(made.doc, 0, MadeDocument::kNode, {});
        CHECK(!plan.overflow);
        // Seven lanes or a clock: either way the rate is there.
        CHECK(plan.find(rate)->animated);
    }
}

// A team diffuse (RGBA, its alpha the team mask) is SC2's `lerp(team, rgb, a)`:
// the sheet keeps `rgb·a` and the team sheet `1 − a`; with no rgb left the
// sheet is the team's alone, and with no mask there is no team (§7.6).
TEST_CASE("SC2 CORN: a team diffuse splits into a sheet and a team sheet", "[corn][sc2corn]") {
    namespace nat = wem::native;
    namespace tx = whiteout::textures;
    nat::M3Standard m;
    m.blendMode = static_cast<decltype(m.blendMode)>(1);
    nat::M3TextureLayer diffuse;
    diffuse.texturePath = "team.dds";
    diffuse.colorType = static_cast<nat::M3ColorChannelSelect>(1);
    m.diffuseLayer = diffuse;
    for (const u8 mask : {u8{128}, u8{0}, u8{255}}) {
        tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, 4, 4, 1);
        const std::span<u8> px = image.data();
        for (std::size_t i = 0; i < px.size(); i += 4) {
            px[i] = 200;
            px[i + 1] = 100;
            px[i + 2] = 50;
            px[i + 3] = mask;
        }
        const Sc2CornTextureFetch fetch = [&](const std::string&) { return &image; };
        const f32 a = static_cast<f32>(mask) / 255.0f;
        Sc2CornSheetBake particle = BakeSc2CornSheet(m, {}, {}, fetch);
        Sc2RibbonSheetBake ribbon = BakeSc2RibbonSheet(m, {}, {}, 0, fetch);
        const auto check = [&](const Sc2CornSheet& s, std::optional<tx::Texture>& pixels,
                               std::optional<tx::Texture>& team) {
            INFO("mask " << static_cast<int>(mask));
            REQUIRE(pixels);
            const std::span<u8> sheet = pixels->data();
            if (mask == 255) {
                CHECK(s.team == Sc2CornTeam::None);
                CHECK(!team);
                CHECK_THAT(Shade(sheet[0]), Catch::Matchers::WithinAbs(200.0 / 255.0, 0.005));
            } else if (mask == 0) {
                CHECK(s.team == Sc2CornTeam::Whole);
                CHECK(!team);
                CHECK(static_cast<int>(sheet[0]) == 255);
                CHECK(static_cast<int>(sheet[2]) == 255);
            } else {
                CHECK(s.team == Sc2CornTeam::Added);
                CHECK(s.teamType.empty());
                REQUIRE(team);
                CHECK_THAT(Shade(sheet[0]), Catch::Matchers::WithinAbs(200.0f / 255.0f * a, 0.005));
                CHECK_THAT(Shade(sheet[2]), Catch::Matchers::WithinAbs(50.0f / 255.0f * a, 0.005));
                CHECK_THAT(Shade(team->data()[0]), Catch::Matchers::WithinAbs(1.0f - a, 0.005));
                CHECK_THAT(Shade(team->data()[2]), Catch::Matchers::WithinAbs(1.0f - a, 0.005));
                CHECK(team->data()[3] == sheet[3]);
            }
        };
        check(particle.sheet, particle.pixels, particle.teamPixels);
        check(ribbon.sheet.look, ribbon.pixels, ribbon.teamPixels);
    }
}

// The team sheet's renderer draws after the sheet's in the particle's colour
// times the player's, at its own gain; a sheet of the team alone takes the
// player's colour itself (§7.6).
TEST_CASE("SC2 CORN: a team sheet is drawn in the player's colour", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    const Lanes player{0.0f, 0.25f, 1.0f, 1.0f};
    for (const Sc2CornTeam mode : {Sc2CornTeam::Added, Sc2CornTeam::Whole}) {
        Sc2CornEmitter e = made.Emitter();
        e.sheet.team = mode;
        e.sheet.teamGain = 2.0f;
        // Each sheet's light is at a shade of its own.
        e.sheet.level = 0.5f;
        e.sheet.teamLevel = 0.4f;
        const f64 near = 4.0 * kShown;
        e.texturePath = "base.dds";
        e.teamTexturePath = "team.dds";
        auto effect = Build(e, mode == Sc2CornTeam::Added ? "team_added" : "team_whole");
        effect->SetAttribute("Game.TeamColor", player);
        effect->Run(30, 1.0f / 60.0f);
        RequireClean(*effect);
        const auto colour = effect->Field(kPart, "Color");
        REQUIRE(!colour.empty());
        if (mode == Sc2CornTeam::Whole) {
            const auto want =
                ShownOver({kPaint[0] * player[0], kPaint[1] * player[1], kPaint[2] * player[2]}, e.sheet.level);
            CHECK(effect->Renderers(kPart).size() == 1);
            for (const auto& c : colour)
                for (std::size_t k = 0; k < 3; ++k)
                    CHECK_THAT(c[k], WithinAbs(want[k], near));
            continue;
        }
        CHECK(effect->Renderers(kPart).size() == 2);
        const auto team = effect->Field(kPart, "w_color1");
        REQUIRE(team.size() == colour.size());
        const auto own = ShownOver(kPaint, e.sheet.level);
        const auto want = ShownOver(
            {kPaint[0] * 2.0f * player[0], kPaint[1] * 2.0f * player[1], kPaint[2] * 2.0f * player[2]},
            e.sheet.teamLevel);
        for (std::size_t i = 0; i < colour.size(); ++i) {
            for (std::size_t k = 0; k < 3; ++k) {
                CHECK_THAT(colour[i][k], WithinAbs(own[k], near));
                CHECK_THAT(team[i][k], WithinAbs(want[k], near));
            }
            CHECK_THAT(team[i][3], WithinAbs(colour[i][3], 1e-6));
        }
    }
}

namespace {

/// One model out of the StarCraft II storage, exported as a Reforged `.mdx` with
/// PopcornFX particles on. The folder goes with it unless WDX_TEST_SC2_CORN_KEEP
/// is set, which keeps the source beside it to draw against.
struct StorageExport {
    io::FileContentProvider provider;
    std::string path;
    std::vector<u8> bytes;
    std::shared_ptr<io::M3ModelAdapter> model;
    std::filesystem::path dir;
    MdxExportReport report;
    whiteout::mdx::Model out;

    ~StorageExport() {
        if (dir.empty())
            return;
        if (std::getenv("WDX_TEST_SC2_CORN_KEEP") != nullptr) {
            std::ofstream(dir / std::filesystem::path(path).filename(), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            WARN("kept in " << dir.string() << "; source: " << path);
            return;
        }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// @p leaf out of the storage, read and not exported. Empty when it ran;
/// otherwise why the case skips.
std::string LoadFromStorage(const std::string& leaf, StorageExport& e) {
    e.provider.SetGame(ProductId::Sc2);
    const std::string root = e.provider.GamePath(ProductId::Sc2);
    if (root.empty())
        return "no StarCraft II install";
    e.provider.SetInstallPath(root);
    if (!e.provider.HasCasc())
        return "no StarCraft II storage at " + root;
    const auto lower = [](std::string s) {
        for (char& c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string want = lower(leaf);
    for (const std::string& file : e.provider.ListFiles("", true)) {
        const std::string l = lower(file);
        if (l.size() >= want.size() + 1 && l.compare(l.size() - want.size(), want.size(), want) == 0 &&
            (l[l.size() - want.size() - 1] == '/' || l[l.size() - want.size() - 1] == '\\')) {
            e.path = file;
            break;
        }
    }
    if (e.path.empty())
        return "no " + leaf + " in the storage";
    std::optional<std::vector<u8>> bytes = e.provider.ReadFile(e.path);
    REQUIRE(bytes);
    e.bytes = std::move(*bytes);
    e.model = io::M3ModelAdapter::Load(ContentRef::FromPath(e.path), e.bytes);
    REQUIRE(e.model);
    return {};
}

/// Empty when it ran; otherwise why the case skips.
std::string ExportFromStorage(const std::string& leaf, StorageExport& e) {
    if (std::string skip = LoadFromStorage(leaf, e); !skip.empty())
        return skip;
    e.dir = std::filesystem::temp_directory_path() /
            ("sc2_corn_export_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(e.dir);
    MdxExportRequest request;
    request.subject.source = e.model.get();
    request.subject.provider = &e.provider;
    request.subject.outPath = e.dir / "model.mdx";
    request.subject.modelName = "model";
    request.options.profile = wem::ProfileId::Wc3Reforged;
    request.options.textures = true;
    request.options.particles = MdxParticles::PopcornFx;
    request.options.keepEffectSources = true;
    e.report = ExportModelAsMdx(request);
    INFO(e.report.error);
    REQUIRE(e.report.ok);
    e.out = whiteout::mdx::Parser().parse(io::PathToUtf8(request.subject.outPath));
    return {};
}

} // namespace

// --- the staging's lengths (SC2_CORN_EXPORT_FIX_PLAN.md phase 0.1) -----------

namespace {

using renderer::effects::Sc2ParticleEmitterConfig;
using renderer::effects::Sc2RibbonEmitterConfig;

void SameField(const std::string& at, f32 got, f32 want) {
    INFO(at << ": " << got << " against " << want);
    // The equal infinities a shipped file's empty flipbook holds are the same.
    CHECK((got == want || std::abs(got - want) <= std::max(std::abs(want) * 1e-4f, 1e-6f)));
}

void SameField(const std::string& at, const Vector3f& got, const Vector3f& want) {
    SameField(at + ".x", got.x, want.x);
    SameField(at + ".y", got.y, want.y);
    SameField(at + ".z", got.z, want.z);
}

/// Every static field but those the crossing resolves itself: the material, the
/// bones, the squirt tables, the peaks, and a child's index, a flag there.
void SameConfig(const std::string& at, const Sc2ParticleEmitterConfig& got, const Sc2ParticleEmitterConfig& want) {
#define SAME(f) SameField(at + " " #f, static_cast<f32>(got.f), static_cast<f32>(want.f))
#define SAME3(f) SameField(at + " " #f, got.f, want.f)
    CHECK(got.flags == want.flags);
    CHECK(got.additionalFlags == want.additionalFlags);
    CHECK(got.rotationFlags == want.rotationFlags);
    CHECK(got.forces == want.forces);
    CHECK(got.forcesFallback == want.forcesFallback);
    SAME(emitShape);
    SAME(velocityType);
    SAME(maxParticles);
    SAME(lodReduce);
    SAME(lodCut);
    SAME(sizeRandom);
    SAME(rotationRandom);
    SAME(colorRandom);
    for (int k = 0; k < 9; ++k)
        SameField(at + " overlayType", static_cast<f32>(got.overlayType[k]), static_cast<f32>(want.overlayType[k]));
    SAME(drag);
    SAME(mass);
    SAME(massRandom);
    SAME3(gravity3);
    SAME(bounce);
    SAME(friction);
    SAME(collisionDieBounce);
    SAME(killRadius);
    SAME(windMultiplier);
    SAME(noiseAmplitude);
    SAME(noiseFrequency);
    SAME(noiseCoherence);
    SAME(noiseEdge);
    SAME(instanceType);
    for (int k = 0; k < 4; ++k) {
        SameField(at + " midTime", got.midTime[k], want.midTime[k]);
        SameField(at + " midHold", got.midHold[k], want.midHold[k]);
    }
    SAME(sizeSmoothing);
    SAME(colorSmoothing);
    SAME(rotationSmoothing);
    SAME(flipbookMidTime);
    SAME(flipbookColumns);
    SAME(flipbookRows);
    SAME(flipbookColumnFraction);
    SAME(flipbookRowFraction);
    SAME(flipbookStartInit);
    SAME(flipbookStartStop);
    SAME(flipbookEndInit);
    SAME(tailLength);
    SAME3(instanceAngle);
    SAME(instanceDistance);
    CHECK((got.collisionSpawnIndex >= 0) == (want.collisionSpawnIndex >= 0));
    SAME(collisionSpawnMin);
    SAME(collisionSpawnMax);
    SAME(collisionSpawnChance);
    SAME(collisionSpawnEnergy);
    CHECK((got.trailLinkIndex >= 0) == (want.trailLinkIndex >= 0));
    SAME(trailChance);
    SAME(splatChance);
    SAME(modelOrientPreset);
    SAME(modelOrientVariant);
    CHECK(got.modelPaths.size() == want.modelPaths.size());
}

void SameConfig(const std::string& at, const Sc2RibbonEmitterConfig& got, const Sc2RibbonEmitterConfig& want) {
    CHECK(got.flags == want.flags);
    CHECK(got.additionalFlags == want.additionalFlags);
    CHECK(got.forces == want.forces);
    CHECK(got.forcesFallback == want.forcesFallback);
    SAME(ribbonType);
    SAME(cullMethod);
    SAME(divisions);
    SAME(edges);
    SAME(innerRadius);
    for (int k = 0; k < 4; ++k) {
        SameField(at + " midTime", got.midTime[k], want.midTime[k]);
        SameField(at + " midHold", got.midHold[k], want.midHold[k]);
    }
    SAME(sizeSmoothing);
    SAME(colorSmoothing);
    SAME(drag);
    SAME(mass);
    SAME3(gravity3);
    SAME(friction);
    SAME(bounce);
    SAME(noiseAmplitude);
    SAME(noiseFrequency);
    SAME(noiseCoherence);
    SAME(noiseEdge);
    SAME(lodReduce);
    SAME(lodCut);
    for (int k = 0; k < 5; ++k)
        SameField(at + " waveTypes", static_cast<f32>(got.waveTypes[k]), static_cast<f32>(want.waveTypes[k]));
    SAME(lifetimeInit);
    SAME(maxLengthInit);
    SAME(initialSpeedInit);
    REQUIRE(got.splines.size() == want.splines.size());
    for (std::size_t s = 0; s < got.splines.size(); ++s) {
        SAME3(splines[s].emissionOffset);
        SAME3(splines[s].emissionVector);
        SAME3(splines[s].endTangent);
        SAME3(splines[s].endOffset);
        SAME(splines[s].emissionVectorNormFactor);
        SAME(splines[s].velocityNormFactor);
        for (int k = 0; k < 3; ++k)
            SAME(splines[s].waveTypes[k]);
    }
#undef SAME3
#undef SAME
}

/// @p payload as the Warcraft III staging leaves it.
template <class Payload>
Payload Staged(const Payload& payload) {
    wem::NodePayload out = payload;
    wem::RescaleNodePayload(out, 100.0f);
    return std::get<Payload>(out);
}

} // namespace

TEST_CASE("SC2 CORN: a staged system reads back in StarCraft II's units", "[corn][sc2corn]") {
    wem::Sc2ParticleEmitterPayload e;
    e.killRadius = 41.0f;
    e.gravity = -3.5f;
    e.drag = 0.7f;
    e.mass = 0.3f;
    e.noiseAmplitude = 0.21f;
    e.noiseFrequency = 1.9f;
    e.noiseCoherence = 0.6f;
    e.noiseEdge = 0.4f;
    e.tailLength = 2.5f;
    e.instanceDistance = 1.7f;
    e.collisionSpawnEnergy = 0.8f;
    const Sc2ParticleEmitterConfig c = Sc2CornConfig(Staged(e));
    SameField("killRadius", c.killRadius, 41.0f);
    SameField("gravity", c.gravity3, {0.0f, 0.0f, -3.5f});
    SameField("drag", c.drag, 0.7f);
    SameField("mass", c.mass, 0.3f);
    SameField("noiseAmplitude", c.noiseAmplitude, 0.21f);
    SameField("noiseFrequency", c.noiseFrequency, 1.9f);
    SameField("noiseCoherence", c.noiseCoherence, 0.6f);
    SameField("noiseEdge", c.noiseEdge, 0.4f);
    SameField("tailLength", c.tailLength, 2.5f);
    SameField("instanceDistance", c.instanceDistance, 1.7f);
    SameField("collisionSpawnEnergy", c.collisionSpawnEnergy, 0.8f);

    wem::Sc2RibbonEmitterPayload r;
    r.gravityX = 0.5f;
    r.gravityY = -0.25f;
    r.gravity = -2.0f;
    r.innerRadius = 0.35f;
    r.maxLength.initValue = 6.0f;
    r.initialSpeed.initValue = 1.5f;
    r.lifetime.initValue = 0.9f;
    r.divisions = 14.0f;
    r.noiseAmplitude = 0.13f;
    r.noiseFrequency = 2.2f;
    r.noiseCoherence = 0.45f;
    r.noiseEdge = 0.15f;
    wem::Sc2RibbonSplinePoint point;
    point.emissionOffset = {0.1f, 0.2f, 0.3f};
    point.emissionVector = {1.1f, -1.2f, 1.3f};
    point.endTangent = {-2.1f, 2.2f, 2.3f};
    point.endOffset = {3.1f, 3.2f, -3.3f};
    point.emissionVectorNormFactor = 0.004f;
    point.velocityNormFactor = 0.0027f;
    r.splinePoints.push_back(point);
    const Sc2RibbonEmitterConfig b = Sc2CornConfig(Staged(r));
    SameField("gravity", b.gravity3, {0.5f, -0.25f, -2.0f});
    SameField("innerRadius", b.innerRadius, 0.35f);
    SameField("maxLength", b.maxLengthInit, 6.0f);
    SameField("initialSpeed", b.initialSpeedInit, 1.5f);
    SameField("lifetime", b.lifetimeInit, 0.9f);
    SameField("divisions", b.divisions, 14.0f);
    SameField("noiseAmplitude", b.noiseAmplitude, 0.13f);
    SameField("noiseFrequency", b.noiseFrequency, 2.2f);
    SameField("noiseCoherence", b.noiseCoherence, 0.45f);
    SameField("noiseEdge", b.noiseEdge, 0.15f);
    REQUIRE(b.splines.size() == 1);
    SameField("emissionOffset", b.splines[0].emissionOffset, point.emissionOffset);
    SameField("emissionVector", b.splines[0].emissionVector, point.emissionVector);
    SameField("endTangent", b.splines[0].endTangent, point.endTangent);
    SameField("endOffset", b.splines[0].endOffset, point.endOffset);
    SameField("emissionVectorNormFactor", b.splines[0].emissionVectorNormFactor, 0.004f);
    SameField("velocityNormFactor", b.splines[0].velocityNormFactor, 0.0027f);
}

// The viewer's reader is the reference: what the crossing builds from has to be
// what the same file is simulated from. WDX_TEST_SC2_CORN_MODEL names another.
TEST_CASE("SC2 CORN: the crossing builds from what the viewer simulates", "[corn][sc2corn][ribbon][casc]") {
    std::vector<std::string> leaves = {"AiurOvermindTentacle.m3", "Aiur_Cliff_Waterfall_Corrupted_00.m3",
                                       "Battlecruiser_Junker_Collection_DeathA.m3", "ZeratulMenu.m3",
                                       "hybrid_nemesis.m3", "SCV.m3"};
    if (const char* chosen = std::getenv("WDX_TEST_SC2_CORN_MODEL"))
        leaves = {chosen};
    std::size_t particles = 0, ribbons = 0;
    for (const std::string& leaf : leaves) {
        StorageExport e;
        if (const std::string skip = LoadFromStorage(leaf, e); !skip.empty())
            SKIP(skip);
        io::WemExportResult exported = io::ExportModelToWem(*e.model, &e.provider);
        REQUIRE(exported.ok());
        io::WemStagingOptions staging;
        staging.rescale =
            wem::RescaleFactorBetween(exported.document->defaultProfile, wem::ProfileId::Wc3Reforged);
        wem::Document scratch;
        const io::WemStagingResult prepared =
            io::PrepareWemExport(*exported.document, wem::ProfileId::Wc3Reforged, scratch, staging);
        REQUIRE(prepared.ok());

        std::vector<Sc2ParticleEmitterConfig> mine;
        std::vector<Sc2RibbonEmitterConfig> strips;
        for (const wem::Node& node : prepared.document->models.at(0).nodes.nodes) {
            // A `PARC` is a slot of its source's config, not one of its own.
            if (const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload); p != nullptr && !p->isCopy())
                mine.push_back(Sc2CornConfig(*p));
            else if (const auto* r = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload))
                strips.push_back(Sc2CornConfig(*r));
        }
        const std::vector<Sc2ParticleEmitterConfig> theirs = e.model->GetSc2ParticleConfigs();
        const std::vector<Sc2RibbonEmitterConfig> theirStrips = e.model->GetSc2RibbonConfigs();
        INFO(leaf);
        REQUIRE(mine.size() == theirs.size());
        REQUIRE(strips.size() == theirStrips.size());
        for (std::size_t k = 0; k < mine.size(); ++k)
            SameConfig(leaf + " PAR_ " + std::to_string(k), mine[k], theirs[k]);
        for (std::size_t k = 0; k < strips.size(); ++k)
            SameConfig(leaf + " RIB_ " + std::to_string(k), strips[k], theirStrips[k]);
        particles += mine.size();
        ribbons += strips.size();
    }
    if (std::getenv("WDX_TEST_SC2_CORN_MODEL") == nullptr) {
        CHECK(particles > 20);
        CHECK(ribbons > 5);
    }
}

// A Mesh emitter's surface, cut up for its effects, against the viewer's own
// sampler over the same file: where the particles are born, and how evenly.
// WDX_TEST_SC2_CORN_MODEL names another model.
TEST_CASE("SC2 surface: the parts cover what the viewer emits from", "[corn][sc2corn][shape][casc]") {
    const char* chosen = std::getenv("WDX_TEST_SC2_CORN_MODEL");
    StorageExport e;
    if (const std::string skip = LoadFromStorage(chosen != nullptr ? chosen : "Artillery_Mengsk_COOP.m3", e);
        !skip.empty())
        SKIP(skip);
    io::WemExportResult exported = io::ExportModelToWem(*e.model, &e.provider);
    REQUIRE(exported.ok());
    io::WemStagingOptions staging;
    staging.rescale = wem::RescaleFactorBetween(exported.document->defaultProfile, wem::ProfileId::Wc3Reforged);
    wem::Document scratch;
    const io::WemStagingResult prepared =
        io::PrepareWemExport(*exported.document, wem::ProfileId::Wc3Reforged, scratch, staging);
    REQUIRE(prepared.ok());
    const wem::Model& model = prepared.document->models.at(0);
    const std::vector<Sc2ParticleEmitterConfig> theirs = e.model->GetSc2ParticleConfigs();

    constexpr std::size_t kDraws = 40000;
    std::size_t emitter = 0, compared = 0;
    for (u32 n = 0; n < model.nodes.size(); ++n) {
        const auto* p = std::get_if<wem::Sc2ParticleEmitterPayload>(&model.nodes.nodes[n].payload);
        if (p == nullptr || p->isCopy())
            continue;
        const Sc2ParticleEmitterConfig& config = theirs.at(emitter++);
        if (config.emitShape != static_cast<u8>(psc2::SpawnShape::Mesh) || config.shapeRegions.empty())
            continue;
        INFO("node " << n << " " << model.nodes.nodes[n].name);

        std::vector<u8> wanted(e.model->SourceModel().divisions.at(e.model->DivisionIndex()).regions.size(), u8{0});
        for (const i32 r : config.shapeRegions)
            wanted.at(static_cast<std::size_t>(r)) = 1;
        const auto mesh = io::BuildM3EmitMesh(e.model->SourceModel(), e.model->DivisionIndex(), wanted);
        REQUIRE(mesh);
        std::vector<psc2::MeshTriangle> table;
        for (const i32 r : config.shapeRegions) {
            const auto& sub = mesh->subs.at(static_cast<std::size_t>(r));
            for (u32 k = 0; k < sub.triCount; ++k)
                table.push_back({3 * (sub.firstTri + k), 0});
        }
        const psc2::MeshRegionBase base{};
        psc2::MeshSurfaceInputs in;
        in.triangles = table;
        in.faces = mesh->tris;
        in.regions = {&base, 1};
        in.colorR = mesh->colorR;
        in.ctx = const_cast<std::vector<Vector3f>*>(&mesh->rest);
        in.position = [](void* ctx, u32 v) { return (*static_cast<std::vector<Vector3f>*>(ctx))[v]; };
        renderer::sc2::Rng rng(0xC0FFEEu, 0);
        std::vector<Vector3f> game;
        for (std::size_t k = 0; k < kDraws; ++k)
            game.push_back(psc2::SampleMeshSurface(rng, in).position);

        const std::vector<Sc2SurfacePart> parts = Sc2SurfaceParts(*prepared.document, 0, p->shapeSections, n);
        std::minstd_rand random(1);
        std::uniform_real_distribution<f32> unit(0.0f, 1.0f);
        std::vector<Vector3f> mine;
        f32 total = 0.0f;
        for (const Sc2SurfacePart& part : parts) {
            total += part.surface.share;
            REQUIRE(!part.surface.triangles.empty());
            REQUIRE(part.surface.triangles.size() <= kSc2SurfaceTriangles);
            const std::size_t count = static_cast<std::size_t>(part.surface.share * kDraws);
            for (std::size_t k = 0; k < count; ++k) {
                const auto& t = part.surface.triangles[static_cast<std::size_t>(
                    unit(random) * static_cast<f32>(part.surface.triangles.size()) * 0.99999f)];
                f32 u = unit(random), v = unit(random);
                if (u + v > 1.0f) {
                    u = 1.0f - u;
                    v = 1.0f - v;
                }
                // From the model's origin, which every part knows.
                mine.push_back(t.corner + t.edge1 * u + t.edge2 * v - part.surface.modelOrigin);
            }
        }
        CHECK_THAT(total, Catch::Matchers::WithinAbs(1.0f, 1e-3f));

        // The cloud's middle, its spread, and what of it lies in each of 4x4x4
        // cells of the game's box.
        const auto box = [](const std::vector<Vector3f>& points) {
            Vector3f lo = points.front(), hi = lo;
            for (const Vector3f& at : points)
                for (std::size_t a = 0; a < 3; ++a) {
                    lo.data[a] = std::min(lo.data[a], at.data[a]);
                    hi.data[a] = std::max(hi.data[a], at.data[a]);
                }
            return std::pair{lo, hi};
        };
        const auto [lo, hi] = box(game);
        const Vector3f size = hi - lo;
        const auto cells = [&](const std::vector<Vector3f>& points) {
            std::array<f32, 64> out{};
            for (const Vector3f& at : points) {
                std::size_t cell = 0;
                for (std::size_t a = 0; a < 3; ++a) {
                    const f32 t = size.data[a] > 1e-4f ? (at.data[a] - lo.data[a]) / size.data[a] : 0.0f;
                    cell = cell * 4 + static_cast<std::size_t>(std::clamp(t * 4.0f, 0.0f, 3.0f));
                }
                out[cell] += 1.0f / static_cast<f32>(points.size());
            }
            return out;
        };
        const std::array<f32, 64> want = cells(game), got = cells(mine);
        f32 apart = 0.0f;
        for (std::size_t c = 0; c < want.size(); ++c)
            apart += 0.5f * std::abs(want[c] - got[c]);
        const auto [mineLo, mineHi] = box(mine);
        INFO("parts " << parts.size() << " box " << lo.x << " " << lo.y << " " << lo.z << " .. " << hi.x << " " << hi.y
                      << " " << hi.z << "; mine " << mineLo.x << " " << mineLo.y << " " << mineLo.z << " .. "
                      << mineHi.x << " " << mineHi.y << " " << mineHi.z);
        CHECK(apart < 0.1f);
        ++compared;
    }
    if (chosen == nullptr)
        CHECK(compared > 0);
}

// The census gate (SC2_CORN_EXPORT_FIX_PLAN.md phase 0.3), run by hand:
//   WDX_SC2_CORN_CENSUS=<file.tsv> [WDX_SC2_CORN_CENSUS_GAME=heroes]
//   [WDX_SC2_CORN_CENSUS_STEP=29] [WDX_SC2_CORN_CENSUS_FROM=0]
//   sc2_corn_export_test "[.sc2corn-census]"
// Every STEPth `.m3` of the storage from the FROMth on through the crossing,
// its effects built and its sheets not written. Per game: what was refused and
// noted, and how often. Against an earlier file of that name no kind of refusal
// may have grown; this run's numbers go beside it as `<file.tsv>.new`.
TEST_CASE("SC2 CORN: census of what the crossing writes and refuses", "[.sc2corn-census]") {
    const char* path = std::getenv("WDX_SC2_CORN_CENSUS");
    if (path == nullptr)
        SKIP("WDX_SC2_CORN_CENSUS names no file");
    const char* game = std::getenv("WDX_SC2_CORN_CENSUS_GAME");
    const char* stepText = std::getenv("WDX_SC2_CORN_CENSUS_STEP");
    const std::size_t step = stepText != nullptr ? static_cast<std::size_t>(std::max(1, std::atoi(stepText))) : 29;
    const char* fromText = std::getenv("WDX_SC2_CORN_CENSUS_FROM");
    const std::size_t from = fromText != nullptr ? static_cast<std::size_t>(std::max(0, std::atoi(fromText))) : 0;
    const bool heroes = game != nullptr && std::string(game) == "heroes";

    io::FileContentProvider provider;
    provider.SetGame(ProductId::Sc2);
    const std::string root = provider.GamePath(ProductId::Sc2);
    if (root.empty())
        SKIP("no StarCraft II install");
    provider.SetInstallPath(root);
    REQUIRE(provider.HasCasc());
    // One provider lists both storages.
    std::vector<std::string> files;
    for (const std::string& file : provider.ListFiles("", true))
        if (file.size() > 3 && file.compare(file.size() - 3, 3, ".m3") == 0 &&
            (file.find("stormmod") != std::string::npos) == heroes)
            files.push_back(file);
    std::sort(files.begin(), files.end());

    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("sc2_corn_census_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::map<std::string, std::size_t> counts;
    // One kind of line a finding, whatever its names and numbers.
    const auto kindOf = [](const std::string& message) {
        std::string out;
        bool quoted = false;
        for (std::size_t i = 0; i < message.size(); ++i) {
            const char c = message[i];
            // A quote opens after a space; the one inside a word is not one.
            if (c == '\'' && (quoted || i == 0 || message[i - 1] == ' '))
                quoted = !quoted;
            else if (!quoted && !std::isdigit(static_cast<unsigned char>(c)))
                out += c == '\t' ? ' ' : c;
        }
        return out;
    };
    std::size_t different = 0;
    for (std::size_t f = from; f < files.size(); f += step) {
        const std::optional<std::vector<u8>> bytes = provider.ReadFile(files[f]);
        if (!bytes)
            continue;
        const std::shared_ptr<io::M3ModelAdapter> model =
            io::M3ModelAdapter::Load(ContentRef::FromPath(files[f]), *bytes);
        if (!model)
            continue;
        const std::vector<Sc2ParticleEmitterConfig> theirs = model->GetSc2ParticleConfigs();
        const std::vector<Sc2RibbonEmitterConfig> theirStrips = model->GetSc2RibbonConfigs();
        if (theirs.empty() && theirStrips.empty())
            continue;
        // As the `.mdx` export reads it: a Heroes shader graph has a standard form.
        io::WemExportOptions reading;
        reading.retargetHeroesToStarCraft2 = true;
        io::WemExportResult exported = io::ExportModelToWem(*model, &provider, reading);
        if (!exported.ok())
            continue;
        io::WemStagingOptions staging;
        staging.rescale =
            wem::RescaleFactorBetween(exported.document->defaultProfile, wem::ProfileId::Wc3Reforged);
        wem::Document staged;
        const io::WemStagingResult prepared =
            io::PrepareWemExport(*exported.document, wem::ProfileId::Wc3Reforged, staged, staging);
        if (!prepared.ok())
            continue;
        if (prepared.document != &staged)
            staged = *prepared.document;
        ++counts["models"];
        counts["particle systems"] += theirs.size();
        counts["ribbons"] += theirStrips.size();

        // The lengths the staging scales, on every file version there is.
        std::size_t p = 0, r = 0;
        for (const wem::Node& node : staged.models.at(0).nodes.nodes) {
            const auto near = [](f32 a, f32 b) {
                return a == b || std::abs(a - b) <= std::max(std::abs(b) * 1e-4f, 1e-6f);
            };
            bool same = true;
            if (const auto* e = std::get_if<wem::Sc2ParticleEmitterPayload>(&node.payload);
                e != nullptr && !e->isCopy() && p < theirs.size()) {
                const Sc2ParticleEmitterConfig mine = Sc2CornConfig(*e);
                const Sc2ParticleEmitterConfig& want = theirs[p++];
                same = mine.flags == want.flags && mine.additionalFlags == want.additionalFlags &&
                       mine.rotationFlags == want.rotationFlags && mine.instanceType == want.instanceType &&
                       mine.emitShape == want.emitShape && near(mine.killRadius, want.killRadius) &&
                       near(mine.noiseAmplitude, want.noiseAmplitude) && near(mine.gravity3.z, want.gravity3.z) &&
                       near(mine.drag, want.drag) && near(mine.tailLength, want.tailLength);
            } else if (const auto* b = std::get_if<wem::Sc2RibbonEmitterPayload>(&node.payload);
                       b != nullptr && r < theirStrips.size()) {
                const Sc2RibbonEmitterConfig mine = Sc2CornConfig(*b);
                const Sc2RibbonEmitterConfig& want = theirStrips[r++];
                same = mine.flags == want.flags && near(mine.noiseAmplitude, want.noiseAmplitude) &&
                       near(mine.gravity3.z, want.gravity3.z) && near(mine.innerRadius, want.innerRadius) &&
                       near(mine.maxLengthInit, want.maxLengthInit) && mine.splines.size() == want.splines.size();
                for (std::size_t k = 0; same && k < mine.splines.size(); ++k)
                    same = near(mine.splines[k].emissionVector.x, want.splines[k].emissionVector.x) &&
                           near(mine.splines[k].endOffset.z, want.splines[k].endOffset.z) &&
                           near(mine.splines[k].emissionVectorNormFactor, want.splines[k].emissionVectorNormFactor);
            }
            if (!same) {
                ++different;
                WARN("reads differently: " << files[f] << " '" << node.name << "'");
            }
        }

        CornBuildContext context;
        context.outputDir = dir;
        context.modelStem = "m";
        wem::Diagnostics diagnostics;
        CrossSc2EmittersToCorn(staged, *exported.document, context, &provider, diagnostics);
        for (const wem::Diagnostic& d : diagnostics.all())
            ++counts[(d.message.find("' is not written: ") != std::string::npos ? "refused: " : "note: ") +
                     kindOf(d.message)];
        for (const wem::Node& node : staged.models.at(0).nodes.nodes)
            counts["written"] += node.kind == wem::NodeKind::Wc3CornEmitter ? 1 : 0;
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    CHECK(different == 0);

    std::map<std::string, std::size_t> before;
    if (std::ifstream in(path); in) {
        for (std::string line; std::getline(in, line);)
            if (const std::size_t tab = line.find('\t'); tab != std::string::npos)
                before[line.substr(tab + 1)] = static_cast<std::size_t>(std::atoll(line.c_str()));
    }
    std::ofstream out(before.empty() ? std::string(path) : std::string(path) + ".new");
    for (const auto& [kind, count] : counts) {
        out << count << '\t' << kind << '\n';
        if (!before.empty() && kind.rfind("refused", 0) == 0) {
            INFO(kind);
            CHECK(count <= before[kind]);
        }
    }
    if (!before.empty())
        CHECK(counts["written"] >= before["written"]);
}

// G3 (SC2_CORN_EXPORT_DESIGN.md §13): a real model through a Reforged MDX
// export with PopcornFX particles on, end to end: its particle systems become
// CORN nodes naming effects built beside it, and each effect loads and runs.
// WDX_TEST_SC2_CORN_MODEL picks the model by its file name (SCV.m3 by
// default); WDX_TEST_SC2_CORN_KEEP keeps the folder. Skips without the install.
TEST_CASE("SC2 CORN: a model's particle systems become PopcornFX nodes", "[corn][sc2corn][casc]") {
    namespace mdx = whiteout::mdx;
    const char* chosen = std::getenv("WDX_TEST_SC2_CORN_MODEL");
    StorageExport e;
    if (const std::string skip = ExportFromStorage(chosen != nullptr ? chosen : "SCV.m3", e); !skip.empty())
        SKIP(skip);
    const auto& model = e.model;
    const mdx::Model& out = e.out;
    CHECK(!out.cornEmitters.empty());

    // Each CORN node sits where its `PAR_` does at the first frame, turned from
    // StarCraft II's frame to Warcraft III's and x100. Four of the SCV's hang on
    // stretched jet bones, whose split once put them 50 units off.
    ClipRef clip;
    clip.sequence = 0;
    PoseRequest pose = PoseRequest::OneClip(clip);
    pose.globalTimeMs = 0;
    pose.world = Matrix44f::identity();
    const FrameState native = model->Evaluate(pose);
    const io::MdxModelAdapter adapter(out);
    // An .m3 name is fixed-width: NULs (or blanks) pad it, which the export trims.
    const auto trimmed = [](std::string name) {
        while (!name.empty() && (name.back() == '\0' || std::isspace(static_cast<unsigned char>(name.back()))))
            name.pop_back();
        return name;
    };
    const std::string first = trimmed(model->GetSequences().front().name);
    for (std::size_t s = 0; s < out.sequences.size(); ++s)
        if (trimmed(out.sequences[s].name) == first) {
            clip.sequence = static_cast<i32>(s);
            clip.timeMs = static_cast<i32>(out.sequences[s].intervalStart);
        }
    REQUIRE(clip.timeMs != 0);
    PoseRequest exported = PoseRequest::OneClip(clip);
    exported.globalTimeMs = 0;
    exported.world = Matrix44f::identity();
    const FrameState wc3 = adapter.Evaluate(exported);
    // A refused system leaves no CORN node, and then the two lists do not pair.
    if (wc3.cornStates.size() == native.particleStates.size()) {
        using Catch::Matchers::WithinAbs;
        for (std::size_t k = 0; k < wc3.cornStates.size(); ++k) {
            const Matrix44f& a = native.particleStates[k].transform;
            const Matrix44f& b = wc3.cornStates[k].transform;
            INFO("particle system " << k);
            CHECK_THAT(b.data[3][0], WithinAbs(-100.0f * a.data[3][1], 0.5));
            CHECK_THAT(b.data[3][1], WithinAbs(100.0f * a.data[3][0], 0.5));
            CHECK_THAT(b.data[3][2], WithinAbs(100.0f * a.data[3][2], 0.5));
        }
    }
    // A lane keys every sequence: Reforged reads 1 from a KPPE keyed only in
    // others, so a sequence left to its rest would emit where the model is quiet.
    for (const mdx::CornEmitter& corn : out.cornEmitters) {
        const mdx::Track<f32>& rate = corn.emissionRateTracks;
        if (!rate.isUsed || rate.globalSequenceId != mdx::Track<f32>::kNoGlobalSequence)
            continue;
        for (const mdx::Sequence& sequence : out.sequences) {
            const bool keyed = std::any_of(rate.timestamps.begin(), rate.timestamps.end(), [&](u32 t) {
                return t >= sequence.intervalStart && t <= sequence.intervalEnd;
            });
            INFO(corn.node.name << " in " << sequence.name);
            CHECK(keyed);
        }
    }

    u32 ran = 0;
    for (const mdx::CornEmitter& corn : out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        INFO(corn.node.name << " -> " << file);
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(error);
        REQUIRE(effect);
        effect->SetAttribute("Game.Scale", {1.0f, 0.0f, 0.0f, 0.0f});
        effect->SetAttribute("Game.EmissionRateMultiplier", {corn.emissionRate, 0.0f, 0.0f, 0.0f});
        effect->Run(90, 1.0f / 60.0f);
        std::string issues;
        for (const std::string& issue : effect->Issues())
            issues += issue + "\n";
        INFO(issues);
        CHECK(effect->Issues().empty());
        ++ran;
    }
    CHECK(ran == out.cornEmitters.size());
}

// An effect model's materials, not its particles: a glow with no diffuse map
// starts from black in StarCraft II, where Reforged's empty slot is white; a
// displacement material warps what is behind it and is left out; and a layer's
// fade rides the geoset's colour. zealotdeath.m3 went out as white sheets and a
// rainbow ring around a dying zealot.
TEST_CASE("SC2 export: an effect model's glows, warps and fades", "[sc2corn][casc]") {
    StorageExport e;
    if (const std::string skip = ExportFromStorage("zealotdeath.m3", e); !skip.empty())
        SKIP(skip);
    for (const auto& texture : e.out.textures) {
        INFO(texture.fileName);
        CHECK(texture.fileName.find("white.dds") == std::string::npos);
    }
    bool fades = false;
    for (const auto& animation : e.out.geosetAnimations)
        fades = fades || animation.colorTracks.isUsed;
    CHECK(fades);
    std::string left;
    for (const auto& d : e.report.diagnostics.all())
        if (d.message.find("displacement") != std::string::npos)
            left = d.message;
    CHECK(!left.empty());
}

// The cinematic and story-mode models: their skin is a `CMP_` stack of whole
// materials, which a Reforged material has no room for, so each is drawn as
// passes of one surface over the other. Every such region once went out in one
// blank white material.
namespace {

/// The file name @p layer wears in @p slot, folder and case dropped.
std::string TextureOf(const whiteout::mdx::Model& out, const whiteout::mdx::Layer& layer,
                      whiteout::mdx::Layer::SlotType slot) {
    for (const auto& sub : layer.subTextures) {
        if (sub.slot != slot || sub.textureId >= out.textures.size())
            continue;
        std::string name = out.textures[sub.textureId].fileName;
        name = name.substr(name.find_last_of("\\/") + 1);
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name;
    }
    return {};
}

/// What holds for every geoset of a story model: a surface to show, a UV set
/// the file has, and no lens flare standing as a card. An additive glow may be
/// painted from a flare's map: the eyes of the Protoss are.
void CheckStorySurfaces(const whiteout::mdx::Model& out) {
    using Slot = whiteout::mdx::Layer::SlotType;
    REQUIRE(!out.geosets.empty());
    for (std::size_t g = 0; g < out.geosets.size(); ++g) {
        const auto& geoset = out.geosets[g];
        REQUIRE(geoset.materialId < out.materials.size());
        for (const auto& layer : out.materials[geoset.materialId].layers) {
            const std::string diffuse = TextureOf(out, layer, Slot::DiffuseMap);
            const std::string glow = TextureOf(out, layer, Slot::EmissiveMap);
            INFO("geoset " << g << " " << geoset.lodName << " material " << geoset.materialId
                           << ": " << diffuse << " + " << glow);
            CHECK_FALSE((diffuse == "white.dds" && glow == "black32.dds"));
            const bool glows = layer.filterMode == whiteout::mdx::Layer::FilterMode::Additive ||
                               layer.filterMode == whiteout::mdx::Layer::FilterMode::AddAlpha;
            CHECK((glows || diffuse.find("lensflare") == std::string::npos));
            CHECK(layer.coordId < geoset.textureCoordinateSets.size());
            // StarCraft II's per-layer alpha factor and flipbook frame are no
            // track of a Reforged layer's: one faded the whole surface, the
            // other named textures by the frame's number.
            CHECK_FALSE(layer.alphaTracks.isUsed);
            CHECK_FALSE(layer.textureIdTracks.isUsed);
            for (const auto& sub : layer.subTextures)
                CHECK_FALSE(sub.tracks.isUsed);
        }
    }
}

} // namespace

TEST_CASE("SC2 export: a story model's composite materials", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx1_kerriganinfestedt1.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    // A skin and its glow are two passes: the same region, two geosets.
    bool passes = false;
    for (std::size_t a = 0; a < e.out.geosets.size() && !passes; ++a)
        for (std::size_t b = a + 1; b < e.out.geosets.size() && !passes; ++b)
            passes = e.out.geosets[a].vertexPositions.size() ==
                         e.out.geosets[b].vertexPositions.size() &&
                     e.out.geosets[a].faces == e.out.geosets[b].faces &&
                     e.out.geosets[a].materialId != e.out.geosets[b].materialId;
    CHECK(passes);
    std::vector<std::string> skins;
    for (const auto& geoset : e.out.geosets)
        for (const auto& layer : e.out.materials[geoset.materialId].layers)
            skins.push_back(TextureOf(e.out, layer, Slot::DiffuseMap));
    std::sort(skins.begin(), skins.end());
    skins.erase(std::unique(skins.begin(), skins.end()), skins.end());
    CHECK(skins.size() >= 4);
}

// The marine's armour decals lie on its third UV set, where an .mdx holds two;
// Alarak's eyes carry lens flares.
TEST_CASE("SC2 export: a story model's decals and lens flares", "[sc2corn][casc]") {
    for (const char* leaf : {"sm_raynormarine.m3", "smx2_alarak.m3"}) {
        INFO(leaf);
        StorageExport e;
        if (const std::string skip = ExportFromStorage(leaf, e); !skip.empty())
            SKIP(skip);
        CheckStorySurfaces(e.out);
    }
}

// The hologram is drawn by fresnels on its masks, there at the silhouette and
// near nothing facing the camera: a layer of little alpha with a rim that
// raises it.
TEST_CASE("SC2 export: a hologram's opacity goes by the angle", "[sc2corn][casc]") {
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx2_rohanna_hologram.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 sheer = 0;
    for (const auto& geoset : e.out.geosets)
        for (const auto& layer : e.out.materials[geoset.materialId].layers)
            sheer +=
                layer.alpha > 0.0f && layer.alpha < 0.5f && layer.fresnelOpacity > 0.1f ? 1 : 0;
    CHECK(sheer >= 3);
}

// The Adjutant's eyes blink over a sheet of eight frames, which steps by its
// texture animation, an eighth of the sheet at a time.
TEST_CASE("SC2 export: a story model's flipbook", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("sm_adjutant.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 eyes = 0;
    for (const auto& material : e.out.materials)
        for (const auto& layer : material.layers) {
            if (TextureOf(e.out, layer, Slot::DiffuseMap).find("adjutant_eyes") ==
                std::string::npos)
                continue;
            ++eyes;
            REQUIRE(layer.textureAnimationId < e.out.textureAnimations.size());
            const auto& animation = e.out.textureAnimations[layer.textureAnimationId];
            REQUIRE_FALSE(animation.scalingTracks.keys_data.empty());
            const auto& cell = animation.scalingTracks.keys_data.front();
            CHECK_THAT(cell.x * cell.y, WithinAbs(1.0 / 8.0, 1e-4));
            CHECK(animation.translationTracks.interpolationType ==
                  whiteout::mdx::InterpolationType::None);
            CHECK(animation.translationTracks.keys_data.size() >= 6);
        }
    CHECK(eyes == 1);
}

// Ouros' glow lies on its own UV set over a tile repeated five times, which
// crosses as its colour. The layer is the glow's: neither the tile's repeat nor
// its stillness is left on it.
TEST_CASE("SC2 export: a glow leads the layer its paint gave way to", "[sc2corn][casc]") {
    using Slot = whiteout::mdx::Layer::SlotType;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("smx2_ouros.m3", e); !skip.empty())
        SKIP(skip);
    CheckStorySurfaces(e.out);
    u32 glows = 0;
    for (const auto& material : e.out.materials)
        for (const auto& layer : material.layers) {
            if (TextureOf(e.out, layer, Slot::DiffuseMap).find("glowmask") == std::string::npos)
                continue;
            ++glows;
            REQUIRE(layer.textureAnimationId < e.out.textureAnimations.size());
            const auto& animation = e.out.textureAnimations[layer.textureAnimationId];
            CHECK_FALSE(animation.translationTracks.keys_data.empty());
            for (const auto& scale : animation.scalingTracks.keys_data)
                CHECK_THAT(scale.x, WithinAbs(1.0, 1e-4));
        }
    CHECK(glows >= 1);
}

// --- ribbons (SC2_RIBBON_CORN_EXPORT_DESIGN.md §13, G1) ------------------------

namespace {

using RR = wem::Sc2RibbonProperty;
using RAF = ::whiteout::m3::RibbonAdditionalFlag;
namespace rib = ::whiteout::flakes::renderer::ribbon;

u32 RSub(RR r) {
    return wem::EmitterPropertySub(static_cast<u32>(r));
}

/// A world-space trail on the first technique: 20 segments over a second's
/// life, launched along +X at rest, a unit wide.
struct MadeRibbon {
    renderer::effects::Sc2RibbonEmitterConfig config;
    Sc2CornLanePlan lanes;

    MadeRibbon() {
        config.additionalFlags = static_cast<u32>(RAF::WorldSpace);
        config.divisions = 20.0f;
        Set(RR::Active, {2.0f});
        Set(RR::Lifetime, {1.0f});
        Set(RR::InitialYaw, {90.0f});
        Set(RR::SizeAnimation, {1.0f, 1.0f, 1.0f});
        Set(RR::ColorStart, {1.0f, 1.0f, 1.0f, 1.0f});
        Set(RR::ColorMid, {1.0f, 1.0f, 1.0f, 1.0f});
        Set(RR::ColorEnd, {1.0f, 1.0f, 1.0f, 0.0f});
    }

    void Set(RR r, std::vector<f32> value) {
        Sc2CornRead read;
        read.components = static_cast<u32>(value.size());
        for (std::size_t c = 0; c < value.size(); ++c)
            read.value[c] = value[c];
        lanes.reads[RSub(r)] = read;
    }

    /// A spline from the emitter up along +Z to two units out along +X, its
    /// end bone the emitter's own.
    void MakeSpline() {
        config.additionalFlags = 0;
        config.cullMethod = 1; // a length-mode spline never dies
        renderer::effects::Sc2SplineRibbonConfig s;
        s.emissionVector = {0.0f, 0.0f, 1.0f};
        s.endTangent = {1.0f, 0.0f, 1.0f};
        s.endOffset = {2.0f, 0.0f, 0.0f};
        config.splines = {s};
        lanes.reads.erase(RSub(RR::Lifetime));
        lanes.reads.erase(RSub(RR::InitialYaw));
        Set(RR::SplineVelocityBaseFactor, {1.0f});
        Set(RR::SplineVelocityEndFactor, {1.0f});
    }

    Sc2RibbonCorn Ribbon() const {
        Sc2RibbonCorn e;
        e.desc = std::make_shared<rib::RibbonDesc>(rib::DescFromSc2Config(config));
        e.lanes = lanes;
        e.sheet.look.vertexColour = true;
        e.sheet.look.vertexAlpha = true;
        e.sheet.look.transparentType = "AlphaBlend";
        return e;
    }
};

std::unique_ptr<Effect> BuildRibbon(const Sc2RibbonCorn& ribbon, const std::string& name,
                                    const Broken& broken = {}) {
    const Sc2CornBundleText text = WriteSc2RibbonBundle(ribbon);
    std::vector<BundleFile> files;
    for (const CfxLibraryFile& lib : Sc2CfxLibrary())
        files.emplace_back("cfxlib/" + std::string(lib.path), std::string(lib.text));
    std::string code;
    for (const auto& [file, body] : text.files) {
        files.emplace_back(name + ".cfxb/" + file, body);
        if (file != "code.cfx")
            continue;
        code = body;
        RequireEventsFit(body);
        if (broken.first.empty())
            continue;
        const std::size_t at = body.find(broken.first);
        INFO(body);
        REQUIRE(at != std::string::npos);
        files.back().second.replace(at, broken.first.size(), broken.second);
    }
    const Built built = BuildBundle(files, name + ".cfxb");
    INFO(built.log);
    INFO(code);
    REQUIRE(built.ok);
    std::string error;
    auto loaded = Effect::Load(built.pkb, error);
    INFO(error);
    REQUIRE(loaded);
    return loaded;
}

// Graph order: Root, Emitter, Node.
constexpr std::size_t kNode = 2;

void RequireRibbonClean(const Effect& effect) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == 3);
}

/// The node layer's live particles as the game strings them: one parent's,
/// newest first (`CRibbon_ThreadSort_Policy::FillSource`).
std::vector<std::size_t> NewestFirst(const Effect& effect) {
    const auto ids = effect.Ids(kNode);
    std::vector<std::size_t> order(ids.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return ids[a].first > ids[b].first; });
    return order;
}

Vector3f Bezier(const Vector3f (&c)[4], f32 t) {
    const f32 u = 1.0f - t;
    const f32 w0 = u * u * u, w1 = 3.0f * t * u * u, w2 = 3.0f * t * t * u, w3 = t * t * t;
    return {c[0].x * w0 + c[1].x * w1 + c[2].x * w2 + c[3].x * w3,
            c[0].y * w0 + c[1].y * w1 + c[2].y * w2 + c[3].y * w3,
            c[0].z * w0 + c[1].z * w1 + c[2].z * w2 + c[3].z * w3};
}

} // namespace

// What of a material moves multiplies what is drawn: the colour and the alpha
// after the particle's own, and the added sheet's by its own curve (§7.7).
TEST_CASE("SC2 CORN: a material's gains multiply the particle", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const auto reading = [](Sc2CornEmitter& e, u32 n, f32 value) {
        const u32 property = Sc2CornMadeProperty(kSc2GainMade + n);
        Sc2CornRead read;
        read.value[0] = value;
        e.lanes.reads[property] = read;
        return property;
    };
    const Made made;
    auto plain = Build(made.Emitter(), "gain_none");
    plain->Run(30, 1.0f / 60.0f);
    const auto own = plain->Field(kPart, "Color");

    Sc2CornEmitter e = made.Emitter();
    e.sheet.lit = true;
    e.generatedFolder = "fx";
    e.texturePath = "base.dds";
    e.normalPath = "base_n.dds";
    e.addTexturePath = "glow.dds";
    e.add = e.sheet;
    e.add->lit = false;
    e.add->gain = 3.0f;
    e.add->transparentType = {};
    e.gains.colour = {reading(e, 0, 0.5f)};
    e.gains.add = {reading(e, 1, 0.2f)};
    e.gains.alpha = {reading(e, 2, 0.25f), reading(e, 3, 0.5f)};
    auto effect = Build(e, "gain");
    effect->Run(30, 1.0f / 60.0f);
    RequireClean(*effect);
    const auto colour = effect->Field(kPart, "Color");
    const auto added = effect->Field(kPart, "w_color2");
    REQUIRE(!colour.empty());
    REQUIRE(colour.size() == own.size());
    REQUIRE(added.size() == own.size());
    const auto times = [](f32 gain) { return Shown({kPaint[0] * gain, kPaint[1] * gain, kPaint[2] * gain}); };
    for (std::size_t i = 0; i < own.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK_THAT(colour[i][k], WithinAbs(times(0.5f)[k], kShown));
            CHECK_THAT(added[i][k], WithinAbs(times(0.6f)[k], kShown));
        }
        CHECK_THAT(colour[i][3], WithinAbs(own[i][3] * 0.125f, 1e-5));
        CHECK_THAT(added[i][3], WithinAbs(own[i][3] * 0.125f, 1e-5));
    }
    const auto renderers = effect->Renderers(kPart);
    REQUIRE(renderers.size() == 2);
    CHECK(renderers[0].lit);
    CHECK_FALSE(renderers[1].lit);
    CHECK(renderers[1].drawOrder == renderers[0].drawOrder + 1);
    for (const auto& [file, body] : WriteSc2CornBundle(e).files)
        if (file == "renderers.cfx")
            CHECK(body.find("Lit.NormalMap = \"base_n.dds\";") != std::string::npos);

    // Added light takes its fade ahead of the curve, and draws at full alpha.
    e.add->alphaInColour = true;
    auto glow = Build(e, "gain_added");
    glow->Run(30, 1.0f / 60.0f);
    RequireClean(*glow);
    const auto whole = glow->Field(kPart, "w_color2");
    REQUIRE(whole.size() == own.size());
    for (std::size_t i = 0; i < own.size(); ++i) {
        CHECK(whole[i][3] == 1.0f);
        for (std::size_t k = 0; k < 3; ++k)
            CHECK_THAT(whole[i][k], WithinAbs(times(0.6f * own[i][3] * 0.125f)[k], kShown));
    }

    // A strip's the same.
    const MadeRibbon strip;
    auto bare = BuildRibbon(strip.Ribbon(), "strip_none");
    bare->Run(30, 1.0f / 60.0f);
    Sc2RibbonCorn ribbon = strip.Ribbon();
    ribbon.gains.colour = {Sc2CornMadeProperty(kSc2GainMade)};
    ribbon.gains.alpha = {Sc2CornMadeProperty(kSc2GainMade + 1)};
    ribbon.lanes.reads[ribbon.gains.colour[0]].value[0] = 0.5f;
    ribbon.lanes.reads[ribbon.gains.alpha[0]].value[0] = 0.25f;
    auto moved = BuildRibbon(ribbon, "strip");
    moved->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*moved);
    const auto was = bare->Field(kNode, "Color");
    const auto is = moved->Field(kNode, "Color");
    REQUIRE(!was.empty());
    REQUIRE(is.size() == was.size());
    for (std::size_t i = 0; i < was.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK_THAT(was[i][k], WithinAbs(Shown({1.0f, 1.0f, 1.0f})[k], kShown));
            CHECK_THAT(is[i][k], WithinAbs(Shown({0.5f, 0.5f, 0.5f})[k], kShown));
        }
        CHECK_THAT(is[i][3], WithinAbs(was[i][3] * 0.25f, 1e-5));
    }
}

// Blend 7 fades its colour by the particle's alpha, never by the masks', and a
// sheet of masks past 1 is read back through the alpha map of its gain.
TEST_CASE("SC2 CORN: a premultiplied fade and an alpha map", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    Sc2CornEmitter e = made.Emitter();
    e.sheet.blend = 7;
    e.sheet.premultiplied = true;
    e.sheet.transparentType = "PremultipliedAlpha";
    e.gains.alpha = {Sc2CornMadeProperty(kSc2GainMade)};
    e.lanes.reads[e.gains.alpha[0]].value[0] = 0.5f;
    auto effect = Build(e, "premultiplied");
    effect->Run(50, 1.0f / 60.0f);
    RequireClean(*effect);
    const auto colour = effect->Field(kPart, "Color");
    REQUIRE(!colour.empty());
    f32 least = 1.0f;
    const auto whole = Shown(kPaint);
    for (const auto& c : colour) {
        // Times the alpha, which the mask then halves.
        for (std::size_t k = 0; k < 3; ++k)
            CHECK_THAT(c[k], WithinAbs(whole[k] * 2.0f * c[3], kShown));
        least = std::min(least, 2.0f * c[3]);
    }
    CHECK(least < 0.9f);

    e = made.Emitter();
    e.generatedFolder = "fx";
    e.texturePath = "base.dds";
    e.sheet.alphaSteps = 2;
    e.sheet.alphaTest = 128.0f / 255.0f;
    const Sc2CornBundleText text = WriteSc2CornBundle(e);
    CHECK(std::find(text.generated.begin(), text.generated.end(), Sc2AlphaLutFor(2, true)) != text.generated.end());
    for (const auto& [file, body] : text.files)
        if (file == "renderers.cfx")
            CHECK(body.find("AlphaRemap.AlphaMap = \"fx/sc2_alpha_test_x4.dds\";") != std::string::npos);
    auto mapped = Build(e, "mapped");
    mapped->Run(10, 1.0f / 60.0f);
    RequireClean(*mapped);
    const auto cursor = mapped->Field(kPart, "w_cursor");
    REQUIRE(!cursor.empty());
    // Row 128 of the map's 256.
    CHECK_THAT(cursor[0][0], WithinAbs(128.5 / 256.0, 1e-5));
}

// What multiplies the scene sends how much of it it leaves, `Mod` whatever the
// particle's alpha is and blend 6 faded by it, under black.
TEST_CASE("SC2 CORN: a particle that multiplies the scene", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    for (const u8 blend : {u8{4}, u8{5}, u8{6}}) {
        INFO("blend " << static_cast<int>(blend));
        Sc2CornEmitter e = made.Emitter();
        e.sheet.blend = blend;
        e.sheet.gain = 1.5f;
        e.texturePath = "dark.dds";
        CHECK(Sc2CornRefusal(e).find("multiplies the scene") != std::string::npos);
        e.generatedFolder = "fx";
        CHECK(Sc2CornRefusal(e).empty());
        const Sc2CornBundleText text = WriteSc2CornBundle(e);
        const std::string map = blend == 5 ? "fx/sc2_multiply_x2.dds" : "fx/sc2_multiply.dds";
        for (const auto& [file, body] : text.files)
            if (file == "renderers.cfx")
                CHECK(body.find("AlphaRemap.AlphaMap = \"" + map + "\";") != std::string::npos);
        auto effect = Build(e, "multiply");
        effect->Run(50, 1.0f / 60.0f);
        RequireClean(*effect);
        const auto colour = effect->Field(kPart, "Color");
        const std::vector<f32> life = effect->LifeRatios(kPart);
        REQUIRE(!colour.empty());
        REQUIRE(life.size() == colour.size());
        const f32 leaves = 1.5f * (0.3f * kPaint[0] + 0.59f * kPaint[1] + 0.11f * kPaint[2]);
        for (std::size_t i = 0; i < colour.size(); ++i) {
            CHECK((colour[i][0] == 0.0f && colour[i][1] == 0.0f && colour[i][2] == 0.0f));
            const f32 alpha = life[i] < 0.5f ? 1.0f : 2.0f * (1.0f - life[i]);
            CHECK_THAT(colour[i][3], WithinAbs(leaves * (blend == 6 ? alpha : 1.0f), 0.02));
        }
    }
}

// A composite's sections are renderers of the one particle, each over the last
// in its own sheet, its own gain and at its own weight.
TEST_CASE("SC2 CORN: a composite's sections are drawn in turn", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    Sc2CornEmitter e = made.Emitter();
    e.texturePath = "first.dds";
    e.drawOrder = 6;
    Sc2CornLook& second = e.over.emplace_back();
    second.sheet = e.sheet;
    second.sheet.gain = 2.0f;
    second.texturePath = "second.dds";
    second.gains.fade = {Sc2CornMadeProperty(kSc2GainMade)};
    second.gains.fadeScale = 0.5f;
    e.lanes.reads[second.gains.fade[0]].value[0] = 0.5f;
    second.add = e.sheet;
    second.add->transparentType = {};
    second.addTexturePath = "glow.dds";
    Sc2CornLook& third = e.over.emplace_back();
    third.sheet = e.sheet;
    third.sheet.vertexColour = false;
    third.sheet.vertexAlpha = false;
    third.sheet.columns = 2;
    third.sheet.variants = 2;
    third.texturePath = "third.dds";
    auto effect = Build(e, "composite");
    effect->Run(50, 1.0f / 60.0f);
    RequireClean(*effect);
    const auto renderers = effect->Renderers(kPart);
    REQUIRE(renderers.size() == 4);
    const std::pair<const char*, i32> want[4] = {
        {"first.dds", 6}, {"second.dds", 8}, {"glow.dds", 9}, {"third.dds", 10}};
    for (std::size_t r = 0; r < 4; ++r) {
        CHECK(renderers[r].diffuse == want[r].first);
        CHECK(renderers[r].drawOrder == want[r].second);
    }
    const auto a = effect->Field(kPart, "Color");
    const auto b = effect->Field(kPart, "w_color0l1");
    const auto c = effect->Field(kPart, "w_color0l2");
    const auto cell = effect->Field(kPart, "w_celll2");
    REQUIRE(!a.empty());
    REQUIRE(b.size() == a.size());
    REQUIRE(c.size() == a.size());
    REQUIRE(cell.size() == a.size());
    const auto once = Shown(kPaint);
    const auto twice = Shown({2.0f * kPaint[0], 2.0f * kPaint[1], 2.0f * kPaint[2]});
    const auto white = Shown({1.0f, 1.0f, 1.0f});
    std::set<f32> cells;
    for (std::size_t i = 0; i < a.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            CHECK_THAT(a[i][k], WithinAbs(once[k], kShown));
            CHECK_THAT(b[i][k], WithinAbs(twice[k], kShown));
            CHECK_THAT(c[i][k], WithinAbs(white[k], kShown));
        }
        CHECK_THAT(b[i][3], WithinAbs(0.25f * a[i][3], 1e-5));
        CHECK(c[i][3] == 1.0f);
        cells.insert(cell[i][0]);
    }
    CHECK(cells == std::set<f32>{0.0f, 1.0f});
}

// What bends the scene is a renderer with a distortion map and no colour, whose
// colour is how far; a shape stands as the screen does, whatever its quad.
TEST_CASE("SC2 CORN: a distortion's renderer", "[corn][sc2corn][distortion]") {
    using Catch::Matchers::WithinAbs;
    using Type = psc2::InstanceType;
    for (const Type type : {Type::Billboard, Type::TerrainOriented, Type::FaceWorldDir, Type::Tail})
        for (const bool upright : {false, true}) {
            INFO("type " << static_cast<u32>(type) << " upright " << upright);
            Made made;
            made.config.instanceType = static_cast<u8>(type);
            made.config.instanceAngle = {0.0f, 1.0f, 1.0f};
            made.config.tailLength = 1.0f;
            made.Set(P::RotationAnimation, {0.75f, 0.75f, 0.75f});
            Sc2CornEmitter e = made.Emitter();
            e.sheet.vertexColour = false;
            e.sheet.vertexAlpha = false;
            e.sheet.distorts = true;
            e.sheet.upright = upright;
            e.sheet.alphaInColour = true;
            e.sheet.gain = 1.25f;
            e.texturePath = "bend.dds";
            e.gains.fade = {Sc2CornMadeProperty(kSc2GainMade)};
            e.lanes.reads[e.gains.fade[0]].value[0] = 0.5f;
            auto effect = Build(e, "bends");
            const Vector3f eye{3.0f, -8.0f, 5.0f};
            effect->LookAt({eye.x, eye.y, eye.z}, {0.0f, 0.0f, 0.0f});
            effect->Run(50, 1.0f / 60.0f);
            RequireClean(*effect);
            const auto renderers = effect->Renderers(kPart);
            REQUIRE(renderers.size() == 1);
            CHECK(renderers[0].diffuse.empty());
            CHECK(renderers[0].distortion == "bend.dds");
            CHECK(renderers[0].opaque);
            const auto colour = effect->Field(kPart, "Color");
            REQUIRE(!colour.empty());
            for (const auto& c : colour) {
                CHECK_THAT(c[0], WithinAbs(0.625, 1e-5));
                CHECK_THAT(c[1], WithinAbs(0.625, 1e-5));
                CHECK(c[3] == 1.0f);
            }
            if (type == Type::Billboard) {
                for (const auto& turn : effect->Field(kPart, "Rotation"))
                    CHECK_THAT(turn[0], WithinAbs(upright ? 0.0 : 0.75, 1e-3));
                continue;
            }
            if (type == Type::Tail || !upright)
                continue;
            // The way up the screen, off the camera itself, in the quad's plane.
            const Vector3f back = eye.normalized();
            const Vector3f up = (Vector3f{0.0f, 0.0f, 1.0f} - back * back.z).normalized();
            const auto along = effect->Field(kPart, "w_ax0");
            const auto normal = effect->Field(kPart, "w_ax1");
            REQUIRE(!along.empty());
            REQUIRE(normal.size() == along.size());
            for (std::size_t i = 0; i < along.size(); ++i) {
                const Vector3f n{normal[i][0], normal[i][1], normal[i][2]};
                const Vector3f want = (up - n * up.dot(n)).normalized();
                for (int k = 0; k < 3; ++k)
                    CHECK_THAT(along[i][k], WithinAbs((&want.x)[k], 2e-3));
            }
        }
}

// A moving texture's cell is the phase its curve stands at, less the laps
// behind it, in the particle's own variant.
TEST_CASE("SC2 CORN: a moving texture's cell", "[corn][sc2corn]") {
    using Catch::Matchers::WithinAbs;
    const Made made;
    for (const f32 at : {30.25f, -5.5f}) {
        Sc2CornEmitter e = made.Emitter();
        e.texturePath = "sheet.dds";
        e.sheet.variants = 2;
        e.sheet.phases = 25;
        e.sheet.lap = 24;
        e.sheet.columns = 8;
        e.sheet.rows = 7;
        e.gains.phase = {Sc2CornMadeProperty(kSc2GainMade)};
        e.lanes.reads[e.gains.phase[0]].value[0] = at;
        auto effect = Build(e, "moving");
        effect->Run(50, 1.0f / 60.0f);
        RequireClean(*effect);
        const auto cell = effect->Field(kPart, "w_cell");
        REQUIRE(!cell.empty());
        const f32 phase = at > 0.0f ? 6.25f : 18.5f;
        std::set<bool> variants;
        for (const auto& c : cell) {
            const bool second = c[0] >= 25.0f;
            variants.insert(second);
            CHECK_THAT(c[0], WithinAbs(phase + (second ? 25.0f : 0.0f), 1e-3));
        }
        CHECK(variants.size() == 2);
    }
}

TEST_CASE("SC2 ribbon: a trail is one strip, its head at the emitter", "[corn][sc2corn][ribbon]") {
    const MadeRibbon made;
    auto effect = BuildRibbon(made.Ribbon(), "trail");
    for (u32 f = 0; f < 120; ++f) {
        effect->SetEmitterPosition(0.0f, static_cast<f32>(f) / 60.0f, 0.0f);
        effect->Tick(1.0f / 60.0f);
    }
    RequireRibbonClean(*effect);
    const auto ids = effect->Ids(kNode);
    // Twenty segments a second over a second's life, and the head.
    CHECK(ids.size() >= 19);
    CHECK(ids.size() <= 23);
    for (const auto& [self, parent] : ids)
        CHECK(parent == ids.front().second);
    const auto position = effect->Field(kNode, "Position");
    const auto half = effect->Field(kNode, "w_half");
    REQUIRE(position.size() == ids.size());
    const std::vector<std::size_t> order = NewestFirst(*effect);
    using Catch::Matchers::WithinAbs;
    CHECK_THAT(position[order.front()][1], WithinAbs(119.0f / 60.0f, 1e-3));
    for (std::size_t k = 1; k < order.size(); ++k) {
        INFO("node " << k << " back");
        CHECK(position[order[k]][1] <= position[order[k - 1]][1] + 1e-4f);
        CHECK(half[order[k]][0] > 0.0f);
    }
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 1);
    CHECK(renderers[0].ribbon);
    // A billboard on the launch's tangent faces the camera across it.
    CHECK(renderers[0].billboardingMode == 2);
}

TEST_CASE("SC2 ribbon: a length-mode trail is cut at its length", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.config.cullMethod = 1;
    made.config.divisions = 10.0f;
    made.lanes.reads.erase(RSub(RR::Lifetime));
    made.Set(RR::MaxLength, {1.0f});
    auto effect = BuildRibbon(made.Ribbon(), "length");
    for (u32 f = 0; f < 120; ++f) {
        effect->SetEmitterPosition(0.0f, 2.0f * static_cast<f32>(f) / 60.0f, 0.0f);
        effect->Tick(1.0f / 60.0f);
    }
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const std::vector<std::size_t> order = NewestFirst(*effect);
    REQUIRE(order.size() >= 3);
    // A segment every tenth of a second at two units a second: the tail is
    // within one segment short of the length.
    const f32 reach = position[order.front()][1] - position[order.back()][1];
    CHECK(reach <= 1.0f + 1e-3f);
    CHECK(reach >= 0.6f);
}

// The zealot's strands and the high templar's cape: a length-mode trail that
// stands still, its segments launched and falling, hangs its length below the
// emitter, its end held at the cut frame after frame (a segment that went
// whole would pull it a segment short).
TEST_CASE("SC2 ribbon: a still length-mode trail hangs its length", "[corn][sc2corn][ribbon]") {
    for (const bool legacy : {true, false}) {
        INFO((legacy ? "technique 4" : "the closed form"));
        MadeRibbon made;
        made.config.cullMethod = 1;
        made.config.divisions = 10.0f;
        made.config.gravity3 = {0.0f, 0.0f, -4.0f};
        if (legacy)
            made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim);
        made.lanes.reads.erase(RSub(RR::Lifetime));
        made.Set(RR::MaxLength, {1.0f});
        made.Set(RR::InitialSpeed, {0.5f});
        auto effect = BuildRibbon(made.Ribbon(), legacy ? "hang4" : "hang2");
        effect->Run(180, 1.0f / 60.0f);
        f32 shortest = 2.0f;
        f32 longest = 0.0f;
        for (int frame = 0; frame < 60; ++frame) {
            effect->Run(1, 1.0f / 60.0f);
            RequireRibbonClean(*effect);
            const auto position = effect->Field(kNode, "Position");
            const std::vector<std::size_t> order = NewestFirst(*effect);
            REQUIRE(order.size() >= 3);
            f32 arc = 0.0f;
            for (std::size_t k = 1; k < order.size(); ++k) {
                const auto& a = position[order[k - 1]];
                const auto& b = position[order[k]];
                arc += std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) +
                                 (a[2] - b[2]) * (a[2] - b[2]));
            }
            shortest = std::min(shortest, arc);
            longest = std::max(longest, arc);
            CHECK(position[order.back()][2] < position[order.front()][2] - 0.5f);
        }
        CHECK(longest <= 1.0f + 1e-3f);
        CHECK(shortest >= 0.95f);
    }
}

// A length-mode trail beside the viewer's own: as many segments live between
// the head and the cut, and each reads its texture and its keys as far along.
// A node sees neither its neighbours nor the cut, so both are its estimates.
TEST_CASE("SC2 ribbon: a length-mode trail is as long as StarCraft II's", "[corn][sc2corn][ribbon]") {
    struct Way {
        const char* name;
        f32 swing;  ///< Degrees of its yaw wave, three a second.
        f32 speed;  ///< Its launch.
        f32 back;   ///< The emitter's, against the launch,
        f32 across; ///< and across it,
        f32 stops;  ///< until then.
        bool legacy;
    };
    constexpr Way kWays[] = {
        {"straight", 0.0f, 2.0f, 0.0f, 0.0f, 9.0f, false},     {"swinging", 22.0f, 3.0f, 0.0f, 0.0f, 9.0f, false},
        {"swinging, stepped", 22.0f, 3.0f, 0.0f, 0.0f, 9.0f, true}, {"swinging far", 45.0f, 3.0f, 0.0f, 0.0f, 9.0f, false},
        {"moving", 0.0f, 0.0f, 3.0f, 0.0f, 9.0f, false},       {"moving and swinging", 22.0f, 2.0f, 3.0f, 0.0f, 9.0f, false},
        {"moving across", 22.0f, 2.0f, 0.0f, 2.0f, 9.0f, false}, {"stopping", 0.0f, 0.0f, 3.0f, 0.0f, 2.5f, false},
    };
    constexpr f32 kDt = 1.0f / 60.0f;
    // How many live here for each there, and how far off V is on average.
    const auto beside = [&](const Way& w, const Broken& broken) {
        MadeRibbon made;
        made.config.cullMethod = 1;
        made.config.divisions = 45.0f;
        made.config.waveTypes[rib::WaveChannel::Yaw] = w.swing != 0.0f ? 1 : 0;
        if (w.legacy)
            made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim);
        made.lanes.reads.erase(RSub(RR::Lifetime));
        made.Set(RR::MaxLength, {1.5f});
        made.Set(RR::InitialSpeed, {w.speed});
        made.Set(RR::YawAmplitude, {w.swing});
        made.Set(RR::YawFrequency, {18.85f});
        const Sc2RibbonCorn ribbon = made.Ribbon();
        rib::RibbonEmitter theirs(*ribbon.desc);
        auto ours = BuildRibbon(ribbon, "beside", broken);
        f32 mine = 0.0f, want = 0.0f, off = 0.0f, seen = 0.0f;
        for (u32 f = 1; f <= 210; ++f) {
            const f32 t = std::min(static_cast<f32>(f) * kDt, w.stops);
            const Vector3f at{-w.back * t, w.across * t, 0.0f};
            rib::RibbonState state;
            state.transform.data[3][0] = at.x;
            state.transform.data[3][1] = at.y;
            state.sc2.speed = w.speed;
            state.sc2.yawDeg = 90.0f;
            state.sc2.maxLength = 1.5f;
            state.sc2.waveAmp[rib::WaveChannel::Yaw] = w.swing;
            state.sc2.waveFreq[rib::WaveChannel::Yaw] = 18.85f;
            theirs.SetState(state);
            theirs.Update(kDt);
            ours->SetEmitterPosition(at.x, at.y, at.z);
            ours->Tick(kDt);
            if (f < 90 || f % 5 != 0)
                continue;
            std::vector<rib::Sc2Node> nodes; // oldest first
            theirs.Sc2Nodes(nodes);
            REQUIRE(nodes.size() >= 3);
            const f32 now = theirs.Sc2State()->headU;
            const auto age = ours->Field(kNode, "w_qage");
            const auto along = ours->Field(kNode, "w_u0");
            REQUIRE(along.size() == age.size());
            // One that stopped piles its segments up at the head there.
            const f32 since = std::max(static_cast<f32>(f) * kDt - w.stops, 0.0f);
            for (const rib::Sc2Node& n : nodes)
                want += now - n.birthU >= since ? 1.0f : 0.0f;
            for (std::size_t i = 0; i < age.size(); ++i) {
                mine += 1.0f;
                std::size_t k = nodes.size() - 1;
                while (k > 0 && now - nodes[k].birthU < age[i][0])
                    --k;
                if (k + 1 >= nodes.size() || now - nodes[k].birthU < age[i][0])
                    continue;
                const f32 a = now - nodes[k + 1].birthU, b = now - nodes[k].birthU;
                const f32 v = nodes[k + 1].v + (nodes[k].v - nodes[k + 1].v) * (age[i][0] - a) / std::max(b - a, 1e-5f);
                off += std::abs(along[i][0] - v);
                seen += 1.0f;
            }
        }
        RequireRibbonClean(*ours);
        return std::pair{mine / want, off / std::max(seen, 1.0f)};
    };
    for (const Way& w : kWays) {
        const auto [many, far] = beside(w, {});
        INFO(w.name << ": " << many << " times the segments, V off by " << far);
        CHECK(many > 0.93f);
        CHECK(many < 1.1f);
        CHECK(far < 0.04f);
    }
    // By its own travel alone, a swinging trail runs on past the cut.
    CHECK(beside(kWays[1], {"w_mt > lw_mkt", "w_mt > lw_mkt + 1000.0"}).first > 1.25f);
    // By the arc, what a stopped trail draws never comes to its end's look.
    CHECK(beside(kWays[7], {"min(w_age / max(w_ca, 0.0001), 1.0)", "min(w_arc / w_ml, 1.0)"}).second > 0.12f);
}

// The high templar's cape: laid before its first frame and falling, it is cut at
// its length from the start, not once the segments of the pre-roll are gone.
TEST_CASE("SC2 ribbon: a falling trail is cut from its first frame", "[corn][sc2corn][ribbon]") {
    constexpr f32 kDt = 1.0f / 60.0f, kLength = 0.65f, kSpeed = 0.75f;
    // How many live here for each of StarCraft II's, and the longest way down.
    const auto start = [&](bool legacy, const Broken& broken) {
        MadeRibbon made;
        made.config.cullMethod = 1;
        made.config.divisions = 30.0f;
        made.config.gravity3 = {0.0f, 0.0f, -3.0f};
        made.config.waveTypes[rib::WaveChannel::Yaw] = 1;
        made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::SimulateInit);
        if (legacy)
            made.config.flags |= static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim);
        made.lanes.reads.erase(RSub(RR::Lifetime));
        made.Set(RR::MaxLength, {kLength});
        made.Set(RR::InitialSpeed, {kSpeed});
        made.Set(RR::YawAmplitude, {21.0f});
        made.Set(RR::YawFrequency, {14.0f});
        Sc2RibbonCorn ribbon = made.Ribbon();
        ribbon.preRoll = kLength / kSpeed;
        rib::RibbonDesc desc = *ribbon.desc;
        desc.sc2.maxLengthBound = kLength;
        rib::RibbonEmitter theirs(desc);
        auto ours = BuildRibbon(ribbon, "falling", broken);
        f32 mine = 0.0f, want = 0.0f, down = 0.0f;
        for (u32 f = 1; f <= 40; ++f) {
            rib::RibbonState state;
            state.sc2.sequence = 0;
            state.sc2.speed = kSpeed;
            state.sc2.yawDeg = 90.0f;
            state.sc2.maxLength = kLength;
            state.sc2.waveAmp[rib::WaveChannel::Yaw] = 21.0f;
            state.sc2.waveFreq[rib::WaveChannel::Yaw] = 14.0f;
            theirs.SetState(state);
            theirs.Update(kDt);
            ours->Tick(kDt);
            if (f < 3)
                continue;
            std::vector<rib::Sc2Node> nodes;
            theirs.Sc2Nodes(nodes);
            want += static_cast<f32>(nodes.size());
            const auto relative = ours->Field(kNode, "w_qrel");
            const auto arc = ours->Field(kNode, "w_qarc");
            mine += static_cast<f32>(arc.size());
            for (std::size_t i = 0; i < arc.size(); ++i)
                if (arc[i][0] < kLength)
                    down = std::max(down, Vector3f{relative[i][0], relative[i][1], relative[i][2]}.length());
        }
        RequireRibbonClean(*ours);
        return std::pair{mine / want, down};
    };
    for (const bool legacy : {false, true}) {
        const auto [many, down] = start(legacy, {});
        INFO((legacy ? "stepped: " : "closed form: ") << many << " times the segments, " << down << " down");
        CHECK(many > 0.85f);
        CHECK(many < 1.15f);
        CHECK(down <= kLength);
    }
    // Without the fall of the pre-roll in its arc, it hangs far past the cut.
    CHECK(start(false, {"let w_mkd : f32 = sqrt(dot(w_rel0, w_rel0));", "let w_mkd : f32 = sqrt(dot(w_v0, w_v0)) * w_a0;"})
              .second > 1.5f * kLength);
}

// The hybrid's trails: launched with half of the emitter's speed in a slow wave,
// as the emitter swings. Each node works out alone how far down the strip it
// is, so one could come to the cut ahead of its elders and leave a hole.
TEST_CASE("SC2 ribbon: a swinging emitter's trail has no holes", "[corn][sc2corn][ribbon]") {
    constexpr f32 kLength = 2.0f;
    struct Swung {
        u32 holes = 0;      ///< Nodes that lie past one.
        f32 off = 0.0f;     ///< How far off the strip as it lies each reads V.
        f32 apart = 0.0f;   ///< How far each is from StarCraft II's strip.
    };
    const auto swung = [&](bool legacy, f32 swings, f32 dt, const Broken& broken) {
        MadeRibbon made;
        made.config.cullMethod = 1;
        made.config.divisions = 40.0f;
        made.config.gravity3 = {0.0f, 0.0f, -0.33f};
        made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::InheritParentVelocity) |
                            (legacy ? static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim) : 0u);
        made.config.waveTypes[rib::WaveChannel::Yaw] = made.config.waveTypes[rib::WaveChannel::Pitch] = 2;
        made.lanes.reads.erase(RSub(RR::Lifetime));
        made.Set(RR::MaxLength, {kLength});
        made.Set(RR::InitialSpeed, {0.9f});
        made.Set(RR::ParticleVelocity, {0.5f});
        made.Set(RR::YawAmplitude, {5.0f});
        made.Set(RR::YawFrequency, {3.0f});
        made.Set(RR::PitchAmplitude, {7.4f});
        made.Set(RR::PitchFrequency, {5.2f});
        const Sc2RibbonCorn ribbon = made.Ribbon();
        rib::RibbonEmitter theirs(*ribbon.desc);
        auto effect = BuildRibbon(ribbon, "swung", broken);
        Swung out;
        f32 seen = 0.0f, beside = 0.0f;
        const u32 every = std::max(static_cast<u32>(0.08f / dt), 1u);
        for (u32 f = 1; static_cast<f32>(f) * dt <= 7.0f; ++f) {
            const f32 a = 0.5f * std::sin(6.2831853f * swings * static_cast<f32>(f) * dt);
            const Vector3f head{1.5f * std::cos(a), 0.0f, 1.5f * std::sin(a)};
            rib::RibbonState state;
            state.transform.data[3][0] = head.x;
            state.transform.data[3][2] = head.z;
            state.sc2.speed = 0.9f;
            state.sc2.yawDeg = 90.0f;
            state.sc2.maxLength = kLength;
            state.sc2.parentVelocityScale = 0.5f;
            state.sc2.waveAmp[rib::WaveChannel::Yaw] = 5.0f;
            state.sc2.waveFreq[rib::WaveChannel::Yaw] = 3.0f;
            state.sc2.waveAmp[rib::WaveChannel::Pitch] = 7.4f;
            state.sc2.waveFreq[rib::WaveChannel::Pitch] = 5.2f;
            theirs.SetState(state);
            theirs.Update(dt);
            effect->SetEmitterPosition(head.x, head.y, head.z);
            effect->Tick(dt);
            if (static_cast<f32>(f) * dt < 3.0f || f % every != 0)
                continue;
            const auto age = effect->Field(kNode, "w_qage");
            const auto at = effect->Field(kNode, "w_qrel");
            const auto arc = effect->Field(kNode, "w_qarc");
            REQUIRE(age.size() > 8);
            std::vector<std::size_t> order(age.size());
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::sort(order.begin(), order.end(), [&](std::size_t l, std::size_t r) { return age[l][0] < age[r][0]; });
            std::vector<rib::Sc2Node> nodes; // oldest first
            theirs.Sc2Nodes(nodes);
            const f32 now = theirs.Sc2State()->headU;
            // The strip as it lies, from the head down.
            f32 lies = 0.0f;
            Vector3f last{0.0f, 0.0f, 0.0f};
            bool cut = false;
            for (const std::size_t n : order) {
                const Vector3f p{at[n][0], at[n][1], at[n][2]};
                lies += (p - last).length();
                last = p;
                out.off += std::abs(std::min(arc[n][0], kLength) - std::min(lies, kLength)) / kLength;
                out.holes += cut && arc[n][0] < kLength ? 1 : 0;
                seen += 1.0f;
                // Against theirs, as far down as it shows.
                if (cut || age[n][0] > now - nodes.front().birthU)
                    continue;
                f32 nearest = 1e9f;
                for (std::size_t k = 0; k + 1 < nodes.size(); ++k) {
                    const Vector3f from = nodes[k].pos - head, way = nodes[k + 1].pos - nodes[k].pos;
                    const f32 w = std::clamp((p - from).dot(way) / std::max(way.dot(way), 1e-9f), 0.0f, 1.0f);
                    nearest = std::min(nearest, (from + way * w - p).length());
                }
                out.apart += nearest;
                beside += 1.0f;
            }
        }
        RequireRibbonClean(*effect);
        REQUIRE(beside > 100.0f);
        out.off /= seen;
        out.apart /= beside;
        return out;
    };
    for (const bool legacy : {true, false}) {
        for (const f32 swings : {0.0f, 0.5f, 0.7f}) {
            for (const f32 dt : {1.0f / 60.0f, 1.0f / 12.0f}) {
                const Swung got = swung(legacy, swings, dt, {});
                INFO((legacy ? "stepped, " : "closed form, ") << swings << " swings a second, " << 1.0f / dt
                                                              << " frames: V off by " << got.off << ", " << got.apart
                                                              << " apart, " << got.holes << " nodes past a hole");
                CHECK(got.holes == 0);
                CHECK(got.off < (dt < 0.05f ? 0.005f : 0.03f));
                CHECK(got.apart < 0.03f);
            }
        }
    }
    // With no marks each sees its own flight alone.
    CHECK(swung(true, 0.5f, 1.0f / 60.0f, {"w_mt > lw_mkt", "w_mt > lw_mkt + 1000.0"}).off > 0.03f);
}

// In the world a trail falls and wobbles by the world's units: its bone's scale
// is in its launch and its width, and in neither of those.
TEST_CASE("SC2 ribbon: a scaled bone does not scale the fall", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    constexpr f32 kDt = 1.0f / 60.0f;
    for (const bool legacy : {false, true}) {
        MadeRibbon made;
        made.config.gravity3 = {0.0f, 0.0f, -4.0f};
        made.Set(RR::InitialSpeed, {0.0f});
        if (legacy) {
            made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::ForceCPUSim);
            made.config.noiseAmplitude = 0.25f;
            made.config.noiseFrequency = 3.0f;
            made.config.noiseCoherence = 0.5f;
            made.config.noiseEdge = 0.2f;
        }
        const Sc2RibbonCorn ribbon = made.Ribbon();
        REQUIRE(rib::IntegratesOnCpu(ribbon.desc->sc2.simTechnique) == legacy);
        const auto run = [&](f32 scale) {
            auto effect = BuildRibbon(ribbon, "scaled");
            effect->SetAttribute("Game.Scale", {scale, 0.0f, 0.0f, 0.0f});
            for (u32 f = 1; f <= 40; ++f) {
                effect->SetEmitterPosition(0.05f * static_cast<f32>(f), 0.0f, 0.0f);
                effect->Tick(kDt);
            }
            RequireRibbonClean(*effect);
            return effect;
        };
        const auto one = run(1.0f), two = run(2.0f);
        const auto a = one->Field(kNode, "Position"), b = two->Field(kNode, "Position");
        const auto wide = one->Field(kNode, "w_half"), wider = two->Field(kNode, "w_half");
        REQUIRE(a.size() == b.size());
        REQUIRE(a.size() > 8);
        f32 lowest = 0.0f;
        for (std::size_t i = 0; i < a.size(); ++i) {
            INFO((legacy ? "stepped " : "closed form ") << i);
            for (int c = 0; c < 3; ++c)
                CHECK_THAT(b[i][c], WithinAbs(a[i][c], 1e-4));
            CHECK_THAT(wider[i][0], WithinAbs(2.0f * wide[i][0], 1e-4));
            lowest = std::min(lowest, a[i][2]);
        }
        CHECK(lowest < -0.4f);

        rib::RibbonEmitter theirs(*ribbon.desc);
        for (u32 f = 1; f <= 40; ++f) {
            rib::RibbonState state;
            for (int r = 0; r < 3; ++r)
                state.transform.data[r][r] = 2.0f;
            state.transform.data[3][0] = 0.05f * static_cast<f32>(f);
            state.sc2.lifetime = 1.0f;
            theirs.SetState(state);
            theirs.Update(kDt);
        }
        std::vector<rib::Sc2Node> nodes;
        theirs.Sc2Nodes(nodes);
        f32 low = 0.0f;
        for (const rib::Sc2Node& n : nodes)
            low = std::min(low, n.pos.z);
        INFO("ours falls to " << lowest << ", StarCraft II's to " << low);
        CHECK_THAT(lowest, WithinAbs(low, 0.15f));
    }
}

TEST_CASE("SC2 ribbon: a spline's samples sit on its Bezier", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.MakeSpline();
    auto effect = BuildRibbon(made.Ribbon(), "spline");
    effect->Run(10, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const auto t = effect->Field(kNode, "w_qt");
    REQUIRE(position.size() == 32);
    const Vector3f c[4] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {2, 0, 0}};
    std::vector<std::size_t> order = NewestFirst(*effect);
    std::reverse(order.begin(), order.end());
    using Catch::Matchers::WithinAbs;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::size_t p = order[i];
        INFO("sample " << i);
        CHECK_THAT(t[p][0], WithinAbs(static_cast<f32>(i) / 31.0f, 1e-6));
        const Vector3f want = Bezier(c, static_cast<f32>(i) / 31.0f);
        CHECK_THAT(position[p][0], WithinAbs(want.x, 1e-4));
        CHECK_THAT(position[p][1], WithinAbs(want.y, 1e-4));
        CHECK_THAT(position[p][2], WithinAbs(want.z, 1e-4));
    }
}

// The high templar's cape: its team sheet is a second strip over the first, in
// the strip's colour times the player's, at its own gain (§7.6).
TEST_CASE("SC2 ribbon: its team sheet is drawn in the player's colour", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.sheet.look.team = Sc2CornTeam::Added;
    ribbon.sheet.look.teamGain = 2.0f;
    ribbon.sheet.look.teamLevel = 0.5f;
    ribbon.texturePath = "base.dds";
    ribbon.teamTexturePath = "team.dds";
    auto effect = BuildRibbon(ribbon, "team");
    const Lanes player{0.0f, 0.25f, 1.0f, 1.0f};
    effect->SetAttribute("Game.TeamColor", player);
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    CHECK(effect->Renderers(kNode).size() == 2);
    const auto colour = effect->Field(kNode, "Color");
    const auto team = effect->Field(kNode, "w_tcolor0");
    REQUIRE(!colour.empty());
    REQUIRE(team.size() == colour.size());
    const auto want =
        ShownOver({2.0f * player[0], 2.0f * player[1], 2.0f * player[2]}, ribbon.sheet.look.teamLevel);
    for (std::size_t i = 0; i < colour.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k)
            CHECK_THAT(team[i][k], WithinAbs(want[k], 4.0 * kShown));
        CHECK_THAT(team[i][3], WithinAbs(colour[i][3], 1e-6));
    }
}

// The game takes a strip's atlas cell from its `TextureID` and lays the strip's
// own U over the cell's width, which is the sheet's.
TEST_CASE("SC2 ribbon: a flip-book's frame", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.texturePath = "sheet.dds";
    ribbon.sheet.look.rows = ribbon.sheet.look.phases = 4;
    ribbon.gains.phase = {Sc2CornMadeProperty(kSc2GainMade)};
    ribbon.lanes.reads[ribbon.gains.phase[0]].value[0] = 2.0f;
    auto effect = BuildRibbon(ribbon, "book");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto inputs = effect->Inputs(kNode);
    CHECK(std::any_of(inputs.begin(), inputs.end(),
                      [](const Effect::Input& in) { return in.additional == "TextureID"; }));
    const auto cell = effect->Field(kNode, "w_cell");
    REQUIRE(!cell.empty());
    for (const auto& c : cell)
        CHECK_THAT(c[0], WithinAbs(2.0, 1e-4));
}

// A tube is drawn from every side (`DrawRibbon` culls nothing): a see-through
// one shows its far wall behind the near one, an opaque one hides it. The
// hybrid nemesis's lightning is a four-edged additive tube whose flame lies
// away from the ring's seam, which a near wall on face 0 alone drew black.
TEST_CASE("SC2 ribbon: a see-through tube bakes its far wall", "[corn][sc2corn][ribbon]") {
    namespace nat = wem::native;
    namespace tx = whiteout::textures;
    // Black on the ring's first half, white on its second.
    tx::Texture image = tx::Texture::create2D(tx::PixelFormat::RGBA8, 8, 8, 1);
    const std::span<u8> px = image.data();
    for (u32 y = 0; y < 8; ++y)
        for (u32 x = 0; x < 8; ++x) {
            u8* p = px.data() + (static_cast<std::size_t>(y) * 8 + x) * 4;
            p[0] = p[1] = p[2] = x < 4 ? 0 : 255;
            p[3] = 255;
        }
    const Sc2CornTextureFetch fetch = [&](const std::string&) { return &image; };
    nat::M3Standard m;
    m.hdrEmissiveMultiplier = 1.0f;
    nat::M3TextureLayer glow;
    glow.texturePath = "ring.dds";
    m.emissiveLayer1 = glow;
    m.emissiveBlendMode1 = nat::M3LayerBlendOp::Add;
    m.blendMode = nat::M3BlendMode::Add;
    m.flags = nat::M3MaterialFlag::Unshaded;
    const auto middle = [](const std::optional<tx::Texture>& t) {
        const std::size_t at = (static_cast<std::size_t>(t->height() / 2) * t->width() + t->width() / 2) * 4;
        return static_cast<int>(t->data()[at]);
    };

    const auto plan = [&] { return PlanSc2Material(m, true, fetch).sheets; };
    const Sc2RibbonSheetBake tube = BakeSc2RibbonSheet(m, plan(), {}, 4, fetch);
    REQUIRE(tube.pixels);
    REQUIRE(tube.far);
    REQUIRE(tube.far->pixels);
    CHECK(!tube.sheet.look.lit);
    // The near wall is face 2, across from the seam, on U 0.5-0.75; face 0
    // behind it spans 0-0.25.
    CHECK(middle(tube.pixels) > 247);
    CHECK(middle(tube.far->pixels) < 8);

    CHECK(!BakeSc2RibbonSheet(m, plan(), {}, 0, fetch).far);
    m.blendMode = nat::M3BlendMode::Opaque;
    m.flags = nat::M3MaterialFlag::None;
    m.diffuseLayer = glow;
    const Sc2RibbonSheetBake opaque = BakeSc2RibbonSheet(m, plan(), {}, 4, fetch);
    CHECK(!opaque.far);
    CHECK(opaque.sheet.look.lit);
    // Its glow is added over the light.
    REQUIRE(opaque.add);
    CHECK(!opaque.add->look.lit);
}

// The far wall's strips draw first, each in its own sheet's gain; a lit
// material's strip goes out `Lit`, as the game builds a ribbon's normals.
TEST_CASE("SC2 ribbon: a far wall draws first, and a lit strip is lit", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.sheet.look.lit = true;
    ribbon.generatedFolder = "fx";
    ribbon.texturePath = "near.dds";
    ribbon.drawOrder = kSc2RibbonLookOrders;
    Sc2RibbonWall& far = ribbon.far.emplace();
    far.sheet = ribbon.sheet;
    far.sheet.look.gain = 2.0f;
    far.texturePath = "far.dds";
    const Sc2CornBundleText text = WriteSc2RibbonBundle(ribbon);
    for (const auto& [file, body] : text.files) {
        if (file == "code.cfx")
            CHECK(body.find("Renderers = [&w_r4, &w_r0];") != std::string::npos);
        if (file == "renderers.cfx") {
            const std::size_t nearAt = body.find("renderer w_r0");
            const std::size_t farAt = body.find("renderer w_r4");
            REQUIRE(nearAt != std::string::npos);
            REQUIRE(farAt != std::string::npos);
            REQUIRE(farAt < nearAt);
            CHECK(body.find("DrawOrder", farAt) > nearAt);
            CHECK(body.find("DrawOrder = 2;", nearAt) != std::string::npos);
        }
    }
    auto effect = BuildRibbon(ribbon, "far");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 2);
    for (const auto& r : renderers) {
        CHECK(r.ribbon);
        CHECK(r.lit);
    }
    const auto colour = effect->Field(kNode, "Color");
    const auto farColour = effect->Field(kNode, "w_fcolor0");
    REQUIRE(!colour.empty());
    REQUIRE(farColour.size() == colour.size());
    const auto bright = Shown({2.0f, 2.0f, 2.0f});
    for (std::size_t i = 0; i < colour.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k)
            CHECK_THAT(farColour[i][k], WithinAbs(bright[k], kShown));
        CHECK_THAT(farColour[i][3], WithinAbs(colour[i][3], 1e-6));
    }
}

// A composite's strips: every far wall behind every near one, each section over
// the last, scrolled by its own lane.
TEST_CASE("SC2 ribbon: a composite's sections are strips in turn", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.generatedFolder = "fx";
    ribbon.texturePath = "first.dds";
    ribbon.sheet.scroll = 1;
    ribbon.lanes.reads[Sc2CornMadeProperty(Sc2RibbonScrollMade(0, 1))].value[0] = 0.25f;
    Sc2RibbonLook& second = ribbon.over.emplace_back();
    second.sheet = ribbon.sheet;
    second.sheet.look.blend = 4;
    second.texturePath = "second.dds";
    ribbon.lanes.reads[Sc2CornMadeProperty(Sc2RibbonScrollMade(1, 1))].value[0] = 0.75f;
    Sc2RibbonWall& far = second.far.emplace();
    far.sheet = second.sheet;
    far.texturePath = "far.dds";
    ribbon.drawOrder = 2 * kSc2RibbonLookOrders;
    CHECK(Sc2RibbonRefusal(ribbon).empty());
    auto effect = BuildRibbon(ribbon, "composite_strip");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 3);
    const std::pair<const char*, i32> want[3] = {{"far.dds", 2}, {"first.dds", 4}, {"second.dds", 6}};
    for (std::size_t r = 0; r < 3; ++r) {
        CHECK(renderers[r].ribbon);
        CHECK(renderers[r].diffuse == want[r].first);
        CHECK(renderers[r].drawOrder == want[r].second);
    }
    const auto u0 = effect->Field(kNode, "w_u0");
    const auto u1 = effect->Field(kNode, "w_u0l1");
    const auto dark = effect->Field(kNode, "w_color0l1");
    REQUIRE(!u0.empty());
    REQUIRE(u1.size() == u0.size());
    REQUIRE(dark.size() == u0.size());
    for (std::size_t i = 0; i < u0.size(); ++i) {
        CHECK_THAT(u0[i][0] - u1[i][0], WithinAbs(0.5, 1e-5));
        CHECK(dark[i][0] == 0.0f);
        // The made strip's own colour, white.
        CHECK_THAT(dark[i][3], WithinAbs(1.0, 1e-3));
    }
    ribbon.generatedFolder.clear();
    CHECK(Sc2RibbonRefusal(ribbon).find("multiplies the scene") != std::string::npos);
}

// A strip and what is added over it, each slid by its own lane over its own
// period; one that holds takes neither.
TEST_CASE("SC2 ribbon: two sheets slide at two rates", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.add = ribbon.sheet;
    ribbon.add->look.transparentType.clear();
    ribbon.add->period = 0.5f;
    ribbon.lanes.reads[Sc2CornMadeProperty(Sc2RibbonScrollMade(0, 2))].value[0] = 0.25f;
    ribbon.lanes.reads[Sc2CornMadeProperty(Sc2RibbonScrollMade(0, 5))].value[0] = 0.75f;
    for (const auto& [base, over] : {std::pair<u32, u32>{2, 5}, {5, 2}, {0, 5}, {2, 0}}) {
        INFO("rates " << base << " and " << over);
        ribbon.sheet.scroll = base;
        ribbon.add->scroll = over;
        auto effect = BuildRibbon(ribbon, "two_rates");
        effect->Run(30, 1.0f / 60.0f);
        RequireRibbonClean(*effect);
        const auto u0 = effect->Field(kNode, "w_u0");
        const auto u1 = effect->Field(kNode, "w_u1");
        REQUIRE(!u0.empty());
        REQUIRE(u1.size() == u0.size());
        const auto slid = [](u32 rate) { return rate == 2 ? 0.25 : rate == 5 ? 0.75 : 0.0; };
        for (std::size_t i = 0; i < u0.size(); ++i)
            CHECK_THAT(u0[i][0] + slid(base) - (u1[i][0] * 0.5 + slid(over)), WithinAbs(0.0, 1e-4));
    }
}

// A mask that slides by itself is read by each point of the strip where its slide
// has it, whatever its sheet does.
TEST_CASE("SC2 ribbon: a mask slides over the strip", "[corn][sc2corn][ribbon]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    for (const bool repeat : {false, true}) {
        Sc2RibbonCorn ribbon = made.Ribbon();
        ribbon.sheet.look.vertexAlpha = false;
        ribbon.sheet.scroll = 2;
        Sc2RibbonWipe wipe;
        wipe.rate = 3;
        wipe.from = 0.25f;
        wipe.span = 0.5f;
        wipe.repeat = repeat;
        wipe.keys = {0.0f, 0.2f, 0.9f, 0.4f};
        ribbon.sheet.wipes = {wipe};
        for (const auto& [rate, at] : {std::pair<u32, f32>{2, 0.6f}, {3, -0.3f}}) {
            Sc2CornRead read;
            read.value[0] = at;
            ribbon.lanes.reads[Sc2CornMadeProperty(Sc2RibbonScrollMade(0, rate))] = read;
        }
        auto effect = BuildRibbon(ribbon, repeat ? "wipe_repeats" : "wipe_ends");
        effect->Run(40, 1.0f / 60.0f);
        RequireRibbonClean(*effect);
        const auto u = effect->Field(kNode, "w_u0");
        const auto colour = effect->Field(kNode, "Color");
        REQUIRE(u.size() > 8);
        f32 lo = 1.0f;
        f32 hi = 0.0f;
        for (std::size_t i = 0; i < u.size(); ++i) {
            const f32 along = u[i][0] + 0.6f; // the sheet's own slide taken back
            INFO("along " << along);
            CHECK_THAT(colour[i][3], WithinAbs(wipe.At(along + 0.3f), 0.01));
            lo = std::min(lo, colour[i][3]);
            hi = std::max(hi, colour[i][3]);
        }
        CHECK(hi - lo > 0.3f);
    }
}

TEST_CASE("SC2 ribbon: a strip that bends the scene", "[corn][sc2corn][ribbon][distortion]") {
    using Catch::Matchers::WithinAbs;
    const MadeRibbon made;
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.sheet.look.vertexColour = false;
    ribbon.sheet.look.vertexAlpha = false;
    ribbon.sheet.look.distorts = true;
    ribbon.sheet.look.alphaInColour = true;
    ribbon.sheet.look.gain = 0.75f;
    ribbon.texturePath = "bend.dds";
    auto effect = BuildRibbon(ribbon, "bends");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto renderers = effect->Renderers(kNode);
    REQUIRE(renderers.size() == 1);
    CHECK(renderers[0].diffuse.empty());
    CHECK(renderers[0].distortion == "bend.dds");
    CHECK(renderers[0].opaque);
    const auto colour = effect->Field(kNode, "Color");
    REQUIRE(!colour.empty());
    for (const auto& c : colour) {
        CHECK_THAT(c[0], WithinAbs(0.75, 1e-5));
        CHECK_THAT(c[1], WithinAbs(0.75, 1e-5));
        CHECK(c[3] == 1.0f);
    }
}

TEST_CASE("SC2 ribbon: its noise is StarCraft II's", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.MakeSpline();
    made.config.noiseAmplitude = 0.25f;
    made.config.noiseFrequency = 3.0f;
    made.config.noiseCoherence = 0.5f;
    made.config.noiseEdge = 0.2f;
    auto effect = BuildRibbon(made.Ribbon(), "noise");
    effect->Run(30, 1.0f / 60.0f);
    RequireRibbonClean(*effect);
    const auto position = effect->Field(kNode, "Position");
    const auto t = effect->Field(kNode, "w_qt");
    const auto age = effect->Field(kNode, "w_qage");
    REQUIRE(position.size() == 32);
    const Vector3f c[4] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {2, 0, 0}};
    using Catch::Matchers::WithinAbs;
    f32 largest = 0.0f;
    for (std::size_t p = 0; p < position.size(); ++p) {
        const Vector3f at = Bezier(c, t[p][0]);
        const Vector3f n = rib::sc2::NoiseDisplacement(t[p][0], age[p][0], 0.25f, 3.0f, 0.5f, 0.2f, true);
        const Vector3f want = at + n;
        INFO("t " << t[p][0] << " age " << age[p][0]);
        CHECK_THAT(position[p][0], WithinAbs(want.x, 1e-3));
        CHECK_THAT(position[p][1], WithinAbs(want.y, 1e-3));
        CHECK_THAT(position[p][2], WithinAbs(want.z, 1e-3));
        largest = std::max(largest, std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z));
    }
    CHECK(largest > 0.01f);
}

// Thrall's lightning hangs between two bones that turn to the camera. Told in
// its emitter's frame its far end swung with the camera, metres off.
TEST_CASE("SC2 ribbon: a spline's ends turn to the camera where they stand", "[corn][sc2corn][ribbon]") {
    using V = Vector3f;
    const V eye{3.0f, -8.0f, 6.0f}, target{0.5f, 1.0f, 1.0f};
    io::M3CameraFrame camera;
    camera.forward = (target - eye).normalized();
    camera.axisX = ::whiteout::cross(camera.forward, V{0, 0, 1}).normalized();
    camera.up = ::whiteout::cross(camera.axisX, camera.forward);
    // The model lies a quarter turn about, one along x.
    const std::array<std::array<f32, 4>, 3> turned{{{0, -1, 0, 1}, {1, 0, 0, 0}, {0, 0, 1, 0}}};
    const auto world = [](const V& v) { return V{1.0f - v.y, v.x, v.z}; };
    const auto rows = [](const V& at) { return std::array<V, 4>{V{0, 0, 1}, V{0, 1, 0}, V{-1, 0, 0}, at}; };
    const auto in = [](const V& v, const std::array<V, 4>& m) { return m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3]; };

    for (const bool noise : {false, true})
        for (const int kind : {0, 1, 2}) { // both ends freely, the start about up, the far end alone
            INFO("kind " << kind << " noise " << noise);
            MadeRibbon made;
            made.MakeSpline();
            if (noise) {
                made.config.noiseAmplitude = 0.25f;
                made.config.noiseFrequency = 3.0f;
                made.config.noiseCoherence = 0.5f;
                made.config.noiseEdge = 0.2f;
            }
            Sc2RibbonCorn ribbon = made.Ribbon();
            if (kind != 2) {
                ribbon.start = Sc2RibbonEnd{rows({0.5f, 0.25f, 0.75f}), false,
                                            Sc2RibbonHinge{{1.0f, 2.0f, 0.5f}, false, kind == 1}};
            }
            ribbon.end.rows = rows({0.25f, 0.0f, -0.5f});
            if (kind != 1)
                ribbon.end.hinge = Sc2RibbonHinge{{6.0f, 1.0f, 1.0f}, false, noise};
            auto effect = BuildRibbon(ribbon, "turned");
            effect->SetEmitter(turned);
            effect->LookAt({eye.x, eye.y, eye.z}, {target.x, target.y, target.z});
            effect->Run(10, 1.0f / 60.0f);
            RequireRibbonClean(*effect);

            // A point and a way of an end's frame in the world.
            const auto place = [&](const Sc2RibbonEnd* end, const V& v, bool point) {
                V local = end != nullptr ? in(v, end->rows) : v;
                if (!point && end != nullptr)
                    local = local - end->rows[3];
                if (end == nullptr || !end->hinge)
                    return point ? world(local) : world(local) - world({0, 0, 0});
                Matrix44f basis = Matrix44f::identity();
                REQUIRE(io::M3BillboardBasis(end->hinge->upright ? 2 : 6, false, camera, Matrix44f::identity(), basis));
                V way{0, 0, 0};
                const f32 by[3] = {local.x, local.y, local.z};
                for (int r = 0; r < 3; ++r)
                    way = way + V{basis.data[r][0], basis.data[r][1], basis.data[r][2]} * by[r];
                return point ? world(end->hinge->at) + way : way;
            };
            const Sc2RibbonEnd* start = ribbon.start ? &*ribbon.start : nullptr;
            // `MakeSpline`'s, the far two in the end's frame.
            const V c[4] = {place(start, {0, 0, 0}, true), place(start, {0, 0, 1}, true),
                            place(&ribbon.end, {1, 0, 1}, true), place(&ribbon.end, {2, 0, 0}, true)};
            const auto position = effect->Field(kNode, "Position");
            const auto t = effect->Field(kNode, "w_qt"), age = effect->Field(kNode, "w_qage");
            REQUIRE(position.size() == 32);
            for (std::size_t p = 0; p < position.size(); ++p) {
                V want = Bezier(c, t[p][0]);
                if (noise)
                    want = want + place(start, rib::sc2::NoiseDisplacement(t[p][0], age[p][0], 0.25f, 3.0f, 0.5f, 0.2f, true), false);
                INFO("t " << t[p][0]);
                CHECK((V{position[p][0], position[p][1], position[p][2]} - want).length() < 2e-3f);
            }
        }
}

// StarCraft II wobbles a strip's points and not the neighbours it takes their
// direction from: a noisy strip is as wide as the smooth one, square to it.
TEST_CASE("SC2 ribbon: a noisy spline is square to its smooth curve", "[corn][sc2corn][ribbon]") {
    const auto along = [](const Vector3f& a, const Vector3f& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    for (const auto type : {::whiteout::m3::RibbonType::Billboard, ::whiteout::m3::RibbonType::Cylinder}) {
        MadeRibbon made;
        made.MakeSpline();
        made.config.ribbonType = static_cast<u8>(type);
        made.config.noiseAmplitude = 0.25f;
        made.config.noiseFrequency = 30.0f;
        made.config.noiseCoherence = 0.5f;
        made.config.noiseEdge = 0.2f;
        const Sc2RibbonCorn ribbon = made.Ribbon();
        // Turned about Z, its bone turns the wobble with it.
        const std::array<std::array<f32, 4>, 3> turned{{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0}}};
        auto effect = BuildRibbon(ribbon, "square");
        effect->SetEmitter(turned);
        effect->LookAt({3.0f, -8.0f, 2.0f}, {0.0f, 0.0f, 1.0f});
        effect->Run(30, 1.0f / 60.0f);
        RequireRibbonClean(*effect);
        REQUIRE(effect->Renderers(kNode).at(0).billboardingMode == 2);
        const Vector3f look = Vector3f{-3.0f, 8.0f, -1.0f}.normalized();

        rib::RibbonEmitter theirs(*ribbon.desc);
        rib::RibbonState state;
        state.transform = Matrix44f::identity();
        state.transform.data[0][0] = state.transform.data[1][1] = 0.0f;
        state.transform.data[0][1] = 1.0f;
        state.transform.data[1][0] = -1.0f;
        state.sc2.splineNodeTransform = state.transform;
        theirs.SetState(state);
        for (int f = 0; f < 30; ++f)
            theirs.Update(1.0f / 60.0f);
        rib::Sc2SplineCurve curve;
        REQUIRE(theirs.SplineCurveSc2(curve));

        const auto position = effect->Field(kNode, "Position"), axis = effect->Field(kNode, "w_axis");
        const auto t = effect->Field(kNode, "w_qt");
        REQUIRE(position.size() == curve.samples.size());
        f32 kinks = 0.0f;
        for (std::size_t p = 0; p < position.size(); ++p) {
            const auto i = static_cast<std::size_t>(std::lround(t[p][0] * 31.0f));
            INFO("sample " << i);
            const Vector3f want = curve.samples[i] + curve.noise[i];
            CHECK((Vector3f{position[p][0], position[p][1], position[p][2]} - want).length() < 0.03f);
            const Vector3f side = Vector3f{axis[p][0], axis[p][1], axis[p][2]}.normalized();
            const Vector3f square = ::whiteout::cross(curve.tangents[i], look).normalized();
            CHECK(along(side, square) > 0.99f);
            if (i > 0 && i < 31) {
                const Vector3f kinked = (curve.samples[i + 1] + curve.noise[i + 1]) - (curve.samples[i - 1] + curve.noise[i - 1]);
                kinks = std::max(kinks, std::fabs(along(kinked.normalized(), side)));
            }
        }
        CHECK(kinks > 0.3f);
    }
}

// A pre-rolled trail is laid out: each segment launched as the head writer
// would have at the instant it was laid.
TEST_CASE("SC2 ribbon: each pre-rolled segment has its own launch", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    made.config.flags = static_cast<u32>(::whiteout::m3::RibbonFlag::SimulateInit);
    made.config.waveTypes[rib::WaveChannel::Yaw] = 1;
    made.config.waveTypes[rib::WaveChannel::Size] = 2;
    made.Set(RR::InitialYaw, {30.0f});
    made.Set(RR::InitialPitch, {10.0f});
    made.Set(RR::InitialSpeed, {2.0f});
    made.Set(RR::YawAmplitude, {40.0f});
    made.Set(RR::YawFrequency, {6.0f});
    made.Set(RR::SizeAmplitude, {0.5f});
    made.Set(RR::SizeFrequency, {9.0f});
    made.Set(RR::Overlay, {0.7f});
    Sc2RibbonCorn ribbon = made.Ribbon();
    ribbon.preRoll = 1.0f;
    const auto worst = [&](const Broken& broken) {
        auto effect = BuildRibbon(ribbon, "preroll", broken);
        effect->Run(3, 1.0f / 60.0f);
        RequireRibbonClean(*effect);
        const f32 clock = effect->Field(kEmitter, "w_evt").at(0)[0];
        const auto age = effect->Field(kNode, "w_qage");
        const auto v0 = effect->Field(kNode, "w_qv0");
        const auto size = effect->Field(kNode, "w_qsz");
        CHECK(age.size() >= 18);
        f32 off = 0.0f;
        for (std::size_t i = 0; i < age.size(); ++i) {
            const auto& d = ribbon.desc->sc2;
            rib::sc2::HeadInputs in;
            in.simTechnique = d.simTechnique;
            in.ribbonType = d.ribbonType;
            in.cullMethod = d.cullMethod;
            in.yawDeg = 30.0f;
            in.pitchDeg = 10.0f;
            in.speed = 2.0f;
            in.size3 = {1.0f, 1.0f, 1.0f};
            for (int k = 0; k < rib::WaveChannel::kCount; ++k)
                in.waveTypes[k] = d.waveTypes[k];
            in.waveAmp[rib::WaveChannel::Yaw] = 40.0f;
            in.waveFreq[rib::WaveChannel::Yaw] = 6.0f;
            in.waveAmp[rib::WaveChannel::Size] = 0.5f;
            in.waveFreq[rib::WaveChannel::Size] = 9.0f;
            in.overlayPhase = 0.7f;
            in.overlayTime = clock - age[i][0];
            const rib::sc2::HeadElement h = rib::sc2::WriteHead(in);
            // A frame's age is not its clock's: both within a sixtieth.
            off = std::max({off, std::abs(v0[i][0] - h.velocity.x), std::abs(v0[i][1] - h.velocity.y),
                            std::abs(v0[i][2] - h.velocity.z), std::abs(size[i][0] - h.size3.x)});
        }
        return off;
    };
    CHECK(worst({}) < 0.15f);
    CHECK(worst({"w_ia.x - select(w_tail, 0.0, w_a0)", "w_ia.x"}) > 0.5f);
}

TEST_CASE("SC2 ribbon: a hidden trail lives out, and a resume joins it unseen", "[corn][sc2corn][ribbon]") {
    MadeRibbon made;
    Sc2CornRead& gate = made.lanes.reads[RSub(RR::Active)];
    gate.animated = true;
    gate.lanes[0] = CornLane::EmissionRate;
    auto effect = BuildRibbon(made.Ribbon(), "gate");
    u32 frame = 0;
    const auto run = [&](f32 g, u32 frames) {
        effect->SetAttribute("Game.EmissionRateMultiplier", {g, 0.0f, 0.0f, 0.0f});
        for (u32 f = 0; f < frames; ++f, ++frame) {
            effect->SetEmitterPosition(0.0f, static_cast<f32>(frame) / 60.0f, 0.0f);
            effect->Tick(1.0f / 60.0f);
        }
    };
    const auto shown = [&] {
        std::size_t n = 0;
        for (const Lanes& e : effect->Field(kNode, "Enabled"))
            n += AsInt(e[0]) != 0 ? 1 : 0;
        return n;
    };
    run(2.0f, 60);
    RequireRibbonClean(*effect);
    const u64 laid = effect->Spawned(kNode);
    CHECK(laid >= 19);
    // Drawn but not laid: no new segment past the next lapse, the head gone.
    run(1.0f, 30);
    const u64 held = effect->Spawned(kNode);
    CHECK(held <= laid + 4);
    CHECK(shown() == effect->Alive(kNode));
    // Its bone hidden: what was laid is still drawn, none laid.
    run(0.0f, 2);
    CHECK(shown() == effect->Alive(kNode));
    CHECK(shown() >= 5);
    CHECK(effect->Spawned(kNode) == held);
    // Laid again over the live trail: the joint's two nodes have no width.
    run(2.0f, 6);
    std::size_t joint = 0;
    for (const Lanes& h : effect->Field(kNode, "w_half"))
        joint += h[0] == 0.0f ? 1 : 0;
    CHECK(joint == 2);
    CHECK(shown() == effect->Alive(kNode));
}

// G3 (SC2_RIBBON_CORN_EXPORT_DESIGN.md §13): a model's ribbons through a
// Reforged MDX export, end to end: each becomes a CORN node whose effect strings
// one strip and runs clean. WDX_TEST_SC2_RIBBON_MODEL picks the model by file
// name (AiurOvermindTentacle.m3 by default). Skips without the install.
TEST_CASE("SC2 ribbon: a model's ribbons become PopcornFX strips", "[corn][sc2corn][ribbon][casc]") {
    namespace mdx = whiteout::mdx;
    const char* chosen = std::getenv("WDX_TEST_SC2_RIBBON_MODEL");
    StorageExport e;
    if (const std::string skip = ExportFromStorage(chosen != nullptr ? chosen : "AiurOvermindTentacle.m3", e); !skip.empty())
        SKIP(skip);
    std::string log;
    for (const auto& d : e.report.diagnostics.all())
        log += d.message + "\n";
    INFO(log);
    u32 strips = 0;
    for (const mdx::CornEmitter& corn : e.out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        INFO(corn.node.name << " -> " << file);
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(error);
        REQUIRE(effect);
        if (effect->LayerCount() != 3)
            continue;
        const auto renderers = effect->Renderers(kNode);
        if (renderers.empty() || !renderers[0].ribbon)
            continue;
        ++strips;
        // The gate open as a sequence opens it: `active` rests off and is
        // keyed on where the ribbon lays.
        f32 gate = corn.emissionRate;
        for (const f32 key : corn.emissionRateTracks.keys_data)
            gate = std::max(gate, key);
        effect->SetAttribute("Game.Scale", {1.0f, 0.0f, 0.0f, 0.0f});
        effect->SetAttribute("Game.EmissionRateMultiplier", {gate, 0.0f, 0.0f, 0.0f});
        for (u32 f = 0; f < 90; ++f) {
            effect->SetEmitterPosition(0.0f, static_cast<f32>(f) / 30.0f, 0.0f);
            effect->Tick(1.0f / 60.0f);
        }
        std::string issues;
        for (const std::string& issue : effect->Issues())
            issues += issue + "\n";
        INFO(issues);
        CHECK(effect->Issues().empty());
        // Whether it shows is its gate's, which may ride the clock: a sequence's
        // to say, not a rest's.
        const auto ids = effect->Ids(kNode);
        CHECK(!ids.empty());
        for (const auto& [self, parent] : ids)
            CHECK(parent == ids.front().second);
    }
    CHECK(strips > 0);
}

// Thrall's lightning end to end: each strip of its export hangs where the viewer
// has the ribbon's own bones, which turn to the camera. Skips without the install.
TEST_CASE("SC2 ribbon: a beam between bones that turn to the camera hangs between them",
          "[corn][sc2corn][ribbon][casc]") {
    namespace mdx = whiteout::mdx;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("storm_fx_thrall_base_beam.m3", e); !skip.empty())
        SKIP(skip);
    // A quarter turn about, as Warcraft III stands a model; from so far the
    // bones that look at the camera look along the view.
    const Vector3f eye{3000.0f, 2400.0f, 1200.0f};
    ClipRef clip;
    clip.sequence = 0;
    PoseRequest pose = PoseRequest::OneClip(clip);
    pose.globalTimeMs = 0;
    pose.world = Matrix44f::rotation_z(1.5707963f);
    pose.cameraPos = eye;
    pose.view = Matrix44f::look_at_rh(eye, {0, 0, 0}, {0, 0, 1});
    const FrameState native = e.model->Evaluate(pose);

    const io::MdxModelAdapter adapter(e.out);
    clip.timeMs = static_cast<i32>(e.out.sequences.front().intervalStart);
    PoseRequest exported = PoseRequest::OneClip(clip);
    exported.globalTimeMs = 0;
    const FrameState wc3 = adapter.Evaluate(exported);
    REQUIRE(wc3.cornStates.size() == e.out.cornEmitters.size());
    u32 beams = 0;
    for (std::size_t n = 0; n < e.out.cornEmitters.size(); ++n) {
        const mdx::CornEmitter& corn = e.out.cornEmitters[n];
        if (corn.node.name.rfind("ribbon_", 0) != 0)
            continue;
        const std::size_t k = static_cast<std::size_t>(std::atoi(corn.node.name.c_str() + 7));
        REQUIRE(k < native.ribbonStates.size());
        INFO(corn.node.name);
        std::string file = corn.path;
        std::replace(file.begin(), file.end(), '\\', '/');
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(error);
        REQUIRE(effect);
        const Matrix44f& at = wc3.cornStates[n].transform;
        std::array<std::array<f32, 4>, 3> frame;
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 4; ++r)
                frame[c][r] = at.data[r][c] * (r == 3 ? 0.01f : 1.0f);
        effect->SetEmitter(frame);
        effect->SetAttribute("Game.Scale", {1.0f, 0.0f, 0.0f, 0.0f});
        effect->SetAttribute("Game.LifespanMultiplier", {wc3.cornStates[n].lifeSpanMul, 0.0f, 0.0f, 0.0f});
        effect->LookAt({eye.x, eye.y, eye.z}, {0.0f, 0.0f, 0.0f});
        effect->Run(3, 1.0f / 60.0f);
        const auto position = effect->Field(kNode, "Position");
        const auto t = effect->Field(kNode, "w_qt");
        for (std::size_t p = 0; p < position.size(); ++p) {
            if (t[p][0] != 0.0f && t[p][0] != 1.0f)
                continue;
            const auto& state = native.ribbonStates[k];
            const Matrix44f& bone = t[p][0] == 0.0f ? state.transform : state.sc2.splineNodeTransform;
            const Vector3f want{bone.data[3][0], bone.data[3][1], bone.data[3][2]};
            const Vector3f got{position[p][0], position[p][1], position[p][2]};
            INFO("end " << t[p][0] << ": " << got.x << " " << got.y << " " << got.z << " against " << want.x << " " << want.y
                        << " " << want.z);
            CHECK((got - want).length() < 0.05f);
            ++beams;
        }
    }
    CHECK(beams == 2);
}

// The hybrid nemesis, end to end: its tail blades glow at the rim from an
// emissive of one colour and no map, which crossed as nothing; its lightning
// is two additive tubes whose flame lies on the far faces; its three
// tentacles are lit.
TEST_CASE("SC2 export: the hybrid nemesis's rim glow, lightning and tentacles", "[sc2corn][ribbon][casc]") {
    namespace mdx = whiteout::mdx;
    using Catch::Matchers::WithinAbs;
    StorageExport e;
    if (const std::string skip = ExportFromStorage("hybrid_nemesis.m3", e); !skip.empty())
        SKIP(skip);
    u32 rims = 0;
    u32 dark = 0;
    for (const mdx::Material& material : e.out.materials)
        for (const mdx::Layer& layer : material.layers) {
            if (layer.fresnelOpacity <= 0.0f)
                continue;
            if (layer.fresnelColor.x + layer.fresnelColor.y + layer.fresnelColor.z == 0.0f) {
                ++dark; // what a solved surface wears against Reforged's own sheen
                continue;
            }
            ++rims;
            // (73, 216, 218) linear, at its peak. The ramp is 0.1 + 0.9 rim^1.5,
            // and the `Add` op weighs the colour by it twice: 0.8425 is what
            // that leaves at the silhouette once it runs as Reforged's rim^2.
            CHECK(layer.fresnelColor.x < 0.2f);
            CHECK(layer.fresnelColor.y > 0.9f);
            CHECK_THAT(layer.fresnelOpacity, WithinAbs(0.8425, 1e-3));
        }
    CHECK(rims == 1);
    CHECK(dark == 1);
    // The ramp's 0.1 floor times the material's 3, the glow facing the camera,
    // is a map of its own.
    CHECK(std::any_of(e.out.textures.begin(), e.out.textures.end(),
                      [](const auto& t) { return t.fileName.find("_rim") != std::string::npos; }));
    u32 walls = 0;
    u32 lit = 0;
    for (const mdx::CornEmitter& corn : e.out.cornEmitters) {
        std::string file = corn.path;
        for (char& c : file)
            if (c == '\\')
                c = '/';
        std::string error;
        auto effect = Effect::Load(e.dir / io::FsPathFromUtf8(file), error);
        INFO(corn.node.name << " -> " << file << ": " << error);
        REQUIRE(effect);
        if (effect->LayerCount() != 3)
            continue;
        const auto renderers = effect->Renderers(kNode);
        walls += renderers.size() == 2 ? 1 : 0;
        lit += std::any_of(renderers.begin(), renderers.end(), [](const auto& r) { return r.lit; }) ? 1 : 0;
    }
    CHECK(walls == 2);
    CHECK(lit == 3);
}
