// ============================================================================
// Diablo IV effects on actors (D4_SUPPORT_PLAN.md P7).
//
// Without the game: the effect player's rules on hand-made plans (an event's
// delay and duration, a looping group's end and cleanup, method 0's draw
// without repeats, a chance of 0, `Inherit HP`, a clip's link and its
// `eOnAnimationEnd`), and a light's normalisation, flicker and outro.
//
// `[install]`: every actor's message events resolve with no unknown payload,
// and 100 of the groups they reach play for 10 s, every child timed out into
// its outro by its `tDuration`, ended by its group's `eOnSequenceEnd`, and a
// looping group starting over; every light reads and shades finite. Without
// an install it skips, and skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_effect_resolver.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_particle_adapter.h"
#include "io/file_content_provider.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/effects/d4_effect_player.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/particle/output/particle_geometry.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/effect.h>
#include <whiteout/sno/d4/game.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
namespace fio = ::whiteout::flakes::io;
namespace fx = ::whiteout::flakes::renderer::effects;
namespace pd4 = ::whiteout::flakes::renderer::particle::d4;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

/// Objects that never end on their own; one in its outro ends after 0.5 s.
class LogHost final : public fx::D4EffectHost {
public:
    struct Object {
        const fio::D4EffectEvent* event = nullptr;
        u32 link = 0;
        f32 start = 0.0f;
        f32 outro = -1.0f;
        f32 removed = -1.0f;
        bool detached = false;
    };
    f32 now = 0.0f;
    std::vector<Object> objects;

    u32 Start(const fx::D4EffectSpawn& s) override {
        objects.push_back({s.event, s.link, now, -1.0f, -1.0f, s.detached});
        return static_cast<u32>(objects.size());
    }
    void Outro(u32 o) override {
        Object& ob = objects[o - 1];
        if (ob.outro < 0.0f)
            ob.outro = now;
    }
    void Remove(u32 o) override {
        Object& ob = objects[o - 1];
        if (ob.removed < 0.0f)
            ob.removed = now;
    }
    void Detach(u32 o) override {
        objects[o - 1].detached = true;
    }
    bool Alive(u32 o) override {
        const Object& ob = objects[o - 1];
        return ob.removed < 0.0f && (ob.outro < 0.0f || now < ob.outro + 0.5f);
    }
};

void Run(fx::D4EffectPlayer& player, LogHost& host, f32 seconds) {
    for (f32 t = 0.0f; t < seconds; t += kDt) {
        host.now += kDt;
        player.Tick(kDt, host);
    }
}

fio::D4EffectEvent Particle(i32 sno, f32 delay = 0.0f, f32 duration = 0.0f) {
    fio::D4EffectEvent e;
    e.kind = fio::D4EffectKind::Particle;
    e.sno = sno;
    e.delay = delay;
    e.duration = duration;
    return e;
}

std::shared_ptr<fio::D4EffectPlan> OneGroup(fio::D4EffectGroupPlan g) {
    auto plan = std::make_shared<fio::D4EffectPlan>();
    plan->groups.push_back(std::move(g));
    return plan;
}

pd4::Path Constant(f32 x, f32 y = 0.0f, f32 z = 0.0f, f32 w = 0.0f) {
    pd4::Path p;
    p.nodes = {{{x, y, z, w}, {x, y, z, w}, 0.0f}};
    return p;
}

/// A white light of @p type, intensity 1, radius 5.
std::shared_ptr<fx::D4LightDesc> WhiteLight(i32 type) {
    auto d = std::make_shared<fx::D4LightDesc>();
    d->type = type;
    d->color = Constant(255, 255, 255, 255);
    d->intensity = Constant(1.0f);
    d->radius = Constant(5.0f);
    return d;
}

/// A white trail of @p type, 0.5 m wide, five segments laid over 0.1 s
/// (N = 8, M = 20), still and unscaled.
std::shared_ptr<pd4::TrailDesc> PlainTrail(i32 type) {
    auto d = std::make_shared<pd4::TrailDesc>();
    d->type = type;
    d->spawnType = 2;
    d->segments = 5;
    d->duration = {0.1f, 0.0f};
    d->systemDuration = {10.0f, 0.0f};
    d->baseWidth = 0.5f;
    d->textureRepeat = 1.0f;
    d->circleSegments = 6;
    d->sineAmplitude = {1.0f, 0.0f};
    const pd4::Path one = Constant(1.0f), white = Constant(255, 255, 255, 255), still = Constant(0, 0, 0);
    d->colorOverTime = d->colorOverLength = white;
    d->alpha = d->alphaOverLength = d->alpha2OverTime = d->alpha2OverLength = one;
    d->distortionOverLength = Constant(0.0f);
    d->intensityOverTime = d->intensityOverLength = one;
    d->gradientOverTime = d->gradientOverLength = one;
    d->scaleOverTime = d->scaleOverLength = one;
    d->sineOverLength = d->sineOverTime = one;
    d->worldVelocityOverTime = d->worldVelocityOverLength = still;
    d->localVelocityOverTime = d->localVelocityOverLength = still;
    d->headLag = Constant(0.0f);
    return d;
}

