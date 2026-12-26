// Ribbon simulation — Warcraft III's trail and World of Warcraft 12.1's.
//
//   * WC3 regression: the MDX numbers, pinned. A ribbon's shape is a curve
//     nobody eyeballs correctly, so these fail if a refactor moves a vertex.
//   * WoW 12.1: how a trail takes its points, when it lets go of them and how
//     its strip is mapped, each against the disassembly
//     (M2_RIBBON_MDX_DESIGN.md §1).
//   * the service around both.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/ribbon/ribbon_service.h"

#include <cmath>
#include <cstddef>

using namespace whiteout::flakes::renderer::ribbon;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using whiteout::flakes::Matrix44f;
using whiteout::flakes::Vector3f;
using Catch::Approx;

namespace {

/// Behaviour rides on the desc since the C2 split; this keeps the cases reading
/// as "this desc, that dialect" without a two-argument constructor.
RibbonDesc WithBehavior(RibbonDesc d, const RibbonBehavior& b) {
    d.behavior = b;
    return d;
}

RibbonDesc MakeDesc() {
    RibbonDesc d;
    d.edgesPerSecond = 10.0f;
    d.edgeLifespan = 1.0f;
    d.gravity = 0.0f;
    d.rows = 1;
    d.cols = 1;
    return d;
}

RibbonState StateAt(const Vector3f& p, f32 above = 10.0f, f32 below = 10.0f) {
    RibbonState st;
    st.transform = Matrix44f::translation(p);
    st.above = above;
    st.below = below;
    st.alpha = 1.0f;
    st.color = {1, 1, 1};
    st.visibility = 1.0f;
    st.slot = 0;
    return st;
}

// Walk the emitter along +X at a fixed step, one Update per step.
void Sweep(RibbonEmitter& em, i32 steps, f32 dt, f32 dx, i32 slot = 0) {
    for (i32 i = 0; i < steps; ++i) {
        RibbonState st = StateAt({dx * static_cast<f32>(i + 1), 0, 0});
        st.slot = slot;
        em.SetState(st);
        em.Update(dt);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// WC3 regression — the MDX path's own numbers
// ---------------------------------------------------------------------------

TEST_CASE("wc3 ribbon seeds prev and curr from the first state", "[ribbon]") {
    RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    REQUIRE_FALSE(em.PositionSeeded());
    em.SetState(StateAt({0, 0, 0}));
    REQUIRE(em.PositionSeeded());

    // Nothing is emitted before the first Update, and an unseeded emitter
    // cannot emit at all — the client's `posSet` gate.
    REQUIRE(em.Edges().empty());
}

TEST_CASE("wc3 ribbon emits a head every frame plus the rate's edges", "[ribbon]") {
    RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    em.SetState(StateAt({0, 0, 0}));

    // 10 edges/sec at dt = 1/60 buys 0.1667 of an edge per frame, so the
    // emission loop contributes nothing for the first five frames. The MDX
    // path still appends a head each frame and KEEPS it, which is why the
    // count tracks the frame rate rather than the emission rate.
    for (i32 i = 0; i < 5; ++i) {
        em.SetState(StateAt({0.1f * static_cast<f32>(i + 1), 0, 0}));
        em.Update(1.0f / 60.0f);
    }
    REQUIRE(em.Edges().size() == 5);

    // Sixth frame: the carry crosses 1.0, so one interpolated edge lands too.
    em.SetState(StateAt({0.6f, 0, 0}));
    em.Update(1.0f / 60.0f);
    REQUIRE(em.Edges().size() == 7);
}

TEST_CASE("wc3 ribbon retires edges past the lifespan", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 0.5f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wc3()));
    em.SetState(StateAt({0, 0, 0}));

    Sweep(em, 20, 0.1f, 1.0f);
    for (const auto& e : em.Edges())
        REQUIRE(e.age < 0.5f);
    const std::size_t afterTwoSeconds = em.Edges().size();

    // The property worth pinning is that the trail is BOUNDED by the lifespan
    // rather than by how long the emitter has run: twice the runtime, same
    // length. Asserting a particular count instead would pin the frame rate.
    Sweep(em, 20, 0.1f, 1.0f);
    REQUIRE(em.Edges().size() == afterTwoSeconds);
}

TEST_CASE("wc3 ribbon restarts the trail when dt exceeds the lifespan", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 0.3f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wc3()));
    em.SetState(StateAt({0, 0, 0}));
    Sweep(em, 10, 1.0f / 60.0f, 0.1f);
    REQUIRE(em.Edges().size() > 1);

    // A hitch longer than the lifespan: the MDX path throws the whole trail
    // away and re-seeds at the current pose rather than retiring edge by edge.
    em.SetState(StateAt({5, 0, 0}));
    em.Update(0.4f);
    REQUIRE(em.Edges().empty());
}

