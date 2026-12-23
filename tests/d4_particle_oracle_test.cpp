// ============================================================================
// Diablo IV particles against the game (D4_SUPPORT_PLAN.md P6.1).
//
// `tests/data/d4/particle_golden.json` holds Diablo IV.exe 3.3.0's own
// answers, recorded under Unicorn by `tools/d4_oracle/record_particle.py`
// (git-ignored, with the image): the particle draw, the easings, the four
// path evaluators and the burst, the path lanes, the emitter sampler, the five
// motion models, the vector field (its sampler, Euler turn and motion), the
// two flipbooks, the two scrolls, the quad UVs, the billboard's half size and
// the vertex's float to half on synthetic inputs; `record_golden.json`
// (`record_records.py`) the billboard's vertex records, `decal_golden.json`
// (`record_decals.py`) the decal's, `system_golden.json` (`record_system.py`)
// whole systems stepped frame by frame and the hanging chain,
// `surface_golden.json` (`record_surface.py`) births on a mesh and the
// particles stuck to it or drawn to a target. The runtime must give the
// same bits: its sine is the game's own vector one (`sub_1422F0B70`), ported.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "oracle_golden.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_path.h"
#include "renderer/particle/d4/d4_rope.h"
#include "renderer/particle/d4/d4_trail.h"
#include "renderer/particle/output/particle_draw.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace ::whiteout;
namespace pd4 = ::whiteout::flakes::renderer::particle::d4;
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
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_PARTICLE_GOLDEN);
    return *doc;
}

Vector4f Lane(const Value& v) {
    Vector4f out{0, 0, 0, 0};
    f32* c[4] = {&out.x, &out.y, &out.z, &out.w};
    for (std::size_t i = 0; i < v.Size() && i < 4; ++i)
        *c[i] = v[i].F();
    return out;
}

pd4::Scalar ReadScalar(const Value& s) {
    pd4::Scalar sc;
    sc.function = s["function"].I();
    sc.flags = s["flags"].U();
    sc.inA = s["in"][0].F();
    sc.inB = s["in"][1].F();
    sc.remapA = s["remap"][0].F();
    sc.remapB = s["remap"][1].F();
    sc.easing = s["easing"].I();
    return sc;
}

pd4::Path ReadPath(const Value& v) {
    pd4::Path p;
    p.loopStart = v["loop"][0].F();
    p.loopEnd = v["loop"][1].F();
    p.distribution = v["distribution"].I();
    p.minMax = v["minMax"].I();
    p.flags = v["flags"].U();
    for (const auto& s : v["scalars"].A())
        p.scalars.push_back(ReadScalar(*s));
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

// Counts the rows that differ and prints the first few (WDX_ORACLE_SHOW sets
// how many), so one run shows what a fix has to explain.
struct Tally {
    const char* what;
    int rows = 0, bad = 0;
    int show = std::getenv("WDX_ORACLE_SHOW") ? std::atoi(std::getenv("WDX_ORACLE_SHOW")) : 6;
    // The golden row a case is on, when its tallies skip rows; else their own count.
    inline static int golden = -1;
    void Check(bool same, const std::string& detail) {
        ++rows;
        if (same)
            return;
        if (bad++ < show)
            std::printf("%s row %d: %s\n", what, golden >= 0 ? golden : rows - 1, detail.c_str());
    }
    ~Tally() {
        std::printf("%s: %d of %d rows differ\n", what, bad, rows);
    }
};

std::string Hex8(u32 v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

Vector3f Vec(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F()};
}

Vector3f HexVec(const Value& v) {
    return {FromBits(Hex(v[0])), FromBits(Hex(v[1])), FromBits(Hex(v[2]))};
}

pd4::EmitterParams ReadParams(const Value& v) {
    pd4::EmitterParams p;
    p.kind = static_cast<pd4::ShapeKind>(v["kind"].I());
    p.quat = {v["quat"][0].F(), v["quat"][1].F(), v["quat"][2].F(), v["quat"][3].F()};
    p.offset = Vec(v["offset"]);
    p.facing = v["facing"].I();
    p.distribution = v["distribution"].I();
    p.radiusLo = v["radius"][0].F();
    p.radiusRange = v["radius"][1].F();
    p.arc = v["arc"].F();
    p.heightLo = v["height"][0].F();
    p.heightRange = v["height"][1].F();
    p.even = v["even"].I() != 0;
    p.edge = v["edge"].F();
    p.outer = v["outer"].I() != 0;
    p.boxLo = Vec(v["boxLo"]);
    p.boxHi = Vec(v["boxHi"]);
    return p;
}

std::string Show(const Vector3f& v) {
    char b[96];
    std::snprintf(b, sizeof b, "(%.9g %.9g %.9g)", v.x, v.y, v.z);
    return b;
}

bool SameBits(const Vector3f& a, const Vector3f& b) {
    return BitsOf(a.x) == BitsOf(b.x) && BitsOf(a.y) == BitsOf(b.y) && BitsOf(a.z) == BitsOf(b.z);
}

// No row a sine reaches may be off: the sine is the game's.
constexpr f32 kSineEpsilons = 0.0f;

// The distance in float epsilons at the scale of the larger of 1 and the
// value, printed for a row that is off.
f32 Epsilons(const Vector3f& a, const Vector3f& b) {
    const auto e = [](f32 x, f32 y) { return std::fabs(x - y) / (1.1920929e-7f * std::max(1.0f, std::fabs(y))); };
    return std::max({e(a.x, b.x), e(a.y, b.y), e(a.z, b.z)});
}

} // namespace

