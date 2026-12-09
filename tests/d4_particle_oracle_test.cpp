// ============================================================================
// Diablo IV particles against the game (D4_SUPPORT_PLAN.md P6.1).
//
// `tests/data/d4/particle_golden.json` holds Diablo IV.exe 3.3.0's own
// answers, recorded under Unicorn by `tools/d4_oracle/record_particle.py`
// (git-ignored, with the image): the particle draw, the easings, the four
// path evaluators and the burst, the path lanes, the emitter sampler, the five
// motion models, the vector field (its sampler, Euler turn and motion), the
// two flipbooks, the two scrolls, the quad UVs, the billboard's half size and
// the vertex's float to half on synthetic inputs. The runtime must give the
// same bits, but where a sine is taken: the game's is its own vector one, so a
// sphere's or cylinder's position, an Euler turn or a turned scroll's UVs, may
// sit a few ulps off it.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "oracle_golden.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_path.h"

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

// The worst sampler row measures 7.
constexpr f32 kSineEpsilons = 16.0f;

// The distance in float epsilons at the scale of the larger of 1 and the
// value: what the game's vector sine leaves between it and std::sin.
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

// Facing 18 carries its yaw's sine through the surface turn and two bases
// (measures 1.25).
constexpr f32 kSurfaceEpsilons = 4.0f;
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