TEST_CASE("wc3 ribbon uses the 0.25s lifespan floor", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 0.05f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wc3()));
    // Below the floor the MDX path simulates and UV-maps at 0.25s, which is
    // what stops a very short-lived ribbon collapsing to a degenerate strip.
    REQUIRE(em.SimLifespan() == Approx(0.25f));

    RibbonEmitter wow(WithBehavior(d, RibbonBehavior::Wow()));
    // World of Warcraft has no floor.
    REQUIRE(wow.SimLifespan() == Approx(0.05f));
}

TEST_CASE("wc3 ribbon gravity integrates as g*t^2, not 0.5*g*t^2", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.gravity = 10.0f;
    d.edgeLifespan = 100.0f;
    d.edgesPerSecond = 1.0f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wc3()));
    em.SetState(StateAt({0, 0, 0}, 0.0f, 0.0f));

    // One edge, then let it fall for a known total time in uneven steps: the
    // per-step form is g*dt^2 + 2*g*age*dt, which telescopes to g*t^2 only if
    // the age term is present. A half-gravity integrator lands at half this.
    em.SetState(StateAt({1, 0, 0}, 0.0f, 0.0f));
    em.Update(1.0f);
    REQUIRE(em.Edges().size() >= 1);

    const f32 startZ = em.Edges()[0].top.z;
    const f32 startAge = em.Edges()[0].age;
    for (i32 i = 0; i < 4; ++i) {
        em.SetState(StateAt({2.0f + static_cast<f32>(i), 0, 0}, 0.0f, 0.0f));
        em.Update(0.25f);
    }
    const f32 endAge = em.Edges()[0].age;
    const f32 fell = startZ - em.Edges()[0].top.z; // WC3 subtracts from z
    REQUIRE(fell == Approx(d.gravity * (endAge * endAge - startAge * startAge)).epsilon(1e-4));
}

TEST_CASE("wc3 ribbon builds two triangles per edge pair", "[ribbon]") {
    RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    em.SetState(StateAt({0, 0, 0}));
    Sweep(em, 4, 1.0f / 60.0f, 0.1f);

    std::vector<whiteout::flakes::renderer::Vertex> verts;
    const i32 n = em.BuildStrip(verts);
    REQUIRE(n == static_cast<i32>(em.Edges().size() - 1) * 6);
    REQUIRE(static_cast<i32>(verts.size()) == n);

    // The strip is a ribbon, not a fan: every quad's first and fourth vertices
    // are the same lower corner, which is what makes the two triangles share
    // an edge instead of overlapping.
    REQUIRE(verts[1].position.x == Approx(verts[3].position.x));
    REQUIRE(verts[1].position.z == Approx(verts[3].position.z));
}

TEST_CASE("wc3 ribbon maps u from age over the lifespan", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.cols = 2;
    d.rows = 2;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wc3()));
    RibbonState st = StateAt({0, 0, 0});
    st.slot = 3; // row 1, col 1 of a 2x2 sheet
    em.SetState(st);
    Sweep(em, 6, 1.0f / 60.0f, 0.1f, 3);

    std::vector<whiteout::flakes::renderer::Vertex> verts;
    em.BuildStrip(verts);
    REQUIRE_FALSE(verts.empty());
    // Slot 3 of a 2x2 grid starts at (0.5, 0.5) and the head edge is age 0, so
    // the newest column sits exactly on the cell's left edge.
    REQUIRE(verts.back().uv.x == Approx(0.5f));
    REQUIRE(verts[0].uv.y == Approx(0.5f));
}