/// @p links links @p apart along Y, all moving +X at 1 m/s for @p frames.
void Sweep(pd4::Trail& t, i32 links, f32 apart, i32 frames) {
    t.SetUnitScale(1.0f);
    for (i32 f = 1; f <= frames; ++f) {
        std::vector<pd4::Trail::Pose> poses;
        for (i32 j = 0; j < links; ++j)
            poses.push_back({pd4::Quat{}, {static_cast<f32>(f) * kDt, apart * static_cast<f32>(j), 0.0f}});
        t.SetPoses(poses);
        t.Update(kDt, 1.0f);
    }
}

i32 BuildMesh(const flakes::renderer::particle::ParticleEmitter& e, std::vector<flakes::renderer::Vertex>& out) {
    const Matrix44f view = Matrix44f::identity();
    flakes::renderer::particle::BuildGeometryInput in;
    in.worldToView = &view;
    return e.BuildGeometry(in, out);
}

/// A white rope of @p type: four knots of four render points (N = 16), 3 m
/// long, 0.2 m either side, laid straight, still and unscaled.
std::shared_ptr<pd4::RopeDesc> PlainRope(i32 type) {
    auto d = std::make_shared<pd4::RopeDesc>();
    d->type = type;
    d->width = 4;
    d->length = 3.0f;
    d->mass = 1.0f;
    d->textureRepeat = 1.0f;
    d->circleSegments = 6;
    d->systemDuration = {10.0f, 0.0f};
    d->sineWidthAmplitude = {1.0f, 0.0f};
    const pd4::Path one = Constant(1.0f), zero = Constant(0.0f), white = Constant(255, 255, 255, 255),
                    none = Constant(0, 0, 0);
    d->colorOverTime = d->colorOverLength = white;
    d->alpha = d->alphaOverLength = d->alpha2OverTime = d->alpha2OverLength = one;
    d->distortionOverTime = d->distortionOverLength = d->knotValue = zero;
    d->intensityOverTime = d->intensityOverLength = d->gradientOverTime = d->gradientOverLength = one;
    d->widthOverTime = one;
    d->widthOverLength = Constant(0.2f);
    d->sourceUp = d->sourceAlong = d->sourcePerpendicular = zero;
    d->destUp = d->destAlong = d->destPerpendicular = zero;
    d->destStretch = d->sourceFollow = d->destFollow = d->separation = one;
    d->xAmpOverLength = d->yAmpOverLength = d->frequencyOverTime = d->phaseSpeedOverTime = zero;
    d->xAmpOverTime = d->yAmpOverTime = one;
    d->sineWidthOverLength = d->sineWidthOverTime = d->sineOffsetOverLength = d->sineOffsetOverTime = one;
    d->noiseOverLength = zero;
    d->tangentSource = d->tangentDest = d->tangentSourceWorld = d->tangentDestWorld = none;
    return d;
}

/// Link 0 at the origin and link 1 @p apart along X, held for @p frames.
void Hold(pd4::Rope& r, f32 apart, i32 frames) {
    r.SetUnitScale(1.0f);
    for (i32 f = 0; f < frames; ++f) {
        r.SetPoses({{pd4::Quat{}, {0.0f, 0.0f, 0.0f}}, {pd4::Quat{}, {apart, 0.0f, 0.0f}}});
        r.Update(kDt, 1.0f);
    }
}

std::vector<pd4::Rope::Link> TwoLinks() {
    return {pd4::Rope::Link{}, pd4::Rope::Link{}};
}

} // namespace

TEST_CASE("A D4 event starts at its delay and times out into its outro", "[d4][effect]") {
    fio::D4EffectGroupPlan g;
    g.items.push_back({100, {Particle(1, 0.5f, 1.0f)}});
    g.items.push_back({100, {Particle(2)}});
    fx::D4EffectPlayer player;
    player.Bind(OneGroup(g), 7);
    LogHost host;
    player.PlayGroup(0, host);
    // Method 2: the undelayed item at once, the other half a second later.
    REQUIRE(host.objects.size() == 1);
    CHECK(host.objects[0].event->sno == 2);
    Run(player, host, 3.0f);
    REQUIRE(host.objects.size() == 2);
    const auto& timed = host.objects[1];
    CHECK(timed.event->sno == 1);
    CHECK(std::abs(timed.start - 0.5f) <= kDt);
    CHECK(std::abs(timed.outro - 1.5f) <= 2 * kDt);
    // Gone once its outro has run, and the untimed one is never asked to end.
    CHECK(timed.removed > timed.outro);
    CHECK(host.objects[0].outro < 0.0f);
}