TEST_CASE("D4 particle draw matches the game", "[d4][particle][oracle]") {
    Tally t{"draw"};
    for (const auto& r : Golden()["draw"].A()) {
        pd4::MwcRng rng{(*r)["state"][0].U(), (*r)["state"][1].U()};
        const u32 got = BitsOf(pd4::DrawDistributed(rng, (*r)["distribution"].I()));
        const u32 want = Hex((*r)["value"]);
        const bool same = got == want && rng.lo == (*r)["after"][0].U() && rng.hi == (*r)["after"][1].U();
        t.Check(same, "dist " + std::to_string((*r)["distribution"].I()) + " got " + Hex8(got) + " want " + Hex8(want));
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 easings match the game", "[d4][particle][oracle]") {
    Tally t{"ease"};
    for (const auto& r : Golden()["ease"].A()) {
        const i32 e = (*r)["easing"].I();
        const f32 x = FromBits(Hex((*r)["t"]));
        const u32 got = BitsOf(pd4::Ease(e, x));
        const u32 want = Hex((*r)["value"]);
        t.Check(got == want, "easing " + std::to_string(e) + " t " + std::to_string(x) + " got " + Hex8(got) +
                                 " (" + std::to_string(FromBits(got)) + ") want " + Hex8(want) + " (" +
                                 std::to_string(FromBits(want)) + ")");
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 float paths match the game", "[d4][particle][oracle]") {
    Tally t{"float"};
    for (const auto& r : Golden()["float"].A()) {
        const pd4::Path p = ReadPath((*r)["path"]);
        const pd4::EvalCtx c = ReadCtx((*r)["ctx"]);
        const u32 got = BitsOf(pd4::DrawFloat(p, (*r)["k"].I(), (*r)["seed"].U(), c, 0.0f));
        const u32 want = Hex((*r)["out"]);
        t.Check(got == want, "got " + Hex8(got) + " (" + std::to_string(FromBits(got)) + ") want " + Hex8(want) +
                                 " (" + std::to_string(FromBits(want)) + ")");
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 vec3 paths match the game", "[d4][particle][oracle]") {
    Tally t{"vec3"};
    for (const auto& r : Golden()["vec3"].A()) {
        const pd4::Path p = ReadPath((*r)["path"]);
        const pd4::EvalCtx c = ReadCtx((*r)["ctx"]);
        const Vector3f v = pd4::DrawVec3(p, (*r)["k"].I(), (*r)["seed"].U(), c, {0, 0, 0});
        const u32 got[3] = {BitsOf(v.x), BitsOf(v.y), BitsOf(v.z)};
        bool same = true;
        std::string detail;
        for (int i = 0; i < 3; ++i) {
            const u32 want = Hex((*r)["out"][i]);
            same = same && got[i] == want;
            detail += std::to_string(FromBits(got[i])) + "/" + std::to_string(FromBits(want)) + " ";
        }
        t.Check(same, "got/want " + detail);
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 colour paths match the game", "[d4][particle][oracle]") {
    Tally t{"color"};
    for (const auto& r : Golden()["color"].A()) {
        const pd4::Path p = ReadPath((*r)["path"]);
        const pd4::EvalCtx c = ReadCtx((*r)["ctx"]);
        const auto v = pd4::EvalColor(p, FromBits(Hex((*r)["r"])), c);
        char got[16];
        std::snprintf(got, sizeof got, "%02x%02x%02x%02x", v[0], v[1], v[2], v[3]);
        t.Check((*r)["out"].S() == got, std::string("got ") + got + " want " + (*r)["out"].S());
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 int paths match the game", "[d4][particle][oracle]") {
    Tally t{"int"};
    for (const auto& r : Golden()["int"].A()) {
        const pd4::Path p = ReadPath((*r)["path"]);
        const pd4::EvalCtx c = ReadCtx((*r)["ctx"]);
        const i32 got = pd4::EvalInt(p, FromBits(Hex((*r)["r"])), c);
        const i32 want = (*r)["out"].I();
        t.Check(got == want, "got " + std::to_string(got) + " want " + std::to_string(want));
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 bursts match the game", "[d4][particle][oracle]") {
    Tally t{"burst"};
    int found = 0;
    for (const auto& r : Golden()["burst"].A()) {
        const Value& v = *r;
        pd4::MwcRng rng{v["global"][0].U(), v["global"][1].U()};
        i32 got = 0;
        const bool hit = pd4::EvalBurst(ReadPath(v["path"]), rng, ReadCtx(v["ctx"]), FromBits(Hex(v["dt"])),
                                        FromBits(Hex(v["outroDuration"])), got);
        found += hit ? 1 : 0;
        const bool same = hit == (v["found"].I() != 0) && got == v["out"].I() && rng.lo == v["after"][0].U() &&
                          rng.hi == v["after"][1].U();
        t.Check(same, "got " + std::to_string(got) + (hit ? " found" : "") + " want " + std::to_string(v["out"].I()) +
                          (v["found"].I() ? " found" : "") + (rng.lo == v["after"][0].U() ? "" : " stream"));
    }
    std::printf("burst: %d rows with a node in the step\n", found);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 path lanes match the game", "[d4][particle][oracle]") {
    Tally t{"lanes"};
    for (const auto& r : Golden()["lanes"].A()) {
        const pd4::Path p = ReadPath((*r)["path"]);
        const pd4::EvalCtx c = ReadCtx((*r)["ctx"]);
        f32 lo = 0.0f, hi = 0.0f;
        pd4::EvalLanes(p, c, lo, hi);
        const u32 wantLo = Hex((*r)["out"][0]), wantHi = Hex((*r)["out"][1]);
        t.Check(BitsOf(lo) == wantLo && BitsOf(hi) == wantHi,
                "got " + std::to_string(lo) + " " + std::to_string(hi) + " want " + std::to_string(FromBits(wantLo)) +
                    " " + std::to_string(FromBits(wantHi)));
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 emitter sampler matches the game", "[d4][particle][oracle]") {
    // Every row must agree on the outcome, the draws taken and the phase; the
    // position and normal bit for bit unless a sine was taken.
    Tally t{"sample"};
    int exact = 0, sined = 0;
    f32 worst = 0.0f;
    for (const auto& r : Golden()["sample"].A()) {
        const Value& pv = (*r)["params"];
        const pd4::EmitterParams p = ReadParams(pv);
        pd4::MwcRng rng{(*r)["state"][0].U(), (*r)["state"][1].U()};
        f32 phase = pv["phase"].F();
        Vector3f pos{}, normal{};
        const bool ok = pd4::SampleEmitter(rng, p, pv["count"].I(), pv["index"].I(), phase, pos, normal);
        const bool wantOk = (*r)["ok"].I() != 0;
        bool same = ok == wantOk && rng.lo == (*r)["after"][0].U() && rng.hi == (*r)["after"][1].U() &&
                    BitsOf(phase) == Hex((*r)["phase"]);
        const Vector3f wantPos = HexVec((*r)["pos"]), wantNormal = HexVec((*r)["normal"]);
        if (same && wantOk) {
            const bool bits = SameBits(pos, wantPos) && SameBits(normal, wantNormal);
            const bool sine = p.kind == pd4::ShapeKind::SphericalCap || p.kind == pd4::ShapeKind::Cylinder;
            const f32 eps = std::max(Epsilons(pos, wantPos), Epsilons(normal, wantNormal));
            exact += bits ? 1 : 0;
            sined += !bits && sine ? 1 : 0;
            worst = sine ? std::max(worst, eps) : worst;
            same = bits || (sine && eps <= kSineEpsilons);
        }
        t.Check(same, "kind " + std::to_string(pv["kind"].I()) + " ok " + std::to_string(ok) + "/" +
                          std::to_string(wantOk) + " pos " + Show(pos) + " want " + Show(wantPos) + " normal " +
                          Show(normal) + " want " + Show(wantNormal));
    }
    std::printf("sample: %d rows bit-exact, %d off by at most %.2f epsilons\n", exact, sined, worst);
    CHECK(t.bad == 0);
}

namespace {

// The particle's motion state in the golden's order (its "particleFields").
std::vector<f32*> MotionFields(pd4::Particle& p) {
    return {&p.cylDir.x,       &p.cylDir.y,         &p.cylRadial,      &p.birthSysPos.x,  &p.birthSysPos.y,
            &p.birthSysPos.z,  &p.sphereDir.x,      &p.sphereDir.y,    &p.sphereDir.z,    &p.sphereRadial,
            &p.worldAccVel.x,  &p.worldAccVel.y,    &p.worldAccVel.z,  &p.relPrev.x,      &p.relPrev.y,
            &p.relPrev.z,      &p.relAccVel.x,      &p.relAccVel.y,    &p.relAccVel.z,    &p.relTravel.x,
            &p.relTravel.y,    &p.relTravel.z,      &p.birthQuat.x,    &p.birthQuat.y,    &p.birthQuat.z,
            &p.birthQuat.w,    &p.pos.x,            &p.pos.y,          &p.pos.z,          &p.worldPrev.x,
            &p.worldPrev.y,    &p.worldPrev.z,      &p.noise.timer,    &p.noise.period,   &p.noise.target.x,
            &p.noise.target.y, &p.noise.target.z,   &p.noise.prev.x,   &p.noise.prev.y,   &p.noise.prev.z};
}

pd4::EmitterDesc ReadMotionDesc(const Value& m) {
    pd4::EmitterDesc d;
    d.flags = m["flags"].U();
    d.flagsEx = m["flagsEx"].U();
    const Value& paths = m["paths"];
    const std::pair<const char*, pd4::Path*> named[] = {
        {"cylRadialPos", &d.cylRadialPos},       {"cylRadialVel", &d.cylRadialVel},
        {"cylAngleVel", &d.cylAngleVel},         {"cylAxis", &d.cylAxis},
        {"sphereRadialPos", &d.sphereRadialPos}, {"sphereRadialVel", &d.sphereRadialVel},
        {"worldPos", &d.worldPos},               {"worldVel", &d.worldVel},
        {"worldAcc", &d.worldAcc},               {"relPos", &d.relPos},
        {"relVel", &d.relVel},                   {"relAcc", &d.relAcc},
        {"noiseFrequency", &d.noiseFrequency},   {"noiseSmoothness", &d.noiseSmoothness},
        {"noiseAmplitude", &d.noiseAmplitude},   {"noiseRange", &d.noiseRange}};
    for (const auto& [name, path] : named)
        if (paths.Has(name))
            *path = ReadPath(paths[name]);
    const std::string& model = m["model"].S();
    d.caps = model == "cylinder" ? pd4::kCapCylinder
             : model == "sphere" ? pd4::kCapSphere
             : model == "world"  ? pd4::kCapWorld
             : model == "relative" ? pd4::kCapRelative
                                   : pd4::kCapNoise;
    return d;
}

} // namespace

TEST_CASE("D4 motion models match the game", "[d4][particle][oracle]") {
    // The displacement, the z accumulator, the particle's motion state and the
    // system's stream, bit for bit; the cylinder's displacement takes a sine.
    Tally t{"motion"};
    int exact = 0, sined = 0;
    f32 worst = 0.0f;
    for (const auto& r : Golden()["motion"].A()) {
        const Value& m = *r;
        const std::string& model = m["model"].S();
        const pd4::EmitterDesc d = ReadMotionDesc(m);
        pd4::MwcRng rng{m["rng"][0].U(), m["rng"][1].U()};
        pd4::MotionSystem s;
        s.desc = &d;
        s.pos = Vec(m["sysPos"]);
        s.quat = {m["sysQuat"][0].F(), m["sysQuat"][1].F(), m["sysQuat"][2].F(), m["sysQuat"][3].F()};
        s.rng = &rng;
        s.noiseFreq = m["sysNoise"][0].F();
        s.noiseSmooth = m["sysNoise"][1].F();
        s.noiseAmp = m["sysNoise"][2].F();
        s.noiseLo = Vec(m["sysNoiseLo"]);
        s.noiseHi = Vec(m["sysNoiseHi"]);
        pd4::Particle p;
        p.seed = m["seed"].U();
        const std::vector<f32*> fields = MotionFields(p);
        for (std::size_t i = 0; i < fields.size(); ++i)
            *fields[i] = m["particle"][i].F();
        const pd4::EvalCtx c = ReadCtx(m["ctx"]);
        const f32 dt = m["dt"].F();
        const bool local = m["local"].I() != 0;
        Vector3f disp = Vec(m["disp"]);
        f32 zAcc = m["zAcc"].F();
        if (model == "cylinder")
            pd4::MotionCylinder(s, c, p, disp, dt);
        else if (model == "sphere")
            pd4::MotionSphere(s, c, p, disp, dt);
        else if (model == "world")
            pd4::MotionWorld(s, c, p, disp, dt, zAcc);
        else if (model == "relative")
            pd4::MotionRelative(s, c, p, disp, zAcc, dt, local);
        else
            pd4::MotionNoise(s, c, p.seed, p.noise, disp, dt, local);

        const Value& out = m["out"];
        std::string diff;
        for (std::size_t i = 0; i < fields.size(); ++i)
            if (BitsOf(*fields[i]) != Hex(out["particle"][i]))
                diff += " field " + std::to_string(i) + " " + Hex8(BitsOf(*fields[i])) + " want " +
                        out["particle"][i].S();
        if (rng.lo != out["rng"][0].U() || rng.hi != out["rng"][1].U())
            diff += " rng";
        if (BitsOf(zAcc) != Hex(out["zAcc"]))
            diff += " zAcc";
        const Vector3f wantDisp = HexVec(out["disp"]);
        bool same = diff.empty();
        if (same && !SameBits(disp, wantDisp)) {
            const f32 eps = Epsilons(disp, wantDisp);
            same = model == "cylinder" && eps <= kSineEpsilons;
            sined += same ? 1 : 0;
            worst = std::max(worst, eps);
        } else if (same) {
            ++exact;
        }
        t.Check(same, model + diff + " disp " + Show(disp) + " want " + Show(wantDisp));
    }
    std::printf("motion: %d rows bit-exact, %d off by at most %.2f epsilons\n", exact, sined, worst);
    CHECK(t.bad == 0);
}

namespace {

pd4::VectorFieldGrid ReadGrid(const Value& g) {
    pd4::VectorFieldGrid out;
    out.dimX = g["dims"][0].I();
    out.dimY = g["dims"][1].I();
    out.dimZ = g["dims"][2].I();
    for (const auto& s : g["samples"].A())
        out.samples.push_back(Vec(*s));
    return out;
}

} // namespace

TEST_CASE("D4 vector field sampler matches the game", "[d4][particle][oracle]") {
    Tally t{"field sample"};
    for (const auto& r : Golden()["vectorFieldSample"].A()) {
        const i32 mode = (*r)["mode"].I();
        const Vector3f got = pd4::SampleVectorField(ReadGrid((*r)["grid"]), HexVec((*r)["uvw"]), mode);
        const Vector3f want = HexVec((*r)["out"]);
        t.Check(SameBits(got, want), "mode " + std::to_string(mode) + " " + Show(got) + " want " + Show(want));
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 Euler turns match the game", "[d4][particle][oracle]") {
    // Each half angle's sine is the game's vector one.
    Tally t{"euler"};
    int exact = 0;
    f32 worst = 0.0f;
    for (const auto& r : Golden()["euler"].A()) {
        const Value& a = (*r)["args"];
        const Value& o = (*r)["out"];
        // The game takes (z, y, x).
        const pd4::Quat q = pd4::QuatFromEuler(FromBits(Hex(a[2])), FromBits(Hex(a[1])), FromBits(Hex(a[0])));
        const pd4::Quat want{FromBits(Hex(o[0])), FromBits(Hex(o[1])), FromBits(Hex(o[2])), FromBits(Hex(o[3]))};
        const bool bits = SameBits({q.x, q.y, q.z}, {want.x, want.y, want.z}) && BitsOf(q.w) == BitsOf(want.w);
        const f32 eps = std::max(Epsilons({q.x, q.y, q.z}, {want.x, want.y, want.z}),
                                 Epsilons({q.w, 0, 0}, {want.w, 0, 0}));
        exact += bits ? 1 : 0;
        worst = std::max(worst, eps);
        t.Check(bits || eps <= kSineEpsilons, Show({q.x, q.y, q.z}) + " " + std::to_string(q.w) + " want " +
                                                  Show({want.x, want.y, want.z}) + " " + std::to_string(want.w));
    }
    std::printf("euler: %d rows bit-exact, the rest off by at most %.2f epsilons\n", exact, worst);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 vector field motion matches the game", "[d4][particle][oracle]") {
    // The displacement and the eased sample, bit for bit.
    Tally t{"field motion"};
    for (const auto& r : Golden()["vectorFieldMotion"].A()) {
        const Value& m = *r;
        pd4::EmitterDesc d;
        d.vectorField = std::make_shared<const pd4::VectorFieldGrid>(ReadGrid(m["grid"]));
        if (m["paths"].Has("mag"))
            d.vectorFieldMagScale = ReadPath(m["paths"]["mag"]);
        if (m["paths"].Has("axis"))
            d.vectorFieldAxisScale = ReadPath(m["paths"]["axis"]);
        pd4::VectorFieldInstance f;
        f.quat = {m["quat"][0].F(), m["quat"][1].F(), m["quat"][2].F(), m["quat"][3].F()};
        f.pos = Vec(m["pos"]);
        f.centre = Vec(m["centre"]);
        f.size = Vec(m["size"]);
        f.mode = m["mode"].I();
        f.strength = m["strength"].F();
        f.scroll = m["scroll"].F();
        pd4::MotionSystem s;
        s.desc = &d;
        s.field = &f;
        Vector3f disp = Vec(m["disp"]), sample = Vec(m["sample"]);
        pd4::MotionVectorField(s, ReadCtx(m["ctx"]), m["seed"].U(), Vec(m["particle"]), sample, disp,
                               FromBits(Hex(m["dt"])));
        const Vector3f wantDisp = HexVec(m["out"]["disp"]), wantSample = HexVec(m["out"]["sample"]);
        t.Check(SameBits(disp, wantDisp) && SameBits(sample, wantSample),
                "mode " + std::to_string(f.mode) + " disp " + Show(disp) + " want " + Show(wantDisp) + " sample " +
                    Show(sample) + " want " + Show(wantSample));
    }
    CHECK(t.bad == 0);
}

namespace {

constexpr u32 kUntouched = 0x7FBADBADu; // a word the game never wrote

f32 Bits(const Value& v) {
    return FromBits(Hex(v));
}

pd4::TexFrame Rect(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F(), v[3].F()};
}

pd4::TexAnim ReadTexAnim(const Value& r, bool curve) {
    const Value& a = r["anim"];
    pd4::TexAnim t;
    t.kind = curve ? pd4::TexAnimKind::FrameByFrameCurve : pd4::TexAnimKind::FrameByFrame;
    t.playbackMode = a["mode"].I();
    t.rateLo = Bits(a["rate"][0]);
    t.rateSpan = Bits(a["rate"][1]);
    t.startMin = a["start"][0].U();
    t.startSpan = a["start"][1].U();
    t.randomSeed = a["randomSeed"].U();
    t.delayLo = Bits(a["delay"][0]);
    t.delaySpan = Bits(a["delay"][1]);
    t.overLife = a["overLife"].I() != 0;
    t.durationLo = Bits(a["duration"][0]);
    t.durationSpan = Bits(a["duration"][1]);
    if (curve)
        t.framesOverTime = ReadPath(r["path"]);
    t.frames.resize(r["n"].U());
    return t;
}

// The state words from +56 in the golden's order; prev only where the game wrote it.
std::string StateDiff(const pd4::TexAnimState& s, const Value& want) {
    const u32 got[7] = {BitsOf(s.prev),  BitsOf(s.frame), static_cast<u32>(s.frameInt), BitsOf(s.limit),
                        BitsOf(s.rate),  BitsOf(s.delay), BitsOf(s.start)};
    std::string diff;
    for (std::size_t i = 0; i < 7; ++i) {
        const u32 w = Hex(want[i]);
        if (w != kUntouched && got[i] != w)
            diff += " word " + std::to_string(i) + " " + Hex8(got[i]) + " want " + Hex8(w);
    }
    return diff;
}

} // namespace

TEST_CASE("D4 flipbooks match the game", "[d4][particle][oracle]") {
    // The init's state and the game stream after it, then each step's state
    // and return, the runtime's own state carried from step to step.
    for (const char* kind : {"frames", "curve"}) {
        const bool curve = kind[0] == 'c';
        Tally t{curve ? "flipbook curve" : "flipbook frames"};
        for (const auto& r : Golden()["texAnim"][kind].A()) {
            const pd4::TexAnim anim = ReadTexAnim(*r, curve);
            pd4::MwcRng global{(*r)["global"][0].U(), (*r)["global"][1].U()};
            pd4::TexAnimState s;
            pd4::TexAnimInit(anim, (*r)["seed"].U(), global, s);
            const Value& init = (*r)["init"];
            std::string diff = StateDiff(s, init["state"]);
            if (global.lo != init["global"][0].U() || global.hi != init["global"][1].U())
                diff += " global";
            if (curve && s.seed != init["seed"].U())
                diff += " seed";
            int step = 0;
            for (const auto& st : (*r)["steps"].A()) {
                if (!diff.empty())
                    break;
                const u32 ret = pd4::TexAnimStep(anim, s, Bits((*st)["dt"]), Bits((*st)["age"]), Bits((*st)["life"]));
                diff = StateDiff(s, (*st)["state"]);
                if (ret != (*st)["ret"].U())
                    diff += " ret " + std::to_string(ret);
                if (!diff.empty())
                    diff = " step " + std::to_string(step) + diff;
                ++step;
            }
            t.Check(diff.empty(), std::string(kind) + diff);
        }
        CHECK(t.bad == 0);
    }
}

TEST_CASE("D4 quad UVs match the game", "[d4][particle][oracle]") {
    // The four corners after the flips, in the game's order (hi, hi), (lo, hi),
    // (hi, lo), (lo, lo), then the centre.
    Tally t{"uv"};
    for (const auto& r : Golden()["texAnim"]["uv"].A()) {
        const Value& v = *r;
        const std::string& kind = v["kind"].S();
        pd4::TexAnim anim;
        anim.kind = kind == "frames"  ? pd4::TexAnimKind::FrameByFrame
                    : kind == "curve" ? pd4::TexAnimKind::FrameByFrameCurve
                    : kind == "scale" ? pd4::TexAnimKind::Scale
                                      : pd4::TexAnimKind::None;
        anim.bound = v["bound"].I() != 0;
        anim.scaleUVsToFrame = v["scaleFlag"].I() != 0;
        anim.uScale = v["scale"][0].F();
        anim.vScale = v["scale"][1].F();
        for (const auto& f : v["frames"].A())
            anim.frames.push_back(Rect(*f));
        pd4::TexAnimState s;
        s.frameInt = v["frameInt"].I();
        const bool flipU = v["flip"][0].I() != 0, flipV = v["flip"][1].I() != 0;
        const pd4::QuadUv uv = pd4::TexAnimUv(anim, s, Rect(v["rect"]), flipU, flipV);
        std::string diff;
        for (int c = 0; c < 5; ++c) {
            const Vector2f& p = c < 4 ? uv.corner[static_cast<std::size_t>(c)] : uv.centre;
            if (BitsOf(p.x) != Hex(v["out"][2 * c]) || BitsOf(p.y) != Hex(v["out"][2 * c + 1]))
                diff += " corner " + std::to_string(c) + " " + std::to_string(p.x) + "," + std::to_string(p.y) +
                        " want " + std::to_string(Bits(v["out"][2 * c])) + "," +
                        std::to_string(Bits(v["out"][2 * c + 1]));
        }
        t.Check(diff.empty(), kind + diff);
    }
    CHECK(t.bad == 0);
}

namespace {

pd4::TexAnim ReadScroll(const Value& v) {
    pd4::TexAnim a;
    const bool curve = v["kind"].S() == "translationCurve";
    a.kind = curve ? pd4::TexAnimKind::TranslationCurve : pd4::TexAnimKind::Translation;
    a.uScale = v["scale"][0].F();
    a.vScale = v["scale"][1].F();
    a.animFlags = v["flags"].U();
    a.uScaleScalar = ReadScalar(v["uScaleScalar"]);
    a.vScaleScalar = ReadScalar(v["vScaleScalar"]);
    if (curve) {
        a.pathU = ReadPath(v["pathU"]);
        a.pathV = ReadPath(v["pathV"]);
        return a;
    }
    a.uInitial = v["uInitial"].F();
    a.vInitial = v["vInitial"].F();
    a.uSpeedLo = v["uRange"][0].F();
    a.uSpeedSpan = v["uRange"][1].F();
    a.vSpeedLo = v["vRange"][0].F();
    a.vSpeedSpan = v["vRange"][1].F();
    a.uSpeedScalar = ReadScalar(v["uSpeedScalar"]);
    a.vSpeedScalar = ReadScalar(v["vSpeedScalar"]);
    a.pin = v["pin"].I();
    a.order = v["order"].I();
    a.uSeed = v["seeds"][0].U();
    a.vSeed = v["seeds"][1].U();
    a.turnSeed = v["seeds"][2].U();
    a.turnSpeedLo = v["turnRange"][0].F();
    a.turnSpeedSpan = v["turnRange"][1].F();
    a.pivot = {v["pivot"][0].F(), v["pivot"][1].F()};
    a.turnInitial = v["turnInitial"].F();
    return a;
}

std::string ScrollDiff(const pd4::ScrollState& s, const Value& want) {
    const f32 got[13] = {s.clock,  s.u,      s.uSpeed,     s.uScale,     s.uRandom, s.v,        s.vSpeed,
                         s.vScale, s.vRandom, s.uSpeedBase, s.vSpeedBase, s.turn,    s.turnSpeed};
    std::string diff;
    for (std::size_t i = 0; i < 13; ++i)
        if (BitsOf(got[i]) != Hex(want[i]))
            diff += " word " + std::to_string(i) + " " + Hex8(BitsOf(got[i])) + " want " + want[i].S();
    return diff;
}

} // namespace

TEST_CASE("D4 texture scrolls match the game", "[d4][particle][oracle]") {
    // The init's state and the stream after it, then each step's state with
    // the context's time moved on, and the quad UVs after each. A turned
    // transform's UVs go through the sine, the rest are bit-exact.
    Tally t{"scroll"};
    int exact = 0, turned = 0;
    f32 worst = 0.0f;
    for (const auto& r : Golden()["texAnim"]["scroll"].A()) {
        const Value& v = *r;
        const pd4::TexAnim a = ReadScroll(v);
        pd4::EvalCtx c = ReadCtx(v["ctx"]);
        pd4::MwcRng global{v["global"][0].U(), v["global"][1].U()};
        const pd4::TexFrame rect = Rect(v["rect"]);
        const bool flipU = v["flip"][0].I() != 0, flipV = v["flip"][1].I() != 0;
        pd4::TexAnimState s;
        const auto uvDiff = [&](const Value& want) {
            const pd4::QuadUv q = pd4::TexAnimUv(a, s, rect, flipU, flipV, &c);
            const bool turn = a.kind == pd4::TexAnimKind::Translation && (s.scroll.turn < 0.0f || s.scroll.turn > 0.0f);
            std::string diff;
            bool same = true;
            // The sine's error scales with the quad's largest term, which a
            // corner near zero only differs from.
            f32 mag = 1.0f, far = 0.0f;
            for (std::size_t i = 0; i < 10; ++i)
                mag = std::max(mag, std::fabs(Bits(want[i])));
            for (std::size_t i = 0; i < 5; ++i) {
                const Vector2f& p = i < 4 ? q.corner[i] : q.centre;
                const Vector3f got{p.x, p.y, 0.0f}, w{Bits(want[2 * i]), Bits(want[2 * i + 1]), 0.0f};
                same = same && SameBits(got, w);
                far = std::max({far, std::fabs(got.x - w.x) / (1.1920929e-7f * mag),
                                std::fabs(got.y - w.y) / (1.1920929e-7f * mag)});
                if (!SameBits(got, w))
                    diff += " uv " + std::to_string(i) + " " + Show(got) + " want " + Show(w);
            }
            if (same) {
                ++exact;
                return std::string{};
            }
            if (turn && far <= kSineEpsilons) {
                ++turned;
                worst = std::max(worst, far);
                return std::string{};
            }
            return diff;
        };
        pd4::TexAnimInit(a, v["seed"].U(), global, s, &c);
        const Value& init = v["init"];
        std::string diff = ScrollDiff(s.scroll, init["state"]);
        if (global.lo != init["global"][0].U() || global.hi != init["global"][1].U())
            diff += " global";
        diff += uvDiff(init["uv"]);
        int step = 0;
        for (const auto& st : v["steps"].A()) {
            if (!diff.empty())
                break;
            c.time = Bits((*st)["time"]);
            const u32 ret = pd4::TexAnimStep(a, s, Bits((*st)["dt"]), 0.0f, 0.0f, &c, Bits((*st)["clock"]));
            diff = ScrollDiff(s.scroll, (*st)["state"]) + uvDiff((*st)["uv"]);
            if (ret != (*st)["ret"].U())
                diff += " ret " + std::to_string(ret);
            if (!diff.empty())
                diff = " step " + std::to_string(step) + diff;
            ++step;
        }
        t.Check(diff.empty(), v["kind"].S() + " pin " + std::to_string(a.pin) + diff);
    }
    std::printf("scroll uv: %d bit-exact, %d turned off by at most %.2f epsilons\n", exact, turned, worst);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 billboard half size matches the game", "[d4][particle][oracle]") {
    Tally t{"half size"};
    for (const auto& r : Golden()["texAnim"]["halfSize"].A()) {
        const Value& v = *r;
        pd4::TexAnim anim;
        anim.width = v["width"].U();
        anim.height = v["height"].U();
        for (const auto& f : v["frames"].A())
            anim.frames.push_back(Rect(*f));
        pd4::TexAnimState s;
        s.frameInt = v["frameInt"].I();
        const bool primary = v["primary"].I() >= 0;
        pd4::TexFrame frame;
        const Vector2f h = pd4::BillboardHalfSize(v["size"].F(), v["axis"][0].F(), v["axis"][1].F(),
                                                  primary ? &anim : nullptr, primary ? &s : nullptr, frame);
        const i32 want = v["frame"].I();
        const pd4::TexFrame wantFrame = want < 0 ? pd4::TexFrame{} : anim.frames[static_cast<std::size_t>(want)];
        const bool sameFrame = BitsOf(frame.u0) == BitsOf(wantFrame.u0) && BitsOf(frame.v0) == BitsOf(wantFrame.v0) &&
                               BitsOf(frame.u1) == BitsOf(wantFrame.u1) && BitsOf(frame.v1) == BitsOf(wantFrame.v1);
        t.Check(BitsOf(h.x) == Hex(v["out"][0]) && BitsOf(h.y) == Hex(v["out"][1]) && sameFrame,
                std::to_string(h.x) + " " + std::to_string(h.y) + " want " + std::to_string(Bits(v["out"][0])) + " " +
                    std::to_string(Bits(v["out"][1])) + (sameFrame ? "" : " frame"));
    }
    CHECK(t.bad == 0);
}

namespace {

pd4::Quat HexQuat(const Value& v) {
    return {FromBits(Hex(v[0])), FromBits(Hex(v[1])), FromBits(Hex(v[2])), FromBits(Hex(v[3]))};
}

bool QuatBits(const pd4::Quat& a, const pd4::Quat& b) {
    return SameBits(Vector3f{a.x, a.y, a.z}, Vector3f{b.x, b.y, b.z}) && BitsOf(a.w) == BitsOf(b.w);
}

f32 QuatEpsilons(const pd4::Quat& a, const pd4::Quat& b) {
    return std::max(Epsilons(Vector3f{a.x, a.y, a.z}, Vector3f{b.x, b.y, b.z}),
                    Epsilons(Vector3f{a.w, 0, 0}, Vector3f{b.w, 0, 0}));
}

std::string Show(const pd4::Quat& q) {
    char b[128];
    std::snprintf(b, sizeof b, "(%.9g %.9g %.9g %.9g)", q.x, q.y, q.z, q.w);
    return b;
}

// Facing 18 carries its yaw's sine through the surface turn and two bases.
constexpr f32 kSurfaceEpsilons = 0.0f;
// The slerp's three sines are the CRT's sinf: bit-exact under the UCRT,
// another libm's may differ.
constexpr f32 kSinfEpsilons = 2.0f;

} // namespace

TEST_CASE("D4 facings match the game", "[d4][particle][oracle]") {
    // Bit for bit, but where a mode takes its yaw's sine (1, 15, 18): the
    // game's vector one.
    Tally t{"facing"};
    int sines = 0, exact = 0;
    f32 worst = 0.0f, worst18 = 0.0f;
    for (const auto& r : Golden()["facing"].A()) {
        const Value& v = *r;
        const i32 facing = v["facing"].I();
        pd4::FacingInput in;
        in.actor = (v["caps"].U() & 0x2000u) != 0 || (v["flags"].U() & 0x40000u) != 0;
        in.sysPos = HexVec(v["sysPos"]);
        in.spin = HexQuat(v["spin"]);
        in.a = HexVec(v["a"]);
        in.b = HexVec(v["b"]);
        in.quat = HexQuat(v["quat"]);
        in.normal = HexVec(v["normal"]);
        in.pos = HexVec(v["pos"]);
        pd4::FacingView view;
        view.quad = HexQuat(v["view"]["quad"]);
        view.actor = HexQuat(v["view"]["actor"]);
        view.forward = HexVec(v["view"]["forward"]);
        const pd4::Quat got = pd4::ApplyFacing(facing, in, view, HexQuat(v["init"]));
        const pd4::Quat want = HexQuat(v["out"]);
        const bool bits = QuatBits(got, want);
        const bool sine = facing == 1 || facing == 15 || facing == 18;
        const f32 eps = QuatEpsilons(got, want);
        if (sine) {
            ++sines;
            exact += bits ? 1 : 0;
            (facing == 18 ? worst18 : worst) = std::max(facing == 18 ? worst18 : worst, eps);
        }
        t.Check(bits || (sine && eps <= (facing == 18 ? kSurfaceEpsilons : kSineEpsilons)),
                "facing " + std::to_string(facing) + (in.actor ? " actor " : " quad ") + Show(got) + " want " +
                    Show(want));
    }
    std::printf("facing: %d of %d sine rows bit-exact, the rest off by at most %.2f epsilons (18: %.2f)\n", exact,
                sines, worst, worst18);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 secondary facing slerp matches the game", "[d4][particle][oracle]") {
    // The nlerp side (within 0.95) bit for bit; the slerp's sines are the CRT's.
    Tally t{"slerp"};
    f32 worst = 0.0f;
    for (const auto& r : Golden()["slerp"].A()) {
        const Value& v = *r;
        const pd4::Quat a = HexQuat(v["a"]), b = HexQuat(v["b"]);
        const pd4::Quat got = pd4::QuatSlerp(a, b, FromBits(Hex(v["t"])));
        const pd4::Quat want = HexQuat(v["out"]);
        const f32 d = (a.y * b.y + b.x * a.x) + (a.w * b.w + a.z * b.z);
        const bool nlerp = std::fabs(d) >= 0.95f;
        const f32 eps = QuatEpsilons(got, want);
        if (!nlerp)
            worst = std::max(worst, eps);
        t.Check(QuatBits(got, want) || (!nlerp && eps <= kSinfEpsilons), Show(got) + " want " + Show(want));
    }
    std::printf("slerp: the sinf rows off by at most %.2f epsilons\n", worst);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 vertex halves match the game", "[d4][particle][oracle]") {
    const auto halfToFloat = [](u32 h) {
        const u32 e = (h >> 10) & 0x1F, m = h & 0x3FF;
        const f32 mag = e == 0    ? std::ldexp(static_cast<f32>(m), -24)
                        : e == 31 ? (m ? std::numeric_limits<f32>::quiet_NaN() : std::numeric_limits<f32>::infinity())
                                  : std::ldexp(static_cast<f32>(1024 + m), static_cast<i32>(e) - 25);
        return (h & 0x8000) ? -mag : mag;
    };
    Tally t{"vertex half"};
    for (const auto& r : Golden()["vertexHalf"].A()) {
        const f32 got = pd4::VertexHalf(FromBits(Hex((*r)["in"])));
        const f32 want = halfToFloat((*r)["out"].U());
        t.Check(std::isnan(want) ? std::isnan(got) : BitsOf(got) == BitsOf(want),
                (*r)["in"].S() + " got " + std::to_string(got) + " want " + std::to_string(want));
    }
    CHECK(t.bad == 0);
}

namespace {

const Value& TimingGolden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_TIMING_GOLDEN);
    return *doc;
}

Vector3f Vec3(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F()};
}

} // namespace

TEST_CASE("D4 system timing matches the game", "[d4][particle][oracle]") {
    Tally spawn{"spawn count"};
    for (const auto& r : TimingGolden()["spawn"].A()) {
        const Value& row = *r;
        const f32 rate = row["rate"].IsNull() ? 0.0f : row["rate"].F();
        const f32 speed = row["speedRate"].IsNull() ? 0.0f : row["speedRate"].F();
        f32 acc = row["acc"].F();
        const i32 n = pd4::SpawnFromRate(rate, speed, Vec3(row["pos"]), Vec3(row["prev"]), row["dt"].F(), acc);
        spawn.Check(n == row["count"].I() && BitsOf(acc) == BitsOf(row["accAfter"].F()),
                    "got " + std::to_string(n) + " acc " + std::to_string(acc) + " want " +
                        std::to_string(row["count"].I()) + " acc " + std::to_string(row["accAfter"].F()));
    }
    CHECK(spawn.rows > 0);
    CHECK(spawn.bad == 0);

    Tally prepump{"prepump"};
    for (const auto& r : TimingGolden()["prepump"].A()) {
        const Value& row = *r;
        const pd4::PrepumpPlan p = pd4::PlanPrepump(row["prepump"].F(), row["duration"].F(), row["flags"].U());
        prepump.Check(BitsOf(p.total) == BitsOf(row["total"].F()) && BitsOf(p.step) == BitsOf(row["step"].F()),
                      "got " + std::to_string(p.total) + "/" + std::to_string(p.step) + " want " +
                          std::to_string(row["total"].F()) + "/" + std::to_string(row["step"].F()));
    }
    CHECK(prepump.rows > 0);
    CHECK(prepump.bad == 0);

    Tally clock{"clock"};
    for (const auto& r : TimingGolden()["clock"].A()) {
        const Value& row = *r;
        f32 elapsed = row["outroElapsed"].F(), fraction = 0.0f;
        const bool done = pd4::AdvanceSystemTime(row["age"].F(), row["duration"].F(), row["looped"].I() != 0,
                                                 row["stopping"].B(), row["outroDuration"].F(), row["dt"].F(),
                                                 elapsed, fraction);
        clock.Check(done == row["done"].B() && BitsOf(elapsed) == BitsOf(row["outroElapsedAfter"].F()) &&
                        BitsOf(fraction) == BitsOf(row["outroFraction"].F()),
                    std::string("got ") + (done ? "done" : "live") + " " + std::to_string(fraction) + " want " +
                        (row["done"].B() ? "done" : "live") + " " + std::to_string(row["outroFraction"].F()));
    }
    CHECK(clock.rows > 0);
    CHECK(clock.bad == 0);
}

// ---- Particle_InitState and Particle_Update, run whole ----------------------

namespace {

const Value& UpdateGolden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_UPDATE_GOLDEN);
    return *doc;
}

pd4::Quat Q4(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F(), v[3].F()};
}

// The particle record's word at byte @p off, as the game left it.
u32 Word(const Value& row, i32 off) {
    return row["after"][static_cast<std::size_t>(off / 4)].U();
}

bool SameAt(const Value& row, i32 off, f32 v) {
    return Word(row, off) == BitsOf(v);
}

bool SameAt(const Value& row, i32 off, const Vector3f& v) {
    return SameAt(row, off, v.x) && SameAt(row, off + 4, v.y) && SameAt(row, off + 8, v.z);
}

bool SameAt(const Value& row, i32 off, const pd4::Quat& q) {
    return SameAt(row, off, q.x) && SameAt(row, off + 4, q.y) && SameAt(row, off + 8, q.z) &&
           SameAt(row, off + 12, q.w);
}

std::string GameAt(const Value& row, i32 off, i32 n) {
    std::string s = "(";
    for (i32 i = 0; i < n; ++i) {
        char b[32];
        std::snprintf(b, sizeof b, "%s%.9g", i ? " " : "", FromBits(Word(row, off + 4 * i)));
        s += b;
    }
    return s + ")";
}

pd4::EmitShape ReadShape(const Value& v) {
    pd4::EmitShape s;
    s.kind = static_cast<pd4::ShapeKind>(v["kind"].I());
    const auto number = [&](const char* name) { return v.Has(name) ? v[name].I() : 0; };
    s.facing = number("facing");
    s.even = number("even") != 0;
    s.edgeWidthEnabled = number("edge") != 0;
    s.outerEdge = number("outer") != 0;
    s.sequential = number("sequential") != 0;
    const std::pair<const char*, pd4::Path pd4::EmitShape::*> kPaths[] = {
        {"cone", &pd4::EmitShape::cone},           {"radius", &pd4::EmitShape::radius},
        {"wedge", &pd4::EmitShape::wedge},         {"edgeWidth", &pd4::EmitShape::edgeWidth},
        {"height", &pd4::EmitShape::height},       {"extents", &pd4::EmitShape::extents},
        {"range", &pd4::EmitShape::sequentialRange},
    };
    for (const auto& [name, member] : kPaths)
        if (v.Has(name) && v[name].Has("nodes"))
            s.*member = ReadPath(v[name]);
    return s;
}

std::shared_ptr<pd4::EmitterDesc> UpdateDesc(const Value& row) {
    auto d = std::make_shared<pd4::EmitterDesc>();
    d->type = row["type"].I();
    d->flags = row["flags"].U();
    d->flagsEx = row["flagsEx"].U();
    if (row.Has("facing"))
        d->facing = row["facing"].I();
    if (row.Has("prepump"))
        d->prepump = row["prepump"].F();
    if (row.Has("duration"))
        d->duration = row["duration"].F();
    if (row.Has("friction"))
        d->explosionFriction = row["friction"].F();
    if (row.Has("radius"))
        d->boundingRadius = row["radius"].F();
    static const std::pair<const char*, pd4::Path pd4::EmitterDesc::*> kPaths[] = {
        {"particleDuration", &pd4::EmitterDesc::particleDuration},
        {"initialScale", &pd4::EmitterDesc::initialScale},
        {"speedDurationFactor", &pd4::EmitterDesc::speedDurationFactor},
        {"color", &pd4::EmitterDesc::color},
        {"intensity", &pd4::EmitterDesc::intensity},
        {"alpha", &pd4::EmitterDesc::alpha},
        {"alphaAux", &pd4::EmitterDesc::alphaAux},
        {"distortion", &pd4::EmitterDesc::distortion},
        {"extra6", &pd4::EmitterDesc::extra6},
        {"scale", &pd4::EmitterDesc::scale},
        {"axisScale", &pd4::EmitterDesc::axisScale},
        {"angularPosition", &pd4::EmitterDesc::angularPosition},
        {"angularVelocity", &pd4::EmitterDesc::angularVelocity},
        {"orientVelocity", &pd4::EmitterDesc::orientVelocity},
        {"orientVelocity2", &pd4::EmitterDesc::orientVelocity2},
        {"orientPosition", &pd4::EmitterDesc::orientPosition},
        {"orientPosition2", &pd4::EmitterDesc::orientPosition2},
        {"orientAxis", &pd4::EmitterDesc::orientAxis},
        {"orientAxis2", &pd4::EmitterDesc::orientAxis2},
        {"worldPos", &pd4::EmitterDesc::worldPos},
        {"worldVel", &pd4::EmitterDesc::worldVel},
        {"worldAcc", &pd4::EmitterDesc::worldAcc},
        {"relPos", &pd4::EmitterDesc::relPos},
        {"relVel", &pd4::EmitterDesc::relVel},
        {"relAcc", &pd4::EmitterDesc::relAcc},
        {"systemCount", &pd4::EmitterDesc::systemCount},
        {"systemBurst", &pd4::EmitterDesc::systemBurst},
        {"systemScale", &pd4::EmitterDesc::systemScale},
        {"systemAlpha", &pd4::EmitterDesc::systemAlpha},
        {"spawnRate", &pd4::EmitterDesc::spawnRate},
        {"speedSpawnRate", &pd4::EmitterDesc::speedSpawnRate},
        {"speedFraction", &pd4::EmitterDesc::speedFraction},
        {"sourceVelocity", &pd4::EmitterDesc::sourceVelocity},
        {"worldVelocity", &pd4::EmitterDesc::worldVelocity},
        {"spread", &pd4::EmitterDesc::spread},
        {"noiseFrequency", &pd4::EmitterDesc::noiseFrequency},
        {"noiseSmoothness", &pd4::EmitterDesc::noiseSmoothness},
        {"noiseAmplitude", &pd4::EmitterDesc::noiseAmplitude},
        {"attractorVel", &pd4::EmitterDesc::attractorVel},
        {"attractorPos", &pd4::EmitterDesc::attractorPos},
        {"attractorOri", &pd4::EmitterDesc::attractorOri},
        {"surfaceVel", &pd4::EmitterDesc::surfaceVel},
        {"surfacePos", &pd4::EmitterDesc::surfacePos},
    };
    for (const auto& [name, member] : kPaths)
        if (row["paths"].Has(name))
            (*d).*member = ReadPath(row["paths"][name]);
    if (row.Has("flagsEx2"))
        d->flagsEx2 = row["flagsEx2"].U();
    if (row.Has("shape"))
        d->shape = ReadShape(row["shape"]);
    // sys+20 as the row gives it: ParticleSystem_Init's tests are not run here.
    d->caps = row["caps"].U();
    return d;
}

} // namespace

namespace whiteout::flakes::renderer::particle::d4 {

// Lays a row's system (sys+n) on an emitter and steps one particle as the
// game's functions do.
struct EmitterTestAccess {
    static void Lay(Emitter& e, const Value& row) {
        e.started_ = e.placed_ = true;
        e.rng_ = MwcRng{row["sysRng"][0].U(), row["sysRng"][1].U()};
        e.seed_ = row["sysSeed"].U();
        e.pos_ = Vec(row["sysPos"]);
        e.prevPos_ = Vec(row["sysPrev"]);
        e.quat_ = Q4(row["sysQuat"]);
        e.noiseFreq_ = row["sysNoise"][0].F();
        e.noiseSmooth_ = row["sysNoise"][1].F();
        e.noiseAmp_ = row["sysNoise"][2].F();
        e.noiseLo_ = Vec(row["sysNoiseLo"]);
        e.noiseHi_ = Vec(row["sysNoiseHi"]);
        LayContext(e, row);
        if (row.Has("sysAge"))
            e.age_ = row["sysAge"].F();
        if (row.Has("sysAngle"))
            e.sysAngle_ = row["sysAngle"].F();
        if (row.Has("camQuat"))
            e.view_.camera = Q4(row["camQuat"]);
        if (row.Has("camForward"))
            e.view_.forward = Vec(row["camForward"]);
        if (row.Has("sysAlpha")) {
            e.sysAlpha_ = row["sysAlpha"].F();
            e.sysAlphaAux_ = row["sysAux"].F();
            e.sysIntensity_ = row["sysIntensity"].F();
            e.sysDistortion_ = row["sysDistortion"].F();
            e.sysExtra_ = row["sysExtra"].F();
            e.sysScale_ = row["sysScale"].F();
        }
    }
    // The particle context's system inputs: its scalars and its outro.
    static void LayContext(Emitter& e, const Value& row) {
        e.attach_.inputScale = Vec(row["inputs"]["vec"]);
        e.attach_.scalar = {row["inputs"]["spawn"][0].F(), row["inputs"]["spawn"][1].F()};
        e.stopping_ = (row["sysFlags"].U() & 4u) != 0;
        e.outroFraction_ = row.Has("outro") ? row["outro"].F() : 0.0f;
    }
    // `sub_140FE8980`: 0 without the cap.
    static f32 CameraOffsetDraw(const Emitter& e, const Particle& p) {
        if (!(e.desc_->caps & kCapCameraOffset))
            return 0.0f;
        return DrawFloat(e.desc_->cameraOffset, 54, p.seed, e.ParticleCtx(p), 0.0f);
    }
    static Vector3f CameraOffset(const Emitter& e, const Particle& p, const Vector3f& eye, const Vector3f& fwd) {
        return e.CameraOffset(p, eye, fwd);
    }
    static void InitState(Emitter& e, Particle& p, f32 dt) {
        e.InitState(p, dt);
    }
    static bool Update(Emitter& e, Particle& p, f32 dt, bool first) {
        return e.UpdateParticle(p, dt, first);
    }
    // A whole system, as `ParticleSystem_Init` leaves the row's.
    static void LaySystem(Emitter& e, const Value& row) {
        e.started_ = e.placed_ = true;
        e.rng_ = MwcRng{row["rng"][0].U(), row["rng"][1].U()};
        e.global_ = MwcRng{row["global"][0].U(), row["global"][1].U()};
        e.seed_ = row["sysSeed"].U();
        e.spawnAcc_ = row["spawnAcc"].F();
        e.prevPos_ = Vec(row["start"]);
        e.view_.forward = Vec(row["camForward"]);
        e.wind_ = Vec(row["wind"]);
        e.chainAwake_ = e.desc_->simulated;
        e.outroDuration_ = e.desc_->outroDuration;
    }
    // One frame of it, placed where the row's is.
    static void Frame(Emitter& e, const Value& frame) {
        e.pos_ = Vec(frame["pos"]);
        e.quat_ = Q4(frame["quat"]);
        e.stopping_ = e.stopping_ || frame.Has("stop");
        e.Frame(frame["dt"].F(), frame["dt"].F(), frame["ends"].I() == 0);
    }
    // What a row's particle stands on and is drawn to.
    static void LaySurface(Emitter& e, const Value& row, const EmitSurface& surface) {
        e.surface_ = surface;
        if (row.Has("part")) {
            e.surfacePart_ = row["part"].I();
            e.surfaceSub_ = row["sub"].I();
        }
        e.attracted_ = row.Has("attractor");
        if (e.attracted_) {
            e.attractor_.quat = Q4(row["attractor"]["quat"]);
            e.attractor_.pos = Vec(row["attractor"]["pos"]);
        }
    }
    static MwcRng Stream(const Emitter& e) {
        return e.rng_;
    }
    static MwcRng Global(const Emitter& e) {
        return e.global_;
    }
    static bool Awake(const Emitter& e) {
        return e.chainAwake_;
    }
};

} // namespace whiteout::flakes::renderer::particle::d4

TEST_CASE("D4 particle init matches the game", "[d4][particle][oracle]") {
    Tally life{"init life and scale"}, noise{"init noise"}, axes{"init axes"}, cyl{"init cylinder turn"},
        dirs{"init directions"}, roll{"init roll"}, stream{"init stream"}, orient{"init orientations"},
        colour{"init colour"};
    Tally::golden = -1;
    for (const auto& r : UpdateGolden()["init"].A()) {
        const Value& row = *r;
        ++Tally::golden;
        auto desc = UpdateDesc(row);
        pd4::Emitter e(desc, 1);
        pd4::EmitterTestAccess::Lay(e, row);
        pd4::Particle p;
        p.seed = row["seed"].U();
        p.rng = pd4::MwcRng{row["rng"][0].U(), row["rng"][1].U()};
        p.pos = Vec(row["pos"]);
        p.age = 5.0f;
        pd4::EmitterTestAccess::InitState(e, p, row["dt"].F());
        const u32 caps = desc->caps;
        const bool billboardInit = !(desc->type == 1 || desc->type == 3 || desc->type == 4);
        life.Check(SameAt(row, 16, p.age) && SameAt(row, 20, p.life) && SameAt(row, 344, p.initScale),
                   "life " + std::to_string(p.life) + " scale " + std::to_string(p.initScale) + " want " +
                       GameAt(row, 20, 1) + " " + GameAt(row, 344, 1));
        if (caps & 0x20u)
            noise.Check(SameAt(row, 504, p.noise.timer) && SameAt(row, 508, p.noise.period) &&
                            SameAt(row, 512, p.noise.target) && SameAt(row, 524, p.noise.prev),
                        "target " + Show(p.noise.target) + " want " + GameAt(row, 512, 3));
        if (caps & 0x10u)
            axes.Check(SameAt(row, 360, p.axis) && (!(desc->flagsEx & 0x800u) || SameAt(row, 372, p.axis2)),
                       "axis " + Show(p.axis) + " want " + GameAt(row, 360, 3));
        if (caps & 1u)
            cyl.Check(SameAt(row, 60, p.cylDir.x) && SameAt(row, 64, p.cylDir.y),
                      "dir " + std::to_string(p.cylDir.x) + " " + std::to_string(p.cylDir.y) + " want " +
                          GameAt(row, 60, 2));
        dirs.Check(SameAt(row, 72, p.birthSysPos) && SameAt(row, 84, p.birthDir) && SameAt(row, 240, p.dir),
                   "dir " + Show(p.dir) + " want " + GameAt(row, 240, 3));
        if (desc->flags & 0x1000u)
            roll.Check(SameAt(row, 304, p.roll), "roll " + std::to_string(p.roll) + " want " + GameAt(row, 304, 1));
        stream.Check(Word(row, 28) == p.rng.lo && Word(row, 32) == p.rng.hi, "stream");
        if (billboardInit) {
            orient.Check(SameAt(row, 384, p.orient) && SameAt(row, 400, p.orient2),
                         "orient " + Show(p.orient) + " " + Show(p.orient2) + " want " + GameAt(row, 384, 4) + " " +
                             GameAt(row, 400, 4));
            // The birth's colour and aux (P+568, P+572), white from every caller.
            colour.Check(Word(row, 316) == 0xFFFFFFFFu && Word(row, 336) == 0xFFFFFFFFu &&
                             p.color == std::array<u8, 4>{255, 255, 255, 255} && p.alphaAux == 1.0f,
                         "colour " + Hex8(Word(row, 316)) + " aux " + Hex8(Word(row, 336)));
        }
    }
    Tally::golden = -1;
    CHECK(life.bad == 0);
    CHECK(noise.bad == 0);
    CHECK(axes.bad == 0);
    CHECK(cyl.bad == 0);
    CHECK(dirs.bad == 0);
    CHECK(roll.bad == 0);
    CHECK(stream.bad == 0);
    CHECK(orient.bad == 0);
    CHECK(colour.bad == 0);
}

TEST_CASE("D4 particle update matches the game", "[d4][particle][oracle]") {
    Tally death{"update death"}, age{"update age"}, motion{"update motion"}, dir{"update direction"},
        roll{"update roll"}, colour{"update colour"}, channels{"update channels"}, alpha{"update alpha"},
        scale{"update scale"}, orient{"update orientation"};
    Tally::golden = -1;
    for (const auto& r : UpdateGolden()["update"].A()) {
        const Value& row = *r;
        ++Tally::golden;
        auto desc = UpdateDesc(row);
        pd4::Emitter e(desc, 1);
        pd4::EmitterTestAccess::Lay(e, row);
        const Value& q = row["particle"];
        pd4::Particle p;
        p.age = q["age"].F();
        p.life = q["life"].F();
        p.seed = q["seed"].U();
        p.rng = pd4::MwcRng{q["rng"][0].U(), q["rng"][1].U()};
        p.moved = (q["pflags"].U() & 1u) != 0;
        p.birthDir = Vec(q["birthDir"]);
        p.vel = Vec(q["vel"]);
        p.birthQuat = Q4(q["birthQuat"]);
        p.pos = Vec(q["pos"]);
        p.disp = Vec(q["disp"]);
        p.dir = Vec(q["dir"]);
        p.explosion = Vec(q["explosion"]);
        p.surfaceNormal = Vec(q["normal"]);
        p.rollPrev = q["rollPrev"].F();
        p.roll = q["roll"].F();
        p.initScale = q["initScale"].F();
        p.axis = Vec(q["axis"]);
        p.axis2 = Vec(q["axis2"]);
        p.orient = Q4(q["orient"]);
        p.orient2 = Q4(q["orient2"]);
        p.orientPrev = q["orientPrev"].F();
        p.orientPrev2 = q["orientPrev2"].F();
        const Value& m = q["motion"];
        p.worldAccVel = {m[0].F(), m[1].F(), m[2].F()};
        p.relPrev = {m[3].F(), m[4].F(), m[5].F()};
        p.relAccVel = {m[7].F(), m[8].F(), m[9].F()};
        p.relTravel = {m[10].F(), m[11].F(), 0.0f};
        p.worldPrev = Vec(q["worldPrev"]);
        // The record's appearance starts zeroed; a faded system leaves it so.
        p.color = {0, 0, 0, 0};
        p.intensity = p.distortion = p.extra6 = p.alpha = p.alphaAux = p.scale = 0.0f;
        p.axisScale = {0, 0, 0};
        const bool live = pd4::EmitterTestAccess::Update(e, p, row["dt"].F(), row["first"].I() != 0);
        const bool dead = row["dead"].I() != 0;
        death.Check(live != dead, std::string("got ") + (live ? "live" : "dead") + " want " + (dead ? "dead" : "live"));
        if (!live || dead)
            continue;
        age.Check(SameAt(row, 16, p.age), "age " + std::to_string(p.age) + " want " + GameAt(row, 16, 1));
        const std::pair<i32, Vector3f> kMotion[] = {{204, p.pos},         {216, p.disp},     {264, p.explosion},
                                                    {136, p.worldAccVel}, {148, p.relPrev},  {164, p.relAccVel},
                                                    {176, p.relTravel},   {228, p.worldPrev}};
        std::string moved;
        for (const auto& [off, v] : kMotion)
            if (!SameAt(row, off, v))
                moved += " P+" + std::to_string(off) + " " + Show(v) + " want " + GameAt(row, off, 3);
        motion.Check(moved.empty(), moved);
        dir.Check(SameAt(row, 240, p.dir), "dir " + Show(p.dir) + " want " + GameAt(row, 240, 3));
        roll.Check(SameAt(row, 300, p.rollPrev) && SameAt(row, 304, p.roll),
                   "roll " + std::to_string(p.roll) + " prev " + std::to_string(p.rollPrev) + " want " +
                       GameAt(row, 300, 2));
        const u32 rgba = static_cast<u32>(p.color[0]) | static_cast<u32>(p.color[1]) << 8 |
                         static_cast<u32>(p.color[2]) << 16 | static_cast<u32>(p.color[3]) << 24;
        colour.Check(Word(row, 316) == rgba, "colour " + Hex8(rgba) + " want " + Hex8(Word(row, 316)));
        channels.Check(SameAt(row, 320, p.intensity) && SameAt(row, 324, p.distortion) && SameAt(row, 328, p.extra6),
                       "channels " + Show(Vector3f{p.intensity, p.distortion, p.extra6}) + " want " +
                           GameAt(row, 320, 3));
        const u8 aux = static_cast<u8>(static_cast<i32>(std::nearbyint(p.alphaAux * 255.0f)));
        alpha.Check(SameAt(row, 312, p.alpha) && (Word(row, 336) & 0xFFu) == aux,
                    "alpha " + std::to_string(p.alpha) + " aux " + std::to_string(aux) + " want " +
                        GameAt(row, 312, 1) + " " + std::to_string(Word(row, 336) & 0xFFu));
        scale.Check(SameAt(row, 340, p.scale) && SameAt(row, 348, p.axisScale),
                    "scale " + std::to_string(p.scale) + " " + Show(p.axisScale) + " want " + GameAt(row, 340, 1) +
                        " " + GameAt(row, 348, 3));
        orient.Check(SameAt(row, 360, p.axis) && SameAt(row, 372, p.axis2) && SameAt(row, 384, p.orient) &&
                         SameAt(row, 400, p.orient2) && SameAt(row, 416, p.orientPrev) &&
                         SameAt(row, 420, p.orientPrev2),
                     "orient " + Show(p.orient) + " " + Show(p.orient2) + " want " + GameAt(row, 384, 4) + " " +
                         GameAt(row, 400, 4) + " axis " + Show(p.axis) + " want " + GameAt(row, 360, 3));
    }
    Tally::golden = -1;
    CHECK(death.bad == 0);
    CHECK(age.bad == 0);
    CHECK(motion.bad == 0);
    CHECK(dir.bad == 0);
    CHECK(roll.bad == 0);
    CHECK(colour.bad == 0);
    CHECK(channels.bad == 0);
    CHECK(alpha.bad == 0);
    CHECK(scale.bad == 0);
    CHECK(orient.bad == 0);
}

// ---- Surfaces, stuck particles and the attractor ------------------------------

namespace {

// Words of ours against the golden's, naming the ones that differ.
struct Words {
    const Value& want;
    std::size_t at = 0;
    std::string off;
    void Is(const char* what, u32 v) {
        const u32 w = want[at++].U();
        if (v != w)
            off += std::string(" ") + what + " " + Hex8(v) + " want " + Hex8(w);
    }
    void Is(const char* what, f32 v) {
        const u32 w = want[at++].U();
        if (BitsOf(v) == w)
            return;
        char b[96];
        std::snprintf(b, sizeof b, " %s %.9g want %.9g", what, v, FromBits(w));
        off += b;
    }
    void Is(const char* what, const Vector3f& v) {
        Is(what, v.x);
        Is(what, v.y);
        Is(what, v.z);
    }
};

using whiteout::flakes::renderer::particle::EmitMesh;
using whiteout::flakes::renderer::particle::EmitSurface;

const Value& SurfaceGolden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_SURFACE_GOLDEN);
    return *doc;
}