TEST_CASE("wc3 ribbon holds when invisible and when the rate is zero", "[ribbon]") {
    RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    RibbonState st = StateAt({0, 0, 0});
    st.visibility = 0.0f;
    em.SetState(st);
    em.Update(1.0f / 60.0f);
    REQUIRE(em.Edges().empty());

    RibbonDesc zero = MakeDesc();
    zero.edgesPerSecond = 0.0f;
    RibbonEmitter noRate(WithBehavior(zero, RibbonBehavior::Wc3()));
    noRate.SetState(StateAt({0, 0, 0}));
    noRate.SetState(StateAt({1, 0, 0}));
    noRate.Update(1.0f / 60.0f);
    REQUIRE(noRate.Edges().empty());
}

// ---------------------------------------------------------------------------
// World of Warcraft 12.1
// ---------------------------------------------------------------------------

TEST_CASE("wow ribbon lays a point per update it moved in, whatever the rate", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 100.0f;
    d.edgesPerSecond = 0.0f; // the client never reads it
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    Sweep(em, 60, 1.0f / 60.0f, 0.1f);
    CHECK(em.Edges().size() == 60);
    CHECK(em.Edges().back().age == 0.0f);
    CHECK(em.Edges().front().age == Approx(59.0f / 60.0f));
}

TEST_CASE("wow ribbon's newest point follows an emitter that stands still", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 100.0f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    Sweep(em, 3, 1.0f / 60.0f, 1.0f);
    REQUIRE(em.Edges().size() == 3);
    for (i32 i = 0; i < 30; ++i) {
        em.SetState(StateAt({3, 0, 0}));
        em.Update(1.0f / 60.0f);
    }
    // The point it stopped at, and the one that keeps following it.
    CHECK(em.Edges().size() == 4);

    // Creeping counts once it adds up to a hundredth of a yard.
    for (i32 i = 0; i < 10; ++i) {
        em.SetState(StateAt({3.0f + 0.004f * static_cast<f32>(i + 1), 0, 0}));
        em.Update(1.0f / 60.0f);
    }
    CHECK(em.Edges().size() == 8);
}

TEST_CASE("wow ribbon's trail outlives its visibility", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 0.5f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    Sweep(em, 10, 0.05f, 1.0f);
    const auto length = [&em] {
        std::vector<whiteout::flakes::renderer::Vertex> v;
        if (em.BuildStrip(v) == 0)
            return 0.0f;
        return std::abs(v.back().position.x - v.front().position.x);
    };
    const f32 whole = length();
    CHECK(whole == Approx(9.0f));

    RibbonState off = StateAt({50, 0, 0});
    off.visibility = 0.0f;
    em.SetState(off);
    em.Update(0.25f);
    const f32 later = length();
    CHECK(later > 0.0f);
    CHECK(later < whole);
    // No point was laid while it was off, wherever the emitter went.
    CHECK(em.Edges().back().top.x == Approx(10.0f));
}

TEST_CASE("wow ribbon ends where its lifespan runs out, between two points", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 0.25f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    // One yard every tenth of a second: 0.25 s behind the head is 2.5 yards.
    Sweep(em, 10, 0.1f, 1.0f);
    std::vector<whiteout::flakes::renderer::Vertex> v;
    REQUIRE(em.BuildStrip(v) > 0);
    CHECK(v.front().position.x == Approx(7.5f));
    CHECK(v.back().position.x == Approx(10.0f));
    // One dead point is kept for that, and no more.
    CHECK(em.Edges().size() == 4);
}

TEST_CASE("wow ribbon clears itself over a jump of a hundred yards", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 100.0f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    Sweep(em, 5, 0.1f, 1.0f);
    em.SetState(StateAt({104, 0, 0}));
    em.Update(0.1f);
    CHECK(em.Edges().size() == 6);
    em.SetState(StateAt({205, 0, 0}));
    em.Update(0.1f);
    CHECK(em.Edges().empty());
}

TEST_CASE("wow ribbon gravity lifts", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.gravity = 10.0f;
    d.edgeLifespan = 100.0f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    for (i32 i = 0; i < 5; ++i) {
        em.SetState(StateAt({static_cast<f32>(i), 0, 0}, 0.0f, 0.0f));
        em.Update(0.25f);
    }
    // g t^2 over the second since the first point was let go.
    REQUIRE(em.Edges().front().age == Approx(1.0f));
    CHECK(em.Edges().front().top.z == Approx(10.0f));
}

