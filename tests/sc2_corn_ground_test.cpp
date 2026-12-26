// What a StarCraft II particle meets and leaves (SC2_CORN_EXPORT_DESIGN.md
// §5.4, §5.5): its contacts with the ground, the particles it asks another
// emitter for there, and the trail it lays, held to the viewer's own kernel.

#include "sc2_corn_made.h"

#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/sc2/sc2_element.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

using namespace whiteout::flakes;
using namespace whiteout::flakes::sc2corn_test;
using whiteout::flakes::corn_sim::Lanes;
using Catch::Matchers::WithinAbs;
namespace psc2 = whiteout::flakes::renderer::particle::sc2;
using PF = ::whiteout::m3::ParticleFlag;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;
/// The children's Parts follow their parent's.
constexpr std::size_t kChild = 3;

u32 Bit(PF flag) {
    return static_cast<u32>(flag);
}

/// Two units up, thrown any way it likes at five a second under a gravity of
/// eight, onto a ground it bounces off.
Made Thrown() {
    Made made;
    made.config.flags |= Bit(PF::CollideTerrain);
    made.config.gravity3 = {0.0f, 0.0f, -8.0f};
    made.config.bounce = 0.4f;
    made.config.friction = 0.5f;
    made.Set(P::InitialSpeed, {5.0f});
    made.Set(P::InitialHorizontal, {3.1415927f});
    made.Set(P::InitialVertical, {1.5f});
    made.Set(P::Lifetime, {3.0f});
    return made;
}

/// `CollideParticle`'s sweep against a level ground at 0.
bool Level(void*, const Vector3f& a, const Vector3f& b, psc2::Contact& out) {
    constexpr f32 r = 0.05f, skin = 0.005f;
    if (!(a.z > 2.0f * skin) || !(a.z - b.z >= 1.1920929e-7f))
        return false;
    const f32 target = a.z > r ? r - skin : a.z - skin;
    const f32 t = (a.z - target) / (a.z - b.z);
    if (t < 0.0f || !(t < 1.0f))
        return false;
    out.hit = true;
    out.position = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, 0.0f};
    out.normal = {0.0f, 0.0f, 1.0f};
    out.toi = t;
    return true;
}

struct State {
    Lanes p, v;
    f32 rest = -1.0f;
};