TEST_CASE("A looping D4 group ends, cleans up and starts over", "[d4][effect]") {
    fio::D4EffectGroupPlan g;
    g.duration = 1.0f;
    g.flags = 0x8;
    fio::D4EffectEvent deleted = Particle(1);
    deleted.cleanup.onSequenceEnd = 1;
    fio::D4EffectEvent outro = Particle(2);
    outro.cleanup.onSequenceEnd = 2;
    fio::D4EffectEvent kept = Particle(3);
    g.items.push_back({0, {deleted, outro, kept}});
    fx::D4EffectPlayer player;
    player.Bind(OneGroup(g), 7);
    LogHost host;
    player.PlayGroup(0, host);
    Run(player, host, 2.5f);
    // Three laps started: at 0, 1 and 2.
    REQUIRE(host.objects.size() == 9);
    for (usize lap = 0; lap < 2; ++lap) {
        const auto* o = &host.objects[lap * 3];
        CHECK(std::abs(o[0].start - static_cast<f32>(lap)) <= 2 * kDt);
        CHECK(std::abs(o[0].removed - static_cast<f32>(lap + 1)) <= 2 * kDt);
        CHECK(std::abs(o[1].outro - static_cast<f32>(lap + 1)) <= 2 * kDt);
        CHECK(o[2].outro < 0.0f);
        CHECK(o[2].removed < 0.0f);
    }
}

TEST_CASE("D4 method 0 draws every item before one repeats", "[d4][effect]") {
    fio::D4EffectGroupPlan g;
    g.weightMethod = 0;
    g.flags = 0x1;
    for (i32 i = 0; i < 4; ++i)
        g.items.push_back({static_cast<u32>(10 + i), {Particle(i)}});
    fx::D4EffectPlayer player;
    player.Bind(OneGroup(g), 99);
    LogHost host;
    for (int round = 0; round < 3; ++round) {
        std::vector<i32> seen;
        for (int k = 0; k < 4; ++k) {
            player.PlayGroup(0, host);
            seen.push_back(host.objects.back().event->sno);
        }
        std::sort(seen.begin(), seen.end());
        CHECK(seen == std::vector<i32>{0, 1, 2, 3});
    }
}

TEST_CASE("A D4 event with no chance never plays; Inherit HP takes its group's link", "[d4][effect]") {
    auto plan = std::make_shared<fio::D4EffectPlan>();
    fio::D4EffectGroupPlan inner;
    fio::D4EffectEvent inherit = Particle(5);
    inherit.links[0] = {fio::kD4HardpointInherit, 0};
    fio::D4EffectEvent never = Particle(6);
    never.chance = 0.0f;
    inner.items.push_back({0, {inherit, never}});
    plan->groups.push_back(inner);
    fio::D4EffectGroupPlan outer;
    fio::D4EffectEvent add;
    add.kind = fio::D4EffectKind::Group;
    add.group = 0;
    add.links[0] = {1234u, 0};
    outer.items.push_back({0, {add}});
    plan->groups.push_back(outer);
    fx::D4EffectPlayer player;
    player.Bind(plan, 3);
    LogHost host;
    player.PlayGroup(1, host);
    Run(player, host, 1.0f);
    REQUIRE(host.objects.size() == 1);
    CHECK(host.objects[0].event->sno == 5);
    CHECK(host.objects[0].link == 1234u);
}

TEST_CASE("A D4 clip's group takes its link and ends with the clip", "[d4][effect]") {
    fio::D4EffectGroupPlan g;
    fio::D4EffectEvent e = Particle(1);
    e.links[0] = {42u, 0};
    e.cleanup.onAnimationEnd = 1;
    g.items.push_back({0, {e}});
    fx::D4EffectPlayer player;
    player.Bind(OneGroup(g), 3);
    LogHost host;
    const u32 id = player.PlayClipGroup(0, 2.0f, 777u, 1.0f, host);
    REQUIRE(host.objects.size() == 1);
    CHECK(host.objects[0].link == 777u);
    Run(player, host, 0.5f);
    player.EndClipGroup(id, host);
    CHECK(std::abs(host.objects[0].removed - 0.5f) <= kDt);
    player.Tick(kDt, host);
    CHECK(player.InstanceCount() == 0);
}

