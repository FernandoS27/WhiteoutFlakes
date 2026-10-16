// ============================================================================
// The SC2 ribbon module measured against the ORIGINAL rather than against its
// own description: `tools/sc2_ribbon_oracle/` runs the real StarCraft II 4.8
// client under Unicorn and records what it computed; this replays those
// goldens. No emulator and no binary needed to run it — that is the point.
//
// O1 (this file's first citizen) is the load-time simulation-technique
// derivation: the golden is the full 720-vector truth table over every
// decision bit `Ribbon_SelectSimTechnique` reads, so a pass means our
// `SelectSc2SimTechnique` IS that function, boundary behaviour included —
// noise exactly float32(0.001) does not demote, and the forces operand is
// the fallback-pair dword (SC2_RIBBON_RE.md §3).
// ============================================================================

#include "oracle_golden.h"
#include "renderer/particle/sc2/sc2_kernels_emit.h"
#include "renderer/ribbon/ribbon_emitter.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_element_math.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <catch2/catch_test_macros.hpp>

using namespace whiteout::flakes;
using namespace whiteout::flakes::renderer::ribbon;
// The element math moved out of `ribbon::` into `sc2::` (R6), so the
// using-directive above no longer reaches it.
namespace vs = whiteout::flakes::renderer::sc2::vs;
namespace fs = std::filesystem;

namespace {

fs::path GoldenDir() {
    if (const char* v = std::getenv("WDX_SC2_RIBBON_GOLDEN"); v && *v)
        return fs::path(v);
#ifdef WDX_SC2_RIBBON_GOLDEN_DIR
    return fs::path(WDX_SC2_RIBBON_GOLDEN_DIR);
#else
    return {};
#endif
}

f32 Bits(const wdx_golden::Value& v) {
    return std::bit_cast<f32>(v.U());
}

/// A float lane stored as a shortest-decimal (elem_f32 / read_f32 in the gate).
void CloseRel(f32 got, f32 want, f32 rtol, const char* what) {
    const f32 tol = rtol * (std::max)(1.0f, std::fabs(want));
    INFO(what << " got=" << got << " want=" << want);
    REQUIRE(std::fabs(got - want) <= tol);
}

} // namespace

TEST_CASE("o1: technique selection replays the binary's truth table",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o1_simtech.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string() + "; record with tools/sc2_ribbon_oracle");

    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() >= 720);

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];

        Sc2RibbonEmitterConfig cfg;
        cfg.flags = in["flags"].U();
        cfg.splines.resize(static_cast<std::size_t>(in["splineCount"].I()));
        cfg.forcesFallback = in["forces"].U();
        cfg.noiseAmplitude = std::bit_cast<f32>(in["noiseBits"].U());
        cfg.cullMethod = static_cast<u8>(in["cull"].I());

        const u8 got = static_cast<u8>(SelectSc2SimTechnique(cfg));
        const u8 want = static_cast<u8>(c["out"]["technique"].I());
        INFO("case " << i << ": flags=0x" << std::hex << cfg.flags << std::dec
                     << " splines=" << cfg.splines.size() << " forces=" << cfg.forcesFallback
                     << " noiseBits=0x" << std::hex << in["noiseBits"].U() << std::dec
                     << " cull=" << int(cfg.cullMethod));
        REQUIRE(int(got) == int(want));
    }
}

TEST_CASE("o1: the derivation lands in the desc at conversion",
          "[ribbon][sc2_ribbon][oracle]") {
    // The truth table proves the function; this pins that DescFromSc2Config
    // actually calls it — a desc whose simTechnique were left 0 would replay
    // green above and still ship the wrong integrator.
    Sc2RibbonEmitterConfig cfg;
    cfg.flags = 0x2000;
    REQUIRE(int(DescFromSc2Config(cfg).sc2.simTechnique) == 3);
    cfg.flags = 0;
    cfg.cullMethod = 1;
    REQUIRE(int(DescFromSc2Config(cfg).sc2.simTechnique) == 2);
    cfg.splines.resize(1);
    REQUIRE(int(DescFromSc2Config(cfg).sc2.simTechnique) == 1);
    cfg.noiseAmplitude = 0.5f;
    REQUIRE(int(DescFromSc2Config(cfg).sc2.simTechnique) == 4);
}

// ---------------------------------------------------------------------------
// O3 — the emit clock. `EmitGate` replays UpdateEmit bit-for-bit: the
// accumulate-or-not behaviour of every early-out, the one-period-per-call
// bank, the 1.0/3.0/startBlend returns, and the renderFlag bookkeeping.
// ---------------------------------------------------------------------------
TEST_CASE("o3: the emit clock replays UpdateEmit", "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o3_emitclock.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string buffer = in["buffer"].S();

        sc2::EmitClock clk;
        clk.dtAccumulator = Bits(in["acc0"]);
        clk.renderFlags = static_cast<u16>(in["rf0"].U());
        clk.renderFlagsHi = static_cast<u8>(in["rfHi0"].U());

        sc2::EmitGateInputs g;
        g.splinePresent = in["spline"].I() != 0;
        g.active = in["active"].I() != 0;
        g.worldReemit = in["flag8"].I() != 0;
        g.simTechnique = static_cast<SimTechnique>(in["tech"].I());
        g.haveHead = (buffer == "head");
        g.headU = Bits(in["headU"]);
        g.headBirthU = Bits(in["birthU"]);
        g.headElemPos = {Bits(in["elemX"]), 0.0f, 0.0f};
        g.quality = in["quality"].I();
        g.lodCut = in["lodCut"].I();
        g.lodReduce = in["lodReduce"].I();
        g.cullMethod = static_cast<CullMethod>(in["cull"].I());
        g.emissionScale = Bits(in["scale"]);
        g.divisions = Bits(in["div"]);
        g.lifetimeAux = Bits(in["lifeAux"]);
        g.maxLengthAux = Bits(in["maxAux"]);
        g.dt = Bits(in["dt"]);
        g.sampledActive = in["sampleActive"].I() != 0;
        g.nodeActive = in["nodeActive"].I() != 0;
        g.elementCount = in["elemCount"].U();

        const sc2::EmitGateResult r = sc2::EmitGate(clk, g);
        INFO("case " << i << " tag=" << (c.Has("tag") ? c["tag"].S() : ""));
        REQUIRE(std::bit_cast<u32>(r.ret) == out["ret_bits"].U());
        REQUIRE(std::bit_cast<u32>(clk.dtAccumulator) == out["acc_bits"].U());
        REQUIRE(u32(clk.renderFlags) == out["rf"].U());
        REQUIRE(u32(clk.renderFlagsHi) == out["rfHi"].U());
        REQUIRE(r.activeState == out["activeState"].U());
        REQUIRE((r.sampled ? 1u : 0u) == out["sampled"].U());
    }
}

