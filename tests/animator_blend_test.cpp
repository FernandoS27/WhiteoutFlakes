// ============================================================================
// G-A (WEM_ANIMATION_RUNTIME_PLAN.md §4): WEM's `Animator` blends as the
// StarCraft II runtime does. Each fixture is an `.m3` played by the real
// `M3ModelAdapter::Evaluate` and, imported, by the `Animator`; the two bone
// palettes must agree to 1e-4, since they are the same arithmetic.
//
// The palettes meet in WEM's space: the import turns StarCraft II's axes a
// quarter turn (`new = (-y, x, z)`), so the adapter's matrices are conjugated
// by that turn before they are compared.
// ============================================================================

#include "io/m3/m3_model_adapter.h"
#include "m3_anim_builders.h"

#include <whiteout/models/wem/anim/animator.h>
#include <whiteout/models/wem/converters.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using namespace whiteout::flakes::io;
namespace wem = ::whiteout::models::wem;

namespace {

struct Request {
    i32 sequence = 0;
    i32 elapsedMs = 0;
    f32 weight = 1.0f;
    bool loop = false;
};

/// The quarter turn the M3 import applies, as a row-vector matrix.
Matrix44f Rebase() {
    Matrix44f r = Matrix44f::identity();
    r.data[0][0] = 0;
    r.data[0][1] = 1;
    r.data[1][0] = -1;
    r.data[1][1] = 0;
    return r;
}

/// The largest element difference between the adapter's palette and the
/// Animator's, over every bone. @p globals are sequences the host plays as
/// global loops, ahead of @p plays as `ClipPlaylist` puts a concurrent one.
f32 PaletteDelta(const m3::Model& model, const std::vector<Request>& plays,
                 const std::vector<i32>& globals = {}, i32 worldMs = 0) {
    M3ModelAdapter adapter(model);
    std::vector<ClipRef> clips;
    for (const i32 g : globals) {
        ClipRef c;
        c.sequence = g;
        c.timeMs = c.elapsedMs = worldMs;
        c.loop = true;
        c.global = true;
        clips.push_back(c);
    }
    for (const Request& p : plays) {
        ClipRef c;
        c.sequence = p.sequence;
        c.timeMs = c.elapsedMs = p.elapsedMs;
        c.weight = p.weight;
        c.loop = p.loop;
        clips.push_back(c);
    }
    PoseRequest request;
    request.clips = clips;
    const renderer::model::FrameState fs = adapter.Evaluate(request);

    wem::M3Converter converter;
    auto converted = converter.fromM3(model, wem::ProfileId::Sc2);
    REQUIRE(converted.ok());
    const wem::Document& document = *converted.value;
    wem::Mix mix;
    mix.globals = !globals.empty();
    mix.worldSeconds = static_cast<f32>(worldMs) / 1000.0f;
    for (const Request& p : plays)
        mix.plays.push_back(
            wem::Play{static_cast<u32>(p.sequence), static_cast<f32>(p.elapsedMs) / 1000.0f, p.weight, p.loop});
    wem::Pose pose;
    wem::Animator(document, 0).evaluate(mix, pose);

    const wem::NodeTree& tree = document.models[0].nodes;
    const Matrix44f r = Rebase();
    const Matrix44f back = Matrix44f::inverse(r);
    f32 worst = 0.0f;
    REQUIRE(fs.boneWorldMatrices.size() == model.bones.size());
    for (std::size_t b = 0; b < model.bones.size(); ++b) {
        u32 node = wem::kInvalidNode;
        for (u32 n = 0; n < tree.size(); ++n)
            if (tree.nodes[n].name == model.bones[b].name)
                node = n;
        REQUIRE(node < pose.skinning.size());
        const Matrix44f adapted = back * fs.boneWorldMatrices[b] * r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                worst = std::max(worst, std::fabs(adapted.data[i][j] - pose.skinning[node].data[i][j]));
    }
    return worst;
}

constexpr f32 kTolerance = 1e-4f;

Quaternion AboutZ(f32 degrees) {
    const f32 half = degrees * 3.14159265f / 360.0f;
    return Quaternion{0, 0, std::sin(half), std::cos(half)};
}

/// Two bones, the child's position and rotation keyed; the root's position
/// keyed in @p ids[0] and the child's in ids[1], its rotation in ids[2].
m3fix::ModelBuilder TwoBones() {
    m3fix::ModelBuilder mb;
    mb.Bone("root", -1, m3fix::Ref<Vector3f>(100, {1, 2, 3}), m3fix::ConstRef(Quaternion{0, 0, 0, 1}),
            m3fix::ConstRef(Vector3f{1, 1, 1}));
    mb.Bone("child", 0, m3fix::Ref<Vector3f>(101, {0, 0, 4}), m3fix::Ref<Quaternion>(102, AboutZ(10)),
            m3fix::ConstRef(Vector3f{1, 1, 1}));
    return mb;
}

/// A container keying all three with its own values, scaled by @p k. Turns stay
/// under `kM3MaxSpanDegrees`: past it the Animator plays the arc an export
/// writes, where the adapter lerps the file's own two keys.
m3::SubTrackContainer Keyed(const char* name, u16 priority, bool concurrent, f32 k) {
    m3fix::StcBuilder stc(name, priority, concurrent);
    stc.Vec3(100, m3fix::Block<Vector3f>({0, 1000}, {{0, 0, 0}, {10 * k, 0, 0}}));
    stc.Vec3(101, m3fix::Block<Vector3f>({0, 1000}, {{0, 0, 4}, {0, 5 * k, 4}}));
    stc.Quat(102, m3fix::Block<Quaternion>({0, 1000}, {AboutZ(0), AboutZ(8 * k)}));
    return stc.Build();
}

} // namespace