TEST_CASE("A D4 light linearises its colour and divides by its shape's solid angle", "[d4][effect][light]") {
    constexpr f32 kPi = 3.14159265f;
    auto point = WhiteLight(1);
    point->sourceRadius = Constant(0.5f);
    point->width = Constant(3.0f);
    const fx::D4LightParams p = fx::D4EffectLight(point, 1).Eval(2.0f);
    CHECK(std::abs(p.color.x - 1.0f / (4.0f * kPi)) < 1e-6f);
    CHECK(p.radius == 10.0f);
    CHECK(p.sourceRadius == 1.0f);
    CHECK(p.halfWidth == 1.5f);
    CHECK(p.exponent == 0.0f);

    auto grey = WhiteLight(3);
    grey->color = Constant(128, 128, 128, 255);
    const f32 lin = std::pow(128.0f / 255.0f, 2.2f);
    CHECK(std::abs(fx::D4EffectLight(grey, 1).Eval(1.0f).color.y - lin / (4.0f * kPi)) < 1e-6f);

    // A spot's cone, its hotspot kept 0.01 inside the falloff.
    auto spot = WhiteLight(2);
    spot->falloff = Constant(kPi / 3.0f);
    spot->hotspot = Constant(2.0f);
    const fx::D4LightParams s = fx::D4EffectLight(spot, 1).Eval(1.0f);
    CHECK(std::abs(s.color.z - 1.0f / kPi) < 1e-5f);
    CHECK(std::abs(s.cosOuter - 0.5f) < 1e-6f);
    CHECK(std::abs(s.cosInner - std::cos(kPi / 3.0f - 0.01f)) < 1e-6f);

    // The exponent only without the inverse square.
    auto old = WhiteLight(1);
    old->inverseSquared = false;
    old->exponent = Constant(8.0f);
    CHECK(fx::D4EffectLight(old, 1).Eval(1.0f).exponent == 8.0f);

    // dwAffectsFlags 0x2 keeps the intensity as written.
    auto raw = WhiteLight(1);
    raw->affectsFlags = 0x2u;
    CHECK(fx::D4EffectLight(raw, 1).Eval(1.0f).color.x == 1.0f);
}

TEST_CASE("A D4 light flickers on the game's hash and decays between draws", "[d4][effect][light]") {
    auto d = WhiteLight(1);
    d->flickerAmount[0] = 0.25f;
    d->flickerAmount[1] = 0.5f;
    d->flickerDelay[0] = 0.2f;
    fx::D4EffectLight a(d, 7), b(d, 7);
    const f32 white = a.Eval(1.0f).color.x;
    a.Tick(0.1f, 0.1f);
    b.Tick(0.1f, 0.1f);
    // `Light_EvalStateParams`: base + u32(1791398085 (id + ms) + 666) 2^-32 spread.
    const f32 amount = 0.25f + static_cast<f32>((7u + 100u) * 1791398085u + 666u) * 2.3283064e-10f * 0.5f;
    CHECK(std::abs(a.Eval(1.0f).color.x - white * (1.0f - amount)) < 1e-6f);
    CHECK(a.Eval(1.0f).color.x == b.Eval(1.0f).color.x);
    // Until the next draw, 0.2 s on, the amount decays by 0.9 a second.
    a.Tick(0.1f, 0.2f);
    CHECK(std::abs(a.Eval(1.0f).color.x - white * (1.0f - amount * std::pow(0.9f, 0.1f))) < 1e-6f);
}

TEST_CASE("A D4 light ends with its outro, or at its duration without 0x800", "[d4][effect][light]") {
    auto d = WhiteLight(1);
    d->instanceFlags = 0x800u;
    d->systemDuration = 3.0f;
    d->outroDuration = 0.5f;
    fx::D4EffectLight l(d, 1);
    l.Tick(30.0f, 30.0f);
    CHECK_FALSE(l.Finished());
    l.Outro();
    l.Tick(0.25f, 30.25f);
    CHECK_FALSE(l.Finished());
    l.Tick(0.3f, 30.55f);
    CHECK(l.Finished());

    // A flash goes at its duration, with no outro.
    auto flash = WhiteLight(1);
    flash->systemDuration = 0.3f;
    flash->outroDuration = 0.5f;
    fx::D4EffectLight f(flash, 1);
    f.Tick(0.25f, 0.25f);
    CHECK_FALSE(f.Finished());
    f.Tick(0.1f, 0.35f);
    CHECK(f.Finished());
}