// Four rows of three, for row vectors.
Matrix44f ReadMatrix(const Value& v) {
    Matrix44f m = Matrix44f::identity();
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t c = 0; c < 3; ++c)
            m.data[r][c] = v[r][c].F();
    return m;
}

std::vector<std::shared_ptr<const EmitMesh>> SurfaceMeshes() {
    std::vector<std::shared_ptr<const EmitMesh>> out;
    for (const auto& v : SurfaceGolden()["meshes"].A()) {
        auto m = std::make_shared<EmitMesh>();
        for (const auto& part : (*v)["parts"].A()) {
            m->parts.push_back({static_cast<u32>(m->subs.size()), static_cast<u32>(part->Size())});
            for (const auto& sub : part->A()) {
                const u32 base = static_cast<u32>(m->rest.size());
                m->subs.push_back({static_cast<u32>(m->tris.size() / 3), static_cast<u32>((*sub)["tris"].Size())});
                for (const auto& at : (*sub)["verts"].A())
                    m->rest.push_back(Vec(*at));
                for (const auto& t : (*sub)["tris"].A())
                    for (std::size_t k = 0; k < 3; ++k)
                        m->tris.push_back(base + (*t)[k].U());
                if (!sub->Has("influences"))
                    continue;
                for (const auto& lanes : (*sub)["influences"].A()) {
                    auto& bones = m->bones.emplace_back();
                    auto& weights = m->weights.emplace_back();
                    for (std::size_t k = 0; k < 4; ++k) {
                        bones[k] = (*lanes)[k][0].I();
                        weights[k] = (*lanes)[k][1].F();
                    }
                }
            }
        }
        pd4::BuildSurfaceAreas(*m);
        out.push_back(std::move(m));
    }
    return out;
}