// ---------------------------------------------------------------------------
// O3b — EmitSegments, the per-frame sub-step marcher (settles A2/A3). The
// binary marches head U/pos per sub-step; the C++ Sc2Append/CommitSc2Segment is
// a per-FRAME model by design (§5 deviation), so this does not replay the
// trajectory bit-for-bit. It pins the recorded truth's invariants into the
// build tree AND checks the one tight correspondence that settles A2/A3: for a
// uniform march (one append per sub-step), the C++ per-segment interpolation
// birthU = headU0 + (k/N)·headAdvance and birthPos = prev0 + k·posDelta
// reproduce the binary's per-sub-step stamping. (smoothedDir is recorded for
// O4b/inherit; the doc-reimpl in conformance.py checks it at the rcpps bound.)
// ---------------------------------------------------------------------------
TEST_CASE("o3b: EmitSegments marches head U/pos per sub-step",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o3b_emitsegments.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        INFO("case " << i << " tag=" << (c.Has("tag") ? c["tag"].S() : ""));

        const int sc = in["segmentCount"].I();
        const f32 headU0 = Bits(in["headU0"]);
        const f32 headAdv = Bits(in["headAdvance"]);
        const Vector3f prev0{in["prev"][0].F(), in["prev"][1].F(), in["prev"][2].F()};
        const Vector3f delta{in["posDelta"][0].F(), in["posDelta"][1].F(),
                             in["posDelta"][2].F()};
        const f32 headUf = Bits(out["headU"]);

        REQUIRE(out["nBegin"].U() == 1u); // begin fires even when segmentCount==0
        const auto& appends = out["appends"];
        REQUIRE(out["nAppend"].U() == appends.Size());

        if (sc == 0) {
            REQUIRE(std::bit_cast<u32>(headUf) == std::bit_cast<u32>(headU0));
            REQUIRE(appends.Size() == 0);
            continue;
        }

        // headU advances by Σ(headAdvance/N) — ≈ headAdvance up to float rounding.
        CloseRel(headUf, headU0 + headAdv, 1e-5f, "headU total");
        // Roll: prevEmitPos ends equal to headPos (bit-exact — a plain copy).
        for (int j = 0; j < 3; ++j)
            REQUIRE(out["prevEmitPos"][j].U() == out["headPos"][j].U());
        // The march endpoint: headPos = prev0 + N·posDelta.
        const Vector3f endPos{prev0.x + sc * delta.x, prev0.y + sc * delta.y,
                              prev0.z + sc * delta.z};
        CloseRel(Bits(out["headPos"][0]), endPos.x, 1e-5f, "endPos.x");
        CloseRel(Bits(out["headPos"][1]), endPos.y, 1e-5f, "endPos.y");
        CloseRel(Bits(out["headPos"][2]), endPos.z, 1e-5f, "endPos.z");

        // birthU non-decreasing (strictly rising when headAdvance>0; a zero
        // advance stamps them all equal), each within the frame's (headU0, headUf].
        f32 prevU = headU0;
        for (std::size_t j = 0; j < appends.Size(); ++j) {
            const f32 u = Bits(appends[j]["u"]);
            REQUIRE(u >= prevU);
            REQUIRE(u <= headUf + 1e-6f);
            prevU = u;
        }

        // A2/A3 tie: when a segment is appended every sub-step, the C++
        // per-segment interpolation reproduces the binary's stamping exactly.
        if (appends.Size() == static_cast<std::size_t>(sc)) {
            for (int k = 1; k <= sc; ++k) {
                const auto& a = appends[static_cast<std::size_t>(k - 1)];
                const f32 fracU = headU0 + (static_cast<f32>(k) / sc) * headAdv;
                CloseRel(Bits(a["u"]), fracU, 3e-6f, "interp birthU");
                CloseRel(Bits(a["pos"][0]), prev0.x + k * delta.x, 1e-5f, "interp pos.x");
                CloseRel(Bits(a["pos"][1]), prev0.y + k * delta.y, 1e-5f, "interp pos.y");
                CloseRel(Bits(a["pos"][2]), prev0.z + k * delta.z, 1e-5f, "interp pos.z");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O4 — the head-element writer. Direction and up run through the sin/cos
// basis, so they replay at rtol 2e-6; the size/rotation/timing/mass lanes are
// exact. (Colours and element position are pass-through in the local subset
// and covered by the surrounding sim test, not here.)
// ---------------------------------------------------------------------------
TEST_CASE("o4: the head element replays UpdateHeadSegment",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o4_head.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];

        sc2::HeadInputs h;
        h.simTechnique = static_cast<SimTechnique>(in["tech"].I());
        h.ribbonType = static_cast<whiteout::m3::RibbonType>(in["ribbonType"].I());
        h.cullMethod = static_cast<CullMethod>(in["cull"].I());
        h.swapYawPitch = (in["flags"].U() & 0x8000u) != 0;
        h.headU = Bits(in["headU"]);
        h.yawDeg = in["yaw"].F();
        h.pitchDeg = in["pitch"].F();
        h.speed = in["speed"].F();
        h.lifetime = in["lifetime"].F();
        h.size3 = {in["size"][0].F(), in["size"][1].F(), in["size"][2].F()};
        h.rotation3 = {in["rotation"][0].F(), in["rotation"][1].F(),
                       in["rotation"][2].F()};
        h.mass = in["mass"].F();
        h.maxLengthBound = 3.0f; // the fixture's constant
        h.nowMs = in["frameMs"].U();
        h.prevExpireMs = in["expire0"].U();

        sc2::HeadElement e = sc2::WriteHead(h);
        // The 1e-4 stationary floor (techs 0/2/3) moved out of WriteHead to
        // the caller (DRIFT-1: the binary floors AFTER transform+inherit). This
        // golden is the full UpdateHeadSegment and its subset is local +
        // no-inherit + identity, so replay the floor here on the local dir.
        if (AppliesStationaryFloor(h.simTechnique)) {
            const f32 sq = (e.velocity.x * e.velocity.x + e.velocity.y * e.velocity.y) +
                           e.velocity.z * e.velocity.z;
            if (sq < 1e-4f)
                e.velocity = {e.dir.x * 1e-4f, e.dir.y * 1e-4f, e.dir.z * 1e-4f};
        }
        INFO("case " << i << " tag=" << (c.Has("tag") ? c["tag"].S() : ""));

        const auto& velA = out["velA"];
        CloseRel(e.velocity.x, velA[0].F(), 2e-6f, "vel.x");
        CloseRel(e.velocity.y, velA[1].F(), 2e-6f, "vel.y");
        CloseRel(e.velocity.z, velA[2].F(), 2e-6f, "vel.z");
        // velB equals velA in the local subset.
        REQUIRE(out["velB"][0].F() == velA[0].F());

        const auto& up = out["up"];
        CloseRel(e.up.x, up[0].F(), 2e-6f, "up.x");
        CloseRel(e.up.y, up[1].F(), 2e-6f, "up.y");
        CloseRel(e.up.z, up[2].F(), 2e-6f, "up.z");

        const auto& sz = out["size3"];
        CloseRel(e.size3.x, sz[0].F(), 1e-6f, "size.x");
        CloseRel(e.size3.y, sz[1].F(), 1e-6f, "size.y");
        CloseRel(e.size3.z, sz[2].F(), 1e-6f, "size.z");

        const auto& rot = out["rot3"];
        CloseRel(e.rotation3.x, rot[0].F(), 1e-6f, "rot.x");
        CloseRel(e.rotation3.y, rot[1].F(), 1e-6f, "rot.y");
        CloseRel(e.rotation3.z, rot[2].F(), 1e-6f, "rot.z");

        REQUIRE(std::bit_cast<u32>(e.invMass) == out["invMass"].U());
        REQUIRE(std::bit_cast<u32>(e.birthU) == out["birthU"].U());
        REQUIRE(std::bit_cast<u32>(e.deathU) == out["deathU"].U());
        REQUIRE(e.expireFrameMs == out["expire"].U());
    }
}

// ---------------------------------------------------------------------------
// O4b — UpdateHeadSegment over its FULL surface (inherit / floor order /
// waves / world). Replays WriteHead (waves + swap) then the
// CommitSc2Segment velocity/up/floor sequence (ribbon_emitter.cpp:638-672),
// reconstructed here because that method reads member state. This pins DRIFT-1
// (the 1e-4 floor runs AFTER the inherit add, on the post-inherit vector) and
// DRIFT-2 (a LOCAL ribbon still folds in inherit — the binary gates on the
// flag alone, no world/local test). Direction/up run through sin/cos (+ the
// world 3x3), rtol 2e-6; size/rotation/timing/mass are exact.
//
// Not replayed, by design: the world element position is the matrix
// translation, which the C++ replaces with the per-frame interpolated origin
// (the accepted A2 deviation). And length-mode expireFrameMs uses the FINAL
// velocity magnitude in the binary, but WriteHead only has the local
// pre-inherit speed; expireFrameMs is a dead reclamation hint (never consumed),
// so a length-mode ribbon that also inherits is an accepted deviation, checked
// only where the two velocities agree.
// ---------------------------------------------------------------------------
TEST_CASE("o4b: the head element replays the full UpdateHeadSegment surface",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o4b_head_full.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        INFO("case " << i << " tag=" << (c.Has("tag") ? c["tag"].S() : ""));

        sc2::HeadInputs h;
        h.simTechnique = static_cast<SimTechnique>(in["tech"].I());
        h.ribbonType = static_cast<whiteout::m3::RibbonType>(in["ribbonType"].I());
        h.cullMethod = static_cast<CullMethod>(in["cull"].I());
        h.swapYawPitch = (in["flags"].U() & 0x8000u) != 0;
        h.headU = Bits(in["headU"]);
        h.yawDeg = in["yaw"].F();
        h.pitchDeg = in["pitch"].F();
        h.speed = in["speed"].F();
        h.lifetime = in["lifetime"].F();
        h.size3 = {in["size"][0].F(), in["size"][1].F(), in["size"][2].F()};
        h.rotation3 = {in["rotation"][0].F(), in["rotation"][1].F(),
                       in["rotation"][2].F()};
        h.mass = in["mass"].F();
        h.maxLengthBound = 3.0f;
        h.nowMs = in["frameMs"].U();
        h.prevExpireMs = in["expire0"].U();
        const auto& wv = in["waves"];
        for (int k = 0; k < 5; ++k) {
            h.waveTypes[k] = wv[static_cast<std::size_t>(k)][0].U();
            h.waveAmp[k] = wv[static_cast<std::size_t>(k)][1].F();
            h.waveFreq[k] = wv[static_cast<std::size_t>(k)][2].F();
        }
        h.overlayPhase = in["overlayPhase"].F();
        h.overlayTime = in["overlayTime"].F();

        const sc2::HeadElement e0 = sc2::WriteHead(h);

        // Reconstruct CommitSc2Segment: world transform -> inherit -> floor.
        const bool world = (in["additionalFlags"].U() & 0x8u) != 0;
        const bool inherit = (in["emitterFlags"].U() & 0x8u) != 0;
        Vector3f vel = e0.velocity, dirRef = e0.dir, up = e0.up;
        if (world) {
            whiteout::Matrix44f M;
            const bool ident = in["worldMat"].IsNull();
            for (int r = 0; r < 4; ++r)
                for (int cc = 0; cc < 4; ++cc)
                    M.data[r][cc] = ident
                        ? (r == cc ? 1.0f : 0.0f)
                        : in["worldMat"][static_cast<std::size_t>(r * 4 + cc)].F();
            vel = whiteout::transform_normal(e0.velocity, M);
            dirRef = whiteout::transform_normal(e0.dir, M);
            up = whiteout::transform_normal(e0.up, M);
        }
        if (inherit) {
            const Vector3f sd{in["smoothedDir"][0].F(), in["smoothedDir"][1].F(),
                              in["smoothedDir"][2].F()};
            const f32 pv = in["particleVel"].F();
            vel = {vel.x + sd.x * pv, vel.y + sd.y * pv, vel.z + sd.z * pv};
        }
        if (AppliesStationaryFloor(h.simTechnique)) {
            const f32 sq = (vel.x * vel.x + vel.y * vel.y) + vel.z * vel.z;
            if (sq < 1e-4f)
                vel = {dirRef.x * 1e-4f, dirRef.y * 1e-4f, dirRef.z * 1e-4f};
        }

        const auto& velA = out["velA"];
        CloseRel(vel.x, velA[0].F(), 2e-6f, "vel.x");
        CloseRel(vel.y, velA[1].F(), 2e-6f, "vel.y");
        CloseRel(vel.z, velA[2].F(), 2e-6f, "vel.z");
        REQUIRE(out["velB"][0].F() == velA[0].F()); // velA == velB

        const auto& upG = out["up"];
        CloseRel(up.x, upG[0].F(), 2e-6f, "up.x");
        CloseRel(up.y, upG[1].F(), 2e-6f, "up.y");
        CloseRel(up.z, upG[2].F(), 2e-6f, "up.z");

        const auto& sz = out["size3"];
        CloseRel(e0.size3.x, sz[0].F(), 2e-6f, "size.x");
        CloseRel(e0.size3.y, sz[1].F(), 2e-6f, "size.y");
        CloseRel(e0.size3.z, sz[2].F(), 2e-6f, "size.z");

        const auto& rot = out["rot3"];
        CloseRel(e0.rotation3.x, rot[0].F(), 1e-6f, "rot.x");
        CloseRel(e0.rotation3.y, rot[1].F(), 1e-6f, "rot.y");
        CloseRel(e0.rotation3.z, rot[2].F(), 1e-6f, "rot.z");

        REQUIRE(std::bit_cast<u32>(e0.invMass) == out["invMass"].U());
        REQUIRE(std::bit_cast<u32>(e0.birthU) == out["birthU"].U());
        REQUIRE(std::bit_cast<u32>(e0.deathU) == out["deathU"].U());
        if (!(h.cullMethod == CullMethod::Length && inherit))
            REQUIRE(e0.expireFrameMs == out["expire"].U());

        // Alpha overlay wave: each stop's alpha byte + wave*255, clamped [0,255]
        // (0 when the sum is negative).
        const u32 col[3] = {in["colStart"].U(), in["colMid"].U(),
                            in["colEnd"].U()};
        for (int k = 0; k < 3; ++k) {
            const f32 v94 = static_cast<f32>((col[k] >> 24) & 0xFFu) +
                            e0.alphaWave * 255.0f;
            const int b = (v94 >= 0.0f) ? static_cast<int>(std::fminf(v94, 255.0f))
                                        : 0;
            INFO("alpha byte " << k);
            REQUIRE(static_cast<u32>(static_cast<u8>(b)) ==
                    out["alphaBytes"][static_cast<std::size_t>(k)].U());
        }
    }
}

// ---------------------------------------------------------------------------
// O4c — the emitter matrix's scale. kind "head": in.worldMat (16 floats), world;
// out.size3 / pos / velA / up (u32 words), deathU, expire, where size3 =
// widthScale·(1,2,4) and widthScale = world ? 0.5·longest row : 0.5. kind
// "cut": out.count, alive (original indices), Type4 arcNorm / pos and Type2/3
// rpVScale / rpTailCutPos (f32 values) for a line trail cut at row·maxLength.
// ---------------------------------------------------------------------------
TEST_CASE("o4c: the head width and the length cut scale with the emitter matrix",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o4c_worldwidth.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // The head half (R7): WriteHead stores the sampled size by the width
    // scale the emitter matrix gives. The cut half is the length walk
    // (RetireByLength) at maxLength x the row length in world space.
    int seen = 0, cuts = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& out = cases[i]["out"];
        INFO("case " << cases[i]["tag"].S());
        Matrix44f m = Matrix44f::identity();
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                m.data[r][c] = in["worldMat"][static_cast<std::size_t>(r * 4 + c)].F();
        if (in["kind"].S() == "cut") {
            // A still line trail, x = i, birthU = 0.1 i, the head on the newest
            // at headU 1. The row length goes through rsqrt + Newton in the
            // binary: rtol 2e-6 on the lanes it reaches. Not replayed: an uncut
            // Type2/3 rpVScale, whose span the binary takes from the newest
            // element where BUILD's live head takes headU (as in O6).
            const bool legacy = in["tech"].I() == 4;
            std::vector<RibbonElement> trail(8);
            std::vector<Vector3f> current(8);
            for (std::size_t k = 0; k < 8; ++k) {
                trail[k].pos = current[k] = {static_cast<f32>(k), 0.0f, 0.0f};
                trail[k].birthU = static_cast<f32>(0.1 * static_cast<double>(k));
                trail[k].deathU = trail[k].birthU + 1.0f;
            }
            const std::vector<RibbonElement> before = trail;
            const f32 maxLen = in["maxLength"].F() * (in["world"].I() != 0 ? MaxRowLength(m) : 1.0f);
            std::vector<f32> arcNorm;
            const sc2::ArcCut cut =
                sc2::RetireByLength(trail, current, {7.0f, 0.0f, 0.0f}, maxLen, legacy, &arcNorm);
            REQUIRE(trail.size() == out["count"].U());
            REQUIRE(out["alive"].Size() == trail.size());
            const std::size_t first = 8 - trail.size();
            for (std::size_t k = 0; k < trail.size(); ++k)
                CHECK(out["alive"][k].I() == static_cast<int>(first + k));
            if (legacy) {
                for (std::size_t k = 0; k < trail.size(); ++k) {
                    CloseRel(arcNorm[k], out["arcNorm"][k].F(), 2e-6f, "arcNorm");
                    CloseRel(trail[k].pos.x, out["pos"][k][0].F(), 2e-6f, "pos.x");
                }
            } else if (cut.cut) {
                const f32 newerU = (cut.crossing + 1 < before.size())
                                       ? before[cut.crossing + 1].birthU
                                       : 1.0f;
                const f32 cutU = newerU + (before[cut.crossing].birthU - newerU) * cut.t;
                CloseRel(cut.pos.x, out["rpTailCutPos"][0].F(), 2e-6f, "cutPos.x");
                CloseRel(cutU, out["rpTailCutPos"][3].F(), 2e-6f, "cutU");
                CloseRel(1.0f / (1.0f - cutU), out["rpVScale"].F(), 2e-6f, "rpVScale");
            } else {
                for (int a = 0; a < 4; ++a)
                    CHECK(out["rpTailCutPos"][static_cast<std::size_t>(a)].F() == 0.0f);
            }
            ++cuts;
            continue;
        }
        sc2::HeadInputs h;
        h.size3 = {in["sampledSize"][0].F(), in["sampledSize"][1].F(), in["sampledSize"][2].F()};
        h.widthScale = in["world"].I() != 0 ? kSizeHalfScale * MaxRowLength(m) : kSizeHalfScale;
        const sc2::HeadElement e = sc2::WriteHead(h);
        CloseRel(e.size3.x, Bits(out["size3"][0]), 2e-6f, "size3.x");
        CloseRel(e.size3.y, Bits(out["size3"][1]), 2e-6f, "size3.y");
        CloseRel(e.size3.z, Bits(out["size3"][2]), 2e-6f, "size3.z");
        ++seen;
    }
    REQUIRE(seen > 0);
    REQUIRE(cuts > 0);
}