TEST_CASE("A D4 trail by time is as long as its duration's travel, head first", "[d4][effect][trail]") {
    pd4::Trail t(PlainTrail(2), 7, {pd4::Trail::Link{}});
    Sweep(t, 1, 0.0f, 60);
    REQUIRE(t.Points().size() == 20);
    CHECK(t.UsedKnots() == 7);
    // Five segments of 0.02 s at 1 m/s, whatever the head's fraction.
    CHECK(std::fabs(t.Length() - 0.1f) < 0.01f);
    const auto& p = t.Points();
    CHECK(std::fabs(p.front().pos[0].x - 1.0f) < 1e-5f);
    CHECK(p.front().dist == 0.0f);
    CHECK(std::fabs(p.back().dist - 1.0f) < 1e-5f);
    for (usize i = 1; i < p.size(); ++i)
        CHECK(p[i].pos[0].x <= p[i - 1].pos[0].x + 1e-6f);
    CHECK(t.TailTravel() > 0.8f);

    // Camera-facing: three vertices a point, 4M - 4 triangles; across the
    // screen's X motion, so 0.25 m either side along the view's up.
    std::vector<flakes::renderer::Vertex> v;
    REQUIRE(BuildMesh(t, v) == (4 * 20 - 4) * 3);
    f32 maxY = 0.0f;
    for (const auto& x : v)
        maxY = std::max(maxY, std::fabs(x.position.y));
    CHECK(std::fabs(maxY - 0.25f) < 1e-4f);
    // U runs from 1 - repeat at the head to 1 at the tail.
    f32 lo = 2.0f, hi = -1.0f;
    for (const auto& x : v) {
        lo = std::min(lo, x.uv.y);
        hi = std::max(hi, x.uv.y);
    }
    CHECK(lo == 0.0f);
    CHECK(std::fabs(hi - 1.0f) < 1e-5f);
}

TEST_CASE("A D4 trail by distance lays a knot each length / segments", "[d4][effect][trail]") {
    auto d = PlainTrail(0);
    d->spawnType = 1;
    d->length = {1.0f, 0.0f};
    pd4::Trail t(d, 7, {pd4::Trail::Link{}});
    // 59/60 m after the first frame: four knots of 0.2 m, past the head's.
    Sweep(t, 1, 0.0f, 60);
    CHECK(t.UsedKnots() == 6);
}

TEST_CASE("A D4 trail expires without an outro, or winds down in one", "[d4][effect][trail]") {
    auto d = PlainTrail(2);
    d->systemDuration = {0.5f, 0.0f};
    d->outroDuration = 0.25f;
    pd4::Trail a(d, 7, {pd4::Trail::Link{}});
    Sweep(a, 1, 0.0f, 29);
    CHECK_FALSE(a.Finished());
    Sweep(a, 1, 0.0f, 2);
    CHECK(a.Finished());

    auto forever = std::make_shared<pd4::TrailDesc>(*d);
    forever->flags = 1;
    pd4::Trail b(forever, 7, {pd4::Trail::Link{}});
    Sweep(b, 1, 0.0f, 120);
    CHECK_FALSE(b.Finished());
    b.StartOutro();
    Sweep(b, 1, 0.0f, 14);
    CHECK_FALSE(b.Finished());
    Sweep(b, 1, 0.0f, 2);
    CHECK(b.Finished());
}

TEST_CASE("Each D4 trail type draws its static index topology", "[d4][effect][trail]") {
    const auto count = [](i32 type, i32 links) {
        std::vector<pd4::Trail::Link> l(static_cast<usize>(links));
        pd4::Trail t(PlainTrail(type), 7, l);
        Sweep(t, links, 0.1f, 60);
        std::vector<flakes::renderer::Vertex> v;
        return BuildMesh(t, v);
    };
    constexpr i32 M = 20;
    CHECK(count(0, 1) == (4 * M - 4) * 3);
    CHECK(count(0, 3) == (4 * M - 4) * 2 * 3);
    CHECK(count(1, 1) == (8 * M - 8) * 3);
    CHECK(count(1, 2) == (8 * M - 8) * 3);
    CHECK(count(2, 3) == (4 * M - 4) * 3);
    CHECK(count(3, 1) == (2 * (M - 1) * 7 - 2) * 3);
}