// The row's mesh where its actor stands. The game's matrices are bone from
// rest already.
struct LaidSurface {
    std::vector<Matrix44f> pose, invBind;
    EmitSurface surface;
    LaidSurface(const Value& row, const std::vector<std::shared_ptr<const EmitMesh>>& meshes) {
        if (!row.Has("mesh") || row["lost"].I() != 0)
            return;
        surface.mesh = meshes[static_cast<std::size_t>(row["mesh"].I())];
        surface.toWorld = ReadMatrix(row["matrix"]);
        if (row.Has("pose"))
            for (const auto& m : row["pose"].A())
                pose.push_back(ReadMatrix(*m));
        invBind.assign(pose.size(), Matrix44f::identity());
        surface.pose = pose;
        surface.invBind = invBind;
    }
};

} // namespace

TEST_CASE("D4 attractor offsets match the game", "[d4][particle][oracle]") {
    Tally t{"attractor offset"};
    for (const auto& r : SurfaceGolden()["offset"].A()) {
        const Value& row = *r;
        const pd4::Attractor a{
            .volume = row["volume"].I(), .radius = row["radius"].F(), .height = row["height"].F()};
        pd4::MwcRng rng{row["rng"][0].U(), row["rng"][1].U()};
        const Vector3f off = pd4::AttractorOffset(a, rng);
        Words w{row["after"]};
        w.Is("offset", off);
        Words s{row["rngAfter"]};
        s.Is("lo", rng.lo);
        s.Is("hi", rng.hi);
        t.Check(w.off.empty() && s.off.empty(), "volume " + std::to_string(a.volume) + w.off + s.off);
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 surface frames match the game", "[d4][particle][oracle]") {
    Tally t{"surface frame"};
    for (const auto& r : SurfaceGolden()["frame"].A()) {
        const Value& row = *r;
        const pd4::Quat sys = Q4(row["sys"]);
        const pd4::Quat ride = row["bone"].I() < 0 ? sys : pd4::QuatMul(Q4(row["actor"]), Q4(row["turn"]));
        const pd4::Quat q = pd4::SurfaceFrame(sys, ride, Vec(row["normal"]));
        Words w{row["after"]};
        w.Is("x", q.x);
        w.Is("y", q.y);
        w.Is("z", q.z);
        w.Is("w", q.w);
        t.Check(w.off.empty(), "bone " + std::to_string(row["bone"].I()) + " normal " + Show(Vec(row["normal"])) + w.off);
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 surface births match the game", "[d4][particle][oracle]") {
    Tally place{"surface place"}, bone{"surface bone"}, stream{"surface stream"};
    const auto meshes = SurfaceMeshes();
    for (const auto& r : SurfaceGolden()["surface"].A()) {
        const Value& row = *r;
        const LaidSurface laid(row, meshes);
        const EmitSurface& surface = laid.surface;
        pd4::EmitterParams p;
        p.kind = pd4::ShapeKind::SubObject;
        p.surface = surface.mesh ? &surface : nullptr;
        p.part = row["part"].I();
        p.sub = row["sub"].I();
        p.counter = row["counter"].U();
        p.sequential = row["sequential"].I() != 0;
        if (p.sequential) {
            p.seqLo = row["range"][0].F();
            p.seqHi = row["range"][1].F();
        }
        pd4::MwcRng rng{row["rng"][0].U(), row["rng"][1].U()};
        Vector3f pos{}, normal{};
        f32 phase = 0.0f;
        i32 under = -1;
        pd4::SampleEmitter(rng, p, 1, 0, phase, pos, normal, &under);
        const std::string where = "mesh " + std::to_string(row["mesh"].I()) + " part " + std::to_string(p.part) +
                                  " sub " + std::to_string(p.sub) + (p.sequential ? " in turn" : "");
        Words w{row["pos"]}, n{row["normal"]}, s{row["rngAfter"]};
        w.Is("pos", pos);
        n.Is("normal", normal);
        s.Is("lo", rng.lo);
        s.Is("hi", rng.hi);
        place.Check(w.off.empty() && n.off.empty(), where + w.off + n.off);
        bone.Check(under == row["bone"].I(),
                   where + " bone " + std::to_string(under) + " want " + std::to_string(row["bone"].I()));
        stream.Check(s.off.empty(), where + s.off);
    }
    CHECK(place.bad == 0);
    CHECK(bone.bad == 0);
    CHECK(stream.bad == 0);
}

TEST_CASE("D4 stuck and attracted particles match the game", "[d4][particle][oracle]") {
    Tally death{"stuck death"}, motion{"stuck motion"}, state{"stuck state"}, stream{"stuck stream"};
    const auto meshes = SurfaceMeshes();
    Tally::golden = -1;
    for (const auto& r : SurfaceGolden()["update"].A()) {
        const Value& row = *r;
        ++Tally::golden;
        auto desc = UpdateDesc(row);
        pd4::Emitter e(desc, 1);
        pd4::EmitterTestAccess::Lay(e, row);
        const LaidSurface laid(row, meshes);
        pd4::EmitterTestAccess::LaySurface(e, row, laid.surface);
        const Value& q = row["particle"];
        pd4::Particle p;
        p.age = q["age"].F();
        p.life = q["life"].F();
        p.seed = q["seed"].U();
        p.rng = pd4::MwcRng{q["rng"][0].U(), q["rng"][1].U()};
        p.moved = true;
        p.local = Vec(q["local"]);
        p.birthIndex = q["index"].I();
        p.birthCount = q["count"].I();
        p.evenPhase = q["evenPhase"].F();
        p.birthSysPos = Vec(q["birthSysPos"]);
        p.vel = Vec(q["vel"]);
        const Value& m = q["motion"];
        p.worldAccVel = {m[0].F(), m[1].F(), m[2].F()};
        p.relPrev = {m[3].F(), m[4].F(), m[5].F()};
        p.relAccVel = {m[7].F(), m[8].F(), m[9].F()};
        p.relTravel = {m[10].F(), m[11].F(), 0.0f};
        p.attractPrev = q["attractPrev"].F();
        p.birthQuat = Q4(q["birthQuat"]);
        p.pos = Vec(q["pos"]);
        p.worldPrev = Vec(q["worldPrev"]);
        p.explosion = Vec(q["explosion"]);
        p.surfacePrev = Vec(q["surfacePrev"]);
        p.counter = q["counter"].U();
        p.normal = Vec(q["normal"]);
        p.attractOff = Vec(q["attractOff"]);
        const Value& n = q["noise"];
        p.noise = {.timer = n[0].F(),
                   .period = n[1].F(),
                   .target = {n[2].F(), n[3].F(), n[4].F()},
                   .prev = {n[5].F(), n[6].F(), n[7].F()}};
        p.dir = {0, 0, 0};
        const bool live = pd4::EmitterTestAccess::Update(e, p, row["dt"].F(), row["first"].I() != 0);
        const bool dead = row["dead"].I() != 0;
        const std::string where = "kind " + std::to_string(row["shape"]["kind"].I()) +
                                  (desc->flags & 2u ? " stuck" : "") + (row.Has("attractor") ? " drawn" : "") +
                                  " facing " + std::to_string(desc->facing);
        death.Check(live != dead, where + (live ? " live" : " dead"));
        const pd4::MwcRng s = pd4::EmitterTestAccess::Stream(e);
        stream.Check(s.lo == row["rngAfter"][0].U() && s.hi == row["rngAfter"][1].U(), where);
        if (!live || dead)
            continue;
        const auto against = [&](std::initializer_list<std::pair<i32, Vector3f>> values) {
            std::string off;
            for (const auto& [at, v] : values)
                if (!SameAt(row, at, v))
                    off += " P+" + std::to_string(at) + " " + Show(v) + " want " + GameAt(row, at, 3);
            return off;
        };
        std::string off = against({{204, p.pos}, {216, p.disp}, {240, p.dir}});
        if (!SameAt(row, 188, p.birthQuat))
            off += " quat " + Show(p.birthQuat) + " want " + GameAt(row, 188, 4);
        motion.Check(off.empty(), where + off);
        off = against({{36, p.local},
                       {136, p.worldAccVel},
                       {148, p.relPrev},
                       {164, p.relAccVel},
                       {176, p.relTravel},
                       {228, p.worldPrev},
                       {264, p.explosion},
                       {276, p.surfacePrev},
                       {444, p.attractOff},
                       {512, p.noise.target}});
        if (!SameAt(row, 160, p.attractPrev) || !SameAt(row, 504, p.noise.timer) || !SameAt(row, 56, p.evenPhase))
            off += " attract " + std::to_string(p.attractPrev) + " want " + GameAt(row, 160, 1);
        state.Check(off.empty(), where + off);
    }
    Tally::golden = -1;
    CHECK(death.bad == 0);
    CHECK(motion.bad == 0);
    CHECK(state.bad == 0);
    CHECK(stream.bad == 0);
}

// ---- The Verlet chain, and whole systems frame by frame ----------------------

namespace {

const Value& SystemGolden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_SYSTEM_GOLDEN);
    return *doc;
}

pd4::ChainPhysics ReadPhysics(const Value& v) {
    return {.flags = v["flags"].U(),
            .maxIterations = v["iterations"].I(),
            .friction = v["friction"].F(),
            .rollingResistance = v["rolling"].F(),
            .restitution = v["restitution"].F(),
            .dragCoeff = v["drag"].F(),
            .airBuoyancy = v["buoyancy"].F(),
            .accelerationMax = v["maxAcceleration"].F(),
            .speedMax = v["maxSpeed"].F(),
            .gravityMultiplier = v["gravity"].F(),
            .randomAccel = {v["random"][0].F(), v["random"][1].F()}};
}

} // namespace

