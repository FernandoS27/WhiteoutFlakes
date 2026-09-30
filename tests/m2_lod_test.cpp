// World of Warcraft 12.1's skin LOD (LDV1): the entity path's formula, the
// skins it switches between, the bone tiers and particles it culls, and the
// draw that follows it (M2_FLAGS_RE.md §3.18a, §4.5). Device-free.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/render_detail.h"
#include "io/m2/m2_model_adapter.h"
#include "renderer/frame_ticker.h"
#include "renderer/model/model_instance.h"
#include "renderer/profiles/wow/m2_lod.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "shading/shading_model.h"

#include <memory>
#include <unordered_map>

using Catch::Approx;
using whiteout::Matrix44f;
using whiteout::Vector3f;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using whiteout::flakes::u32;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace model = whiteout::flakes::renderer::model;
namespace core = whiteout::flakes::renderer::core;
namespace rd = whiteout::flakes::renderer::render_detail;
namespace wm2 = whiteout::m2;

namespace {

// One triangle section in a skin.
wm2::SkinProfile TriangleSkin() {
    wm2::SkinProfile skin;
    skin.vertices = {0, 1, 2};
    skin.indices = {0, 1, 2};
    wm2::SkinSection sec;
    sec.vertexCount = 3;
    sec.indexCount = 3;
    skin.submeshes.push_back(sec);
    wm2::Batch batch;
    batch.skinSectionIndex = 0;
    skin.batches.push_back(batch);
    return skin;
}

// Two bones, the second tiered 0x10000; a skin, two `_lod0i` skins and LDV1.
wm2::Model LodModel(u32 lodCount = 3, whiteout::u16 ldv1Flags = 0) {
    wm2::Model m;
    wm2::Sequence stand;
    stand.duration = 1000;
    stand.bounding.minimum = {0.0f, 0.0f, 0.0f};
    stand.bounding.maximum = {0.0f, 0.0f, 0.0f};
    m.sequences.push_back(stand);
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f};
    m.bones.push_back(root);
    wm2::Bone finger = root;
    finger.parentBoneId = 0;
    finger.flags = static_cast<u32>(wm2::BoneFlag::Transformed) | 0x10000u;
    finger.translation.interpolationType = wm2::InterpolationType::Linear;
    finger.translation.timestamps = {{0u}};
    finger.translation.values = {{Vector3f{0.0f, 0.0f, 1.0f}}};
    m.bones.push_back(finger);
    m.vertices.resize(3);
    m.skinProfiles.push_back(TriangleSkin());
    m.lodProfiles = {TriangleSkin(), TriangleSkin()};
    wm2::LodProfile ldv1;
    ldv1.flags = ldv1Flags;
    ldv1.numLodLevels = static_cast<whiteout::u16>(lodCount);
    ldv1.particleBoneLod = {0, 0, 1, 2};
    m.lodProfile = ldv1;
    return m;
}

} // namespace

TEST_CASE("the entity path's LOD, by the plain and the size formula", "[m2][wow][lod]") {
    wow::M2LodInputs in;
    in.cameraFactor = 1.0f;
    in.scale = 1.0f;
    // Plain: one level per ten yards past the first ten, capped at 7.
    in.distance = 15.0f;
    CHECK(wow::M2RequestedLod(in) == 0u);
    in.distance = 45.0f;
    CHECK(wow::M2RequestedLod(in) == 3u);
    in.distance = 500.0f;
    CHECK(wow::M2RequestedLod(in) == 7u);

    // Size path, k = D/σ = 5 <= 25, so f = B: m = (1 - (4/35)²)·0.85 + 0.15,
    // B = (d' - 50) / (m·150).
    in.flags = 4;
    in.lodDistance = 5.0f;
    in.radius = 1.0f;
    in.distance = 300.0f; // d' = 299: B = 249 / 148.33 = 1.68
    CHECK(wow::M2RequestedLod(in) == 1u);
    in.distance = 336.0f; // B = 285 / 148.33 = 1.92, where (1 - 4/35) would make it 2.10
    CHECK(wow::M2RequestedLod(in) == 1u);
    in.distance = 500.0f; // B = 449 / 148.33 = 3.03
    CHECK(wow::M2RequestedLod(in) == 3u);

    CHECK(wow::M2CurrentLod(3, 0, 2) == 2u);
    CHECK(wow::M2CurrentLod(0, 1, 2) == 1u);
}

TEST_CASE("only LDV1's own levels are LODs", "[m2][wow][lod]") {
    CHECK(wow::M2LodSkins(LodModel(3), 0).size() == 3);
    // A count the loaded `_lod0i` skins cannot back turns LODs off.
    CHECK(wow::M2LodSkins(LodModel(4), 0).size() == 1);
    wm2::Model plain = LodModel(3);
    plain.lodProfile.reset();
    CHECK(wow::M2LodSkins(plain, 0).size() == 1);
}

TEST_CASE("every LOD skin uploads, its geosets tagged and offset", "[m2][wow][lod]") {
    whiteout::flakes::io::M2ModelAdapter adapter(LodModel(3));
    const auto meshes = adapter.GetMeshes();
    REQUIRE(meshes.size() == 3);
    for (u32 lod = 0; lod < 3; ++lod) {
        CHECK(meshes[lod].lod == lod);
        CHECK(meshes[lod].geosetId == static_cast<i32>(lod) * wow::kM2LodGeosetStride);
    }
    const auto table = wow::BuildM2SurfaceTable(adapter.SourceModel(), 0);
    REQUIRE(table->Count() == 3);
    CHECK(table->Surface(2)->lod == 2);
    CHECK(adapter.GetSkinWeights().size() == 3);
}