TEST_CASE("A D4 rope lays its knots straight between its links and curves through them", "[d4][effect][rope]") {
    pd4::Rope r(PlainRope(0), 7, TwoLinks());
    Hold(r, 3.0f, 2);
    REQUIRE(r.Knots() == 4);
    REQUIRE(r.Points().size() == 16);
    for (i32 k = 0; k < 4; ++k) {
        CHECK(std::fabs(r.KnotPos(k).x - static_cast<f32>(k)) < 1e-6f);
        CHECK(r.KnotPos(k).z == 0.0f);
    }
    // Catmull-Rom through evenly spaced knots on a line stays on it.
    CHECK(std::fabs(r.TotalLength() - 3.0f) < 1e-4f);
    for (const auto& p : r.Points()) {
        CHECK(p.width == 0.2f);
        CHECK(p.c0 == std::array<u8, 4>{255, 255, 255, 255});
    }

    // The ribbon lies across link 0's up and the rope: 0.2 m either side
    // along Y, V from 1 at link 0 to 0 at link 1.
    std::vector<flakes::renderer::Vertex> v;
    REQUIRE(BuildMesh(r, v) == 15 * 4 * 3);
    f32 maxY = 0.0f, maxZ = 0.0f, lo = 2.0f, hi = -1.0f;
    for (const auto& x : v) {
        maxY = std::max(maxY, std::fabs(x.position.y));
        maxZ = std::max(maxZ, std::fabs(x.position.z));
        lo = std::min(lo, x.uv.y);
        hi = std::max(hi, x.uv.y);
    }
    CHECK(std::fabs(maxY - 0.2f) < 1e-6f);
    CHECK(maxZ == 0.0f);
    CHECK(std::fabs(lo) < 1e-5f);
    CHECK(hi == 1.0f);
}

TEST_CASE("A D4 rope's link without a hardpoint lies its length along the link before", "[d4][effect][rope]") {
    std::vector<pd4::Rope::Link> links = TwoLinks();
    links[1].placed = false;
    pd4::Rope r(PlainRope(0), 7, links);
    Hold(r, 10.0f, 2);
    REQUIRE(r.Knots() == 4);
    CHECK(std::fabs(r.KnotPos(3).x - 3.0f) < 1e-6f);
}

TEST_CASE("A D4 rope on a chain sags under gravity between its pinned ends", "[d4][effect][rope]") {
    auto d = PlainRope(0);
    d->width = 8;
    d->length = 4.0f;
    d->simulated = true;
    d->physics.flags = 6;
    d->physics.gravityMultiplier = 1.0f;
    d->physics.maxIterations = 8;
    d->physics.dragCoeff = 0.05f;
    pd4::Rope r(d, 7, TwoLinks());
    Hold(r, 3.0f, 300);
    REQUIRE(r.Knots() == 8);
    CHECK(r.KnotPos(0).x == 0.0f);
    CHECK(r.KnotPos(0).z == 0.0f);
    CHECK(r.KnotPos(7).x == 3.0f);
    CHECK(r.KnotPos(7).z == 0.0f);
    CHECK(r.KnotPos(4).z < -0.3f);
    CHECK(r.KnotPos(4).z > -3.0f);

    // Laid out, the same rope has no gravity.
    d->simulated = false;
    pd4::Rope still(d, 7, TwoLinks());
    Hold(still, 3.0f, 300);
    CHECK(still.KnotPos(4).z == 0.0f);
}

TEST_CASE("A D4 rope ends at its duration, or winds down in its outro", "[d4][effect][rope]") {
    auto d = PlainRope(0);
    d->systemDuration = {0.5f, 0.0f};
    d->outroDuration = 0.25f;
    pd4::Rope a(d, 7, TwoLinks());
    Hold(a, 3.0f, 29);
    CHECK_FALSE(a.Finished());
    Hold(a, 3.0f, 3);
    CHECK(a.Finished());

    auto looped = std::make_shared<pd4::RopeDesc>(*d);
    looped->flags = 8;
    pd4::Rope b(looped, 7, TwoLinks());
    Hold(b, 3.0f, 120);
    CHECK_FALSE(b.Finished());
    b.StartOutro();
    Hold(b, 3.0f, 14);
    CHECK_FALSE(b.Finished());
    Hold(b, 3.0f, 2);
    CHECK(b.Finished());
}

TEST_CASE("Each D4 rope type draws its static index topology", "[d4][effect][rope]") {
    const auto count = [](i32 type) {
        pd4::Rope r(PlainRope(type), 7, TwoLinks());
        Hold(r, 3.0f, 2);
        std::vector<flakes::renderer::Vertex> v;
        return BuildMesh(r, v);
    };
    constexpr i32 N = 16;
    CHECK(count(0) == (N - 1) * 4 * 3);
    CHECK(count(1) == (N - 1) * 8 * 3);
    CHECK(count(2) == (N - 1) * 4 * 3);
    CHECK(count(3) == (2 * (N - 1) * 7 - 2) * 3);
}