TEST_CASE("D4 Verlet chain matches the game", "[d4][particle][oracle]") {
    Tally step{"chain step"}, sleep{"chain sleep"}, stream{"chain stream"};
    Tally::golden = -1;
    for (const auto& r : SystemGolden()["chain"].A()) {
        const Value& row = *r;
        ++Tally::golden;
        const pd4::ChainPhysics physics = ReadPhysics(row["physics"]);
        std::vector<pd4::PointMass> masses;
        for (const auto& m : row["masses"].A())
            masses.push_back({.invMass = (*m)["invMass"].F(),
                              .pos = Vec((*m)["pos"]),
                              .prev = Vec((*m)["pos"]),
                              .vel = Vec((*m)["vel"]),
                              .touching = (*m)["touching"].I() != 0});
        std::vector<pd4::ChainConstraint> constraints;
        for (const auto& c : row["constraints"].A())
            constraints.push_back({(*c)[0].I(), (*c)[1].I(), (*c)[2].F()});
        pd4::MwcRng rng{row["global"][0].U(), row["global"][1].U()};
        const f32 k = row["windFactor"].F();
        const Vector3f wind = Vec(row["wind"]);
        const pd4::ChainWorld world{.wind = {wind.x * k, wind.y * k, wind.z * k},
                                    .collides = row["collide"].I() != 0,
                                    .radius = row["radius"].F(),
                                    .rng = &rng};
        bool awake = true;
        for (const auto& s : row["steps"].A()) {
            if (awake)
                awake = pd4::ChainStep(masses, constraints, physics, world, (*s)["dt"].F());
            std::string off;
            for (std::size_t i = 0; i < masses.size(); ++i) {
                Words w{(*s)["after"][i]};
                w.Is("invMass", masses[i].invMass);
                w.Is("pos", masses[i].pos);
                w.Is("prev", masses[i].prev);
                w.Is("vel", masses[i].vel);
                w.Is("touching", static_cast<u32>(masses[i].touching));
                off += w.off;
            }
            step.Check(off.empty(), off);
            sleep.Check(awake == ((*s)["awake"].I() != 0), awake ? "awake" : "asleep");
            stream.Check(rng.lo == (*s)["global"][0].U() && rng.hi == (*s)["global"][1].U(), "stream");
        }
    }
    Tally::golden = -1;
    CHECK(step.bad == 0);
    CHECK(sleep.bad == 0);
    CHECK(stream.bad == 0);
}

