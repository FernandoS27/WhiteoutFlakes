// What pushes a StarCraft II particle off its flight, and what draws it beside
// it (SC2_CORN_EXPORT_DESIGN.md §5.7): the force fields and the noise, held to
// the viewer's own kernels.

#include "sc2_corn_made.h"

#include "renderer/particle/sc2/sc2_kernels_move.h"
#include "renderer/sc2/sc2_element.h"
#include "renderer/sc2/sc2_force_field.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

using namespace whiteout::flakes;
using namespace whiteout::flakes::sc2corn_test;
using whiteout::flakes::corn_sim::Lanes;
using Catch::Matchers::WithinAbs;
namespace rsc2 = whiteout::flakes::renderer::sc2;
namespace psc2 = whiteout::flakes::renderer::particle::sc2;
using rsc2::ForceKind;
using rsc2::ForceVolume;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

/// Thrown any way it likes at three a second, two seconds long.
Made Thrown(bool world) {
    Made made;
    if (!world)
        made.config.additionalFlags = 0;
    made.config.mass = 2.0f;
    made.config.drag = 0.6f;
    made.Set(P::InitialSpeed, {3.0f});
    made.Set(P::InitialHorizontal, {3.1415927f});
    made.Set(P::InitialVertical, {1.5f});
    made.Set(P::Lifetime, {2.0f});
    made.Set(P::EmissionRate, {40.0f});
    return made;
}

/// A tilted field beside the emitter, a little stretched.
rsc2::ForceFieldInstance Field(ForceKind kind, ForceVolume volume, u32 flags) {
    rsc2::ForceFieldInstance f;
    f.type = static_cast<u32>(kind);
    f.shape = static_cast<u32>(volume);
    f.flags = flags | rsc2::kForceAffectsParticles;
    f.channels = 1;
    // A box's vortex pushes as a radial field does.
    const bool turns = kind == ForceKind::Vortex && volume != ForceVolume::Box;
    f.strength = turns ? 0.04f : kind == ForceKind::Drag ? 3.0f : -6.0f;
    f.width = 1.4f;
    f.height = volume == ForceVolume::Cone ? 0.5f : 0.9f;
    f.length = 0.8f;
    const f32 c = std::cos(0.6f), s = std::sin(0.6f);
    f.world = {1.1f, 0.0f, 0.0f, 0.0f, 0.0f, 1.1f * c, 1.1f * s, 0.0f, 0.0f, -1.1f * s, 1.1f * c, 0.0f, 0.2f, -0.1f, 0.3f, 1.0f};
    return f;
}

/// @p made in @p field, told of it as the crossing tells it.
Sc2CornEmitter In(const Made& made, const rsc2::ForceFieldInstance& f) {
    Sc2CornEmitter e = made.Emitter();
    Sc2CornField field;
    field.kind = f.type;
    field.volume = f.shape;
    field.falloff = (f.flags & rsc2::kForceFalloff) != 0;
    field.heightGradient = (f.flags & rsc2::kForceHeightGradient) != 0;
    field.unbounded = (f.flags & rsc2::kForceUnbounded) != 0;
    const auto tell = [&](u32 value, std::vector<f32> v) {
        Sc2CornRead read;
        read.components = static_cast<u32>(v.size());
        std::copy(v.begin(), v.end(), read.value.begin());
        e.lanes.reads[Sc2CornFieldValue(field, value)] = read;
    };
    const auto row = [&](int r) { return std::vector<f32>{f.world[r * 4], f.world[r * 4 + 1], f.world[r * 4 + 2]}; };
    tell(kSc2FieldAxisX, row(0));
    tell(kSc2FieldAxisY, row(1));
    tell(kSc2FieldAxisZ, row(2));
    tell(kSc2FieldOrigin, row(3));
    tell(kSc2FieldStrength, {f.strength});
    tell(kSc2FieldWidth, {f.width});
    tell(kSc2FieldHeight, {f.height});
    tell(kSc2FieldLength, {f.length});
    e.fields.push_back(field);
    return e;
}

using States = std::map<u64, std::pair<Lanes, Lanes>>;
States Now(const Effect& effect) {
    States out;
    const auto ids = effect.Ids(kPart);
    const auto p = effect.Field(kPart, "w_qp");
    const auto v = effect.Field(kPart, "w_qv");
    REQUIRE(p.size() == ids.size());
    REQUIRE(v.size() == ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i)
        out[ids[i].first] = {p[i], v[i]};
    return out;
}