// ---------------------------------------------------------------------------
// O5 — the pre-roll clock. The tick count IS the observable (the loop body is
// Update, stubbed to a counter in the recording); a zero-tick result is the
// length-mode too-slow skip.
// ---------------------------------------------------------------------------
TEST_CASE("o5: catch-up tick count replays CatchUpEmission",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o5_catchup.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];

        const u8 cull = static_cast<u8>(in["cull"].I());
        f32 speed = in["speed"].F();
        f32 lifetime = in["lifetime"].F();
        const f32 maxLen = in["maxLen"].F();

        // The track reduction is what sampling would have done: min over the
        // speed keys, max over the lifetime keys.
        const auto& track = in["track"];
        if (track.Size() > 0) {
            if (cull == 1) {
                speed = track[0].F();
                for (std::size_t k = 1; k < track.Size(); ++k)
                    speed = (std::min)(speed, track[k].F());
            } else {
                lifetime = track[0].F();
                for (std::size_t k = 1; k < track.Size(); ++k)
                    lifetime = (std::max)(lifetime, track[k].F());
            }
        }

        const sc2::CatchUpResult r = sc2::CatchUpTicks(static_cast<CullMethod>(cull), speed, lifetime, maxLen);
        INFO("case " << i << " tag=" << (c.Has("tag") ? c["tag"].S() : ""));
        REQUIRE(r.ticks == out["ticks"].I());
    }
}

// ---------------------------------------------------------------------------
// O5b — the pre-rolled trail STATE. Composes the two real functions the pre-roll
// is built from: CatchUpEmission (K + earlyOut) and EmitSegments run K times,
// carrying headU / the scroll remainder / elementCount across ticks. The golden
// is the resulting emission SCHEDULE: per-tick emit count, headU trajectory,
// scroll remainder, running count, and the cumulative birthU total. This is the
// binary's own multi-tick composition with a scripted uvStep (the scroll
// accumulator: numNew = floor(accum + uvStep), remainder carried), replayed
// here as such: K from the real CatchUpTicks, then the accumulator. Bit-exact.
// The emitter's own pre-roll, with UpdateEmit supplying each step, is O5d's.
//
// Pins the cross-tick composition (counts, headU, remainder, total). The
// per-SEGMENT birthU spread within a tick is the A2 per-frame deviation (§5 item
// 8), and the element COMMIT (AppendAndMaintain / CParticlePool) + deathU/retire
// are out of this gate (O4b deathU, O6/O7 recycle). The smoothing ring converging
// to the (constant) per-tick posDelta is O3b's; checked lightly here.
// ---------------------------------------------------------------------------
TEST_CASE("o5b: the pre-roll emission schedule composes CatchUpEmission + EmitSegments",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o5b_catchup_state.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    const f32 dt = std::bit_cast<f32>(0x3D072B02u); // float32(0.033), the tick dt

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        // K + earlyOut from the real pre-roll clock.
        const sc2::CatchUpResult cu = sc2::CatchUpTicks(
            static_cast<CullMethod>(in["cull"].I()), in["speed"].F(), in["lifetime"].F(),
            in["maxLen"].F());
        // The binary signals "no pre-roll" by running zero ticks (the too-slow
        // length skip returns before the loop); the C++ reports it as earlyOut.
        // The observable both share is the executed tick count.
        const i32 kCpp = cu.earlyOut ? 0 : cu.ticks;
        REQUIRE(kCpp == out["ticks"].I());
        REQUIRE(out["earlyOut"].B() == (out["ticks"].I() == 0));
        if (out["ticks"].I() == 0) {
            REQUIRE(out["totalEmitted"].I() == 0);
            continue;
        }

        // The scroll accumulator over K ticks, with the scripted per-tick step.
        const f32 uvStep = std::bit_cast<f32>(in["uvStep"].U());
        const auto& perTick = out["perTick"];
        REQUIRE((i32)perTick.Size() == cu.ticks);
        f32 accum = 0.0f, headU = 0.0f;
        i32 total = 0;
        for (i32 k = 0; k < cu.ticks; ++k) {
            const f32 endCount = accum + uvStep;
            const i32 numNew = static_cast<i32>(std::floor(endCount));
            accum = endCount - std::floor(endCount);
            headU += dt;
            total += numNew;
            const auto& p = perTick[k];
            REQUIRE(numNew == p["emit"].I());
            REQUIRE(std::bit_cast<u32>(headU) == p["headU"].U());   // f32-exact
            REQUIRE(std::bit_cast<u32>(accum) == p["scroll"].U());  // f32-exact
            REQUIRE(total == p["count"].I());
        }
        REQUIRE(total == out["totalEmitted"].I());

        // Smoothing ring: identical per-tick posDelta -> smoothedDir converges to
        // it (the dt-weighted average of equal taps). O3b pins the ring math; here
        // just confirm the cross-tick convergence.
        const auto& sd = out["smoothedDir"];
        if (in["emitterFlags"].I() & 8) {
            const auto& pd = in["posDelta"];
            for (int k = 0; k < 3; ++k)
                CloseRel(sd[k].F(), pd[k].F(), 3e-4f, "smoothedDir");
        }
    }
}

// ---------------------------------------------------------------------------
// O5c — when the pre-roll runs. in: sim (RIB_ 0x800), spline, cull, player,
// scaleTime, guard, last0 (lastTickMs), lifetime / speed / maxLength, frames
// [structurePass, dtMs, nowMs, timeScale]. out.frames[k]: armed (bit 31 after
// slot 13), entered (CatchUp called), gapArg, ticks, flagsAfter, seqIndex,
// lastTickMs, emits (each EmitSegments call: first, nSteps, subDt / dt /
// catchUp / remainder as f32 bits).
// ---------------------------------------------------------------------------
TEST_CASE("o5c: the pre-roll runs on SimulateInit and a tick gap over 2 dt",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o5c_preroll.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // Through the driver the emitter runs (sc2::TickRibbon), with a recorder
    // for EmitSegments; slot 13's arm is the bit it sets. Not replayed: the
    // spline vectors (our spline tick never reaches the driver, so it never
    // pre-rolls), `seqIndex` (the sequence arrives with the frame here, not
    // stored by slot 13) and the flag dword's bits we do not carry (0x200).
    namespace element = whiteout::flakes::renderer::sc2;
    int seen = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& frames = cases[i]["out"]["frames"];
        INFO("case " << cases[i]["tag"].S());
        if (in["spline"].B())
            continue;
        const auto cull = static_cast<CullMethod>(in["cull"].I());
        sc2::ElementClock clock;
        clock.lastTimeMs = in["last0"].I();
        if (in["scaleTime"].B())
            clock.stateFlags |= element::kStateScaleTimeByParent;
        if (in["guard"].B())
            clock.stateFlags |= element::kStateRestartBusy;
        f32 timeOffset = 0.0f;
        sc2::CatchUpInputs cu;
        cu.cullMethod = cull;
        cu.sequence = in["player"].B() ? 0 : -1;
        cu.lifetime = in["lifetime"].F();
        cu.speed = in["speed"].F();
        // Init's bound: one sequence, maxLength unkeyed at its init.
        const f32 peaks[] = {in["maxLength"].F()};
        cu.maxLengthBound = sc2::MaxLengthBound(cull, false, peaks);
        constexpr u32 kModelled = element::kStateSequenceChanged | element::kStateRestartBusy |
                                  element::kStateScaleTimeByParent;
        int frameIndex = 10;
        for (std::size_t f = 0; f < frames.Size(); ++f) {
            const auto& fr = in["frames"][f];
            const auto& want = frames[f];
            INFO("frame " << f);
            ++frameIndex;
            if (fr[0].I() != 0 && in["sim"].I() != 0)
                clock.stateFlags |= element::kStateSequenceChanged;
            CHECK(((clock.stateFlags >> 31) & 1u) == want["armed"].U());
            sc2::ClockInputs ci;
            ci.dtMs = fr[1].I();
            ci.nowMs = fr[2].I();
            ci.timeScale = fr[3].F();
            ci.frameIndex = frameIndex;
            ci.subStepRate = kSubStepRateInit;
            std::vector<sc2::StepPlan> plans;
            const sc2::RibbonTick t = sc2::TickRibbon(
                clock, timeOffset, ci, cu, [&](const sc2::StepPlan& p) { plans.push_back(p); });
            CHECK(t.entered == (want["entered"].I() != 0));
            if (t.entered)
                CHECK(t.gapMs == want["gapArg"].U());
            CHECK(t.blocks == want["ticks"].I());
            CHECK((clock.stateFlags & kModelled) == (want["flagsAfter"].U() & kModelled));
            CHECK(clock.lastTimeMs == want["lastTickMs"].I());
            const auto& emits = want["emits"];
            REQUIRE(plans.size() == emits.Size());
            for (std::size_t k = 0; k < plans.size(); ++k) {
                INFO("emit " << k);
                const auto& w = emits[k];
                CHECK(plans[k].fullStep == (w["first"].I() != 0));
                CHECK(plans[k].nSteps == w["nSteps"].U());
                CHECK(std::bit_cast<u32>(plans[k].subDt) == w["subDt"].U());
                CHECK(std::bit_cast<u32>(plans[k].dt) == w["dt"].U());
                CHECK(std::bit_cast<u32>(plans[k].catchUp) == w["catchUp"].U());
                CHECK(std::bit_cast<u32>(plans[k].remainder) == w["remainder"].U());
            }
        }
        ++seen;
    }
    REQUIRE(seen > 0);
}