TEST_CASE("D4 systems match the game frame by frame", "[d4][particle][oracle]") {
    using Access = pd4::EmitterTestAccess;
    Tally count{"system count"}, particles{"system particles"}, streams{"system streams"}, ends{"system end"},
        sleep{"system sleep"};
    Tally::golden = -1;
    for (const auto& r : SystemGolden()["system"].A()) {
        const Value& row = *r;
        ++Tally::golden;
        auto d = UpdateDesc(row);
        d->boundingRadius = 0.0f; // "radius" is the masses' here
        d->collisionRadius = row["radius"].F();
        d->outroDuration = row["outroDuration"].F();
        d->mass = row["mass"].F();
        d->windFactor = row["windFactor"].F();
        d->simulated = row["physics"].Has("flags");
        if (d->simulated)
            d->physics = ReadPhysics(row["physics"]);
        pd4::Emitter e(d, 1);
        Access::LaySystem(e, row);
        int n = -1;
        for (const auto& f : row["frames"].A()) {
            const Value& frame = *f;
            const std::string where = "type " + std::to_string(d->type) + " frame " + std::to_string(++n) + ":";
            const bool ended = e.Finished();
            Access::Frame(e, frame);
            const bool over = frame.Has("over");
            ends.Check(over ? e.Finished() : !ended, where + (over ? " the game's ended" : " ours ended"));
            if (over || ended)
                break;
            const auto& want = frame["particles"];
            const auto& got = e.Particles();
            count.Check(got.size() == want.Size(), where + " " + std::to_string(got.size()) + " live, want " +
                                                       std::to_string(want.Size()));
            std::string off;
            for (std::size_t i = 0; i < std::min<std::size_t>(got.size(), want.Size()) && off.empty(); ++i) {
                const pd4::Particle& p = got[i];
                Words w{want[i]};
                w.Is("flags", static_cast<u32>(p.moved) | (p.dead ? 4u : 0u));
                w.Is("pos", p.pos);
                w.Is("seed", p.seed);
                w.Is("age", p.age);
                w.Is("life", p.life);
                w.Is("disp", p.disp);
                w.Is("dir", p.dir);
                w.Is("roll", p.roll);
                if (p.dead) {
                    w.at += 2; // no appearance yet when its first update killed it; nothing draws it
                } else {
                    w.Is("alpha", p.alpha);
                    w.Is("scale", p.scale);
                }
                if (d->PointMasses()) {
                    w.Is("invMass", p.mass.invMass);
                    w.Is("mass", p.mass.pos);
                    w.Is("vel", p.mass.vel);
                    w.Is("touching", static_cast<u32>(p.mass.touching));
                }
                if (!w.off.empty())
                    off = " particle " + std::to_string(i) + w.off;
            }
            particles.Check(off.empty(), where + off);
            const pd4::MwcRng s = Access::Stream(e), g = Access::Global(e);
            const bool same = s.lo == frame["rng"][0].U() && s.hi == frame["rng"][1].U() &&
                              g.lo == frame["global"][0].U() && g.hi == frame["global"][1].U();
            streams.Check(same, where + " streams");
            if (d->PointMasses())
                sleep.Check(Access::Awake(e) == (frame["awake"].I() != 0), where + (Access::Awake(e) ? " awake" : " asleep"));
            // Past its first difference a row says nothing more.
            if (!off.empty() || !same || got.size() != want.Size())
                break;
        }
    }
    Tally::golden = -1;
    CHECK(count.bad == 0);
    CHECK(particles.bad == 0);
    CHECK(streams.bad == 0);
    CHECK(ends.bad == 0);
    CHECK(sleep.bad == 0);
}