TEST_CASE("Animator: a lone play and the weight budget match the M3 runtime", "[animator][ga]") {
    m3fix::ModelBuilder mb = TwoBones();
    const u32 a = mb.AddStc(Keyed("a", 1, false, 1.0f));
    const u32 b = mb.AddStc(Keyed("b", 1, false, -2.0f));
    mb.Sequence("A", 0, 1000, {a});
    mb.Sequence("B", 0, 1000, {b});
    mb.IdentityIref();
    const m3::Model model = mb.Build();

    CHECK(PaletteDelta(model, {{0, 0}}) < kTolerance);
    CHECK(PaletteDelta(model, {{0, 400}}) < kTolerance);
    // Budget spend: two plays that sum past one, and two that do not.
    CHECK(PaletteDelta(model, {{0, 500, 0.4f}, {1, 500, 0.6f}}) < kTolerance);
    CHECK(PaletteDelta(model, {{0, 500, 0.7f}, {1, 500, 0.7f}}) < kTolerance);
    CHECK(PaletteDelta(model, {{0, 500, 0.2f}, {1, 250, 0.3f}}) < kTolerance);
    // Weights are relative: a lone play at 0.3 shows at full strength.
    CHECK(PaletteDelta(model, {{1, 700, 0.3f}}) < kTolerance);
}

TEST_CASE("Animator: ties go to the newer play and to a concurrent global", "[animator][ga]") {
    m3fix::ModelBuilder mb = TwoBones();
    const u32 older = mb.AddStc(Keyed("older", 2, false, 1.0f));
    const u32 newer = mb.AddStc(Keyed("newer", 2, false, 3.0f));
    const u32 global = mb.AddStc(Keyed("global", 2, true, -1.0f));
    mb.Sequence("Older", 0, 1000, {older});
    mb.Sequence("Newer", 0, 1000, {newer});
    mb.Sequence("Global", 0, 1000, {global}, m3::SequenceFlag::AlwaysGlobal);
    mb.IdentityIref();
    const m3::Model model = mb.Build();

    CHECK(PaletteDelta(model, {{1, 600}, {0, 600}}) < kTolerance);
    CHECK(PaletteDelta(model, {{0, 600}}, {2}, 300) < kTolerance);
    CHECK(PaletteDelta(model, {{1, 600, 0.5f}, {0, 200, 0.5f}}, {2}, 800) < kTolerance);
}

