// World of Warcraft 12.1's transparent sort (M2_FLAGS_RE.md §3.3): the keys
// BeginDraw composes, the comparator that reads them (sub_1418FB420), the
// additive regroup (sub_1418F2030), and BuildDrawLists handing them over.
// Device-free.

#include <catch2/catch_test_macros.hpp>

#include "core/draw_list.h"
#include "core/render_detail.h"
#include "renderer/model/model_instance.h"
#include "renderer/profiles/wow/m2_sort.h"
#include "renderer/profiles/wow/m2_surface_table.h"
#include "shading/shading_model.h"

#include <algorithm>
#include <cfloat>
#include <memory>
#include <unordered_map>
#include <vector>

using namespace whiteout::flakes;
namespace core = whiteout::flakes::renderer::core;
namespace model = whiteout::flakes::renderer::model;
namespace rd = whiteout::flakes::renderer::render_detail;
namespace wow = whiteout::flakes::renderer::profiles::wow;

namespace {

// The camera at the origin, looking down +Y.
rd::M2SortInputs Inputs(f32 modelDist) {
    rd::M2SortInputs in;
    in.camera.position = {0, 0, 0};
    in.camera.forward = {0, 1, 0};
    in.modelDist = modelDist;
    return in;
}

Matrix44f Translation(f32 x, f32 y, f32 z) {
    Matrix44f m = Matrix44f::identity();
    m.data[3][0] = x;
    m.data[3][1] = y;
    m.data[3][2] = z;
    return m;
}

Matrix44f Scale(f32 s) {
    Matrix44f m = Matrix44f::identity();
    m.data[0][0] = m.data[1][1] = m.data[2][2] = s;
    return m;
}

wow::M2Surface Batch(Vector3f sortCenter, u16 materialFlags = 0, u8 sortPush = 0,
                     f32 sortRadius = 0.0f) {
    wow::M2Surface s;
    s.blend = wow::M2Blend::Alpha;
    s.baseBlend = wow::M2Blend::Alpha;
    s.sortCenter = sortCenter;
    s.materialFlags = materialFlags;
    s.sortPush = sortPush;
    s.sortRadius = sortRadius;
    return s;
}

rd::M2SortKey Keys(const wow::M2Surface& s, const Matrix44f& world, f32 modelDist,
                   bool sortAsOneUnit, const Matrix44f& bone = Matrix44f::identity()) {
    rd::M2SortKey key;
    wow::M2BatchSortKeys(s, 0, bone, world, 1.0f, sortAsOneUnit, Inputs(modelDist), key);
    return key;
}

} // namespace

TEST_CASE("12.1 keys: global 0x10 sorts a batch inside its model's distance",
          "[m2][sort]") {
    // Model A stands 10 away; its NoDepthWrite batch's centre is 2 away. Model
    // B's plain batch sits at 5.
    const auto a = Batch({0, -8, 0}, wow::kM2NoDepthWrite);
    const auto b = Batch({0, 0, 0});
    const rd::M2SortKey bKey = Keys(b, Translation(0, 5, 0), 25.0f, false);
    CHECK(bKey.key1 == 25.0f);
    CHECK(bKey.key2 == 25.0f);

    // Without the flag, a NoDepthWrite batch sorts alone by its own centre:
    // nearer than B, so it draws after B.
    const rd::M2SortKey alone = Keys(a, Translation(0, 10, 0), 100.0f, false);
    CHECK(alone.key1 == 4.0f);
    CHECK(alone.key2 == 4.0f);
    CHECK(rd::M2Before(bKey, 0, alone, 0));

    // With it, the batch sorts at its model's distance: before B.
    const rd::M2SortKey unit = Keys(a, Translation(0, 10, 0), 100.0f, true);
    CHECK(unit.key1 == 100.0f);
    CHECK(unit.key2 == 4.0f);
    CHECK(rd::M2Before(unit, 0, bKey, 0));

    // A depth-writing batch takes the model's distance either way.
    CHECK(Keys(Batch({0, -8, 0}), Translation(0, 10, 0), 100.0f, false).key1 == 100.0f);
}