/// One step of the viewer's from @p at, in @p field where there is one.
psc2::SpawnedElement Stepped(const std::pair<Lanes, Lanes>& at, const Made& made,
                             const rsc2::ForceFieldInstance* field) {
    std::vector<psc2::SpawnedElement> elements(1);
    psc2::SpawnedElement& e = elements[0];
    e.position = {at.first[0], at.first[1], at.first[2]};
    e.velocity = {at.second[0], at.second[1], at.second[2]};
    e.invMass = 1.0f / made.config.mass;
    e.deathTime = 100.0f;
    const bool world = (made.config.additionalFlags & static_cast<u32>(AF::WorldSpace)) != 0;
    // The effect's frame stands a quarter turn off StarCraft II's, which is the
    // turn a node has whose effect stands straight.
    const std::array<f32, 16> node{0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    rsc2::CollectedFields fields;
    rsc2::ForceFieldInstance placed;
    if (field != nullptr) {
        placed = *field;
        if (!world)
            for (int r = 0; r < 4; ++r) {
                const f32 x = field->world[r * 4], y = field->world[r * 4 + 1];
                placed.world[r * 4] = y;
                placed.world[r * 4 + 1] = -x;
            }
        const rsc2::ForceFieldInstance* one = &placed;
        rsc2::CollectForceFields({&one, 1}, {}, 1, false, {0, 0, 0}, world ? nullptr : &node, fields);
        REQUIRE(fields.count == 1);
    }
    psc2::SimulateInputs in;
    in.dt = kDt;
    in.emitterTime = 1.0f;
    in.gravity = made.config.gravity3;
    in.drag = made.config.drag;
    in.parFlags = made.config.flags;
    in.worldSpace = world;
    in.fields = fields.Active();
    psc2::ElementList list;
    list.Reset(1);
    rsc2::Rng rng;
    psc2::ChildRequests asked;
    psc2::SimulateParticles(list, elements, in, {}, rng, asked, nullptr, nullptr);
    return e;
}

struct Apart {
    f32 position = 0.0f, velocity = 0.0f;
    u32 steps = 0, pushed = 0;
    /// Steps from a place on the field's very border, inside it for one and
    /// not for the other.
    u32 split = 0;
};
Apart Compare(Effect& effect, const Made& made, const rsc2::ForceFieldInstance& field, u32 frames) {
    Apart out;
    for (u32 frame = 0; frame < frames; ++frame) {
        const States before = Now(effect);
        effect.Tick(kDt);
        for (const auto& [id, now] : Now(effect)) {
            const auto was = before.find(id);
            if (was == before.end())
                continue;
            ++out.steps;
            const psc2::SpawnedElement e = Stepped(was->second, made, &field);
            const psc2::SpawnedElement bare = Stepped(was->second, made, nullptr);
            const Vector3f mine{now.second[0], now.second[1], now.second[2]};
            const f32 push = (e.velocity - bare.velocity).length();
            out.pushed += push > 1e-3f ? 1 : 0;
            if ((mine - bare.velocity).length() < 1e-4f && push > 1e-3f) {
                ++out.split;
                continue;
            }
            const f32 p[3] = {e.position.x, e.position.y, e.position.z};
            const f32 v[3] = {e.velocity.x, e.velocity.y, e.velocity.z};
            for (int k = 0; k < 3; ++k) {
                out.position = std::max(out.position, std::fabs(now.first[k] - p[k]));
                out.velocity = std::max(out.velocity, std::fabs(now.second[k] - v[k]));
            }
        }
    }
    return out;
}

} // namespace

