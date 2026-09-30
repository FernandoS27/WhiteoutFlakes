// World of Warcraft 12.1's bone emitters (type 4, global 0x100): the spawn
// table a SOURCE model offers, which model is the source, and a birth with none
// (M2_FLAGS_RE.md §3.6). Device-free: hand-built models through the real adapter.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/particle_dialect.h"
#include "io/m2/m2_model_adapter.h"
#include "renderer/model/model_instance.h"
#include "renderer/particle/base/particle2_emitter.h"
#include "renderer/particle/base/particle_shape.h"

#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::u16;
using whiteout::flakes::u32;
using whiteout::flakes::usize;
using BoneSpawn = whiteout::flakes::renderer::model::FrameState::BoneSpawn;
namespace wm2 = whiteout::m2;
namespace model = whiteout::flakes::renderer::model;
namespace particle = whiteout::flakes::renderer::particle;

namespace {

// Root at the origin, a bone one up the Z axis, a 0x800 bone above it, and a
// fourth bone only a section NO batch draws references.
wm2::Model SourceModel() {
    wm2::Model m;
    m.sequences.emplace_back().duration = 1000;
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f}; // no default initialiser
    m.bones.push_back(root);
    wm2::Bone spine;
    spine.parentBoneId = 0;
    spine.pivot = {0.0f, 0.0f, 1.0f};
    m.bones.push_back(spine);
    wm2::Bone excluded = spine;
    excluded.parentBoneId = 1;
    excluded.pivot = {0.0f, 0.0f, 2.0f};
    excluded.flags = static_cast<u32>(wm2::BoneFlag::NoBodySpawn);
    m.bones.push_back(excluded);
    wm2::Bone undrawn = spine;
    undrawn.pivot = {3.0f, 0.0f, 0.0f};
    m.bones.push_back(undrawn);
    m.boneCombos = {0, 1, 2, 3};

    wm2::SkinProfile skin;
    wm2::SkinSection drawn;
    drawn.boneComboIndex = 0;
    drawn.boneCount = 3;
    wm2::SkinSection unused;
    unused.boneComboIndex = 3;
    unused.boneCount = 1;
    skin.submeshes = {drawn, unused};
    wm2::Batch batch;
    batch.skinSectionIndex = 0;
    skin.batches.push_back(batch);
    m.skinProfiles.push_back(skin);
    return m;
}

Matrix44f Translation(f32 x, f32 y, f32 z) {
    Matrix44f t = Matrix44f::identity();
    t.data[3][0] = x;
    t.data[3][1] = y;
    t.data[3][2] = z;
    return t;
}

// A model that can never be a source: every format but `.m2`.
class NotASource final : public model::IAnimationSource {
public:
    model::FrameState Evaluate(const whiteout::flakes::PoseRequest&) const override {
        return {};
    }
    std::vector<whiteout::flakes::SequenceInfo> GetSequences() const override {
        return {};
    }
};

} // namespace

TEST_CASE("a source's table is its batches' bones less 0x800, at pivot times bone times world",
          "[m2][particle][bone]") {
    const whiteout::flakes::io::M2ModelAdapter adapter(SourceModel());
    const Matrix44f bones[] = {Matrix44f::identity(), Translation(0.0f, 0.0f, 0.5f),
                               Matrix44f::identity(), Matrix44f::identity()};
    std::vector<BoneSpawn> table;
    REQUIRE(adapter.BoneSpawnTable(bones, Translation(10.0f, 0.0f, 0.0f), table));

    // Bone 2 is 0x800 and bone 3 only a batch-less section's: neither is listed.
    REQUIRE(table.size() == 2);
    CHECK_FALSE(table[0].hasParent);
    CHECK(table[0].pos.x == Approx(10.0f));
    CHECK(table[0].axisA.x == Approx(1.0f)); // the root's fixed axes
    CHECK(table[0].axisB.z == Approx(1.0f));

    // The spine: its pivot through its animated matrix, then the world.
    CHECK(table[1].hasParent);
    CHECK(table[1].pos.x == Approx(10.0f));
    CHECK(table[1].pos.z == Approx(1.5f));
    CHECK(table[1].parentPos.z == Approx(0.0f));
    // Rest axes across the bone: A0 = norm(d.z, 0, -d.x), A1 = norm(d x A0).
    CHECK(table[1].axisA.x == Approx(1.0f));
    CHECK(table[1].axisA.z == Approx(0.0f).margin(1e-6f));
    CHECK(table[1].axisB.y == Approx(1.0f));
}

TEST_CASE("a bone emitter's source is its parent, and with 0x100 the nearest M2 above it",
          "[m2][particle][bone]") {
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    auto add = [&](u32 handle, u32 parent, std::shared_ptr<model::IAnimationSource> src) {
        auto a = std::make_unique<model::Actor>();
        a->handle = handle;
        a->parent = parent;
        a->animation.Bind(std::move(src));
        actors[handle] = std::move(a);
    };
    add(1, 0, std::make_shared<whiteout::flakes::io::M2ModelAdapter>(SourceModel()));
    actors[1]->worldScale = 100.0f;
    add(2, 1, std::make_shared<NotASource>());
    add(3, 2, std::make_shared<whiteout::flakes::io::M2ModelAdapter>(SourceModel()));
    add(4, 1, std::make_shared<whiteout::flakes::io::M2ModelAdapter>(SourceModel()));
    const auto find = [&](u32 h) -> const model::Actor* {
        const auto it = actors.find(h);
        return it != actors.end() ? it->second.get() : nullptr;
    };
    std::vector<BoneSpawn> table;

    // Never the model itself: a top-level emitter has no source.
    CHECK(model::ResolveBoneEmitterSource(*actors[1], true, find, table) == nullptr);
    CHECK(table.empty());

    // Under an M2, that M2, with or without the flag.
    CHECK(model::ResolveBoneEmitterSource(*actors[4], false, find, table) == actors[1].get());
    REQUIRE(table.size() == 2);
    // In the source's game units: the renderer's hundredfold scale is divided
    // back out, because the emitter frame applies it again.
    CHECK(table[1].pos.z == Approx(1.0f));

    // Under a model that cannot be one, only 0x100 walks on up.
    CHECK(model::ResolveBoneEmitterSource(*actors[3], false, find, table) == nullptr);
    CHECK(table.empty());
    CHECK(model::ResolveBoneEmitterSource(*actors[3], true, find, table) == actors[1].get());
}

