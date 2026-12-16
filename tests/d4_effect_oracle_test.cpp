// ============================================================================
// Diablo IV effects against the game (D4_SUPPORT_PLAN.md P7.6).
//
// `tests/data/d4/effect_golden.json` holds Diablo IV.exe 3.3.0's own answers,
// recorded under Unicorn by `tools/d4_oracle/record_effect.py` (git-ignored,
// with the image), on synthetic inputs: a trail's Catmull-Rom point, and a
// light's state and flicker. The runtime must give the same bits, but where
// the CRT's powf or cosf is taken (the colour, the flicker's decay, the
// spot's solid angle): there it may sit a few ulps off.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "oracle_golden.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/effects/d4_effect_player.h"
#include "renderer/particle/d4/d4_trail.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace ::whiteout;
namespace pd4 = ::whiteout::flakes::renderer::particle::d4;
namespace fx = ::whiteout::flakes::renderer::effects;
using wdx_golden::Value;

namespace {

u32 Hex(const Value& v) {
    return static_cast<u32>(std::strtoul(v.S().c_str(), nullptr, 16));
}

u32 BitsOf(f32 f) {
    u32 b = 0;
    std::memcpy(&b, &f, 4);
    return b;
}

f32 FromBits(u32 b) {
    f32 f = 0.0f;
    std::memcpy(&f, &b, 4);
    return f;
}

const Value& Golden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_EFFECT_GOLDEN);
    return *doc;
}

// Counts the rows that differ and prints the first few (WDX_ORACLE_SHOW sets
// how many).
struct Tally {
    const char* what;
    int rows = 0, bad = 0;
    int show = std::getenv("WDX_ORACLE_SHOW") ? std::atoi(std::getenv("WDX_ORACLE_SHOW")) : 6;
    void Check(bool same, const std::string& detail) {
        ++rows;
        if (same)
            return;
        if (bad++ < show)
            std::printf("%s row %d: %s\n", what, rows - 1, detail.c_str());
    }
    ~Tally() {
        std::printf("%s: %d of %d rows differ\n", what, bad, rows);
    }
};

// The distance in ulps between two finite floats of one sign.
u32 Ulps(f32 a, f32 b) {
    const u32 x = BitsOf(a), y = BitsOf(b);
    if ((x ^ y) & 0x80000000u)
        return x == y ? 0u : 0xFFFFFFFFu;
    return x > y ? x - y : y - x;
}

std::string Hex8(u32 v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

Vector4f Lane(const Value& v) {
    Vector4f out{0, 0, 0, 0};
    f32* c[4] = {&out.x, &out.y, &out.z, &out.w};
    for (std::size_t i = 0; i < v.Size() && i < 4; ++i)
        *c[i] = v[i].F();
    return out;
}

pd4::Path ReadPath(const Value& v) {
    pd4::Path p;
    p.loopStart = v["loop"][0].F();
    p.loopEnd = v["loop"][1].F();
    p.distribution = v["distribution"].I();
    p.minMax = v["minMax"].I();
    p.flags = v["flags"].U();
    for (const auto& sp : v["scalars"].A()) {
        const Value& s = *sp;
        pd4::Scalar sc;
        sc.function = s["function"].I();
        sc.flags = s["flags"].U();
        sc.inA = s["in"][0].F();
        sc.inB = s["in"][1].F();
        sc.remapA = s["remap"][0].F();
        sc.remapB = s["remap"][1].F();
        sc.easing = s["easing"].I();
        p.scalars.push_back(sc);
    }
    for (const auto& n : v["nodes"].A())
        p.nodes.push_back({Lane((*n)["min"]), Lane((*n)["max"]), (*n)["time"].F()});
    return p;
}

pd4::EvalCtx ReadCtx(const Value& v) {
    pd4::EvalCtx c;
    c.looped = v["looped"].I() != 0;
    c.time = v["time"].F();
    c.period = v["period"].F();
    c.outroWeight = v["outroWeight"].F();
    c.outroT = v["outroT"].F();
    c.outro = v["outro"].I() != 0;
    c.vec = {v["vec"][0].F(), v["vec"][1].F(), v["vec"][2].F()};
    c.spawn1 = v["spawn"][0].F();
    c.spawn2 = v["spawn"][1].F();
    c.input7 = v["input7"].F();
    c.gain = v["gain"].F();
    return c;
}

// [pos, normal, dir], each links x 3 floats.
pd4::Trail::Knot ReadKnot(const Value& v, i32 links) {
    pd4::Trail::Knot k;
    std::array<Vector3f, pd4::Trail::kMaxLinks>* out[3] = {&k.pos, &k.normal, &k.dir};
    for (std::size_t a = 0; a < 3; ++a)
        for (i32 j = 0; j < links; ++j) {
            const std::size_t u = static_cast<std::size_t>(j);
            (*out[a])[u] = {v[a][3 * u].F(), v[a][3 * u + 1].F(), v[a][3 * u + 2].F()};
        }
    return k;
}

} // namespace