// A document's bones are in Warcraft III's axes, an effect's vectors in StarCraft
// II's, a quarter turn away: what lay beside its emitter was put behind it.
TEST_CASE("SC2 force: a bone's frame is told in StarCraft II's axes", "[corn][sc2corn][force]") {
    namespace wem = ::whiteout::models::wem;
    // StarCraft II (x, y, z) is the document's (-y, x, z).
    const auto staged = [](const Vector3f& v) { return Vector3f{-v.y, v.x, v.z}; };
    const f32 half = std::sqrt(0.5f);
    wem::Document document;
    wem::Model& model = document.models.emplace_back();
    model.nodes.rig = wem::RigConvention::ExplicitBind;
    const auto add = [&](const Vector3f& at, const Quaternion& turn) {
        wem::Node node;
        node.kind = wem::NodeKind::Bone;
        node.local.translation = staged(at);
        node.local.rotation = turn;
        model.nodes.add(node);
    };
    // The rider looks a quarter turn round z, the other about StarCraft II's x.
    add({1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, half, half});
    add({1.0f, 3.0f, 2.0f}, {0.0f, half, 0.0f, half});
    wem::Clip& clip = document.clips.emplace_back();
    clip.model = 0;
    clip.duration = 1.0f;
    const std::vector<u32> sourceOf{0};
    const auto near = [](const Vector3f& got, const Vector3f& want) {
        INFO(got.x << " " << got.y << " " << got.z);
        CHECK((got - want).length() < 1e-5f);
    };
    // Against the model: its own place and axes.
    const auto alone = Sc2NodeFrames(document, 0, 0xFFFFFFFFu, 1, sourceOf).RowsAt(0, 0.0f);
    near(alone[0], {1.0f, 0.0f, 0.0f});
    near(alone[1], {0.0f, 0.0f, 1.0f});
    near(alone[2], {0.0f, -1.0f, 0.0f});
    near(alone[3], {1.0f, 3.0f, 2.0f});
    // Against the rider: three to the rider's right, whose x points along y.
    const auto beside = Sc2NodeFrames(document, 0, 0, 1, sourceOf).RowsAt(0, 0.0f);
    near(beside[3], {3.0f, 0.0f, 2.0f});
    near(beside[0], {0.0f, -1.0f, 0.0f});
    near(beside[2], {-1.0f, 0.0f, 0.0f});
}

TEST_CASE("SC2 force: every field pushes as the viewer's does", "[corn][sc2corn][force]") {
    for (u32 kind = 0; kind < 4; ++kind)
        for (u32 volume = 0; volume < 5; ++volume)
            for (const bool world : {true, false}) {
                // Bounded and open, plain and weighed, as the numbers fall.
                const u32 n = kind + volume + (world ? 1 : 0);
                const u32 flags = (n % 2 == 0 ? rsc2::kForceFalloff : 0u) |
                                  ((kind + volume) % 3 == 1 || (volume == 0 && !world) ? rsc2::kForceHeightGradient
                                                                                         : 0u) |
                                  (n % 5 == 4 ? rsc2::kForceUnbounded : 0u);
                rsc2::ForceFieldInstance field =
                    Field(static_cast<ForceKind>(kind), static_cast<ForceVolume>(volume), flags);
                if (!world && static_cast<ForceVolume>(volume) == ForceVolume::Cylinder)
                    // The game leaves its top in the world, which the effect
                    // does not follow: upright, the two are one.
                    field.world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.2f, -0.1f, 0.3f, 1};
                const Made made = Thrown(world);
                INFO("kind " << kind << " volume " << volume << " flags " << flags << (world ? " world" : " local"));
                auto effect = Build(In(made, field), "force");
                const Apart apart = Compare(*effect, made, field, 90);
                RequireClean(*effect);
                INFO(apart.position << " " << apart.velocity << " over " << apart.steps << " steps, " << apart.pushed
                                    << " pushed, " << apart.split << " split");
                CHECK(apart.steps > 1000);
                CHECK(apart.pushed > 60);
                CHECK(apart.split < 3);
                CHECK(apart.position < 2e-4f);
                CHECK(apart.velocity < 5e-3f);
            }
}

TEST_CASE("SC2 force: the check fails on a field that pushes otherwise", "[corn][sc2corn][force]") {
    const Made made = Thrown(true);
    const rsc2::ForceFieldInstance field = Field(ForceKind::Radial, ForceVolume::Sphere, rsc2::kForceFalloff);
    auto wrong = Build(In(made, field), "force_wrong", {"sc2.force_out(w_f0d", "sc2.force_out(w_f0u"});
    CHECK(Compare(*wrong, made, field, 60).velocity > 0.02f);
}