TEST_CASE("a bone in the LOD's tier stops animating; its emitter stops at the requested LOD",
          "[m2][wow][lod]") {
    wm2::Model m = LodModel(3);
    wm2::ParticleEmitter emitter;
    emitter.boneId = 1;
    m.particleEmitters.push_back(emitter);
    whiteout::flakes::io::M2ModelAdapter adapter(m);
    whiteout::flakes::ClipRef clip{};
    clip.sequence = 0;
    const whiteout::flakes::ClipRef clips[] = {clip};
    whiteout::flakes::PoseRequest req{};
    req.clips = clips;

    const auto lod0 = adapter.Evaluate(req);
    CHECK(lod0.boneWorldMatrices[1].data[3][2] == Approx(1.0f));
    // Every LOD skin's batches, numbered on from the last.
    REQUIRE(lod0.surfaceStates.size() == 3);
    CHECK(lod0.surfaceStates[2].surface == 2);
    REQUIRE(lod0.particleStates.size() == 1);
    CHECK(lod0.particleStates[0].enabled);

    req.lod = 1;
    req.requestedLod = 1;
    const auto lod1 = adapter.Evaluate(req);
    CHECK(lod1.boneWorldMatrices[1].data[3][2] == 0.0f);
    CHECK_FALSE(lod1.particleStates[0].enabled);
}

TEST_CASE("the ticker picks each model's LOD, and an attachment with flag 1 takes its parent's",
          "[m2][wow][lod]") {
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    auto add = [&](u32 h, u32 parent, model::ActorRole role, const wm2::Model& m) {
        auto a = std::make_unique<model::Actor>();
        a->handle = h;
        a->parent = parent;
        a->role = role;
        a->animation.Bind(std::make_shared<whiteout::flakes::io::M2ModelAdapter>(m));
        actors[h] = std::move(a);
    };
    add(1, 0, model::ActorRole::Unit, LodModel(3));
    add(2, 1, model::ActorRole::Attachment, LodModel(3, /*flags=*/1));
    const auto find = [&](u32 h) -> const model::Actor* {
        const auto it = actors.find(h);
        return it != actors.end() ? it->second.get() : nullptr;
    };

    actors[1]->worldTransform.data[3][1] = 15.0f;
    whiteout::flakes::renderer::UpdateWowLod(*actors[1], {0, 0, 0}, 1.0f, find);
    CHECK(actors[1]->autoLod == 0);

    actors[1]->worldTransform.data[3][1] = 40.0f; // requests 3, draws the last of 3
    whiteout::flakes::renderer::UpdateWowLod(*actors[1], {0, 0, 0}, 1.0f, find);
    CHECK(actors[1]->requestedLod == 3);
    CHECK(actors[1]->autoLod == 2);

    // Right under the camera, but it takes the model it rides.
    whiteout::flakes::renderer::UpdateWowLod(*actors[2], {0, 0, 0}, 1.0f, find);
    CHECK(actors[2]->autoLod == 2);
}

namespace {

class OpaqueM2 final : public whiteout::flakes::renderer::shading::IShadingModel {
public:
    core::ShadingModelId Id() const override {
        return core::ShadingModelId::M2Combiners;
    }
    bool IsAvailable() const override {
        return true;
    }
    bool BeginPass(const core::PassContext&, const rd::CollectedDrawLists&) override {
        return true;
    }
    void Draw(const rd::DrawItem&, const core::PassContext&) override {}
    core::SurfaceClass Classify(const rd::RenderableView&, const model::GPUGeoset&) const override {
        return {.visible = true, .blend = core::BlendClass::Opaque};
    }
    core::VertexNeeds Needs(u32) const override {
        return {};
    }
    i32 SelectLights(whiteout::flakes::renderer::bls::FrameInputs&,
                     const whiteout::flakes::renderer::bls::LightingContext&, const Matrix44f&,
                     const Vector3f&) const override {
        return 0;
    }
    core::EmitMask Emits(u32, core::PassSlot) const override {
        return core::EmitMask::None;
    }
    std::span<const core::SurfaceParamDecl> Params() const override {
        return {};
    }
};

} // namespace

TEST_CASE("the draw takes the actor's own LOD", "[m2][wow][lod]") {
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    auto a = std::make_unique<model::Actor>();
    a->handle = 1;
    a->shadingModel = core::ShadingModelId::M2Combiners;
    for (u32 lod = 0; lod < 3; ++lod) {
        model::GPUGeoset geo;
        geo.lod = lod;
        geo.unskinnedVb = static_cast<whiteout::flakes::gfx::BufferHandle>(1);
        geo.ib = static_cast<whiteout::flakes::gfx::BufferHandle>(2);
        geo.indexCount = 3;
        a->render.gpuGeosets.push_back(std::move(geo));
    }
    a->render.hasLods = true;
    a->autoLod = 2;
    actors[1] = std::move(a);
    const OpaqueM2 shading;
    const auto lists = rd::BuildDrawLists(actors, /*selectedLod=*/0, {0, 0, 0}, shading);
    REQUIRE(lists.lists.opaque.size() == 1);
    CHECK(lists.lists.opaque[0].geoIdx == 2);
}