TEST_CASE("D4 trail points match the game", "[d4][effect][oracle]") {
    Tally t{"trail"};
    for (const auto& r : Golden()["trail"].A()) {
        const i32 links = (*r)["links"].I();
        std::vector<pd4::Trail::Knot> knots;
        for (const auto& k : (*r)["knots"].A())
            knots.push_back(ReadKnot(*k, links));
        pd4::Trail::Point o;
        pd4::TrailEvalPoint(knots, static_cast<i32>(knots.size()), links, (*r)["seg"].I(),
                            FromBits(Hex((*r)["t"])), ReadKnot((*r)["ph"], links), ReadKnot((*r)["pt"], links),
                            ReadKnot((*r)["pb"], links), o);
        const std::array<Vector3f, pd4::Trail::kMaxLinks>* got[3] = {&o.pos, &o.normal, &o.dir};
        std::string first;
        for (std::size_t a = 0; a < 3 && first.empty(); ++a)
            for (i32 j = 0; j < links && first.empty(); ++j) {
                const std::size_t u = static_cast<std::size_t>(j);
                const Vector3f& g = (*got[a])[u];
                const f32 gc[3] = {g.x, g.y, g.z};
                for (std::size_t c = 0; c < 3; ++c) {
                    const u32 want = Hex((*r)["out"][a][3 * u + c]);
                    if (BitsOf(gc[c]) != want) {
                        char b[160];
                        std::snprintf(b, sizeof b, "%s link %d axis %zu got %.9g want %.9g (seg %d of %zu)",
                                      a == 0 ? "pos" : a == 1 ? "normal" : "dir", j, c, gc[c], FromBits(want),
                                      (*r)["seg"].I(), knots.size());
                        first = b;
                        break;
                    }
                }
            }
        t.Check(first.empty(), first);
    }
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}

// A field the CRT's powf or cosf reaches: every row measures 0 here, but the
// CRT may take its FMA3 path on another CPU.
constexpr u32 kCrtUlps = 4;

TEST_CASE("D4 light states match the game", "[d4][effect][oracle]") {
    Tally t{"light"};
    u32 worstCrt = 0;
    for (const auto& rp : Golden()["light"].A()) {
        const Value& r = *rp;
        fx::D4LightDesc d;
        d.type = r["type"].I();
        d.affectsFlags = r["affects"].U();
        d.flickerAmount[0] = r["amount"][0].F();
        d.flickerAmount[1] = r["amount"][1].F();
        d.flickerDelay[0] = r["delay"][0].F();
        d.flickerDelay[1] = r["delay"][1].F();
        const Value& ps = r["paths"];
        d.radius = ReadPath(ps["radius"]);
        d.sourceRadius = ReadPath(ps["sourceRadius"]);
        d.softRadius = ReadPath(ps["softRadius"]);
        d.falloffBias = ReadPath(ps["falloffBias"]);
        d.width = ReadPath(ps["width"]);
        d.hotspot = ReadPath(ps["hotspot"]);
        d.falloff = ReadPath(ps["falloff"]);
        d.exponent = ReadPath(ps["exponent"]);
        d.color = ReadPath(ps["color"]);
        d.intensity = ReadPath(ps["intensity"]);

        // The randoms in sub_140CB9450's draw order.
        const Value& rr = r["randoms"];
        fx::D4LightRandoms rnd;
        rnd.radius = rr[0].F();
        rnd.sourceRadius = rr[1].F();
        rnd.softRadius = rr[2].F();
        rnd.width = rr[4].F();
        rnd.hotspot = rr[8].F();
        rnd.shared = rr[9].F();

        f32 next = r["next"].F();
        f32 flicker = r["flicker"].F();
        const f32 before = flicker;
        pd4::MwcRng stream{r["stream"][0].U(), r["stream"][1].U()};
        fx::StepD4LightFlicker(d, r["id"].U(), r["now"].F(), FromBits(Hex(r["dt"])), stream, next, flicker);
        const fx::D4LightState s = fx::EvalD4LightState(d, ReadCtx(r["ctx"]), rnd, r["scale"].F(), flicker);

        std::string first;
        // @p crt: a field the CRT's powf or cosf reaches, a few ulps allowed.
        const auto check = [&](const char* what, f32 got, u32 want, bool crt = false) {
            const u32 u = Ulps(got, FromBits(want));
            if (crt)
                worstCrt = std::max(worstCrt, u);
            if (first.empty() && u > (crt ? kCrtUlps : 0u))
                first = std::string(what) + " got " + Hex8(BitsOf(got)) + " want " + Hex8(want);
        };
        const Value& out = r["out"];
        const Value& after = r["after"];
        check("next", next, Hex(after["next"]));
        // The decay is powf's; a new amount is exact.
        const bool decayed = flicker != before && BitsOf(next) == BitsOf(r["next"].F());
        check("flicker", flicker, Hex(after["flicker"]), decayed);
        if (first.empty() && (stream.lo != after["stream"][0].U() || stream.hi != after["stream"][1].U()))
            first = "stream";
        check("radius", s.radius, Hex(out[0]));
        check("sourceRadius", s.sourceRadius, Hex(out[1]));
        check("softRadius", s.softRadius, Hex(out[2]));
        check("falloffBias", s.falloffBias, Hex(out[4]));
        check("halfWidth", s.halfWidth, Hex(out[5]));
        check("exponent", s.exponent, Hex(out[6]));
        check("hotspot", s.hotspot, Hex(out[7]));
        check("falloff", s.falloff, Hex(out[8]));
        check("linear.x", s.linear.x, Hex(out[13]), true);
        check("linear.y", s.linear.y, Hex(out[14]), true);
        check("linear.z", s.linear.z, Hex(out[15]), true);
        const bool spot = d.type == 2 && !(d.affectsFlags & 2u);
        check("intensity", s.intensity, Hex(out[17]), spot || decayed);
        t.Check(first.empty(), first + " (type " + std::to_string(d.type) + ")");
    }
    std::printf("light: the worst CRT field is %u ulps off\n", worstCrt);
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}