TEST_CASE("Diablo IV actors' effects resolve and play", "[d4][effect][install]") {
    flakes::io::FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    flakes::io::FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    flakes::io::D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);

    // Every actor's every message, into one plan.
    auto plan = std::make_shared<fio::D4EffectPlan>();
    usize actors = 0, events = 0, creates = 0;
    for (const auto& e : game->toc().entriesForGroup(sno::SnoGroup::Actor)) {
        const auto actor = game->actor(e.snoId);
        if (!actor)
            continue;
        ++actors;
        for (i32 key : fio::D4MessageKeys(*actor)) {
            const auto out = fio::ResolveD4Message(*game, *plan, actor->events, key);
            events += out.size();
            if (key == fio::kD4MsgCreate)
                creates += out.size();
        }
    }
    std::printf("[d4 effects] %zu actors, %zu events kept (%zu on creation), %zu groups\n", actors, events, creates,
                plan->groups.size());
    for (const auto& [what, n] : plan->dropped)
        if (n >= 1000)
            std::printf("  dropped %s: %d\n", what.c_str(), n);
    CHECK(actors > 2000);
    CHECK(plan->groups.size() > 1000);
    CHECK(plan->unknown == 0);

    // Each event's group, to judge what the player did with it.
    std::map<const fio::D4EffectEvent*, i32> groupOf;
    for (usize g = 0; g < plan->groups.size(); ++g)
        for (const auto& item : plan->groups[g].items)
            for (const auto& ev : item.events)
                groupOf[&ev] = static_cast<i32>(g);

    // 100 groups, each in its own player for 10 s: a third that loop, a third
    // that end, the rest across the table.
    std::vector<usize> sample, ending, other;
    for (usize g = 0; g < plan->groups.size(); ++g) {
        const fio::D4EffectGroupPlan& gp = plan->groups[g];
        const bool ends = gp.duration > 0.0f && gp.duration < 4.0f;
        if (ends && (gp.flags & 0x8u) && sample.size() < 33)
            sample.push_back(g);
        else
            (ends ? ending : other).push_back(g);
    }
    for (usize i = 0; i < ending.size() && sample.size() < 66; i += std::max<usize>(1, ending.size() / 33))
        sample.push_back(ending[i]);
    const usize need = 100 - sample.size();
    for (usize i = 0; i < other.size() && sample.size() < 100; i += std::max<usize>(1, other.size() / need))
        sample.push_back(other[i]);
    CHECK(sample.size() == 100);
    usize played = 0, made = 0, timed = 0, ended = 0, looped = 0;
    for (usize g : sample) {
        ++played;
        const fio::D4EffectGroupPlan& gp = plan->groups[g];
        fx::D4EffectPlayer player;
        player.Bind(plan, static_cast<u32>(g));
        LogHost host;
        player.PlayGroup(static_cast<i32>(g), host);
        Run(player, host, 10.0f);
        CHECK(host.objects.size() < 5000);
        made += host.objects.size();
        // The group's own end, at its longest loop delay.
        const f32 end = gp.duration + std::max(0.0f, gp.loopDelay.a + std::max(0.0f, gp.loopDelay.b));
        const bool ends = gp.duration > 0.0f && end < 9.0f;
        const bool loops = ends && (gp.flags & 0x8u);
        bool restarted = false, firstLap = false;
        for (const auto& o : host.objects) {
            const auto it = groupOf.find(o.event);
            const bool own = it != groupOf.end() && it->second == static_cast<i32>(g);
            // `tDuration`: into its outro when it runs out, unless something ended it first.
            if (o.event->duration > 0.0f && !o.event->spawn) {
                ++timed;
                const f32 due = o.start + o.event->duration + 2 * kDt;
                if (host.now > due) {
                    const f32 first = o.outro < 0.0f ? o.removed : (o.removed < 0.0f ? o.outro : std::min(o.outro, o.removed));
                    CHECK(first >= 0.0f);
                    CHECK(first <= due);
                }
            }
            if (!own || !ends)
                continue;
            firstLap |= o.start < gp.duration - kDt;
            restarted |= o.start >= gp.duration - kDt;
            // `eOnSequenceEnd` at the group's end (or a later lap's).
            const i32 rule = o.event->cleanup.onSequenceEnd;
            if (o.start < gp.duration - kDt && (rule == 1 || rule == 2)) {
                ++ended;
                const f32 at = rule == 1 ? o.removed : o.outro;
                const bool earlier = o.outro >= 0.0f || o.removed >= 0.0f;
                CHECK(earlier);
                CHECK(at <= end + 2 * kDt);
            }
        }
        if (loops && firstLap) {
            ++looped;
            CHECK(restarted);
        }
    }
    std::printf("[d4 effects] %zu groups played: %zu objects, %zu timed, %zu ended by their group, %zu looping\n",
                played, made, timed, ended, looped);
    CHECK(made > 0);
    CHECK(timed > 0);

    // Every light shades finite through its cycle, and most light at some point of it.
    usize lights = 0, lit = 0, kept = 0;
    for (const auto& e : game->toc().entriesForGroup(sno::SnoGroup::Light)) {
        const auto light = game->light(e.snoId);
        if (!light)
            continue;
        ++lights;
        fx::D4EffectLight l(flakes::io::BuildD4LightDesc(*light), e.snoId);
        const f32 step = (light->systemDuration > 0.0f ? light->systemDuration : 1.0f) / 8.0f;
        bool on = false;
        for (i32 k = 1; k <= 8; ++k) {
            l.Tick(step, step * static_cast<f32>(k));
            const fx::D4LightParams p = l.Eval(1.0f);
            CHECK(std::isfinite(p.color.x + p.color.y + p.color.z + p.radius + p.cosOuter + p.cosInner));
            on = on || (p.radius > 0.0f && p.color.x + p.color.y + p.color.z > 0.0f);
        }
        lit += on;
        l.Tick(step, step * 9.0f);
        kept += !l.Finished();
    }
    std::printf("[d4 effects] %zu lights, %zu lit with a reach, %zu kept past their duration\n", lights, lit, kept);
    CHECK(lights > 3000);
    CHECK(lit * 10 > lights * 9);
    CHECK(kept > 2000);

    // Every rope held 2 m apart for 2 s stays finite; those alive draw.
    usize ropes = 0, chains = 0, alive = 0, drawn = 0;
    for (const auto& e : game->toc().entriesForGroup(sno::SnoGroup::Rope)) {
        const auto rope = game->rope(e.snoId);
        if (!rope)
            continue;
        ++ropes;
        std::optional<sno::d4::Physics> physics;
        if (rope->physics > 0)
            physics = game->physics(rope->physics);
        auto desc = flakes::io::BuildD4RopeDesc(*rope, physics ? &*physics : nullptr);
        chains += desc->simulated;
        pd4::Rope r(desc, static_cast<u32>(e.snoId), TwoLinks());
        Hold(r, 2.0f, 120);
        bool finite = true;
        for (const auto& p : r.Points())
            finite = finite && std::isfinite(p.pos.x + p.pos.y + p.pos.z + p.width + p.offset);
        CHECK(finite);
        if (r.Finished())
            continue;
        ++alive;
        std::vector<flakes::renderer::Vertex> v;
        drawn += BuildMesh(r, v) > 0;
    }
    std::printf("[d4 effects] %zu ropes (%zu on a chain), %zu alive after 2 s, %zu of them drawn\n", ropes, chains,
                alive, drawn);
    CHECK(ropes > 900);
    CHECK(chains > 50);
}