TEST_CASE("12.1 keys: the sort centre rides the centre bone", "[m2][sort]") {
    const auto s = Batch({0, 1, 0});
    // Bone lifts the centre from 1 to 3 away.
    const rd::M2SortKey key = Keys(s, Matrix44f::identity(), 0.0f, false, Translation(0, 2, 0));
    CHECK(key.key2 == 9.0f);
}

TEST_CASE("12.1 keys: the sortRadius push flips a tie", "[m2][sort]") {
    // Two batches sharing a centre 5 away tie on every key...
    const rd::M2SortKey plain = Keys(Batch({0, 5, 0}, 0, 0, 1.0f), Matrix44f::identity(), 0, false);
    CHECK(plain.key2 == 25.0f);

    // ...until one is pulled toward the camera (1) and the other pushed (2).
    const rd::M2SortKey pulled = Keys(Batch({0, 5, 0}, 0, 1, 1.0f), Matrix44f::identity(), 0, false);
    const rd::M2SortKey pushed = Keys(Batch({0, 5, 0}, 0, 2, 1.0f), Matrix44f::identity(), 0, false);
    CHECK(pulled.key2 == 16.0f);
    CHECK(pushed.key2 == 36.0f);
    CHECK(rd::M2Before(pushed, 0, pulled, 0));
    CHECK_FALSE(rd::M2Before(pulled, 0, pushed, 0));

    // The radius scales with the bone's row, not with the model.
    const Matrix44f bone2 = Scale(2.0f);
    const rd::M2SortKey bonePush =
        Keys(Batch({0, 2.5f, 0}, 0, 2, 1.0f), Matrix44f::identity(), 0, false, bone2);
    CHECK(bonePush.key2 == 49.0f); // 5 + 2·1
    const rd::M2SortKey modelPush =
        Keys(Batch({0, 2.5f, 0}, 0, 2, 1.0f), Scale(2.0f), 0, false);
    CHECK(modelPush.key2 == 36.0f); // 5 + 1
}

TEST_CASE("12.1 keys: a pushed centre behind the camera sorts negative", "[m2][sort]") {
    // The client signs a pushed key by the view z; an unpushed one keeps |c|².
    CHECK(Keys(Batch({0, -5, 0}, 0, 2, 1.0f), Matrix44f::identity(), 0, false).key2 == -36.0f);
    CHECK(Keys(Batch({0, -5, 0}), Matrix44f::identity(), 0, false).key2 == 25.0f);
}

TEST_CASE("12.1 comparator: the transparent order term by term", "[m2][sort]") {
    rd::M2SortKey a, b;
    a.key1 = b.key1 = 10.0f;
    a.key2 = b.key2 = 5.0f;

    // 1. Decals ahead of everything, whatever their distance.
    rd::M2SortKey decal = a;
    decal.kind = rd::M2SortKey::Decal;
    decal.key1 = 1.0f;
    CHECK(rd::M2Before(decal, 0, a, 0));
    CHECK_FALSE(rd::M2Before(a, 0, decal, 0));

    // 2. key1 back to front, ahead of the priority plane.
    rd::M2SortKey far = a;
    far.key1 = 20.0f;
    CHECK(rd::M2Before(far, 5, a, 0));

    // 3. Priority plane ascending, ahead of key2.
    rd::M2SortKey farKey2 = a;
    farKey2.key2 = 50.0f;
    CHECK(rd::M2Before(a, 0, farKey2, 1));

    // 4. key2 back to front.
    CHECK(rd::M2Before(farKey2, 0, a, 0));

    // 5. The depth-only half of a pair first.
    rd::M2SortKey twin = a;
    twin.twin = true;
    CHECK(rd::M2Before(twin, 0, a, 0));

    // 6. Across models, the model's order before its kind.
    rd::M2SortKey particle = a;
    particle.kind = rd::M2SortKey::Particle;
    particle.model = 1;
    b.model = 2;
    CHECK(rd::M2Before(particle, 0, b, 0));

    // 7. Inside one model, kind ascending: batch, ribbon, particle.
    particle.model = b.model;
    rd::M2SortKey ribbon = b;
    ribbon.kind = rd::M2SortKey::Ribbon;
    CHECK(rd::M2Before(b, 0, ribbon, 0));
    CHECK(rd::M2Before(ribbon, 0, particle, 0));

    // 8. Batches: material layer, then the per-kind ties down to the index.
    rd::M2SortKey layer1 = b;
    layer1.layer = 1;
    layer1.index = 0;
    b.index = 9;
    CHECK(rd::M2Before(b, 0, layer1, 0));
    rd::M2SortKey tie = b;
    tie.boneCombo = 1;
    CHECK(rd::M2Before(b, 0, tie, 0));
    tie = b;
    tie.blend = 4;
    CHECK(rd::M2Before(b, 0, tie, 0));
    tie = b;
    tie.matFlags = 0x10;
    CHECK(rd::M2Before(b, 0, tie, 0));
    b.textureCount = tie.textureCount = 1;
    b.texture[0] = 3;
    tie = b;
    tie.texture[0] = 4;
    CHECK(rd::M2Before(b, 0, tie, 0));
    tie = b;
    tie.index = 10;
    CHECK(rd::M2Before(b, 0, tie, 0));
    CHECK_FALSE(rd::M2Before(b, 0, b, 0));
}