TEST_CASE("the joint variant spawns at the joint; the segment one along the bone",
          "[m2][particle][bone]") {
    std::vector<BoneSpawn> table(1);
    table[0].pos = {0.0f, 0.0f, 4.0f};
    table[0].parentPos = {0.0f, 0.0f, 0.0f};
    table[0].hasParent = true;
    particle::SpawnParams p;
    p.boneTable = table;

    // Joint: speed, bone, radius, angle — and no draw along the bone.
    particle::RndSeed joint(99u), raw(99u);
    particle::SpawnSample s;
    particle::WowBoneShape(false).Sample(s, p, joint);
    for (int i = 0; i < 4; ++i)
        particle::CRandom::next_u32(raw);
    CHECK(joint.state == raw.state);
    CHECK(s.localPos.z == Approx(4.0f));

    // Segment: one more draw, and the spawn slides down the bone.
    particle::RndSeed segment(99u);
    particle::WowBoneShape(true).Sample(s, p, segment);
    particle::CRandom::next_u32(raw);
    CHECK(segment.state == raw.state);
    CHECK(s.localPos.z < 4.0f);
}

TEST_CASE("the disc radius runs from the area length toward the width", "[m2][particle][bone]") {
    std::vector<BoneSpawn> table(1);
    particle::SpawnParams p;
    p.boneTable = table;
    p.width = 0.5f;  // emissionAreaWidth
    p.height = 2.0f; // emissionAreaLength
    particle::RndSeed rnd(7u), raw(7u);
    particle::SpawnSample s;
    particle::WowBoneShape(false).Sample(s, p, rnd);
    particle::CRandom::next_u32(raw); // speed
    particle::CRandom::next_u32(raw); // bone
    const f32 r = particle::CRandom::real_(raw);
    const f32 radius = std::sqrt(s.localPos.x * s.localPos.x + s.localPos.y * s.localPos.y +
                                 s.localPos.z * s.localPos.z);
    CHECK(radius == Approx(2.0f + r * (0.5f - 2.0f)).margin(1e-5f));
}

TEST_CASE("a bone emitter with no source births zeroed particles at its frame",
          "[m2][particle][bone]") {
    auto desc = std::make_shared<particle::EmitterDesc>();
    desc->shape = std::make_shared<particle::WowBoneShape>(false);
    desc->wowBoneGenerator = true;
    desc->lifeSpan = 10.0f;
    desc->lifespanVariation = 5.0f;
    desc->sheet.Set(1, 1);

    particle::Emitter2 em;
    em.SetDesc(desc);
    em.SetBehavior(whiteout::flakes::renderer::core::ParticleBehavior::Wow());
    em.SetSeed(1234u);
    em.SetEmissionRate(50.0f);
    em.SetLifeSpan(10.0f);
    em.Spawn().speed.base = 3.0f;
    em.SetModelToWorld(Translation(7.0f, 8.0f, 9.0f));
    em.SetBoneSource({}, nullptr);
    for (int i = 0; i < 10; ++i) {
        em.SetVisible(true);
        em.Update(0.05f, 1.0f);
    }
    REQUIRE(em.Pool().AliveCount() > 0);
    for (usize i = 0; i < em.Pool().AliveCount(); ++i) {
        const particle::Particle2& pt = em.Pool()[em.Pool().AliveAt(i)];
        CHECK(pt.position.x == Approx(7.0f));
        CHECK(pt.position.y == Approx(8.0f));
        CHECK(pt.position.z == Approx(9.0f));
        CHECK(pt.velocity.x == 0.0f);
        CHECK(pt.velocity.z == 0.0f);
        CHECK(pt.RenderSeed() == 0);
        CHECK(pt.LifespanVariance() == 0.0f);
    }

    // With a source, its world is the frame and its table places the spawn.
    std::vector<BoneSpawn> table(1);
    table[0].pos = {1.0f, 0.0f, 0.0f};
    const Matrix44f sourceWorld = Translation(100.0f, 0.0f, 0.0f);
    particle::Emitter2 sourced;
    sourced.SetDesc(desc);
    sourced.SetBehavior(whiteout::flakes::renderer::core::ParticleBehavior::Wow());
    sourced.SetSeed(1234u);
    sourced.SetEmissionRate(50.0f);
    sourced.SetLifeSpan(10.0f);
    sourced.SetModelToWorld(Translation(7.0f, 8.0f, 9.0f));
    sourced.SetBoneSource(table, &sourceWorld);
    sourced.SetVisible(true);
    sourced.Update(0.05f, 1.0f);
    REQUIRE(sourced.Pool().AliveCount() > 0);
    const particle::Particle2& first = sourced.Pool()[sourced.Pool().AliveAt(0)];
    CHECK(first.position.x == Approx(101.0f));
    CHECK(first.position.y == Approx(0.0f).margin(1e-4f));
}