TEST_CASE("A D4 actor's effects add whole actors, each in the look they name", "[d4][effect][install]") {
    flakes::io::FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    flakes::io::FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    flakes::io::D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);

    // The Fallen Shaman's creation adds his staff, an actor of its own.
    const sno::TocEntry* shamanEntry = game->find(sno::SnoGroup::Actor, "fallen_shaman");
    const sno::TocEntry* staffEntry = game->find(sno::SnoGroup::Actor, "fallen_shaman_staff");
    REQUIRE(shamanEntry);
    REQUIRE(staffEntry);
    const auto shaman = fio::D4ModelAdapter::LoadBySno(shamanEntry->snoId, cache);
    REQUIRE(shaman);
    const auto& payloads = shaman->ActorPayloads();
    CHECK(std::any_of(payloads.begin(), payloads.end(),
                      [&](const auto& p) { return p.snoId == staffEntry->snoId && p.lookHash == 0; }));
    CHECK(fio::D4ModelAdapter::LoadBySno(staffEntry->snoId, cache) != nullptr);

    // A look the event names overrides the actor's default.
    bool overridden = false;
    for (const auto& e : game->toc().entriesForGroup(sno::SnoGroup::Actor)) {
        const auto actor = game->actor(e.snoId);
        if (!actor)
            continue;
        for (const auto& m : actor->events)
            for (const auto& ev : m.events) {
                const auto* o = std::get_if<sno::d4::AddObjectEvent>(&ev.data);
                if (overridden || !o || o->group != static_cast<i32>(sno::SnoGroup::Actor) || o->lookHash == 0)
                    continue;
                const auto plain = fio::D4ModelAdapter::LoadBySno(o->sno, cache);
                const auto looked = fio::D4ModelAdapter::LoadBySno(o->sno, cache, o->lookHash);
                if (!plain || !looked || plain->Look() == looked->Look())
                    continue;
                CHECK(looked->Look() == looked->Appearance().findLook(o->lookHash));
                overridden = true;
            }
        if (overridden)
            break;
    }
    CHECK(overridden);
}