// `EffectGroup_PlayItems`' choice (`tests/data/d4/group_golden.json`, from
// `record_group.py`): the items that play for an actor, in order, or the
// fallback; method 0's draw and its played bits.
TEST_CASE("D4 effect group choices match the game", "[d4][effect][oracle]") {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_GROUP_GOLDEN);
    const auto ints = [](const Value& v) {
        std::vector<i32> out;
        for (const auto& e : v.A())
            out.push_back(e->I());
        return out;
    };
    const auto bools = [](const Value& v) {
        std::vector<bool> out;
        for (const auto& e : v.A())
            out.push_back(e->B());
        return out;
    };
    Tally t{"group"};
    for (const auto& rp : (*doc)["rows"].A()) {
        const Value& r = *rp;
        flakes::io::D4EffectGroupPlan g;
        g.weightMethod = r["method"].I();
        g.flags = r["flags"].U();
        for (const auto& ip : r["items"].A()) {
            const Value& it = *ip;
            flakes::io::D4EffectItem item;
            item.weight = it["weight"].U();
            item.surfaces = ints(it["surfaces"]);
            item.weaponItemTypes = ints(it["weapons"]);
            item.variantTypes = ints(it["variants"]);
            item.topology = ints(it["topology"]);
            item.hash = it["hash"].U();
            g.items.push_back(std::move(item));
        }
        const Value& a = r["actor"];
        flakes::io::D4EffectActor actor;
        actor.variant = a["variant"].I();
        actor.topology = a["topology"].I();
        actor.weapons = {a["mainHand"].I(), a["offHand"].I()};
        actor.surface = a["surface"].I();
        actor.hash = a["hash"].U();
        pd4::MwcRng rng{r["mwc"][0].U(), r["mwc"][1].U()};
        std::vector<bool> played = bools(r["playedBefore"]);
        const fx::D4ItemChoice c = fx::ChooseD4Items(g, actor, rng, played);

        std::vector<std::size_t> want;
        for (const auto& e : r["played"].A())
            want.push_back(static_cast<std::size_t>(e->I()));
        std::string got;
        for (std::size_t i : c.items)
            got += std::to_string(i) + " ";
        const bool same = c.items == want && c.fallback == r["fallback"].B() &&
                          played == bools(r["playedAfter"]) && rng.lo == r["mwcAfter"][0].U() &&
                          rng.hi == r["mwcAfter"][1].U();
        t.Check(same, "method " + std::to_string(g.weightMethod) + " got [" + got + "] fallback " +
                          std::to_string(c.fallback));
    }
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}