TEST_CASE("wow ribbon is mapped head to tail by length", "[ribbon]") {
    RibbonDesc d = MakeDesc();
    d.edgeLifespan = 100.0f;
    RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
    // Uneven steps and times: 1, 3 and 6 yards.
    const f32 at[] = {0.0f, 1.0f, 4.0f, 10.0f};
    for (i32 i = 0; i < 4; ++i) {
        em.SetState(StateAt({at[i], 0, 0}));
        em.Update(i == 2 ? 0.5f : 0.1f);
    }
    std::vector<whiteout::flakes::renderer::Vertex> v;
    REQUIRE(em.BuildStrip(v) == 18);
    CHECK(v[0].uv.x == Approx(1.0f));  // the tail
    CHECK(v[6].uv.x == Approx(0.9f));
    CHECK(v[12].uv.x == Approx(0.6f));
    CHECK(v[17].uv.x == Approx(0.0f)); // the head
    // v is 0 above the emitter and 1 below it.
    CHECK(v[0].uv.y == 0.0f);
    CHECK(v[1].uv.y == 1.0f);

    // Shorter than a fifth of a yard, the texture is cut at the head instead.
    RibbonEmitter tiny(WithBehavior(d, RibbonBehavior::Wow()));
    for (i32 i = 0; i < 2; ++i) {
        tiny.SetState(StateAt({0.05f * static_cast<f32>(i), 0, 0}));
        tiny.Update(0.1f);
    }
    v.clear();
    REQUIRE(tiny.BuildStrip(v) == 6);
    CHECK(v.front().uv.x == Approx(1.0f));
    CHECK(v.back().uv.x == Approx(0.75f));
}

// ---------------------------------------------------------------------------
// The service around it
// ---------------------------------------------------------------------------