// ---------------------------------------------------------------------------
// O5d — the production emission schedule, Tick down to the element list. in:
// dts (ms per frame), tech, cull, world, active (per period lapse), sim,
// structureFirst, lifetime, divisions, speed, motionX, fixed. out.frames[k]: calls
// (each EmitSegments: first, nSteps, subDt, headAdvance, uvSteps, appends),
// headU, acc, variation, lastSubStep, prevEmitPos, headPos (f32 bits),
// renderFlags, count, elems ([birthU, deathU, pos.xyz, size3.x] as u32 words
// plus the start alpha byte).
// ---------------------------------------------------------------------------
TEST_CASE("o5d: the frame loop's sub-steps, emit clock and list replay the binary",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o5d_emitschedule.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // The emitter itself, fed the fixture's frames on the game's clock (now
    // from 1000 ms, frame 10 at Init). Everything the golden pins as bits
    // replays as bits, except a legacy trail's positions: its launch velocity
    // goes through sin/cos, and the integrate carries the ULP a few steps, so
    // those take 1e-5. Not replayed: renderFlags bits other than emitting
    // (0x2), which we do not carry.
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& frames = cases[i]["out"]["frames"];
        INFO("case " << cases[i]["tag"].S());
        const int tech = in["tech"].I();
        const bool world = in["world"].I() != 0;
        Sc2RibbonEmitterConfig cfg;
        cfg.flags = (tech == 3 ? 0x2000u : tech == 4 ? 0x200u : 0u) | (in["sim"].I() ? 0x800u : 0u);
        cfg.cullMethod = static_cast<u8>(in["cull"].I());
        cfg.additionalFlags = world ? 8u : 0u;
        cfg.ribbonType = 1;
        cfg.drag = 0.5f;
        cfg.mass = 2.0f;
        cfg.divisions = in["divisions"].F();
        cfg.maxLengthPeaks = {3.0f}; // one sequence, maxLength unkeyed at 3
        RibbonEmitter e;
        e.SetDesc(DescFromSc2Config(cfg));
        REQUIRE(int(e.Desc().sc2.simTechnique) == tech);
        std::vector<sc2::EmitSegmentsRecord> trace;
        e.TraceSc2(&trace);

        // RIB_.active is sampled once per period lapse, from a script. A lapse
        // consumes a period, and each period here (0.05 s) outlasts a 30 Hz
        // step, so with one step in the frame a lapse is a fall of the
        // accumulator. Frames of several steps carry a constant script.
        const auto& script = in["active"];
        std::size_t lapses = 0;
        int nowMs = 1000, frameIndex = 10;
        for (std::size_t k = 0; k < frames.Size(); ++k) {
            INFO("frame " << k);
            const int dtMs = in["dts"][k].I();
            nowMs += dtMs;
            ++frameIndex;
            RibbonState st;
            if (world)
                st.transform.data[3][0] = in["motionX"][k].F();
            st.visibility = 1.0f;
            st.sc2.speed = in["speed"].F();
            st.sc2.yawDeg = 30.0f;
            st.sc2.pitchDeg = 15.0f;
            st.sc2.lifetime = in["lifetime"].F();
            st.sc2.maxLength = 3.0f;
            st.sc2.size3 = {2.0f, 3.0f, 1.0f};
            for (Vector4f& c : st.sc2.color3)
                c = {1.0f, 1.0f, 1.0f, 128.0f / 255.0f};
            st.sc2.sequence = 0;
            st.sc2.active = script.Size() == 0 ||
                            script[(std::min)(lapses, script.Size() - 1)].I() != 0;
            e.SetState(st);
            const f32 acc0 = e.Sc2State()->emit.dtAccumulator;
            trace.clear();
            e.UpdateSc2At(dtMs, nowMs, frameIndex);
            const Sc2Runtime& rt = *e.Sc2State();
            if (trace.size() == 1 && trace[0].plan.nSteps == 1 && rt.emit.dtAccumulator < acc0)
                ++lapses;

            const auto& want = frames[k];
            const auto& calls = want["calls"];
            REQUIRE(trace.size() == calls.Size());
            for (std::size_t c = 0; c < trace.size(); ++c) {
                INFO("call " << c);
                const auto& w = calls[c];
                const sc2::EmitSegmentsRecord& r = trace[c];
                CHECK(r.plan.fullStep == (w["first"].I() != 0));
                CHECK(r.plan.nSteps == w["nSteps"].U());
                CHECK(std::bit_cast<u32>(r.plan.subDt) == w["subDt"].U());
                CHECK(std::bit_cast<u32>(r.plan.catchUp) == w["headAdvance"].U());
                REQUIRE(r.uvSteps.size() == w["uvSteps"].Size());
                for (std::size_t s = 0; s < r.uvSteps.size(); ++s)
                    CHECK(std::bit_cast<u32>(r.uvSteps[s]) == w["uvSteps"][s].U());
                REQUIRE(r.appends.size() == w["appends"].Size());
                for (std::size_t s = 0; s < r.appends.size(); ++s)
                    CHECK(r.appends[s] == w["appends"][s].I());
            }
            CHECK(std::bit_cast<u32>(rt.headU) == want["headU"].U());
            CHECK(std::bit_cast<u32>(rt.emit.dtAccumulator) == want["acc"].U());
            CHECK(std::bit_cast<u32>(rt.clock.variationTime) == want["variation"].U());
            CHECK(std::bit_cast<u32>(rt.clock.lastSubStepTime) == want["lastSubStep"].U());
            const f32 prev[3] = {rt.clock.prevPos.x, rt.clock.prevPos.y, rt.clock.prevPos.z};
            const f32 head[3] = {rt.headPos.x, rt.headPos.y, rt.headPos.z};
            for (std::size_t a = 0; a < 3; ++a) {
                CHECK(std::bit_cast<u32>(prev[a]) == want["prevEmitPos"][a].U());
                CHECK(std::bit_cast<u32>(head[a]) == want["headPos"][a].U());
            }
            CHECK((rt.emit.renderFlags & kEmittingFlag) == (want["renderFlags"].U() & kEmittingFlag));
            const auto& elems = want["elems"];
            REQUIRE(e.Edges().size() == want["count"].U());
            REQUIRE(e.Edges().size() == elems.Size());
            for (std::size_t j = 0; j < elems.Size(); ++j) {
                INFO("element " << j);
                const RibbonElement& el = e.Edges()[j];
                const auto& w = elems[j];
                CHECK(std::bit_cast<u32>(el.birthU) == w[0].U());
                CHECK(std::bit_cast<u32>(el.deathU) == w[1].U());
                const f32 pos[3] = {el.pos.x, el.pos.y, el.pos.z};
                for (std::size_t a = 0; a < 3; ++a) {
                    if (tech == 4)
                        CHECK(std::fabs(pos[a] - Bits(w[2 + a])) <= 1e-5f);
                    else
                        CHECK(std::bit_cast<u32>(pos[a]) == w[2 + a].U());
                }
                CHECK(std::bit_cast<u32>(el.size3.x) == w[5].U());
                CHECK(std::lround(el.color3[0].w * 255.0f) == w[6].I());
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O6 — the analytic simulators Simulate_Type2 (0x10295F520) / Simulate_Type3
// (0x10295FBE0). Three pins:
//   * DRAG CLOSED FORM (every element, both techs): curPos = birthPos +
//     vs::CalculateDisplacementAndVelocity(age, v0, mass, drag, g = -gravity).
//     Through expf -> rtol 3e-6. Confirms the "gravity quirk" sign convention.
//   * LENGTH-MODE ARC WALK (cull 1): the head-to-tail arc = maxLength cut that
//     sets rpVScale / cutU / cutPos. This pins DRIFT-3 (arc-based V, stable
//     maxLength denominator). The UNCUT denominator is the binary's literal
//     v45/(v72-v41) with v72 = the newest element's birthU — kept literal so the
//     gate pins the binary truth on these synthetic inputs. In the real runtime
//     the newest element is the persistent head (pBuffer[3]) re-stamped at
//     birthU==headU every frame, so v72==headU; BuildStripSc2 synthesises that
//     live head, so its headU-oldest span equals v72-v41 (matches, not a
//     deviation). Arc length uses rsqrt+1 Newton in the binary -> rtol 3e-4.
//   * TECH-3 INTERIOR TANGENT: the binary precomputes an adjacent-segment
//     central-difference tangent; the interior nodes match BuildStripSc2's
//     recomputed central difference. The head region (last two elements), the
//     per-segment degenerate->(0,0,1) guard, and the binormal sign-flip diverge
//     (RIBBON_REVIEW_FINDINGS A6/O6) — head-of-ribbon cosmetics for Track C, so
//     only the interior is asserted here.
//
// Not replayed here: the binary's arc walk opens with an emitterHeadPos->newest
// segment. BuildStripSc2 now supplies it via the synthesised live head (a head
// node at the emitter, birthU==headU), so the leading edge tracks the emitter
// between the sub-frame spawns instead of snapping (the at-rest twinkle). This
// synthetic replay still measures arc from the newest element, so it does not
// exercise that opening segment.
// ---------------------------------------------------------------------------
TEST_CASE("o6: the analytic simulators replay the drag form and the arc walk",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o6_analytic.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];

    auto vec3 = [](const wdx_golden::Value& a) {
        return Vector3f{a[0].F(), a[1].F(), a[2].F()};
    };

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        const bool tech3 = in["func"].S() == "t3";
        const f32 headU = in["headU"].F();
        const f32 mass = in["mass"].F();
        const f32 drag = in["drag"].F();
        const f32 g = -in["gravity"].F();           // BuildStripSc2:1035 (local)
        const auto& elemsIn = in["elems"];
        const auto& elemsOut = out["elems"];
        const std::size_t n = elemsIn.Size();

        // Drag closed form for every element, and collect curPos for the arc walk.
        // displacement = A·(1−e⁻ᵏᵗ) − vMgod·age, A = (v0+vMgod)·(mass/drag),
        // vMgod = (0,0, mass·g/drag). Those two terms nearly cancel for a young,
        // low-drag element, so the tolerance scales with that cancelling magnitude:
        // the binary's in-image expf and std::exp differ by a couple ULP, which a
        // cancellation of scale S inflates to ~S·3e-5 (tight where well-conditioned).
        const f32 mOverDrag = mass / drag;
        const f32 gz = mass * g / drag;   // vMgod.z
        std::vector<Vector3f> pos(n);
        std::vector<f32> birthU(n);
        for (std::size_t k = 0; k < n; ++k) {
            const Vector3f bp = vec3(elemsIn[k]["birthPos"]);
            const Vector3f v0 = vec3(elemsIn[k]["v0"]);
            birthU[k] = elemsIn[k]["birthU"].F();
            const f32 age = headU - birthU[k];
            const vs::DragResult d = vs::CalculateDisplacementAndVelocity(
                age, v0, mass, 1.0f / mass, drag, 1.0f / drag, g);
            pos[k] = vs::Add(bp, d.displacement);
            const Vector3f got = vec3(elemsOut[k]["curPos"]);
            const f32 oneMinus = 1.0f - std::exp(-(drag / mass) * age);
            auto chk = [&](f32 want, f32 gotc, f32 v0c, f32 vMgodC, const char* w) {
                const f32 A = (v0c + vMgodC) * mOverDrag;
                const f32 tol = (std::fabs(A * oneMinus) + std::fabs(vMgodC * age))
                                    * 3e-5f + 1e-6f;
                INFO(w << " got=" << gotc << " want=" << want);
                REQUIRE(std::fabs(want - gotc) <= tol);
            };
            // Type3 leaves the NEWEST element (the head) untouched — its curPos
            // is UpdateHeadSegment's, not re-simulated — so only Type2 pins it.
            if (tech3 && k + 1 == n)
                continue;
            chk(pos[k].x, got.x, v0.x, 0.0f, "curPos.x");
            chk(pos[k].y, got.y, v0.y, 0.0f, "curPos.y");
            chk(pos[k].z, got.z, v0.z, gz, "curPos.z");
        }

        // Length-mode arc walk (cull 1) -> rpVScale / cutU / cutPos.
        if (in["cull"].I() == 1 && tag != "arc-headpos-off" && n >= 2) {
            const f32 maxLen = in["maxLength"].F();
            const std::size_t head = n - 1;
            std::vector<f32> arcFromHead(n, 0.0f);
            f32 acc = 0.0f;
            bool cutFound = false;
            f32 cutU = birthU.front();
            Vector3f cutPos = pos.front();
            for (std::size_t j = head; j > 0; --j) {
                const f32 seg = vs::Length3(vs::Sub(pos[j - 1], pos[j]));
                if (acc + seg >= maxLen && seg > 1e-6f) {
                    const f32 t = (maxLen - acc) / seg;
                    cutPos = vs::Lerp(pos[j], pos[j - 1], t);
                    arcFromHead[j - 1] = maxLen;
                    cutU = birthU[j] + (birthU[j - 1] - birthU[j]) * t;
                    cutFound = true;
                    break;
                }
                acc += seg;
                arcFromHead[j - 1] = acc;
            }
            // Uncut span keeps the binary's newest-birthU denominator to pin the
            // recorded truth; production anchors it to headU instead (see header).
            const f32 span = cutFound ? (headU - cutU) : (birthU.back() - cutU);
            const f32 rpVScale = (span <= 1e-6f) ? 0.0f
                               : cutFound        ? 1.0f / span
                                                 : (arcFromHead.front() / maxLen) / span;
            CloseRel(rpVScale, out["rpVScale"].F(), 3e-4f, "rpVScale");
            const auto& cut = out["rpTailCutPos"];
            if (cutFound) {
                CloseRel(cutPos.x, cut[0].F(), 3e-4f, "cutPos.x");
                CloseRel(cutPos.y, cut[1].F(), 3e-4f, "cutPos.y");
                CloseRel(cutPos.z, cut[2].F(), 3e-4f, "cutPos.z");
                CloseRel(cutU, cut[3].F(), 3e-4f, "cutU");
            }
        }

        // Tech-3 interior tangent = central difference (skip the head region and
        // the degenerate-segment vector, both documented deviations).
        if (tech3 && n >= 4 && tag != "tan-degenerate") {
            for (std::size_t k = 1; k + 2 < n; ++k) {
                const Vector3f cd = vs::Sub(pos[k + 1], pos[k - 1]);
                const Vector3f bt = vec3(elemsOut[k]["tangent"]);
                CloseRel(cd.x, bt.x, 3e-5f, "tangent.x");
                CloseRel(cd.y, bt.y, 3e-5f, "tangent.y");
                CloseRel(cd.z, bt.z, 3e-5f, "tangent.z");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O7 — the legacy simulator CRibbon_Simulate_Type4 (0x1029604A0). Two pins:
//   * PHASE-1 EULER + DRAG (cull 0): each `steps` snapshot of every element's
//     pos/vel under the semi-implicit integrate — pos += (0.5·a·dt + v)·dt on the
//     OLD velocity, v += a·dt, v *= max(1 − invMass·drag·dt, 0), a = gravity3, the
//     damp floor 0.0. Pure float32 (no libm), reconstructed in the binary's op
//     order → rtol 1e-6 absorbs only FMA-contraction. This pins A4's integration.
//     The NEWEST element (the head) is EXCLUDED from phase-1 under renderFlags&2
//     (the shipped render config): the loop stops at the tail, so the head is
//     UpdateHeadSegment's, exactly as Simulate_Type3 leaves it. Our C++ integrates
//     every edge, moving the head one frame early — a head-of-ribbon cosmetic for
//     Track C; the golden shows the head unmoved and this asserts it (deviation).
//   * PHASE-2 LENGTH-MODE ARC V (cull 1) — DRIFT-3's tech-4 pin. The kept
//     (post-recycle) elements' arcNorm = arcFromHead/maxLength, reconstructed as
//     BuildStripSc2's tech-4 path does it (walk newest→oldest, interpolate the cut
//     onto arc = maxLength, drop beyond). flags&0x1000 maxes arcNorm with the age
//     fraction (headU − birthU)/(deathU − birthU). Arc length uses rsqrt+1 Newton
//     in the binary → rtol 3e-4. Every tested cut keeps ≥3 naturally, so the
//     binary's min-3 recycle floor (absent from our erase) never bites; the <3
//     degenerate case (pathologically short maxLength) is a documented deviation.
// ---------------------------------------------------------------------------
TEST_CASE("o7: the legacy simulator replays Euler+drag and the tech-4 arc V",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o7_legacy.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];

    auto vec3 = [](const wdx_golden::Value& a) {
        return Vector3f{a[0].F(), a[1].F(), a[2].F()};
    };

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        const auto& elemsIn = in["elems"];
        const std::size_t n = elemsIn.Size();

        if (in["cull"].I() == 0) {
            // Semi-implicit Euler + drag, reconstructed in the binary's op order.
            const f32 dt = in["dt"].F();
            const f32 halfDt = 0.5f * dt;
            const Vector3f a = vec3(in["gravity"]);
            const f32 dragCoeff = in["drag"].F() * dt;
            const f32 damping = (std::max)(1.0f - in["invMass"].F() * dragCoeff, 0.0f);
            std::vector<Vector3f> pos(n), vel(n);
            for (std::size_t k = 0; k < n; ++k) {
                pos[k] = vec3(elemsIn[k]["pos"]);
                vel[k] = vec3(elemsIn[k]["v0"]);
            }
            const int steps = in["steps"].I();
            for (int s = 0; s < steps; ++s) {
                const auto& snap = out["steps"][(std::size_t)s];
                for (std::size_t k = 0; k < n; ++k) {
                    // The head (newest) is excluded — its lanes stay at birth. The
                    // golden proves it; our C++ would move it (documented deviation).
                    if (k + 1 == n) {
                        const Vector3f gp = vec3(snap[k]["pos"]);
                        const Vector3f gv = vec3(snap[k]["vel"]);
                        const Vector3f bp = vec3(elemsIn[k]["pos"]);
                        const Vector3f bv = vec3(elemsIn[k]["v0"]);
                        CloseRel(bp.x, gp.x, 1e-6f, "head.pos.x (excluded)");
                        CloseRel(bp.y, gp.y, 1e-6f, "head.pos.y (excluded)");
                        CloseRel(bp.z, gp.z, 1e-6f, "head.pos.z (excluded)");
                        CloseRel(bv.x, gv.x, 1e-6f, "head.vel.x (excluded)");
                        CloseRel(bv.y, gv.y, 1e-6f, "head.vel.y (excluded)");
                        CloseRel(bv.z, gv.z, 1e-6f, "head.vel.z (excluded)");
                        continue;
                    }
                    const Vector3f ov = vel[k];
                    pos[k] = {(halfDt * a.x + ov.x) * dt + pos[k].x,
                              (halfDt * a.y + ov.y) * dt + pos[k].y,
                              (halfDt * a.z + ov.z) * dt + pos[k].z};
                    vel[k] = {(a.x * dt + ov.x) * damping, (a.y * dt + ov.y) * damping,
                              (a.z * dt + ov.z) * damping};
                    const Vector3f gp = vec3(snap[k]["pos"]);
                    const Vector3f gv = vec3(snap[k]["vel"]);
                    CloseRel(pos[k].x, gp.x, 1e-6f, "pos.x");
                    CloseRel(pos[k].y, gp.y, 1e-6f, "pos.y");
                    CloseRel(pos[k].z, gp.z, 1e-6f, "pos.z");
                    CloseRel(vel[k].x, gv.x, 1e-6f, "vel.x");
                    CloseRel(vel[k].y, gv.y, 1e-6f, "vel.y");
                    CloseRel(vel[k].z, gv.z, 1e-6f, "vel.z");
                }
            }
            continue;
        }

        // Length-mode arc V (cull 1). v0 = 0 and dt = 0, so phase-1 is a no-op and
        // the walk runs on the static positions — headPos = newest, so the virtual
        // head→newest segment is 0. Mirrors BuildStripSc2's tech-4 length path.
        const f32 maxLen = in["maxLength"].F();
        const f32 headU = in["headU"].F();
        const bool lengthAndTime = (in["flags"].U() & 0x1000u) != 0;
        std::vector<Vector3f> pos(n);
        std::vector<f32> birthU(n), deathU(n);
        for (std::size_t k = 0; k < n; ++k) {
            pos[k] = vec3(elemsIn[k]["pos"]);
            birthU[k] = elemsIn[k]["birthU"].F();
            deathU[k] = elemsIn[k]["deathU"].F();
        }
        const std::size_t head = n - 1;
        std::vector<f32> arcFromHead(n, 0.0f);
        f32 acc = 0.0f;
        std::size_t keepFrom = 0;
        bool cutFound = false;
        for (std::size_t j = head; j > 0; --j) {
            const f32 seg = vs::Length3(vs::Sub(pos[j - 1], pos[j]));
            if (acc + seg >= maxLen && seg > 1e-6f) {
                const f32 t = (maxLen - acc) / seg;
                pos[j - 1] = vs::Lerp(pos[j], pos[j - 1], t);
                arcFromHead[j - 1] = maxLen;
                keepFrom = j - 1;
                cutFound = true;
                break;
            }
            acc += seg;
            arcFromHead[j - 1] = acc;
        }
        (void)cutFound;
        const std::size_t keptN = n - keepFrom;
        REQUIRE(out["elementCount"].I() == (int)keptN);
        REQUIRE(out["kept"].Size() == keptN);
        for (std::size_t m = 0; m < keptN; ++m) {
            const std::size_t idx = keepFrom + m;
            f32 v = arcFromHead[idx] / maxLen;
            if (lengthAndTime) {
                const f32 ageV = (headU - birthU[idx]) / (deathU[idx] - birthU[idx]);
                v = (std::max)(v, ageV);
            }
            const auto& kp = out["kept"][m];
            CloseRel(v, kp["arcNorm"].F(), 3e-4f, "arcNorm");
            const Vector3f gp = vec3(kp["pos"]);
            CloseRel(pos[idx].x, gp.x, 3e-4f, "pos.x");
            CloseRel(pos[idx].y, gp.y, 3e-4f, "pos.y");
            CloseRel(pos[idx].z, gp.z, 3e-4f, "pos.z");
        }
    }
}

// ---------------------------------------------------------------------------
// O8 — the ground-collision response. `CRibbon_CollideSegment_Terrain`/`_Dual`
// share one response block, reconstructed here in the binary's op order and
// compared to the golden. For the shipped path (terrain-only, vertical normal)
// this reduces exactly to `Sc2GroundCollide` (ribbon_emitter.cpp:213); the
// Dual selector, forward query, and `tilt-normal` vectors pin binary behavior
// the viewer does not ship (deviations §5.2/5.3) — the golden records what the
// binary does, and the reconstruction matches it. `bounceCounter` is a
// binary-only field (element+60) the C++ never maintains.
// ---------------------------------------------------------------------------
TEST_CASE("o8: the ground collision replays the CollideSegment response",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o8_collide.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];

    auto vec3 = [](const wdx_golden::Value& a) {
        return Vector3f{a[0].F(), a[1].F(), a[2].F()};
    };
    struct Hit { Vector3f pos, nrm; f32 toi; bool ok; };
    auto hit = [&](const wdx_golden::Value& h) -> Hit {
        return {vec3(h["pos"]), vec3(h["nrm"]), h["toi"].F(), h["hit"].I() != 0};
    };

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        const Vector3f vel = vec3(in["vel"]);
        const f32 dt = in["dt"].F();
        const f32 friction = in["friction"].F();
        const f32 bounce = in["bounce"].F();
        const std::string func = in["func"].S();
        const std::uint32_t flags = in["flags"].U();
        const Hit terrain = hit(in["terrain"]);
        const Hit forward = hit(in["forward"]);

        // Which hit reaches the response, per the binary's control flow.
        Hit chosen{}; chosen.ok = false;
        if (func == "terrain") {
            // _Terrain: the direct branch fires only at toi==0; else the dead
            // forward fallback (which never hits in these vectors).
            if (terrain.ok && terrain.toi == 0.0f) chosen = terrain;
            else if (forward.ok) chosen = forward;
        } else {
            // _Dual: nearer toi of the enabled queries; terrain wins ties/misses.
            const bool t = (flags & 0x2u) && terrain.ok;
            const bool f = (flags & 0x4u) && forward.ok;
            if (t) chosen = terrain;
            if (f && (!t || terrain.toi > forward.toi)) chosen = forward;
        }

        // Response in the binary's op order (== Sc2GroundCollide for vertical n).
        Vector3f vNew = vel, pos = vec3(in["startPos"]);
        bool responded = false;
        if (chosen.ok) {
            const Vector3f n = chosen.nrm;
            const f32 vn = ((n.z * vel.z) + (n.x * vel.x)) + (n.y * vel.y);
            if (vn < 0.0f) {
                responded = true;
                const Vector3f vNorm = {vn * n.x, vn * n.y, n.z * vn};
                vNew = {-bounce * vNorm.x, -bounce * vNorm.y, -bounce * vNorm.z};
                const f32 speedSq =
                    ((vel.z * vel.z) + (vel.x * vel.x)) + (vel.y * vel.y);
                if (speedSq > 0.01f) {
                    vNew.x += friction * (vel.x - vNorm.x);
                    vNew.y += friction * (vel.y - vNorm.y);
                    vNew.z += (vel.z - vNorm.z) * friction;
                }
                const f32 rem = 1.0f - chosen.toi;
                pos = {(vNew.x * dt) * rem + chosen.pos.x,
                       (vNew.y * dt) * rem + chosen.pos.y,
                       (vNew.z * dt) * rem + chosen.pos.z};
            }
        }

        const Vector3f gv = vec3(out["vel"]);
        const Vector3f gp = vec3(out["pos"]);
        CloseRel(vNew.x, gv.x, 1e-6f, "vel.x");
        CloseRel(vNew.y, gv.y, 1e-6f, "vel.y");
        CloseRel(vNew.z, gv.z, 1e-6f, "vel.z");
        CloseRel(pos.x, gp.x, 1e-6f, "pos.x");
        CloseRel(pos.y, gp.y, 1e-6f, "pos.y");
        CloseRel(pos.z, gp.z, 1e-6f, "pos.z");
        REQUIRE(out["bounceCounter"].I() == (responded ? 1 : 0));
    }
}

// ---------------------------------------------------------------------------
// O9 — the spline simulator. One cubic Bezier per SRIB, rebuilt each frame from
// FOUR control points (SC2_RIBBON_RE.md §3.4, corrected by this gate):
//   C0 = emissionOffset            C3 = endOffset · R_srib
//   C1 = emissionVector · R_rib · baseFactor     (a DIRECT control point)
//   C2 = endTangent    · R_srib · endFactor      (a DIRECT control point)
// The gate's decisive find: the binary does NOT add the endpoints to the
// tangents — rot-srib records C2 == R_srib·endTangent and C3 == R_srib·endOffset
// with no cross term, so C2 = C3/4 exactly for endTangent=(0,0,1)/endOffset=
// (0,0,4). The two rotations run through __sincosf_stret, so every rotated lane
// replays at rtol 3e-4 (not bit-exact); identity/offset/factor cases are exact.
// Sag is gravity3·dtAccum² per control point and PERSISTS (sag += ... each call:
// the `sag-twice` vector doubles it), so a `calls`-fold multiplies it here.
// ---------------------------------------------------------------------------
TEST_CASE("o9: the spline simulator replays the cubic control points",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o9_spline.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];

    auto vec3 = [](const wdx_golden::Value& a) {
        return Vector3f{a[0].F(), a[1].F(), a[2].F()};
    };
    // Math_MatrixFromYawPitchRoll(roll=0) as a row-major 3x3, matching the
    // (anon-namespace, so inlined here) production YawPitchMat.
    auto ypm = [](f32 yawDeg, f32 pitchDeg, bool swap) {
        constexpr f32 kDegToRad = 0.017453292f;
        const f32 a2 = (swap ? yawDeg : pitchDeg) * kDegToRad;
        const f32 a3 = (swap ? pitchDeg : yawDeg) * kDegToRad;
        const f32 s2 = std::sin(a2), c2 = std::cos(a2);
        const f32 s3 = std::sin(a3), c3 = std::cos(a3);
        vs::Mat3 m{};
        m.m[0][0] = c3;   m.m[0][1] = s3 * s2;   m.m[0][2] = -s3 * c2;
        m.m[1][0] = 0.0f; m.m[1][1] = c2;        m.m[1][2] = s2;
        m.m[2][0] = s3;   m.m[2][1] = -s2 * c3;  m.m[2][2] = c3 * c2;
        return m;
    };

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        const bool swap = in["swap"].I() != 0;
        const vs::Mat3 rRib = ypm(in["ribYaw"].F(), in["ribPitch"].F(), swap);
        const vs::Mat3 rSrib = ypm(in["sribYaw"].F(), in["sribPitch"].F(), swap);
        // Emitter world is identity; the node frame is identity rotation + a
        // translation, applied to C2/C3 as points (transform_point) — never
        // added to each other.
        const Vector3f nt = vec3(in["nodeTranslate"]);
        const Vector3f c0 = vec3(in["emissionOffset"]);
        const Vector3f c1 =
            vs::Scale(vs::MulVecMat3(vec3(in["emissionVector"]), rRib),
                      in["velBaseFactor"].F());
        const Vector3f c2 = vs::Add(
            vs::Scale(vs::MulVecMat3(vec3(in["endTangent"]), rSrib),
                      in["velEndFactor"].F()), nt);
        const Vector3f c3 = vs::Add(vs::MulVecMat3(vec3(in["endOffset"]), rSrib), nt);

        const Vector3f g = vec3(in["gravity"]);
        const f32 age = in["age"].F();
        const f32 calls = static_cast<f32>(in["calls"].I());
        const f32 age2 = age * age * calls;   // persistent: `calls` folds add
        const Vector3f sag = {g.x * age2, g.y * age2, g.z * age2};

        const Vector3f p[4] = {vs::Add(c0, sag), vs::Add(c1, sag),
                               vs::Add(c2, sag), vs::Add(c3, sag)};

        // Control points WITH sag (CRibbon+632) and the sag field (CRibbon+680).
        const auto& gcp = out["cp"];
        const auto& gsag = out["sag"];
        const char* lbl[4] = {"C0", "C1", "C2", "C3"};
        for (int k = 0; k < 4; ++k) {
            CloseRel(p[k].x, gcp[k * 3 + 0].F(), 3e-4f, lbl[k]);
            CloseRel(p[k].y, gcp[k * 3 + 1].F(), 3e-4f, lbl[k]);
            CloseRel(p[k].z, gcp[k * 3 + 2].F(), 3e-4f, lbl[k]);
            CloseRel(sag.x, gsag[k * 3 + 0].F(), 3e-4f, "sag");
            CloseRel(sag.y, gsag[k * 3 + 1].F(), 3e-4f, "sag");
            CloseRel(sag.z, gsag[k * 3 + 2].F(), 3e-4f, "sag");
        }

        // 32-sample cubic B(t)=p0(1-t)^3+3p1·t(1-t)^2+3p2·t^2(1-t)+p3·t^3, t=i/(n-1).
        const auto& gs = out["samples"];
        const int n = static_cast<int>(gs.Size());
        for (int j = 0; j < n; ++j) {
            const f32 t = static_cast<f32>(j) / (n - 1.0f);
            const f32 u = 1.0f - t;
            const f32 w0 = u * u * u, w1 = 3.0f * t * u * u, w2 = 3.0f * t * t * u,
                      w3 = t * t * t;
            const Vector3f b = {
                p[0].x * w0 + p[1].x * w1 + p[2].x * w2 + p[3].x * w3,
                p[0].y * w0 + p[1].y * w1 + p[2].y * w2 + p[3].y * w3,
                p[0].z * w0 + p[1].z * w1 + p[2].z * w2 + p[3].z * w3};
            CloseRel(b.x, gs[j][0].F(), 3e-4f, "sample.x");
            CloseRel(b.y, gs[j][1].F(), 3e-4f, "sample.y");
            CloseRel(b.z, gs[j][2].F(), 3e-4f, "sample.z");
        }
    }
}