// ---- The quad's camera offset and pixel clamp --------------------------------

TEST_CASE("D4 camera offset and pixel clamp match the game", "[d4][particle][oracle]") {
    Tally draw{"camera offset draw"}, offset{"camera offset"}, clamp{"pixel clamp"};
    for (const auto& r : UpdateGolden()["offset"].A()) {
        const Value& row = *r;
        auto desc = std::make_shared<pd4::EmitterDesc>();
        desc->flags = row["flags"].U();
        desc->caps = row["caps"].U();
        if (row["paths"].Has("cameraOffset"))
            desc->cameraOffset = ReadPath(row["paths"]["cameraOffset"]);
        pd4::Emitter e(desc, 1);
        pd4::EmitterTestAccess::LayContext(e, row);
        pd4::Particle p;
        p.age = row["age"].F();
        p.life = row["life"].F();
        p.seed = row["seed"].U();
        p.pos = Vec(row["pos"]);
        const f32 off = pd4::EmitterTestAccess::CameraOffsetDraw(e, p);
        draw.Check(BitsOf(off) == row["offset"].U(),
                   "offset " + std::to_string(off) + " want " + std::to_string(FromBits(row["offset"].U())));
        const Vector3f at = pd4::EmitterTestAccess::CameraOffset(e, p, Vec(row["eye"]), Vec(row["forward"]));
        const Value& w = row["posAfter"];
        offset.Check(BitsOf(at.x) == w[0].U() && BitsOf(at.y) == w[1].U() && BitsOf(at.z) == w[2].U(),
                     "pos " + Show(at) + " want " + Show(Vector3f{FromBits(w[0].U()), FromBits(w[1].U()),
                                                                     FromBits(w[2].U())}));
    }
    for (const auto& r : UpdateGolden()["clamp"].A()) {
        const Value& row = *r;
        pd4::EmitterDesc d;
        d.minSize = static_cast<u32>(row["min"].I());
        d.maxSize = static_cast<u32>(row["max"].I());
        Matrix44f view{}, proj{};
        for (std::size_t i = 0; i < 16; ++i) {
            view.data[i / 4][i % 4] = FromBits(row["view"][i].U());
            proj.data[i / 4][i % 4] = FromBits(row["proj"][i].U());
        }
        // The game's metres are the renderer's units here.
        const f32 got = pd4::ClampPixelSize(d, row["size"].F(), {row["axes"][0].F(), row["axes"][1].F(), 0.0f},
                                            Vec(row["pos"]), view, pd4::ViewProjection(view, proj),
                                            static_cast<f32>(row["target"][0].I()),
                                            static_cast<f32>(row["target"][1].I()), 1.0f);
        clamp.Check(BitsOf(got) == row["out"].U(),
                    "size " + std::to_string(got) + " want " + std::to_string(FromBits(row["out"].U())));
    }
    CHECK(offset.rows > 0);
    CHECK(clamp.rows > 0);
    CHECK(draw.bad == 0);
    CHECK(offset.bad == 0);
    CHECK(clamp.bad == 0);
}