TEST_CASE("ribbon service keys emitters by model and id", "[ribbon]") {
    RibbonService svc;
    svc.AddEmitter(1, 0, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    svc.AddEmitter(1, 1, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    svc.AddEmitter(2, 0, WithBehavior(MakeDesc(), RibbonBehavior::Wow()));

    REQUIRE(svc.EmitterCount() == 3);
    REQUIRE(svc.HasEmittersForModel(1));
    REQUIRE(svc.HasEmittersForModel(2));
    REQUIRE_FALSE(svc.HasEmittersForModel(3));

    // Two models can hold different dialects at once, which is the whole point
    // of the behaviour living on the emitter rather than on a global.
    REQUIRE_FALSE(svc.GetEmitter(1, 0)->Behavior().pointPerUpdate);
    REQUIRE(svc.GetEmitter(2, 0)->Behavior().pointPerUpdate);

    svc.RemoveModel(1);
    REQUIRE(svc.EmitterCount() == 1);
    REQUIRE_FALSE(svc.HasEmittersForModel(1));
    REQUIRE(svc.GetEmitter(1, 0) == nullptr);
}

TEST_CASE("ribbon service simulates one model at a time", "[ribbon]") {
    RibbonService svc;
    svc.AddEmitter(1, 0, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    svc.AddEmitter(2, 0, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    svc.SetState(1, 0, StateAt({0, 0, 0}));
    svc.SetState(2, 0, StateAt({0, 0, 0}));
    svc.SetState(1, 0, StateAt({1, 0, 0}));
    svc.SetState(2, 0, StateAt({1, 0, 0}));

    svc.SimulateModel(1, 1.0f / 60.0f);
    REQUIRE(svc.EdgeCountForModel(1) > 0);
    // Model 2 was not ticked, so the visibility gate FrameTicker applies per
    // actor really does isolate one model's trail from another's.
    REQUIRE(svc.EdgeCountForModel(2) == 0);
}

TEST_CASE("ribbon service builds geometry per model with local offsets", "[ribbon]") {
    RibbonService svc;
    svc.AddEmitter(7, 0, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    svc.AddEmitter(7, 1, WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
    for (i32 id : {0, 1}) {
        svc.SetState(7, id, StateAt({0, 0, 0}));
        for (i32 i = 0; i < 5; ++i) {
            svc.SetState(7, id, StateAt({0.1f * static_cast<f32>(i + 1), 0, 0}));
            svc.SimulateModel(7, 1.0f / 60.0f);
        }
    }

    std::vector<whiteout::flakes::renderer::Vertex> verts;
    std::vector<RibbonDrawList> lists;
    svc.BuildGeometry(7, RibbonBuildContext{}, verts, lists);

    REQUIRE(lists.size() == 2);
    // Offsets are relative to this call, because the pipeline uploads each
    // actor into its own vertex buffer and binds it before the draw.
    REQUIRE(lists[0].vertexOffset == 0);
    REQUIRE(lists[1].vertexOffset == lists[0].vertexCount);
    REQUIRE(lists[0].vertexCount + lists[1].vertexCount == static_cast<i32>(verts.size()));
    // Emitter order is the map's, so the draw-order tie-break stays a function
    // of the id rather than of a hash.
    REQUIRE(lists[0].emitterId == 0);
    REQUIRE(lists[1].emitterId == 1);
}

TEST_CASE("ribbon desc carries the mdx config through unchanged", "[ribbon]") {
    whiteout::flakes::renderer::effects::RibbonEmitterConfig cfg;
    cfg.textureId = 4;
    cfg.filterMode = 3;
    cfg.rows = 2;
    cfg.cols = 4;
    cfg.unshaded = true;
    cfg.twoSided = false;
    cfg.emission = 25.0f;
    cfg.life = 0.75f;
    cfg.gravity = -3.0f;
    cfg.priorityPlane = 2;

    const RibbonDesc d = DescFromWc3Config(cfg);
    REQUIRE(d.textureId == 4);
    REQUIRE(d.filterMode == 3);
    REQUIRE(d.rows == 2);
    REQUIRE(d.cols == 4);
    REQUIRE(d.unshaded);
    REQUIRE_FALSE(d.twoSided);
    REQUIRE(d.edgesPerSecond == Approx(25.0f));
    REQUIRE(d.edgeLifespan == Approx(0.75f));
    REQUIRE(d.gravity == Approx(-3.0f));
    REQUIRE(d.priorityPlane == 2);
}

// ---------------------------------------------------------------------------
// Model units vs renderer units.
//
// The simulation runs on positions the actor's transform has already scaled,
// but `above`/`below` and `gravity` come off the `.m2` record unscaled. Across
// the corpus those heights run 0.04..6.9 model units (mean 0.6), so at the wow
// profile's 100 an unscaled ribbon draws roughly 1% of its authored width — a
// sub-pixel sliver against a model 200+ renderer units tall. The independent
// check on the factor is WC3's own authoring: its half-widths are ~20 renderer
// units, which is what 0.22 model units becomes.
// ---------------------------------------------------------------------------

TEST_CASE("a ribbon's half-widths are model units and scale to renderer units") {
    const f32 kAbove = 0.25f, kBelow = 0.75f;

    auto widthAfterSweep = [&](f32 unitScale) {
        RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wc3()));
        for (i32 i = 0; i < 4; ++i) {
            RibbonState st = StateAt({static_cast<f32>(i) * 10.0f, 0, 0}, kAbove, kBelow);
            st.unitScale = unitScale;
            em.SetState(st);
            em.Update(0.1f);
        }
        REQUIRE_FALSE(em.Edges().empty());
        // The edge straddles the emitter's vertical axis, which for a pure
        // translation is +Y — so measure the separation, not a chosen component.
        const auto& e = em.Edges().front();
        const f32 dx = e.top.x - e.bot.x, dy = e.top.y - e.bot.y, dz = e.top.z - e.bot.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    SECTION("unscaled, as MDX leaves it") {
        CHECK(widthAfterSweep(1.0f) == Approx(kAbove + kBelow));
    }
    SECTION("at the wow profile's 100") {
        CHECK(widthAfterSweep(100.0f) == Approx((kAbove + kBelow) * 100.0f));
    }
}

TEST_CASE("a wow ribbon's width takes its bone's scale with the model's") {
    RibbonEmitter em(WithBehavior(MakeDesc(), RibbonBehavior::Wow()));
    RibbonState st = StateAt({0, 0, 0}, 0.25f, 0.75f);
    // The bone doubled, in a scene of 100 units a yard.
    st.transform = Matrix44f::scaling({200.0f, 200.0f, 200.0f});
    st.unitScale = 100.0f;
    em.SetState(st);
    em.Update(0.1f);
    REQUIRE(em.Edges().size() == 1);
    CHECK((em.Edges()[0].top - em.Edges()[0].bot).length() == Approx(200.0f));
}

TEST_CASE("ribbon gravity is model units per second squared too") {
    // Same record value under two scales: the fall has to differ by the scale,
    // not stay put. Gravity lives on the desc, which is built at load time with
    // no actor to ask, so this is the reason the factor rides the frame state.
    auto fallAfter = [](f32 unitScale) {
        RibbonDesc d = MakeDesc();
        d.gravity = -2.0f;
        RibbonEmitter em(WithBehavior(d, RibbonBehavior::Wow()));
        for (i32 i = 0; i < 3; ++i) {
            RibbonState st = StateAt({static_cast<f32>(i) * 10.0f, 0, 0}, 0.25f, 0.25f);
            st.unitScale = unitScale;
            em.SetState(st);
            em.Update(0.1f);
        }
        REQUIRE_FALSE(em.Edges().empty());
        return em.Edges().front().top.z;
    };

    const f32 one = fallAfter(1.0f);
    const f32 hundred = fallAfter(100.0f);
    // The vertical axis of a pure translation is +Y, so top.z carries the fall
    // and nothing else. Scaled gravity makes it linear in the factor; an
    // unscaled one would leave both runs falling by the same absolute amount.
    CHECK(one < 0.0f);
    CHECK(hundred == Approx(one * 100.0f));
}

TEST_CASE("a ribbon submits one draw") {
    whiteout::flakes::renderer::effects::RibbonEmitterConfig cfg;
    cfg.emission = 10.0f;
    cfg.life = 1.0f;
    cfg.textureId = 7;

    RibbonService svc;
    svc.AddEmitter(1, 0, WithBehavior(DescFromWc3Config(cfg), RibbonBehavior::Wc3()));
    for (i32 i = 0; i < 4; ++i) {
        svc.SetState(1, 0, StateAt({static_cast<f32>(i) * 10.0f, 0, 0}));
        svc.SimulateModel(1, 0.1f);
    }

    std::vector<whiteout::flakes::renderer::Vertex> verts;
    std::vector<RibbonDrawList> lists;
    svc.BuildGeometry(1, RibbonBuildContext{}, verts, lists);
    REQUIRE(lists.size() == 1);
    CHECK(lists[0].textureId == 7);
    CHECK_FALSE(lists[0].wow.used);
}

TEST_CASE("a wow ribbon's draw carries its three textures and where they scrolled to") {
    whiteout::flakes::renderer::effects::RibbonEmitterConfig cfg;
    cfg.life = 1.0f;
    cfg.textureId = 7;
    cfg.wow.used = true;
    cfg.wow.textureId2 = 8;
    cfg.wow.textureId3 = 9;
    cfg.wow.premultiplied = true;

    const auto drawAfter = [&cfg](i32 updates) {
        RibbonService svc;
        svc.AddEmitter(1, 0, WithBehavior(DescFromWc3Config(cfg), RibbonBehavior::Wow()));
        for (i32 i = 0; i < updates; ++i) {
            RibbonState st = StateAt({static_cast<f32>(i), 0, 0});
            st.uvScale[0] = {2.0f, 1.0f};
            st.uvScroll[0] = {3.0f, 0.0f};
            st.uvScroll[1] = {0.0f, -0.5f};
            svc.SetState(1, 0, st);
            svc.SimulateModel(1, 0.1f);
        }
        std::vector<whiteout::flakes::renderer::Vertex> verts;
        std::vector<RibbonDrawList> lists;
        svc.BuildGeometry(1, RibbonBuildContext{}, verts, lists);
        REQUIRE(lists.size() == 1);
        return lists[0];
    };
    const RibbonDrawList a = drawAfter(4);
    CHECK(a.wow.textureId2 == 8);
    CHECK(a.wow.textureId3 == 9);
    CHECK(a.wow.premultiplied);
    CHECK(a.uvScale[0].x == 2.0f);
    // 1.2 turns, which wraps, and an axis that does not scroll stays at 0.
    CHECK(a.uvOffset[0].x == Approx(0.2f).margin(1e-5));
    CHECK(a.uvOffset[0].y == 0.0f);

    // The second and third start anywhere, the same for the same emitter, and
    // stay there on an axis that does not scroll.
    const RibbonDrawList b = drawAfter(5);
    CHECK(b.uvOffset[1].x == a.uvOffset[1].x);
    CHECK(b.uvOffset[2].x == a.uvOffset[2].x);
    CHECK(b.uvOffset[2].y == a.uvOffset[2].y);
    CHECK(a.uvOffset[1].x > 0.0f);
    CHECK(a.uvOffset[1].x != a.uvOffset[2].x);
    CHECK(std::fmod(a.uvOffset[1].y - b.uvOffset[1].y + 1.0f, 1.0f) == Approx(0.05f).margin(1e-5));
}

TEST_CASE("the sprite-sheet slot indexes U by rows and V by cols") {
    // Initialize @0x100e7cc20 divides U by ROWS and V by COLS (texBox is
    // {0,0,1,1} for every `.m2`), and SetTexSlot indexes U by slot/cols and V
    // by slot%cols — the transpose of the obvious reading. Unobservable in
    // shipped data (all 5293 corpus ribbons are 1x1), so it is pinned here.
    whiteout::flakes::renderer::effects::RibbonEmitterConfig cfg;
    cfg.emission = 10.0f;
    cfg.life = 1.0f;
    cfg.rows = 4; // U is quartered
    cfg.cols = 2; // V is halved

    auto vAt = [&](i32 slot) {
        RibbonEmitter em(WithBehavior(DescFromWc3Config(cfg), RibbonBehavior::Wc3()));
        for (i32 i = 0; i < 4; ++i) {
            RibbonState st = StateAt({static_cast<f32>(i) * 10.0f, 0, 0});
            st.slot = slot;
            em.SetState(st);
            em.Update(0.1f);
        }
        std::vector<whiteout::flakes::renderer::Vertex> out;
        em.BuildStrip(out);
        REQUIRE_FALSE(out.empty());
        return out[0].uv;
    };

    // slot 0 -> row 0, col 0.
    const auto s0 = vAt(0);
    CHECK(s0.y == Approx(0.0f));
    // slot 1 -> row 0, col 1: V advances by 1/cols, U stays put.
    const auto s1 = vAt(1);
    CHECK(s1.y == Approx(0.5f));
    // slot 2 -> row 1, col 0: U advances by 1/rows, V returns to 0.
    const auto s2 = vAt(2);
    CHECK(s2.y == Approx(0.0f));
    CHECK(s2.x == Approx(s0.x + 0.25f));
}

TEST_CASE("an out-of-range sprite slot is clamped into the sheet") {
    // SetTexSlot @0x100e7d460 asserts `slot < m_rows * m_cols`. The slot comes
    // off an animation track, so a bad file must not index outside the sheet.
    whiteout::flakes::renderer::effects::RibbonEmitterConfig cfg;
    cfg.emission = 10.0f;
    cfg.life = 1.0f;
    cfg.rows = 2;
    cfg.cols = 2;

    auto uvFor = [&](i32 slot) {
        RibbonEmitter em(WithBehavior(DescFromWc3Config(cfg), RibbonBehavior::Wc3()));
        for (i32 i = 0; i < 4; ++i) {
            RibbonState st = StateAt({static_cast<f32>(i) * 10.0f, 0, 0});
            st.slot = slot;
            em.SetState(st);
            em.Update(0.1f);
        }
        std::vector<whiteout::flakes::renderer::Vertex> out;
        em.BuildStrip(out);
        REQUIRE_FALSE(out.empty());
        return out[0].uv;
    };

    // Past the end lands on the last cell, not outside the texture.
    CHECK(uvFor(99).x == Approx(uvFor(3).x));
    CHECK(uvFor(99).y == Approx(uvFor(3).y));
    // Negative lands on the first.
    CHECK(uvFor(-5).x == Approx(uvFor(0).x));
    CHECK(uvFor(-5).y == Approx(uvFor(0).y));

    // Every corner stays inside [0,1] whatever the track says.
    for (i32 s : {-100, -1, 0, 3, 4, 1000}) {
        const auto uv = uvFor(s);
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
    }
}
