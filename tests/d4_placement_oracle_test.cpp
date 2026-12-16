// ============================================================================
// Diablo IV system placement against the game (D4_PARTICLE_AUDIT_PLAN.md A1).
//
// `tests/data/d4/placement_golden.json` holds Diablo IV.exe 3.3.0's own
// answers, recorded under Unicorn by `tools/d4_oracle/record_placement.py`
// (git-ignored, with the image) on synthetic inputs: Actor_HardpointWorld
// with the trigger's world and actor turns and frame B after it,
// ParticleSystem_SetTransform's carry of the live particles, and the scalar
// inputs 13-20 over a system's scale B. The runtime gives the same bits.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "oracle_golden.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_path.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace ::whiteout;
namespace pd4 = ::whiteout::flakes::renderer::particle::d4;
using wdx_golden::Value;

namespace {

const Value& Golden() {
    static const wdx_golden::ValuePtr doc = wdx_golden::Load(WDX_D4_PLACEMENT_GOLDEN);
    return *doc;
}

Vector3f V3(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F()};
}

pd4::Quat Q(const Value& v) {
    return {v[0].F(), v[1].F(), v[2].F(), v[3].F()};
}

bool Same(f32 a, f32 b) {
    return std::memcmp(&a, &b, 4) == 0;
}

bool Same(const Vector3f& a, const Vector3f& b) {
    return Same(a.x, b.x) && Same(a.y, b.y) && Same(a.z, b.z);
}

bool Same(const pd4::Quat& a, const pd4::Quat& b) {
    return Same(a.x, b.x) && Same(a.y, b.y) && Same(a.z, b.z) && Same(a.w, b.w);
}

// Counts the rows that differ and prints the first few.
struct Tally {
    const char* what;
    int rows = 0, bad = 0;
    void Row(bool ok, int row) {
        ++rows;
        if (ok)
            return;
        if (bad++ < 6)
            std::printf("[%s] row %d differs\n", what, row);
    }
    ~Tally() {
        std::printf("[%s] %d/%d rows match\n", what, rows - bad, rows);
    }
};

} // namespace

TEST_CASE("D4 frame B composes after the trigger's turn as the game does", "[d4][particle][oracle]") {
    using Turn = pd4::Emitter::Attach::Turn;
    Tally t{"frame B"};
    int row = 0;
    for (const auto& r : Golden()["hardpoint"].A()) {
        const Value& at = (*r)["hardpoint"];
        for (const auto& [key, turn] : {std::pair{"hardpoint", Turn::Hardpoint}, std::pair{"world", Turn::World},
                                        std::pair{"actor", Turn::Actor}}) {
            Vector3f pos;
            pd4::Quat q;
            pd4::PlaceFrameB(V3(at["atPos"]), Q(at["atQuat"]), Q((*r)["actorQuat"]), turn, V3((*r)["bPos"]),
                             Q((*r)["bQuat"]), 1.0f, pos, q);
            const Value& want = (*r)[key];
            t.Row(Same(pos, V3(want["pos"])) && Same(q, Q(want["quat"])), row);
        }
        ++row;
    }
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 local systems carry their particles as the game does", "[d4][particle][oracle]") {
    Tally t{"carry"};
    int row = 0;
    for (const auto& r : Golden()["carry"].A()) {
        pd4::EmitterDesc d;
        d.type = (*r)["type"].I();
        d.flags = (*r)["flags"].U();
        std::vector<pd4::Particle> ps;
        for (const auto& p : (*r)["particles"].A()) {
            pd4::Particle x;
            x.pos = V3((*p)["pos"]);
            x.birthQuat = Q((*p)["birthQuat"]);
            x.dir = V3((*p)["dir"]);
            ps.push_back(x);
        }
        pd4::CarryParticles(ps, d, (*r)["worldTurn"].B(), V3((*r)["fromPos"]), Q((*r)["fromQuat"]),
                            V3((*r)["pos"]), Q((*r)["quat"]));
        bool ok = true;
        for (std::size_t i = 0; i < ps.size(); ++i) {
            const Value& want = (*r)["after"][i];
            ok = ok && Same(ps[i].pos, V3(want["pos"])) && Same(ps[i].birthQuat, Q(want["birthQuat"])) &&
                 Same(ps[i].dir, V3(want["dir"]));
        }
        t.Row(ok, row++);
    }
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}

TEST_CASE("D4 scalar inputs 13-20 read the system's scale B", "[d4][particle][oracle]") {
    Tally t{"scale inputs"};
    int row = 0;
    for (const auto& r : Golden()["scale"].A()) {
        pd4::EvalCtx c;
        c.vec = V3((*r)["scaleB"]);
        for (int fn = 13; fn <= 20; ++fn) {
            // An identity remap: the input itself.
            pd4::Scalar s;
            s.function = fn;
            s.inA = 0.0f;
            s.inB = 1.0f;
            s.remapA = 0.0f;
            s.remapB = 1.0f;
            f32 out = 0.0f;
            const bool read = pd4::ScalarOut(s, c, out);
            const Value& want = (*r)["inputs"][std::to_string(fn)];
            t.Row(read == (want[0].I() != 0) && Same(out, want[1].F()), row);
        }
        ++row;
    }
    CHECK(t.rows > 0);
    CHECK(t.bad == 0);
}