std::map<u64, State> States(const Effect& effect, std::size_t layer = kPart) {
    std::map<u64, State> out;
    const auto ids = effect.Ids(layer);
    const auto p = effect.Field(layer, "w_qp");
    const auto v = effect.Field(layer, "w_qv");
    const auto rest = effect.Field(layer, "w_qrest");
    REQUIRE(p.size() == ids.size());
    REQUIRE(v.size() == ids.size());
    REQUIRE(rest.size() == ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
        out[ids[i].first] = {p[i], v[i], rest[i][0]};
    return out;
}

/// @p from one step on, as the viewer moves it.
psc2::SpawnedElement Stepped(const State& from, const renderer::effects::Sc2ParticleEmitterConfig& config) {
    std::vector<psc2::SpawnedElement> elements(1);
    psc2::SpawnedElement& e = elements[0];
    e.position = {from.p[0], from.p[1], from.p[2]};
    e.velocity = {from.v[0], from.v[1], from.v[2]};
    e.invMass = 1.0f;
    e.deathTime = 100.0f;
    e.flags = renderer::sc2::kElemCollideTerrain;
    if (from.rest >= 0.0f)
        e.flags = static_cast<u16>(e.flags | renderer::sc2::kElemAtRest);
    psc2::SimulateInputs in;
    in.dt = kDt;
    in.emitterTime = 1.0f;
    in.gravity = config.gravity3;
    in.parFlags = config.flags;
    in.bounce = config.bounce;
    in.friction = config.friction;
    in.collisionEnabled = true;
    in.worldSpace = true;
    psc2::Collider ground;
    ground.terrain = Level;
    psc2::ElementList list;
    list.Reset(1);
    renderer::sc2::Rng rng;
    psc2::ChildRequests asked;
    psc2::SimulateParticles(list, elements, in, ground, rng, asked, nullptr, nullptr);
    return e;
}

/// @p effect built and standing two units over a level ground.
std::unique_ptr<Effect> Over(const Sc2CornEmitter& e, const std::string& name, const Broken& broken = {}) {
    auto effect = Build(e, name, broken);
    effect->SetEmitterPosition(0.0f, 0.0f, 2.0f);
    effect->SetGround(0.0f);
    return effect;
}

/// The furthest a step of the effect's particles falls from the kernel's, and
/// how many of them met the ground or came to rest.
struct Apart {
    f32 position = 0.0f, velocity = 0.0f;
    u32 met = 0, rested = 0, steps = 0;
    /// Steps where one met the ground and the other just missed it.
    u32 split = 0;
};
Apart Compare(Effect& effect, const renderer::effects::Sc2ParticleEmitterConfig& config, u32 frames) {
    Apart out;
    for (u32 frame = 0; frame < frames; ++frame) {
        const auto before = States(effect);
        effect.Tick(kDt);
        for (const auto& [id, now] : States(effect)) {
            const auto was = before.find(id);
            if (was == before.end())
                continue;
            ++out.steps;
            const psc2::SpawnedElement e = Stepped(was->second, config);
            const bool met = was->second.rest < 0.0f && was->second.v[2] < 0.0f && now.v[2] >= 0.0f;
            const bool meets = was->second.rest < 0.0f && was->second.v[2] < 0.0f && e.velocity.z >= 0.0f;
            out.met += met ? 1 : 0;
            if (met != meets) {
                ++out.split;
                continue;
            }
            out.rested += was->second.rest < 0.0f && now.rest >= 0.0f ? 1 : 0;
            const f32 p[3] = {e.position.x, e.position.y, e.position.z};
            const f32 v[3] = {e.velocity.x, e.velocity.y, e.velocity.z};
            for (int k = 0; k < 3; ++k) {
                out.position = std::max(out.position, std::fabs(now.p[k] - p[k]));
                out.velocity = std::max(out.velocity, std::fabs(now.v[k] - v[k]));
            }
        }
    }
    return out;
}

/// An emitter another's particles ask: half a second of life, two a second out.
std::shared_ptr<Sc2CornEmitter> Asked(bool world = true) {
    Made made;
    if (!world)
        made.config.additionalFlags = 0;
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.Set(P::Lifetime, {0.5f});
    made.Set(P::SizeAnimation, {0.25f, 0.25f, 0.25f});
    return std::make_shared<Sc2CornEmitter>(made.Emitter());
}

void Clean(const Effect& effect, std::size_t layers) {
    std::string issues;
    for (const std::string& issue : effect.Issues())
        issues += issue + "\n";
    INFO(issues);
    REQUIRE(effect.Issues().empty());
    REQUIRE(effect.LayerCount() == layers);
}

} // namespace

TEST_CASE("SC2 ground: with none under it, a stepped flight is the closed one", "[corn][sc2corn][ground]") {
    for (const f32 drag : {0.0f, 1.5f}) {
        Made made;
        made.config.drag = drag;
        made.config.gravity3 = {1.0f, 0.0f, -4.0f};
        // Sorting alone keeps SC2 off its closed form, which floors the drag
        // and knows no sideways gravity.
        made.config.flags = Bit(PF::Sort);
        auto closed = Build(made.Emitter(), "flight_closed");
        made.config.flags = Bit(PF::CollideTerrain);
        auto stepped = Build(made.Emitter(), "flight_stepped");
        closed->Run(50, kDt);
        stepped->Run(50, kDt);
        RequireClean(*stepped);
        const auto a = closed->Field(kPart, "Position");
        const auto b = stepped->Field(kPart, "Position");
        REQUIRE(a.size() > 10);
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i)
            for (int k = 0; k < 3; ++k)
                CHECK_THAT(b[i][k], WithinAbs(a[i][k], 1e-3));
    }
}