// ---------------------------------------------------------------------------
// O10 — the vertex-byte assembler. `FillVertices_Line` (0x1029587D0, the type
// 0/2/3 line/cylinder/star path) marches the element list and emits, per
// element, `subdivCount` 76-byte fat vertices that differ only by their
// cross-section slot; the GPU vertex shader (O12) extrudes each into a strip
// corner. This replays the golden with a direct reimplementation of the pack:
// pos/birthU/colours/velB/deathU are verbatim, and U/size/rot/corner/up are
// s16 snorm ((int)(x)-0x7FFF, low-16; size caps at nearZ then flips a negative
// component to 0x8001). Bit-exact — inline SSE, no libm. The C++ ribbon service
// extrudes on the CPU into a float vertex instead (RIBBON_SERVICE.md §9 item 7),
// so this pins the assembly + the element-attribute routing that path rests on,
// not EmitSc2Strip's output. The 120-byte animated fillers' noise offset is
// O13's.
// ---------------------------------------------------------------------------
TEST_CASE("o10: FillVertices_Line packs the fat vertex bit-exactly",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o10_fillverts.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() >= 10);

    // Image snorm constants, bit-exact (gate_fillverts selfcheck pins them).
    const f32 uScale = std::bit_cast<f32>(0x477FFE00u);
    const f32 cornerScale = std::bit_cast<f32>(0x46FFFE00u);
    const f32 sizeScale = std::bit_cast<f32>(0x45CCCB33u);
    const f32 rotBias = std::bit_cast<f32>(0x441D1463u);
    const f32 rotScale = std::bit_cast<f32>(0x425099E8u);
    const f32 nearZ = 10.0f, startBlend = 1.0f;

    auto snorm = [](f32 x) -> i16 {  // (int)(x)-0x7FFF, low 16 bits
        return static_cast<i16>(static_cast<u16>(static_cast<int>(x) - 0x7FFF));
    };
    auto packU = [&](u32 bits) { return snorm(std::bit_cast<f32>(bits) * uScale); };
    auto packBias = [&](u32 bits, f32 bias, f32 scale) {
        return snorm((std::bit_cast<f32>(bits) + bias) * scale);
    };
    auto packSize = [&](u32 bits) -> i16 {
        const f32 s = std::bit_cast<f32>(bits);
        if (s < 0.0f)
            return static_cast<i16>(static_cast<u16>(0x8001));  // negative override
        return snorm((std::min)(nearZ, s) * sizeScale);
    };

    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string tag = c.Has("tag") ? c["tag"].S() : "";
        INFO("case " << i << " tag=" << tag);

        const int subdiv = in["subdiv"].I();
        const int segCount = in["segCount"].I();
        const u32 seed = in["seed"].U();
        const auto& elems = in["elems"];
        const auto& uv = in["uv"];
        const auto& corner = in["corner"];

        // The filler returns filledCount and marches min(segCount, nElems).
        const u32 filled = out["filled"].U();
        REQUIRE(out["ret"].U() == filled);
        REQUIRE(filled == (u32)(std::min)(segCount, (int)elems.Size()));
        const auto& verts = out["verts"];
        REQUIRE(verts.Size() == filled * (u32)subdiv);

        std::size_t vi = 0;
        for (u32 e = 0; e < filled; ++e) {
            const auto& el = elems[e];
            for (int j = 0; j < subdiv; ++j, ++vi) {
                const auto& gv = verts[vi];
                INFO("elem " << e << " subdiv " << j);
                // Verbatim lanes: position+birthU, colours, velB+deathU, seed.
                for (int k = 0; k < 3; ++k)
                    REQUIRE(gv["pos"][k].U() == el["pos"][k].U());
                REQUIRE(gv["w"].U() == el["birthU"].U());
                for (int k = 0; k < 3; ++k)
                    REQUIRE(gv["col"][k].U() == el["col"][k].U());
                for (int k = 0; k < 3; ++k)
                    REQUIRE(gv["velB"][k].U() == el["velB"][k].U());
                REQUIRE(gv["deathU"].U() == el["deathU"].U());
                REQUIRE(gv["seed"].U() == seed);
                // Snorm lanes: size (cap+neg override), rotation, up ((v+1)·scale).
                for (int k = 0; k < 3; ++k) {
                    REQUIRE((i16)gv["size"][k].I() == packSize(el["size3"][k].U()));
                    REQUIRE((i16)gv["rot"][k].I() ==
                            packBias(el["rot3"][k].U(), rotBias, rotScale));
                    REQUIRE((i16)gv["up"][k].I() ==
                            packBias(el["up"][k].U(), startBlend, cornerScale));
                }
                // Cross-section lanes: U from uvTable[j], corner pair from
                // colorTable[2j..2j+1] — depend on the slot, not the element.
                REQUIRE((i16)gv["u"].I() == packU(uv[j].U()));
                REQUIRE((i16)gv["corner"][0].I() ==
                        packBias(corner[2 * j].U(), startBlend, cornerScale));
                REQUIRE((i16)gv["corner"][1].I() ==
                        packBias(corner[2 * j + 1].U(), startBlend, cornerScale));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O11 — the overlay-wave sampler. `sc2::SampleWave` replays
// M3_SampleAnimValue: type 0 off, 1 sin·amp, 2 cos·amp, 3 saw
// (amp·(2·fmod(phase,1)−1)), 4 square.
// Types 0/4 are bit-exact; 1/2 go through libm sin/cos and 3 narrows a double
// fmod, so those carry a ULP bound. Type 6 is `Noise1D_Sample` over a second
// seed-0 table, which the gate builds the way `InitFunc_3733` does; it reads
// only `perm` and `grad1`, neither through rsqrt, so it is bit-exact too. Type 5
// (the global RNG) is a documented deviation the gate does not record.
// ---------------------------------------------------------------------------
TEST_CASE("o11: the overlay-wave sampler replays M3_SampleAnimValue",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o11_waves.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() >= 100);
    usize noiseRows = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const u32 type = in["type"].U();
        const f32 phase = Bits(in["phaseBits"]);
        const f32 amp = Bits(in["ampBits"]);
        const f32 want = Bits(c["out"]["retBits"]);
        const f32 got = sc2::SampleWave(type, phase, amp);
        INFO("case " << i << " type=" << type << " phase=" << phase << " amp=" << amp);
        noiseRows += type == 6 ? 1u : 0u;
        if (type == 0 || type == 4 || type == 6)
            REQUIRE(std::bit_cast<u32>(got) == std::bit_cast<u32>(want)); // exact
        else
            CloseRel(got, want, 1e-6f, "wave"); // 1/2 sin/cos, 3 double fmod
    }
    // An older golden has no type-6 rows, and a pass over it says nothing
    // about the noise lane.
    CHECK(noiseRows >= 30u);
}