TEST_CASE("D4 billboard vertex records match the game", "[d4][particle][oracle]") {
    // `tools/d4_oracle/record_records.py`: `ParticleBillboard_EmitVertices`
    // over a context with no texture resource, so every UV set is the plain
    // quad over its frame. A word the game leaves unwritten is not compared.
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_RECORD_GOLDEN);
    Tally t{"billboard record"};
    for (const auto& r : (*doc)["billboard"].A()) {
        const Value& v = *r;
        pd4::BillboardRecord b;
        const u32 flags = v["flags"].U();
        b.flipU = (flags & 2u) != 0;
        b.flipV = (flags & 4u) != 0;
        b.scale = v["size"].F();
        b.axes = {v["axis"][0].F(), v["axis"][1].F()};
        b.roll = v["roll"].F();
        b.color0 = v["color"][0].U();
        b.color1 = v["color"][1].U();
        for (std::size_t i = 0; i < 4; ++i) {
            b.t10[i] = v["t10"][i].F();
            b.t11[i] = v["t11"][i].F();
        }
        b.pos = {v["pos"][0].F(), v["pos"][1].F(), v["pos"][2].F()};
        b.frame = {v["quat"][0].F(), v["quat"][1].F(), v["quat"][2].F(), v["quat"][3].F()};

        const i32 primary = v["primary"].I();
        pd4::TexAnim anim;
        anim.width = 256;
        anim.height = 256;
        for (const auto& f : v["frames"].A())
            anim.frames.push_back(Rect(*f));
        pd4::TexAnimState s;
        s.frameInt = v["frameInt"].I();
        pd4::TexFrame frame;
        const Vector2f h = pd4::BillboardHalfSize(b.scale, b.axes.x, b.axes.y, primary >= 0 ? &anim : nullptr,
                                                  primary >= 0 ? &s : nullptr, frame);
        b.half = {h.x, h.y};
        const Value& uv = v["uv"];
        i32 top = -1;
        for (std::size_t k = 0; k < uv.Size(); ++k) {
            const i32 set = uv[k].I();
            if (set < 0)
                continue;
            top = std::max(top, set);
            b.sets[static_cast<std::size_t>(set)] =
                pd4::PlainQuadUv(static_cast<i32>(k) == primary ? frame : pd4::TexFrame{}, b.flipU, b.flipV);
        }
        b.setCount = top + 1;
        // Only the primary has a state to read a frame from.
        const Value& blend = v["blend"];
        for (std::size_t i = 0; i < blend.Size() && i < 2; ++i)
            b.t12[i] = primary >= 0 && blend[i].I() == primary ? v["frame"].F() : 0.0f;

        flakes::renderer::particle::D4GameParticleVertex out[5];
        pd4::BillboardRecords(b, out);
        u32 words[5 * 29];
        std::memcpy(words, out, sizeof words);
        const Value& want = v["out"];
        std::string bad;
        for (std::size_t i = 0; i < 5 * 29; ++i) {
            const u32 w = Hex(want[i]);
            if (w != 0x7FBADBADu && w != words[i] && bad.size() < 200)
                bad += " word " + std::to_string(i) + " " + std::to_string(words[i]) + " want " + std::to_string(w);
        }
        t.Check(bad.empty(), bad);
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 decal records match the game", "[d4][particle][oracle]") {
    // `tools/d4_oracle/record_decals.py`: `sub_140FEDB10` over a system of one
    // particle. A word the game leaves unwritten is not compared.
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_DECAL_GOLDEN);
    Tally t{"decal record"};
    for (const auto& r : (*doc)["decal"].A()) {
        const Value& v = *r;
        pd4::DecalRecord d;
        d.pos = Vec(v["pos"]);
        d.frame = {v["quat"][0].F(), v["quat"][1].F(), v["quat"][2].F(), v["quat"][3].F()};
        d.roll = v["roll"].F();
        d.scale = v["size"].F();
        d.axes = {v["axis"][0].F(), v["axis"][1].F()};
        d.depth = v["depth"].F();
        d.alignment = v["alignment"].I();
        for (std::size_t i = 0; i < 3; ++i)
            d.color[i] = static_cast<u8>(v["color"][i].U());
        d.color[3] = static_cast<u8>(static_cast<i32>(std::nearbyint(v["alpha"].F() * 255.0f)));
        d.aux = static_cast<u8>(v["aux"].U());
        for (std::size_t i = 0; i < 4; ++i)
            d.values[i] = v["values"][i].F();
        for (std::size_t i = 0; i < 2; ++i)
            if (const i32 k = v["flipbook"][i].I(); k >= 0)
                d.frames[i] = v["frame"][static_cast<std::size_t>(k)].F();
        if (v["primary"].I() >= 0) {
            pd4::TexAnim anim;
            anim.kind = v["kind"].S() == "scale" ? pd4::TexAnimKind::Scale : pd4::TexAnimKind::FrameByFrame;
            anim.uScale = v["scale"][0].F();
            anim.vScale = v["scale"][1].F();
            anim.playbackMode = v["playback"].I();
            anim.width = v["texture"][0].U();
            anim.height = v["texture"][1].U();
            for (const auto& f : v["frames"].A()) {
                const Value& w = *f;
                anim.frames.push_back({w[0].F(), w[1].F(), w[2].F(), w[3].F(), w[4].F(), w[5].F(), w[6].F(), w[7].F()});
            }
            pd4::TexAnimState s;
            s.frameInt = v["frameInt"].I();
            s.rate = v["rate"].F();
            pd4::TexFrame frame;
            d.aspect = pd4::BillboardHalfSize(2.0f, 1.0f, 1.0f, &anim, &s, frame).y;
            if (v["trimmed"].B())
                d.trim = pd4::DecalTrim(anim, s, v["blended"].I() != 0);
        }
        const flakes::renderer::particle::D4GameDecal out = pd4::MakeDecal(d);

        u32 words[80], box[21];
        std::memcpy(words, &out, sizeof words);
        std::memcpy(box, out.world, 12 * 4);
        for (std::size_t i = 0; i < 3; ++i)
            std::memcpy(box + 12 + 3 * i, &out.inverse[i], 3 * 4);
        std::string bad;
        const auto check = [&](const char* what, const u32* have, const Value& want) {
            for (std::size_t i = 0; i < want.Size(); ++i) {
                const u32 w = Hex(want[i]);
                if (w != 0x7FBADBADu && w != have[i] && bad.size() < 200)
                    bad += std::string(" ") + what + std::to_string(i) + " " + std::to_string(FromBits(have[i])) +
                           " want " + std::to_string(FromBits(w)) + " (" +
                           std::to_string(static_cast<i64>(have[i]) - static_cast<i64>(w)) + ")";
            }
        };
        check("word ", words, v["out"]);
        check("box ", box, v["box"]);
        t.Check(bad.empty(), bad);
    }
    CHECK(t.bad == 0);
}

TEST_CASE("D4 trail vertex records match the game", "[d4][particle][oracle]") {
    // `tools/d4_oracle/record_trails.py`: the four `Trail_Build*` over
    // synthetic points, each point's vertices in the order the game writes them.
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_TRAIL_GOLDEN);
    const std::pair<const char*, i32> kinds[] = {{"ribbon", 0}, {"cross", 1}, {"camera", 2}, {"tube", 3}};
    const auto vec = [](const Value& a) { return Vector3f{a[0].F(), a[1].F(), a[2].F()}; };
    for (const auto& [name, type] : kinds) {
        Tally t{name};
        for (const auto& r : (*doc)[name].A()) {
            const Value& v = *r;
            const i32 links = v["links"].I();
            std::vector<pd4::Trail::Point> points;
            for (const auto& pp : v["points"].A()) {
                const Value& p = *pp;
                pd4::Trail::Point o;
                for (i32 j = 0; j < links; ++j) {
                    const std::size_t u = static_cast<std::size_t>(j);
                    o.pos[u] = vec(p["pos"][u]);
                    o.normal[u] = vec(p["normal"][u]);
                    o.dir[u] = vec(p["dir"][u]);
                }
                const u32 c0 = p["c0"].U(), c1 = p["c1"].U();
                std::memcpy(o.c0.data(), &c0, 4);
                std::memcpy(o.c1.data(), &c1, 4);
                o.intensity = p["values"][0].F();
                o.distortion = p["values"][1].F();
                o.gradient = p["values"][2].F();
                o.random = p["values"][3].F();
                o.dist = p["dist"].F();
                o.width = p["width"].F();
                points.push_back(o);
            }
            std::vector<Vector3f> sides;
            if (v.Has("side"))
                for (const auto& s : v["side"].A())
                    sides.push_back(vec(*s));
            Vector3f ref = vec(v["tangentRef"]);
            std::vector<pd4::TrailMeshVertex> mesh;
            std::vector<u32> tris;
            pd4::TrailBuildMesh({type, links, v["circle"].I(), v["base"].F(), v["scaleT"].F(), points, sides}, ref,
                                mesh, tris);
            const f32 f = pd4::TrailOutroFactor(v["outro"].I() != 0, v["length"].F(), v["outroLength"].F());
            std::vector<u32> words;
            for (const pd4::TrailMeshVertex& m : mesh) {
                const flakes::renderer::particle::D4GameTrailVertex rec =
                    pd4::TrailRecord(m, points[static_cast<std::size_t>(m.point)], v["repeat"].F(), f);
                u32 w[12];
                std::memcpy(w, &rec, sizeof w);
                words.insert(words.end(), w, w + 12);
            }
            const Value& want = v["out"];
            std::string bad;
            if (words.size() != want.Size())
                bad = "vertices " + std::to_string(words.size() / 12) + " want " + std::to_string(want.Size() / 12);
            for (std::size_t i = 0; bad.empty() && i < words.size(); ++i)
                if (Hex(want[i]) != words[i])
                    bad = "vertex " + std::to_string(i / 12) + " word " + std::to_string(i % 12) + " " +
                          Hex8(words[i]) + " want " + want[i].S();
            const Vector3f after = vec(v["tangentRefAfter"]);
            if (bad.empty() && (BitsOf(after.x) != BitsOf(ref.x) || BitsOf(after.y) != BitsOf(ref.y) ||
                                BitsOf(after.z) != BitsOf(ref.z)))
                bad = "+256 after the build";
            t.Check(bad.empty(), bad);
        }
        CHECK(t.bad == 0);
    }
}

TEST_CASE("D4 rope vertex records match the game", "[d4][particle][oracle]") {
    // `tools/d4_oracle/record_ropes.py`: Rope_Submit's four builders over
    // synthetic points, each point's vertices in the order the game writes them.
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_ROPE_GOLDEN);
    const std::pair<const char*, i32> kinds[] = {{"ribbon", 0}, {"cross", 1}, {"camera", 2}, {"tube", 3}};
    const auto vec = [](const Value& a) { return Vector3f{a[0].F(), a[1].F(), a[2].F()}; };
    const auto mat = [](const Value& a) {
        Matrix44f m;
        for (std::size_t k = 0; k < 16; ++k)
            m.data[k / 4][k % 4] = a[k].F();
        return m;
    };
    for (const auto& [name, type] : kinds) {
        Tally t{name};
        for (const auto& r : (*doc)[name].A()) {
            const Value& v = *r;
            std::vector<pd4::Rope::Point> points;
            for (const auto& pp : v["points"].A()) {
                const Value& p = *pp;
                pd4::Rope::Point o;
                o.pos = vec(p["pos"]);
                o.offset = p["offset"].F();
                o.width = p["width"].F();
                const u32 c0 = p["c0"].U(), c1 = p["c1"].U();
                std::memcpy(o.c0.data(), &c0, 4);
                std::memcpy(o.c1.data(), &c1, 4);
                o.intensity = p["values"][0].F();
                o.distortion = p["values"][1].F();
                o.gradient = p["values"][2].F();
                o.random = p["values"][3].F();
                points.push_back(o);
            }
            pd4::RopeMeshInput in{type,          v["circle"].I(),       v["bend"].F(),         v["repeat"].F(),
                                  v["total"].F(), v["flipU"].I() != 0, v["flipV"].I() != 0, vec(v["up"]),
                                  points};
            Matrix44f view, inverse;
            if (v.Has("view")) {
                view = mat(v["view"]);
                inverse = mat(v["viewInverse"]);
                in.view = &view;
                in.viewInverse = &inverse;
            }
            std::vector<pd4::RopeMeshVertex> mesh;
            std::vector<u32> tris;
            pd4::RopeBuildMesh(in, mesh, tris);
            std::vector<u32> words;
            for (const pd4::RopeMeshVertex& m : mesh) {
                const flakes::renderer::particle::D4GameTrailVertex rec =
                    pd4::RopeRecord(m, points[static_cast<std::size_t>(m.point)]);
                u32 w[12];
                std::memcpy(w, &rec, sizeof w);
                words.insert(words.end(), w, w + 12);
            }
            const Value& want = v["out"];
            std::string bad;
            if (words.size() != want.Size())
                bad = "vertices " + std::to_string(words.size() / 12) + " want " + std::to_string(want.Size() / 12);
            for (std::size_t i = 0; bad.empty() && i < words.size(); ++i)
                if (Hex(want[i]) != words[i])
                    bad = "vertex " + std::to_string(i / 12) + " word " + std::to_string(i % 12) + " " +
                          Hex8(words[i]) + " want " + want[i].S();
            t.Check(bad.empty(), bad);
        }
        CHECK(t.bad == 0);
    }
}