TEST_CASE("SC2 ground: a bounce is the viewer's", "[corn][sc2corn][ground]") {
    const Made made = Thrown();
    auto effect = Over(made.Emitter(), "bounce");
    const Apart apart = Compare(*effect, made.config, 240);
    RequireClean(*effect);
    INFO(apart.position << " " << apart.velocity << " over " << apart.steps << " steps, " << apart.met << " met, "
                        << apart.split << " split, " << apart.rested << " rested");
    CHECK(apart.met > 40);
    CHECK(apart.split * 4 < apart.met);
    CHECK(apart.rested > 5);
    // The effect steps exactly and SC2 by Euler: half of g·dt² in a step, and
    // what that moves the instant of a shallow contact by.
    CHECK(apart.position < 0.01f);
    CHECK(apart.velocity < 0.01f);
    // None is under the ground, and one at rest stays.
    for (const auto& [id, s] : States(*effect)) {
        CHECK(s.p[2] > 0.04f);
        if (s.rest >= 0.0f)
            CHECK(std::fabs(s.v[0]) + std::fabs(s.v[1]) + std::fabs(s.v[2]) == 0.0f);
    }

    // The same check on a bounce that keeps all its speed fails.
    auto wrong = Over(made.Emitter(), "bounce_wrong", {"0.4, 0.5)", "1.0, 0.5)"});
    CHECK(Compare(*wrong, made.config, 120).velocity > 0.5f);
}

TEST_CASE("SC2 ground: an emitter's own frame carries its contacts", "[corn][sc2corn][ground]") {
    Made made = Thrown();
    made.config.additionalFlags = 0;
    Sc2CornEmitter e = made.Emitter();
    auto effect = Build(e, "bounce_local");
    // Turned a quarter about Z and lifted: the ground is 2 under it.
    effect->SetEmitter({{{0.0f, -1.0f, 0.0f, 3.0f}, {1.0f, 0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 1.0f, 2.0f}}});
    effect->SetGround(0.0f);
    effect->Run(240, kDt);
    RequireClean(*effect);
    u32 low = 0;
    for (const Lanes& p : effect->Field(kPart, "Position")) {
        CHECK(p[2] > 0.04f);
        low += p[2] < 0.06f ? 1 : 0;
    }
    CHECK(low > 5);
}

TEST_CASE("SC2 ground: it dies at its last bounce", "[corn][sc2corn][ground]") {
    Made made = Thrown();
    made.config.collisionDieBounce = 2;
    auto effect = Over(made.Emitter(), "last_bounce");
    std::map<u64, u32> bounces;
    std::set<u64> gone;
    for (u32 frame = 0; frame < 170; ++frame) {
        const auto before = States(*effect);
        effect->Tick(kDt);
        const auto now = States(*effect);
        for (const auto& [id, s] : before) {
            const auto found = now.find(id);
            if (found == now.end())
                gone.insert(id);
            else if (s.v[2] < 0.0f && found->second.v[2] > 0.0f)
                ++bounces[id];
        }
    }
    RequireClean(*effect);
    CHECK(gone.size() > 10);
    // Dead with the second, none is seen to leave the ground twice for long.
    for (const u64 id : gone)
        CHECK(bounces[id] >= 1);
    for (const auto& [id, n] : bounces)
        CHECK(n <= 2);
}

TEST_CASE("SC2 ground: a contact asks its child and ends the particle", "[corn][sc2corn][ground]") {
    Made made = Thrown();
    made.config.collisionSpawnIndex = 0;
    made.config.collisionSpawnChance = 1.0f;
    made.config.collisionSpawnMin = 2;
    made.config.collisionSpawnMax = 4;
    made.config.collisionSpawnEnergy = 0.5f;
    Sc2CornEmitter e = made.Emitter();
    e.children.push_back({false, Asked(), "sparks"});
    auto effect = Over(e, "impact");
    u64 parents = 0;
    std::set<u64> gone;
    std::map<u64, u32> of;
    std::set<u64> seen;
    for (u32 frame = 0; frame < 120; ++frame) {
        const auto before = States(*effect);
        effect->Tick(kDt);
        const auto now = States(*effect);
        for (const auto& [id, s] : before)
            if (!now.contains(id) && gone.insert(id).second)
                ++parents;
        const auto ids = effect->Ids(kChild);
        const auto p0 = effect->Field(kChild, "w_qp0");
        const auto v0 = effect->Field(kChild, "w_qv0");
        REQUIRE(p0.size() == ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (!seen.insert(ids[i].first).second)
                continue;
            ++of[ids[i].second];
            CHECK_THAT(p0[i][2], WithinAbs(0.05, 2e-3));
            // Straight up at 2, halved.
            CHECK_THAT(v0[i][2], WithinAbs(1.0, 2e-3));
        }
    }
    Clean(*effect, 4);
    CHECK(parents > 10);
    CHECK(of.size() >= parents);
    std::set<u32> counts;
    for (const auto& [id, n] : of) {
        CHECK((n == 2 || n == 3));
        counts.insert(n);
    }
    CHECK(counts.size() == 2);

    // One that cannot be drawn still ends the particle that asks for it.
    e.children[0].emitter = nullptr;
    auto alone = Over(e, "impact_alone");
    alone->Run(200, kDt);
    RequireClean(*alone);
    for (const auto& [id, s] : States(*alone))
        CHECK(s.p[2] > 0.06f);
}