// ---------------------------------------------------------------------------
// O13 — the animated fillers' noise. `NoiseTable::Sample3D` replays the 3-D
// sampler both 120-byte fillers call (`sub_100D69F60`) over the seed-0 table,
// and `Sc2NoiseDisplacement` the envelope they wrap it in: which t, which of the
// two mutes, the three z lanes. Positions inherit the table's rtol 2e-6 — its
// gradients went through rsqrtss, which the emulator rounds correctly and the
// hardware does not.
// ---------------------------------------------------------------------------
TEST_CASE("o13: Sample3D replays the fillers' 3-D noise sampler",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o13_noise3d.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() >= 1000);
    const auto& table = whiteout::flakes::renderer::sc2::GlobalNoiseTable();
    usize wraps = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        if (in.Has("check")) {
            // The shipped wrap copy is `grad3[i % 256]`, which is what lets the
            // port fold its unmasked index rather than carry the copy.
            CHECK(c["out"]["equal"].B());
            continue;
        }
        wraps += c["tag"].S() == "wrap" ? 1u : 0u;
        const f32 x = Bits(in["xBits"]), y = Bits(in["yBits"]), z = Bits(in["zBits"]);
        INFO("case " << i << " x=" << x << " y=" << y << " z=" << z);
        CloseRel(table.Sample3D(x, y, z), Bits(c["out"]["retBits"]), 2e-6f, "noise3d");
    }
    // The rows whose corner index runs past 255: without them a masked index
    // would pass as well.
    CHECK(wraps > 100u);
}