TEST_CASE("Animator: opaque layers fill with rest and transparent ones abstain", "[animator][ga]") {
    m3fix::ModelBuilder mb = TwoBones();
    const u32 body = mb.AddStc(Keyed("body", 1, false, 1.0f));
    m3fix::StcBuilder upper("upper", 5, true);
    upper.Quat(102, m3fix::Block<Quaternion>({0, 1000}, {AboutZ(25), AboutZ(-4)}));
    m3fix::StcBuilder cover("cover", 5, false);
    cover.Vec3(101, m3fix::Block<Vector3f>({0, 1000}, {{0, 0, 1}, {0, 0, 2}}));
    // An empty block: bound, with nothing in it — rest, even transparent,
    // which the import keeps as an empty sub-track.
    m3fix::StcBuilder empty("empty", 6, true);
    empty.Vec3(100, m3fix::Block<Vector3f>({}, {}));
    const u32 up = mb.AddStc(upper.Build());
    const u32 co = mb.AddStc(cover.Build());
    const u32 em = mb.AddStc(empty.Build());
    mb.Sequence("Split", 0, 1000, {body, up});
    mb.Sequence("Cover", 0, 1000, {co});
    mb.Sequence("Empty", 0, 1000, {em});
    mb.Sequence("Body", 0, 1000, {body});
    mb.IdentityIref();
    const m3::Model model = mb.Build();

    CHECK(PaletteDelta(model, {{0, 250}}) < kTolerance);
    CHECK(PaletteDelta(model, {{1, 500}, {3, 500}}) < kTolerance);
    CHECK(PaletteDelta(model, {{2, 500}, {3, 500}}) < kTolerance);
}

TEST_CASE("Animator: 16 contributions are kept and 64 plays are read", "[animator][ga]") {
    m3fix::ModelBuilder mb = TwoBones();
    for (int s = 0; s < 70; ++s) {
        m3fix::StcBuilder stc("s", 1, s < 64);
        // The first 64 key only the child's rotation; the rest key the root.
        if (s < 64)
            stc.Quat(102, m3fix::Block<Quaternion>({0, 1000}, {AboutZ(0), AboutZ(static_cast<f32>(s))}));
        else
            stc.Vec3(100, m3fix::Block<Vector3f>({0, 1000}, {{0, 0, 0}, {static_cast<f32>(s), 0, 0}}));
        mb.Sequence("S" + std::to_string(s), 0, 1000, {mb.AddStc(stc.Build())});
    }
    mb.IdentityIref();
    const m3::Model model = mb.Build();

    std::vector<Request> seventeen;
    for (int s = 0; s < 17; ++s)
        seventeen.push_back({s, 500, 0.05f});
    CHECK(PaletteDelta(model, seventeen) < kTolerance);

    // 64 plays keying the rotation, then one keying the root that is dropped.
    std::vector<Request> many;
    for (int s = 0; s < 65; ++s)
        many.push_back({s, 500, 0.01f});
    CHECK(PaletteDelta(model, many) < kTolerance);
}

TEST_CASE("Animator: an M3 track wraps at its block's end", "[animator][ga]") {
    m3fix::ModelBuilder mb = TwoBones();
    m3fix::StcBuilder stc("short", 1, false);
    // One track short of the end and one keyed past it, each ending where the
    // sequence does, as every shipped block does.
    auto slide = m3fix::Block<Vector3f>({0, 400}, {{0, 0, 0}, {40, 0, 0}});
    auto turn = m3fix::Block<Quaternion>({0, 300, 1700}, {AboutZ(0), AboutZ(25), AboutZ(-4)});
    slide.endFrame = turn.endFrame = 1000;
    stc.Vec3(100, std::move(slide));
    stc.Quat(102, std::move(turn));
    mb.Sequence("Short", 0, 1000, {mb.AddStc(stc.Build())});
    mb.IdentityIref();
    const m3::Model model = mb.Build();
    for (const i32 t : {0, 150, 399, 400, 650, 900, 1000, 1150, 1900, 2300})
        CHECK(PaletteDelta(model, {{0, t, 1.0f, true}}) < kTolerance);
    CHECK(PaletteDelta(model, {{0, 900, 1.0f, false}}) < kTolerance);
}