TEST_CASE("12.1 regroup: particles lead each additive run", "[m2][sort]") {
    auto entry = [](u32 unit, u8 kind, bool additive, u8 blend = 0) {
        rd::TransparentDraw e;
        e.unit = unit;
        e.m2.kind = kind;
        e.m2.additive = additive;
        e.m2.blend = blend;
        return e;
    };
    using K = rd::M2SortKey;
    std::vector<rd::TransparentDraw> list = {
        entry(0, K::Batch, true),         entry(1, K::Particle, true, 3),
        entry(2, K::Batch, false),        entry(3, K::Ribbon, true),
        entry(4, K::Particle, true, 10),  entry(5, K::Particle, true, 3),
    };
    rd::M2RegroupAdditive(list);
    const std::vector<u32> want = {1, 0, 2, 5, 4, 3};
    REQUIRE(list.size() == want.size());
    for (usize i = 0; i < want.size(); ++i)
        CHECK(list[i].unit == want[i]);
}

namespace {

// Two transparent surfaces on one geoset: 0 keeps a depth twin, 1 does not.
class StubM2Model final : public renderer::shading::IShadingModel {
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
        return {};
    }
    core::SurfaceClass ClassifySurface(const rd::RenderableView&, const model::GPUGeoset&,
                                       u32 surface) const override {
        return {.visible = true,
                .blend = core::BlendClass::Transparent,
                .needsDepthFill = surface == 0,
                .needsDepthTwin = surface == 0};
    }
    void M2SortKeys(const rd::RenderableView&, const model::GPUGeoset&, u32 surface,
                    const rd::M2SortInputs& in, rd::M2SortKey& key) const override {
        key.key1 = in.modelDist;
        key.key2 = 7.0f + static_cast<f32>(surface);
        key.index = surface;
    }
    core::VertexNeeds Needs(u32) const override {
        return {};
    }
    i32 SelectLights(renderer::bls::FrameInputs&, const renderer::bls::LightingContext&,
                     const Matrix44f&, const Vector3f&) const override {
        return 0;
    }
    core::EmitMask Emits(u32, core::PassSlot) const override {
        return core::EmitMask::None;
    }
    std::span<const core::SurfaceParamDecl> Params() const override {
        return {};
    }
};

std::unique_ptr<model::Actor> TwoSurfaceActor(u32 handle, const Vector3f& at) {
    auto actor = std::make_unique<model::Actor>();
    actor->handle = handle;
    actor->shadingModel = core::ShadingModelId::M2Combiners;
    actor->worldTransform = Translation(at.x, at.y, at.z);
    model::GPUGeoset geo;
    geo.lod = 0;
    geo.unskinnedVb = static_cast<gfx::BufferHandle>(1);
    geo.ib = static_cast<gfx::BufferHandle>(2);
    geo.indexCount = 3;
    geo.surfaceBegin = 0;
    geo.surfaceCount = 2;
    actor->render.gpuGeosets.push_back(std::move(geo));
    for (u32 s = 0; s < 2; ++s) {
        core::SurfaceKey key;
        key.model = core::ShadingModelId::M2Combiners;
        key.surface = s;
        key.priorityPlane = 3;
        actor->render.surfaces.push_back(key);
    }
    return actor;
}

} // namespace