TEST_CASE("SC2 trail: a request a whole unit of its rate, one held back", "[corn][sc2corn][ground]") {
    Made made;
    made.config.flags |= Bit(PF::SpawnTrailingParticles);
    made.config.trailLinkIndex = 0;
    made.config.trailChance = 1.0f;
    made.config.gravity3 = {0.0f, 0.0f, 0.0f};
    made.Set(P::InitialSpeed, {4.0f});
    made.Set(P::Lifetime, {0.5f});
    made.Set(P::TrailEmissionRate, {24.0f});
    for (const bool world : {true, false}) {
        INFO((world ? "a world child" : "a local child"));
        Sc2CornEmitter e = made.Emitter();
        e.children.push_back({true, Asked(world), "smoke"});
        auto effect = Build(e, world ? "trail" : "trail_local");
        std::map<u64, u32> laid;
        std::set<u64> seen, gone;
        std::set<u64> alive;
        for (u32 frame = 0; frame < 90; ++frame) {
            effect->Tick(kDt);
            std::set<u64> now;
            for (const auto& [self, kicker] : effect->Ids(kPart))
                now.insert(self);
            for (const u64 id : alive)
                if (!now.contains(id))
                    gone.insert(id);
            alive = now;
            const auto ids = effect->Ids(kChild);
            const auto v0 = effect->Field(kChild, "w_qv0");
            const auto p0 = effect->Field(kChild, "w_qp0");
            for (std::size_t i = 0; i < ids.size(); ++i) {
                if (!seen.insert(ids[i].first).second)
                    continue;
                ++laid[ids[i].second];
                // Straight up at 2 times a unit direction, axis by axis, from
                // somewhere along the way up.
                CHECK(std::fabs(v0[i][0]) + std::fabs(v0[i][1]) < 1e-3f);
                CHECK(std::fabs(v0[i][2]) <= 2.001f);
                CHECK(p0[i][2] > 0.05f);
                CHECK(p0[i][2] < 2.1f);
            }
        }
        Clean(*effect, 4);
        CHECK(gone.size() > 10);
        // 24 a second for half a second is twelve, less the one held back; the
        // frame it dies in lays or not.
        for (const u64 id : gone)
            CHECK((laid[id] == 11 || laid[id] == 12 || laid[id] == 10));
    }

    // Half of them lay one.
    made.config.trailChance = 0.5f;
    Sc2CornEmitter e = made.Emitter();
    e.children.push_back({true, Asked(), "smoke"});
    auto some = Build(e, "trail_half");
    some->Run(300, kDt);
    Clean(*some, 4);
    const f32 each = static_cast<f32>(some->Spawned(kChild)) / static_cast<f32>(some->Spawned(kPart));
    CHECK(each > 3.5f);
    CHECK(each < 8.0f);
}

TEST_CASE("SC2 trail: a child's own trail, and one behind what is never seen", "[corn][sc2corn][ground]") {
    Made made;
    made.config.flags |= Bit(PF::SpawnTrailingParticles);
    made.config.trailLinkIndex = 0;
    made.config.trailChance = 1.0f;
    made.Set(P::TrailEmissionRate, {20.0f});
    Sc2CornEmitter middle = made.Emitter();
    middle.children.push_back({true, Asked(), "embers"});
    Sc2CornEmitter e = made.Emitter();
    e.children.push_back({true, std::make_shared<Sc2CornEmitter>(middle), "smoke"});
    e.unseen = true;
    auto effect = Build(e, "trail_twice");
    effect->Run(90, kDt);
    Clean(*effect, 5);
    CHECK(effect->Renderers(kPart).empty());
    CHECK(effect->Renderers(kChild).size() == 1);
    CHECK(effect->Spawned(kChild) > 50);
    CHECK(effect->Spawned(kChild + 1) > effect->Spawned(kChild));
}