TEST_CASE("o13: the animated fillers displace each vertex by the retail envelope",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o13_fillnoise.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() >= 10);
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const bool lifetime = in["kind"].S() == "animlife";
        const f32 headU = Bits(in["headUBits"]);
        const f32 amp = Bits(in["ampBits"]), freq = Bits(in["freqBits"]);
        const f32 coh = Bits(in["cohBits"]), edge = Bits(in["edgeBits"]);
        const bool spline = in["spline"].B();
        const u32 subdiv = in["subdiv"].U();
        const u32 filled = out["filled"].U();
        const auto& elems = in["elems"];
        const auto& verts = out["verts"];
        INFO("case " << i << " (" << c["tag"].S() << ")");
        REQUIRE(filled <= elems.Size());
        REQUIRE(verts.Size() == static_cast<std::size_t>(filled) * subdiv);
        for (u32 e = 0; e < filled; ++e) {
            const auto& el = elems[e];
            const f32 birthU = Bits(el["birthU"]), deathU = Bits(el["deathU"]);
            // `AnimatedLifetime` takes the life fraction, `Animated` the
            // element's arc parameter.
            const f32 t = lifetime ? (headU - birthU) / (deathU - birthU) : Bits(el["arcNorm"]);
            const Vector3f off = sc2::NoiseDisplacement(t, headU, amp, freq, coh, edge, spline);
            const f32 got[3] = {off.x + Bits(el["pos"][0]), off.y + Bits(el["pos"][1]),
                                off.z + Bits(el["pos"][2])};
            for (u32 s = 0; s < subdiv; ++s) {
                const auto& v = verts[e * subdiv + s];
                INFO("element " << e << " slot " << s << " t=" << t);
                // The t the filler used is exact, so a wrong one shows here and
                // not as a noise sample that happens to be off.
                REQUIRE(std::bit_cast<u32>(t) == v["t"].U());
                for (usize k = 0; k < 3; ++k)
                    CloseRel(got[k], Bits(v["pos"][k]), 2e-6f, "position");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O12 — the vertex-shader math. `sc2/sc2_element_math.h` is the CPU
// transcription of the shipped .fx family; this replays the refimpl golden
// against it so the two stay identical (the slang M3_RIBBON permutation
// implements the same math on the GPU). The W3 BUILD uses these functions; the
// drag closed form and the GPU spline (fn "drag"/"spline"/"splineup") land
// with W4/W5, so those cases are skipped here and picked up when their
// consumers exist.
// ---------------------------------------------------------------------------
namespace {

Vector3f Vec(const wdx_golden::Value& a) {
    return {a[0].F(), a[1].F(), a[2].F()};
}
void CloseVec(const Vector3f& got, const wdx_golden::Value& want, f32 rtol,
              const char* what) {
    CloseRel(got.x, want[0].F(), rtol, what);
    CloseRel(got.y, want[1].F(), rtol, what);
    CloseRel(got.z, want[2].F(), rtol, what);
}

} // namespace

TEST_CASE("o12: the CPU vertex math matches the .fx refimpl",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o12_vsmath.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];

    // The refimpl's fixed control values (gate_vsmath.py) — the golden `in`
    // carries only the varying inputs, so these must match verbatim.
    const f32 v0s = 0.25f, v1s = 1.5f, v2s = 0.75f;
    const Vector3f v03 = {0.25f, 1.0f, -0.5f}, v13 = {1.5f, 0.125f, 2.0f},
                   v23 = {0.75f, -1.25f, 0.5f};
    const Vector3f rotVec = {0.3f, -0.7f, 0.64f};
    const Vector3f frameTan0 = {1, 0, 0};
    const Vector3f frameTan1 = vs::Normalize3({1, 1, 0.5f});
    const Vector3f frameCam = vs::Normalize3({0.2f, -1.0f, -0.3f});
    const Vector3f frameUp = {0, 0, 1};

    int seen = 0, skipped = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& c = cases[i];
        const auto& in = c["in"];
        const auto& out = c["out"];
        const std::string fn = in["fn"].S();
        INFO("case " << i << " fn=" << fn);

        if (fn == "interp") {
            const int mode = in["mode"].I();
            const f32 age = in["age"].F(), mid = in["mid"].F(), hold = in["hold"].F();
            const f32 invMid = 1.0f / mid;
            const f32 s =
                vs::InterpolateValue(age, v0s, v1s, v2s, mid, invMid, hold, mode);
            const Vector3f v =
                vs::InterpolateValue3(age, v03, v13, v23, mid, invMid, hold, mode);
            CloseRel(s, out["scalar"].F(), 2e-6f, "interp.scalar");
            CloseVec(v, out["vec3"], 2e-6f, "interp.vec3");
            ++seen;
        } else if (fn == "twist") {
            const auto& r = in["rot"];
            const f32 a = vs::TwistAngle(in["age"].F(), r[0].F(), r[1].F(),
                                         r[2].F(), in["rotMid"].F());
            CloseRel(a, out["angle"].F(), 2e-6f, "twist.angle");
            ++seen;
        } else if (fn == "rotate") {
            const vs::Mat3 m = vs::MakeRotation(in["angle"].F(), Vec(in["axis"]));
            const Vector3f r = vs::MulVecMat3(rotVec, m);
            CloseVec(r, out["rotated"], 1e-5f, "rotate"); // trig lanes
            ++seen;
        } else if (fn == "safenorm") {
            const Vector3f r = vs::SafeNormalize(Vec(in["v"]), Vec(in["d"]));
            CloseVec(r, out["out"], 2e-6f, "safenorm");
            ++seen;
        } else if (fn == "age") {
            const f32 a = vs::FAge(in["headU"].F(), in["birthU"].F(),
                                   in["deathU"].F(), in["ageScalar"].F());
            const f32 v = vs::VFromAge(a, -1.0f, 1.0f);
            CloseRel(a, out["fAge"].F(), 2e-6f, "age.fAge");
            CloseRel(v, out["v"].F(), 2e-6f, "age.v");
            ++seen;
        } else if (fn == "frame") {
            const int type = in["type"].I();
            const bool smooth = in["smooth"].B();
            const Vector3f tan = (in["tangent"].I() == 0) ? frameTan0 : frameTan1;
            const vs::Frame f = vs::BuildFrame(type, tan, frameUp, frameCam,
                                               0.70710678f, 0.70710678f, 0.5f,
                                               smooth);
            CloseVec(f.offset, out["offset"], 1e-5f, "frame.offset");
            CloseVec(f.normal, out["normal"], 1e-5f, "frame.normal");
            CloseVec(f.tangent, out["vtangent"], 1e-5f, "frame.vtangent");
            CloseVec(f.binormal, out["binormal"], 1e-5f, "frame.binormal");
            ++seen;
        } else if (fn == "drag") {
            const f32 mass = in["mass"].F(), drag = in["drag"].F();
            const vs::DragResult r = vs::CalculateDisplacementAndVelocity(
                in["t"].F(), Vec(in["v0"]), mass, 1.0f / mass, drag, 1.0f / drag,
                in["gravity"].F());
            CloseVec(r.displacement, out["displacement"], 1e-5f, "drag.disp");
            CloseVec(r.velocity, out["velocity"], 1e-5f, "drag.vel");
            ++seen;
        } else {
            ++skipped; // spline / splineup — W5 consumers.
        }
    }
    INFO("replayed " << seen << " vs-math cases, skipped " << skipped
                     << " (W4/W5 fn kinds)");
    REQUIRE(seen > 0);
}