TEST_CASE("12.1 lists: a depth twin pair shares FLT_MAX and its plane, twin first",
          "[m2][sort]") {
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    actors[1] = TwoSurfaceActor(1, {0, 10, 0});
    const StubM2Model stub;
    rd::M2SortCamera camera;
    camera.forward = {0, 1, 0};

    const auto lists = rd::BuildDrawLists(actors, 0, camera.position, stub, false, nullptr, &camera);
    const auto& t = lists.lists.transparent;
    REQUIRE(t.size() == 3);
    // The pair's key2 is FLT_MAX, so it leads the model's group, twin first.
    CHECK(t[0].m2.twin);
    CHECK(t[0].key.surface == 0);
    CHECK(t[1].key.surface == 0);
    CHECK_FALSE(t[1].m2.twin);
    CHECK(t[2].key.surface == 1);
    CHECK(t[0].m2.key2 == FLT_MAX);
    CHECK(t[1].m2.key2 == FLT_MAX);
    CHECK(t[2].m2.key2 == 8.0f);
    for (const rd::DrawItem& item : t) {
        CHECK(item.m2.key1 == 100.0f);
        CHECK(item.m2.model == 1u);
        CHECK(item.priorityPlane == 3);
    }

    // Without the M2 rule nothing is keyed.
    const auto wc3 = rd::BuildDrawLists(actors, 0, camera.position, stub, false, nullptr, nullptr);
    for (const rd::DrawItem& item : wc3.lists.transparent)
        CHECK(item.m2.key2 == 0.0f);
}

TEST_CASE("12.1 lists: an attachment sorts at the distance of the model it rides",
          "[m2][sort]") {
    std::unordered_map<u32, std::unique_ptr<model::Actor>> actors;
    actors[1] = TwoSurfaceActor(1, {0, 10, 0});
    actors[2] = TwoSurfaceActor(2, {0, 1, 0});
    actors[2]->parent = 1;
    actors[2]->role = model::ActorRole::Attachment;
    rd::M2SortCamera camera;
    camera.forward = {0, 1, 0};
    CHECK(rd::M2ModelDistance(*actors[2], actors, camera) == 100.0f);
    actors[2]->role = model::ActorRole::Unit;
    CHECK(rd::M2ModelDistance(*actors[2], actors, camera) == 1.0f);
}

TEST_CASE("a model's PopcornFX effects draw in their DrawOrder, other draws as before", "[corn][sort]") {
    // All of a model's effects sit at its depth, so the order the game sorts
    // its draw calls by first decides, and then the node.
    const auto draw = [](f32 sqDist, rd::TransparentKind kind, u32 unit, i32 order) {
        rd::TransparentDraw d{sqDist, 0, kind, unit};
        d.cornOrder = order;
        return d;
    };
    std::vector<rd::TransparentDraw> draws = {
        draw(4.0f, rd::TransparentKind::Corn, 0, 1),  draw(4.0f, rd::TransparentKind::Corn, 1, 0),
        draw(4.0f, rd::TransparentKind::Corn, 2, 2),  draw(4.0f, rd::TransparentKind::Corn, 3, 1),
        draw(9.0f, rd::TransparentKind::Corn, 4, 5),  draw(4.0f, rd::TransparentKind::Geoset, 7, 0),
    };
    std::sort(draws.begin(), draws.end(), rd::TransparentDrawOrder);
    std::vector<u32> units;
    for (const rd::TransparentDraw& d : draws)
        units.push_back(d.unit);
    CHECK(units == std::vector<u32>{4, 7, 1, 0, 3, 2});
}