TEST_CASE("SC2 force: one after the other, and in a scaled model", "[corn][sc2corn][force]") {
    const Made made = Thrown(true);
    // A drag then a push: the first's velocity is what the second is added to.
    const rsc2::ForceFieldInstance drag = Field(ForceKind::Drag, ForceVolume::Sphere, rsc2::kForceUnbounded);
    rsc2::ForceFieldInstance push = Field(ForceKind::Directional, ForceVolume::Sphere, rsc2::kForceUnbounded);
    push.channels = 1;
    Sc2CornEmitter both = In(made, drag);
    Sc2CornEmitter second = In(made, push);
    second.fields[0].slot = 1;
    for (u32 v = 0; v < kSc2FieldValues; ++v)
        both.lanes.reads[Sc2CornFieldValue(second.fields[0], v)] =
            second.lanes.reads[Sc2CornFieldValue(Sc2CornField{}, v)];
    both.fields.push_back(second.fields[0]);
    auto effect = Build(both, "force_two");
    effect->Run(20, kDt);
    const States before = Now(*effect);
    effect->Tick(kDt);
    RequireClean(*effect);
    std::size_t compared = 0;
    for (const auto& [id, now] : Now(*effect)) {
        const auto was = before.find(id);
        if (was == before.end())
            continue;
        const auto& v = was->second.second;
        const f32 im = 0.5f;
        const f32 k = made.config.drag * im;
        const f32 left = 1.0f - im * kDt * drag.strength;
        const f32 len = std::sqrt(push.world[8] * push.world[8] + push.world[9] * push.world[9] +
                                  push.world[10] * push.world[10]);
        for (int c = 0; c < 3; ++c) {
            const f32 a = push.world[8 + c] / len * push.strength * im + (c == 2 ? made.config.gravity3.z : 0.0f);
            CHECK_THAT(now.second[c], WithinAbs(v[c] * left + (a - k * v[c] * left) * kDt, 1e-4));
        }
        ++compared;
    }
    CHECK(compared > 10);
}

// The noise is drawn over the flight in the world's axes, by the table the
// ribbons share, two of whose rows it reads elsewhere (`CpuVertexBody`).
TEST_CASE("SC2 noise: a particle is drawn beside its flight as the viewer draws it", "[corn][sc2corn][force]") {
    Made made;
    made.config.noiseAmplitude = 0.7f;
    made.config.noiseFrequency = 3.5f;
    made.config.noiseCoherence = 2.0f;
    made.config.noiseEdge = 0.25f;
    made.config.maxParticles = 200;
    auto effect = Build(made.Emitter(), "noise");
    effect->Run(50, kDt);
    RequireClean(*effect);
    const auto at = effect->Field(kPart, "Position");
    const auto age = effect->Field(kPart, "w_qage");
    const auto phase = effect->Field(kPart, "w_qnp");
    REQUIRE(at.size() > 10);
    f32 most = 0.0f;
    for (std::size_t i = 0; i < at.size(); ++i) {
        const f32 t = age[i][0];
        CHECK(phase[i][0] >= 0.0f);
        CHECK(phase[i][0] <= 2.0f);
        f32 s[3];
        rsc2::GlobalNoiseTable().Sample(t * 3.5f, t * 2.0f + phase[i][0], s);
        const f32 amp = 0.7f * std::min(t / 0.25f, 1.0f);
        const f32 want[3] = {-amp * s[1], amp * s[0], amp * s[2] + 2.0f * t - 0.5f * t * t};
        for (int k = 0; k < 3; ++k) {
            CHECK_THAT(at[i][k], WithinAbs(want[k], 2e-3));
            most = std::max(most, std::fabs(amp * s[k]));
        }
    }
    CHECK(most > 0.05f);
}

TEST_CASE("SC2 noise: a wave of noise is the viewer's", "[corn][sc2corn][force]") {
    Made made;
    made.config.overlayType[2] = 6; // the speed, by the noise
    made.Set(P::SpeedAmplitude, {1.5f});
    made.Set(P::SpeedFrequency, {2.3f});
    made.Set(P::PhaseShift, {0.4f});
    made.Set(P::Lifetime, {4.0f});
    auto effect = Build(made.Emitter(), "noise_wave");
    effect->Run(120, kDt);
    RequireClean(*effect);
    const auto v0 = effect->Field(kPart, "w_qv0");
    const auto age = effect->Field(kPart, "w_qage");
    REQUIRE(v0.size() > 20);
    f32 low = 1e9f, high = -1e9f;
    for (std::size_t i = 0; i < v0.size(); ++i) {
        const f32 born = 120.0f * kDt - age[i][0];
        const auto at = [&](f32 t) { return rsc2::GlobalNoiseTable().Sample1D(2.3f * t + 0.4f) * 1.5f; };
        const f32 wave = at(born);
        // The newborns of a frame share its clock.
        const auto [least, greatest] = std::minmax({at(born - kDt), wave, at(born + kDt)});
        CHECK(v0[i][2] >= 2.0f + least - 0.005f);
        CHECK(v0[i][2] <= 2.0f + greatest + 0.005f);
        low = std::min(low, wave);
        high = std::max(high, wave);
    }
    CHECK(high - low > 0.3f);
}