// ---------------------------------------------------------------------------
// O12b — the Ribbon.fx:520/:535 branch per permutation. in: simTech, spline,
// type, tangent / up (indices) with tangentVec, upVec, cam. out: bits (the four
// permutation booleans), averagedTangent, smoothFrame, reachable, and the frame
// at twist 0: offset, normal, vtangent, binormal (f32 values).
// ---------------------------------------------------------------------------
TEST_CASE("o12b: the frame branch follows the spline and technique permutation",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o12b_splineframe.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // The branch is what this pins; the frame math under it is O12's. A case a
    // technique and spline pair cannot produce (a spline is technique 1, or 4
    // when noise demotes it) asserts nothing.
    int seen = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& out = cases[i]["out"];
        if (!out["reachable"].B())
            continue;
        const auto tech = static_cast<SimTechnique>(in["simTech"].I());
        const bool spline = in["spline"].I() != 0;
        INFO("case " << i << " simTech=" << in["simTech"].I() << " spline=" << spline);
        const bool smooth = UsesSmoothFrame(tech, spline);
        REQUIRE(smooth == out["smoothFrame"].B());
        const vs::Frame f = vs::BuildFrame(in["type"].I(), Vec(in["tangentVec"]), Vec(in["upVec"]),
                                           Vec(in["cam"]), 0.70710678f, 0.70710678f, 0.0f, smooth);
        CloseVec(f.offset, out["offset"], 1e-5f, "offset");
        CloseVec(f.normal, out["normal"], 1e-5f, "normal");
        CloseVec(f.tangent, out["vtangent"], 1e-5f, "vtangent");
        CloseVec(f.binormal, out["binormal"], 1e-5f, "binormal");
        ++seen;
    }
    REQUIRE(seen > 0);
}

// ---------------------------------------------------------------------------
// O15 — retirement over K ticks. in: tech, cull, n, lives, emitting, attach,
// ticks, spacing, maxLen, step, rpEmit, headU0 / dt / birthU / deathU (f32
// bits), fixed (invMass, drag, mass, ribbonType). out.ticks[k]:
// called, headU, headPos (f32 bits), count, buffer, free, alive (original
// indices oldest -> newest); length vectors add pos and, for Type4, arcNorm.
// ---------------------------------------------------------------------------
TEST_CASE("o15: the simulators retire elements as the binary does",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o15_retire.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // Through the kernels the simulators run: RetireByDeathU in time mode,
    // RetireByLength in length mode. Not replayed: the pool's free list (the
    // trail is a vector), and Type4's integrate, which moves nothing here
    // (velocity 0, no gravity).
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& ticks = cases[i]["out"]["ticks"];
        INFO("case " << cases[i]["tag"].S());
        const auto tech = static_cast<SimTechnique>(in["tech"].I());
        const bool lengthMode = in["cull"].I() == 1;
        const bool legacy = tech == SimTechnique::Legacy;
        const std::size_t n = static_cast<std::size_t>(in["n"].I());
        std::vector<RibbonElement> trail(n);
        for (std::size_t k = 0; k < n; ++k) {
            trail[k].birthU = Bits(in["birthU"][k]);
            trail[k].deathU = Bits(in["deathU"][k]);
            trail[k].pos = trail[k].birthPos = {static_cast<f32>(k) * in["spacing"].F(), 0, 0};
        }
        const auto originalIndex = [&](const RibbonElement& e) {
            for (std::size_t k = 0; k < n; ++k)
                if (std::bit_cast<u32>(e.birthU) == in["birthU"][k].U())
                    return static_cast<int>(k);
            return -1;
        };
        // The newest is shielded while emitting and not attached.
        const bool shield = in["emitting"].I() != 0 && in["attach"].I() != 1;
        const f32 maxLen = in["maxLen"].F();
        for (std::size_t t = 0; t < ticks.Size(); ++t) {
            const auto& tk = ticks[t];
            INFO("tick " << t);
            const f32 headU = Bits(tk["headU"]);
            const Vector3f headPos = {Bits(tk["headPos"][0]), Bits(tk["headPos"][1]),
                                      Bits(tk["headPos"][2])};
            // EmitSegments runs Update only on a live list.
            const bool called = !trail.empty();
            REQUIRE(called == tk["called"].B());
            std::vector<f32> arcNorm;
            if (called && !lengthMode) {
                sc2::RetireByDeathU(trail, tech, headU, shield);
            } else if (called && !(tech == SimTechnique::MixedTangent && in["rpEmit"].I() == 0)) {
                std::vector<Vector3f> current;
                for (const RibbonElement& e : trail)
                    current.push_back(e.pos);
                sc2::RetireByLength(trail, current, headPos, maxLen, legacy, &arcNorm);
            }
            REQUIRE(trail.size() == tk["count"].U());
            REQUIRE(trail.size() == tk["buffer"].U());
            const auto& alive = tk["alive"];
            REQUIRE(alive.Size() == trail.size());
            for (std::size_t k = 0; k < trail.size(); ++k)
                CHECK(originalIndex(trail[k]) == alive[k].I());
            if (!lengthMode)
                continue;
            // The crossing element lands on the cut through rsqrt + Newton in the
            // binary: rtol 3e-4 there, as in O7; Type2/3 move nothing.
            const auto& pos = tk["pos"];
            for (std::size_t k = 0; k < trail.size(); ++k) {
                if (legacy) {
                    CloseRel(trail[k].pos.x, pos[k][0].F(), 3e-4f, "pos.x");
                    CloseRel(trail[k].pos.y, pos[k][1].F(), 3e-4f, "pos.y");
                    CloseRel(trail[k].pos.z, pos[k][2].F(), 3e-4f, "pos.z");
                } else {
                    CHECK(trail[k].pos.x == pos[k][0].F());
                    CHECK(trail[k].pos.y == pos[k][1].F());
                    CHECK(trail[k].pos.z == pos[k][2].F());
                }
            }
            if (legacy && called) {
                REQUIRE(arcNorm.size() == trail.size());
                for (std::size_t k = 0; k < trail.size(); ++k)
                    CloseRel(arcNorm[k], tk["arcNorm"][k].F(), 3e-4f, "arcNorm");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// O16 — CRibbon_Init. in: cull, flags, rtype, edges, spline, seqs, animId, init,
// tracks (per-sequence key lists, null = no track), decoys ([animId, seq,
// keys]). out: maxLengthBound and rate (f32 bits), simTechnique, maxSegments,
// crossSectionVerts, indicesPerSegment, elementCount.
// ---------------------------------------------------------------------------
TEST_CASE("o16: maxLengthBound and the init caps replay CRibbon_Init",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o16_init.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // The loader reduces each sequence's maxLength keys through the particle
    // pre-roll's own PreRollPeak (the init where the sequence holds no track or
    // nothing animates it) and DescFromSc2Config takes the bound, as Init does.
    // Not replayed: the decoy rows (the loader's table is indexed by animId row
    // already, so no stride can reach them) and indicesPerSegment (the strip
    // is drawn as a triangle list).
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& out = cases[i]["out"];
        INFO("case " << cases[i]["tag"].S());
        Sc2RibbonEmitterConfig cfg;
        cfg.cullMethod = static_cast<u8>(in["cull"].I());
        cfg.flags = in["flags"].U();
        cfg.ribbonType = static_cast<u8>(in["rtype"].I());
        cfg.edges = in["edges"].I();
        const bool spline = in["spline"].B();
        cfg.splines.resize(spline ? 1u : 0u);
        const f32 init = in["init"].F();
        const bool animated = in["animId"].I() != 0xFFFF;
        const auto& tracks = in["tracks"];
        for (int s = 0; s < in["seqs"].I(); ++s) {
            const std::size_t k = static_cast<std::size_t>(s);
            if (!animated || k >= tracks.Size() || tracks[k].IsNull()) {
                cfg.maxLengthPeaks.push_back(init);
                continue;
            }
            std::vector<f32> keys;
            for (std::size_t j = 0; j < tracks[k].Size(); ++j)
                keys.push_back(tracks[k][j].F());
            cfg.maxLengthPeaks.push_back(renderer::particle::sc2::PreRollPeak(keys, true, init));
        }
        const RibbonDesc d = DescFromSc2Config(cfg);
        CHECK(std::bit_cast<u32>(d.sc2.maxLengthBound) == out["maxLengthBound"].U());
        CHECK(int(d.sc2.simTechnique) == out["simTechnique"].I());
        const Sc2Section sec = Sc2SectionFor(d.sc2, false);
        CHECK(MaxSegmentsSc2(sec) == out["maxSegments"].U());
        CHECK(sec.Verts() == out["crossSectionVerts"].I());
        if (spline) {
            // InitSpline's 32 elements are the spline's samples; its tick has
            // no sub-step clock to zero.
            CHECK(out["elementCount"].I() == kSplineSamples);
        } else {
            CHECK(std::bit_cast<u32>(kSubStepRateInit) == out["rate"].U());
            CHECK(out["elementCount"].I() == 0);
        }
    }
}

// ---------------------------------------------------------------------------
// O17 — resuming emission. kind "emit": in.active per frame, live, emitting;
// out.frames[k] = ret, acc (f32 bits), renderFlags, emitting, activeState.
// kind "append": in.tiles, tech, cull, world, ribbonType, trail, head; out =
// elementCount, buffer, rpEmitCounter, expire, ctxCount, order, trail / added
// (payload u32 words: pos, curPos, birthU, deathU, size3, colours, alphaBytes,
// packed, velA, velB, up, rot3, invMass, flagByte).
// ---------------------------------------------------------------------------
TEST_CASE("o17: resuming on a live trail appends the zero-size joint and the head",
          "[ribbon][sc2_ribbon][oracle]") {
    const fs::path path = GoldenDir() / "o17_reactivate.json";
    if (!fs::exists(path))
        SKIP("no golden at " + path.string());
    const auto doc = wdx_golden::Load(path.string());
    const auto& cases = (*doc)["cases"];
    REQUIRE(cases.Size() > 0);
    REQUIRE(static_cast<std::size_t>((*doc)["count"].I()) == cases.Size());

    // The joint rule, on the golden's own elements: fed the trail's newest
    // element and the head the binary stamped, AppendResumeJoint must produce
    // the two invisible elements it appended before that head. The head's own
    // values are the head stage's, pinned by O4/O4b.
    const auto element = [](const wdx_golden::Value& w) {
        RibbonElement e;
        e.pos = {Bits(w["pos"][0]), Bits(w["pos"][1]), Bits(w["pos"][2])};
        e.birthU = Bits(w["birthU"]);
        e.deathU = Bits(w["deathU"]);
        e.size3 = {Bits(w["size3"][0]), Bits(w["size3"][1]), Bits(w["size3"][2])};
        for (int k = 0; k < ColorStop::kCount; ++k)
            e.color3[k].w = static_cast<f32>(w["alphaBytes"][static_cast<std::size_t>(k)].I()) / 255.0f;
        return e;
    };
    int seen = 0;
    for (std::size_t i = 0; i < cases.Size(); ++i) {
        const auto& in = cases[i]["in"];
        const auto& out = cases[i]["out"];
        if (!in.Has("trail") || in["tiles"].I() != 3 || in["live"].I() == 0)
            continue;
        INFO("case " << cases[i]["tag"].S());
        const auto& trail = out["trail"];
        const auto& added = out["added"];
        REQUIRE(added.Size() == 3);
        std::vector<RibbonElement> got = {element(trail[trail.Size() - 1])};
        AppendResumeJoint(got, element(added[2]));
        REQUIRE(got.size() == 4);
        for (std::size_t k = 0; k < 2; ++k) {
            const RibbonElement want = element(added[k]);
            const RibbonElement& e = got[1 + k];
            CHECK(std::bit_cast<u32>(e.birthU) == std::bit_cast<u32>(want.birthU));
            CHECK(std::bit_cast<u32>(e.deathU) == std::bit_cast<u32>(want.deathU));
            CHECK(e.pos.x == want.pos.x);
            CHECK(e.pos.y == want.pos.y);
            CHECK(e.pos.z == want.pos.z);
            CHECK(e.size3.x == want.size3.x);
            CHECK(e.size3.y == want.size3.y);
            CHECK(e.size3.z == want.size3.z);
            for (int c = 0; c < ColorStop::kCount; ++c)
                CHECK(e.color3[c].w == want.color3[c].w);
        }
        ++seen;
    }
    REQUIRE(seen > 0);
}
