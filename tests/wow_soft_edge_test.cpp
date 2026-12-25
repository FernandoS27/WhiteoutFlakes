// ============================================================================
// World of Warcraft 12.1's depth copy and what fades against it
// (M2_FLAGS_RE.md §3.9–§3.9b, §5.2): the copy's depth, the fades' curves, the
// per-particle `p.w`, which emitters take the soft program, and which are
// exempt.
//
// Pure: no device, no corpus. The shaders' own arithmetic is gated by the M2
// goldens; these pin the values the shaders are handed.
// ============================================================================

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "io/m2/m2_model_adapter.h"
#include "renderer/camera.h"
#include "renderer/depth_copy/depth_copy_service.h"
#include "renderer/particle/output/multitex_particle_service.h"
#include "renderer/particle/particle_adapters.h"
#include "renderer/particle/particle_service.h"
#include "renderer/profiles/wow/wow_soft_fade.h"

#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

using Catch::Approx;
using whiteout::flakes::f32;
using whiteout::flakes::i32;
using whiteout::flakes::Matrix44f;
using whiteout::flakes::u32;
using whiteout::flakes::usize;
using whiteout::flakes::Vector2f;
using whiteout::flakes::Vector3f;
using whiteout::flakes::Vector4f;
using whiteout::flakes::renderer::Camera;
using whiteout::flakes::renderer::Vertex;
using whiteout::flakes::renderer::core::ParticleBehavior;

namespace wfr = whiteout::flakes::renderer;
namespace wow = whiteout::flakes::renderer::profiles::wow;
namespace wm2 = whiteout::m2;
namespace io = whiteout::flakes::io;
using namespace whiteout::flakes::renderer::particle;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

// Row vector times matrix, the renderer's convention.
Vector4f Mul(const Vector4f& v, const Matrix44f& m) {
    const f32 in[4] = {v.x, v.y, v.z, v.w};
    f32 out[4] = {};
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            out[c] += in[r] * m.data[r][c];
    return {out[0], out[1], out[2], out[3]};
}

Camera Orbit() {
    Camera cam;
    cam.SetOrbitalMode();
    cam.SetTarget(10.0f, -20.0f, 30.0f);
    cam.SetPitch(0.6f);
    cam.SetYaw(0.8f);
    cam.SetDistance(500.0f);
    return cam;
}

Vector3f Forward(const Camera& cam) {
    const Vector3f s = cam.GetSource();
    const Vector3f t = cam.GetTarget();
    Vector3f f{t.x - s.x, t.y - s.y, t.z - s.z};
    const f32 len = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
    return {f.x / len, f.y / len, f.z / len};
}

f32 AlongForward(const Camera& cam, const Vector3f& p) {
    const Vector3f s = cam.GetSource();
    const Vector3f f = Forward(cam);
    return (p.x - s.x) * f.x + (p.y - s.y) * f.y + (p.z - s.z) * f.z;
}

std::shared_ptr<EmitterDesc> SpriteDesc(Vector2f size) {
    auto d = std::make_shared<EmitterDesc>();
    d->shape = std::make_shared<WowPlaneShape>();
    d->lifeSpan = 10.0f;
    d->sheet.Set(1, 1);
    d->curves.color.AddKey(0.0f, Vector3f{1.0f, 1.0f, 1.0f});
    d->curves.alpha.AddKey(0.0f, 1.0f);
    d->curves.size.AddKey(0.0f, size);
    return d;
}

void Arm(Emitter2& e, u32 seed) {
    e.SetBehavior(ParticleBehavior::Wow());
    e.SetSeed(seed);
    e.SetEmissionRate(60.0f);
    e.SetLifeSpan(e.Desc().lifeSpan);
    e.Spawn().speed.base = 0.0f;
    e.Spawn().speed.variance = 0.0f;
    e.SetModelToWorld(Matrix44f::identity());
    e.SetWorldPosition({0, 0, 0});
}

// The soft scale each vertex of a one-particle emitter carries.
std::vector<f32> SoftScales(std::shared_ptr<EmitterDesc> d, f32 unit) {
    Emitter2 e;
    e.SetDesc(std::move(d));
    Arm(e, 0x50F70001u);
    e.SetUnitScale(unit);
    e.SetVisible(true);
    e.Update(kDt, 1.0f);
    REQUIRE(e.Pool().AliveCount() == 1);

    const Matrix44f view = Matrix44f::identity();
    std::vector<Vertex> verts;
    std::vector<Vector4f> extra;
    std::vector<f32> soft;
    BuildGeometryInput in{};
    in.worldToView = &view;
    in.extraUV = &extra;
    in.softScale = &soft;
    BuildEmitterGeometry(e, in, verts);
    REQUIRE_FALSE(soft.empty());
    REQUIRE(soft.size() == verts.size());
    return soft;
}

void AddArmed(ParticleService& svc, i32 id, std::shared_ptr<EmitterDesc> desc) {
    auto e = std::make_unique<Emitter2>();
    e->SetDesc(std::move(desc));
    Arm(*e, 0x50F70100u + static_cast<u32>(id));
    svc.AddEmitter(7, id, std::move(e));
}

wm2::Model OneEmitterModel() {
    wm2::Model m;
    wm2::Sequence seq;
    seq.duration = 1000;
    m.sequences.push_back(seq);
    wm2::Bone root;
    root.parentBoneId = -1;
    root.pivot = {0.0f, 0.0f, 0.0f}; // no default initializer
    m.bones.push_back(root);
    m.particleEmitters.emplace_back();
    return m;
}

} // namespace

TEST_CASE("the depth copy measures along the camera's forward axis", "[wow][soft][depthcopy]") {
    const bool ortho = GENERATE(false, true);
    INFO("orthographic " << ortho);
    Camera cam = Orbit();
    cam.SetOrthographic(ortho);
    const f32 aspect = 16.0f / 9.0f;
    const Matrix44f view = cam.GetViewMatrix();
    const Matrix44f proj = cam.ProjectionRH(aspect);
    const Vector3f f = Forward(cam);

    const Vector4f axis = wfr::DepthCopyViewAxis(view, proj, cam.GetSource());
    CHECK(axis.x == Approx(f.x).margin(1e-5f));
    CHECK(axis.y == Approx(f.y).margin(1e-5f));
    CHECK(axis.z == Approx(f.z).margin(1e-5f));

    // A left-handed camera looks the same way: the projection's sign says which
    // view axis is ahead.
    const auto lh = cam.Compute(aspect);
    const Vector4f axisLH = wfr::DepthCopyViewAxis(lh.viewLH, lh.projLH, cam.GetSource());
    CHECK(axisLH.x == Approx(f.x).margin(1e-5f));
    CHECK(axisLH.y == Approx(f.y).margin(1e-5f));
    CHECK(axisLH.z == Approx(f.z).margin(1e-5f));

    // A point's depth by the axis, and by linearising its device depth, is its
    // distance ahead of the camera.
    const auto c = wfr::MakeDepthCopyConstants(view, proj, cam.GetSource(), false, 0.0f, 1920, 1080);
    for (const Vector3f p : {Vector3f{10.0f, -20.0f, 30.0f}, Vector3f{60.0f, 5.0f, -12.0f},
                             Vector3f{-40.0f, 80.0f, 100.0f}}) {
        const f32 expected = AlongForward(cam, p);
        CHECK(p.x * axis.x + p.y * axis.y + p.z * axis.z + axis.w == Approx(expected).epsilon(1e-5));
        const Vector4f clip = Mul({p.x, p.y, p.z, 1.0f}, view * proj);
        CHECK(wfr::LinearDepthFromDevice(c, clip.z / clip.w) == Approx(expected).epsilon(1e-3));
    }
}

TEST_CASE("the depth copy's ground is where the grid is, seen from above", "[wow][soft][depthcopy]") {
    // depth_copy.slang's ground, off the constants alone: the pixel's ray from
    // the near plane to the far one, cut at the ground's height.
    const Camera cam = Orbit();
    const Matrix44f view = cam.GetViewMatrix();
    const Matrix44f proj = cam.ProjectionRH(16.0f / 9.0f);
    const f32 groundZ = -5.0f;
    const auto c = wfr::MakeDepthCopyConstants(view, proj, cam.GetSource(), true, groundZ, 1920, 1080);
    CHECK(c.cameraPos[3] == 1.0f);
    CHECK(c.cameraForward[3] == groundZ);

    const Matrix44f inv = c.invViewProj.transpose();
    const Vector3f g{35.0f, -10.0f, groundZ};
    const Vector4f clip = Mul({g.x, g.y, g.z, 1.0f}, view * proj);
    const f32 nx = clip.x / clip.w;
    const f32 ny = clip.y / clip.w;
    const Vector4f n = Mul({nx, ny, 0.0f, 1.0f}, inv);
    const Vector4f fa = Mul({nx, ny, 1.0f, 1.0f}, inv);
    const Vector3f o{n.x / n.w, n.y / n.w, n.z / n.w};
    const Vector3f dir{fa.x / fa.w - o.x, fa.y / fa.w - o.y, fa.z / fa.w - o.z};
    REQUIRE(dir.z < 0.0f);
    REQUIRE(c.cameraPos[2] > groundZ);
    const f32 t = (groundZ - o.z) / dir.z;
    const Vector3f hit{o.x + dir.x * t, o.y + dir.y * t, o.z + dir.z * t};
    // Float unprojection across the whole near-far range: hundredths of a unit.
    CHECK(hit.x == Approx(g.x).margin(0.1f));
    CHECK(hit.y == Approx(g.y).margin(0.1f));
    const f32 depth = (hit.x - c.cameraPos[0]) * c.cameraForward[0] +
                      (hit.y - c.cameraPos[1]) * c.cameraForward[1] +
                      (hit.z - c.cameraPos[2]) * c.cameraForward[2];
    CHECK(depth == Approx(AlongForward(cam, g)).epsilon(1e-4));

    // No grid, no ground.
    CHECK(wfr::MakeDepthCopyConstants(view, proj, cam.GetSource(), false, groundZ, 1920, 1080)
              .cameraPos[3] == 0.0f);
}

TEST_CASE("the soft particle fade and its view weight are 12.1's", "[wow][soft]") {
    // 0 at 45° below the horizon or less, 1 from 75°.
    CHECK(wow::WowSoftViewWeight(0.0f) == 0.0f);
    CHECK(wow::WowSoftViewWeight(-0.70710677f) == 0.0f);
    CHECK(wow::WowSoftViewWeight(-std::sin(1.0471976f)) == Approx(0.61400f).margin(1e-4f));
    CHECK(wow::WowSoftViewWeight(-std::sin(1.3089969f)) == Approx(1.0f).margin(1e-5f));
    CHECK(wow::WowSoftViewWeight(-1.0f) == 1.0f);

    // f^1.2 at weight 0, f^0.7 at weight 1, and the ends fixed either way.
    CHECK(wow::WowSoftParticleFade(0.5f, 0.0f) == Approx(0.435275f).margin(1e-5f));
    CHECK(wow::WowSoftParticleFade(0.5f, 1.0f) == Approx(0.615572f).margin(1e-5f));
    CHECK(wow::WowSoftParticleFade(0.5f, 0.5f) == Approx(0.525424f).margin(1e-5f));
    CHECK(wow::WowSoftParticleFade(1.0f, 0.3f) == Approx(1.0f));
    CHECK(wow::WowSoftParticleFade(0.0f, 0.3f) == 0.0f);
}

TEST_CASE("a WoW particle fades toward the camera and the far clip", "[wow][particle]") {
    // `particle_mod`'s cb0[6] = (_, 1/farClip, 1, _): saturate(5 - 5z/far) times
    // saturate(z/16.5)^0.6, z the view depth in yards. Whole from 16.5 yards to 800.
    const f32 inv = 1.0f / wow::kWowParticleFarClip;
    CHECK(wow::WowParticleCameraFade(16.5f, inv) == Approx(1.0f).margin(1e-5f));
    CHECK(wow::WowParticleCameraFade(400.0f, inv) == Approx(1.0f).margin(1e-5f));
    CHECK(wow::WowParticleCameraFade(3.5f, inv) == Approx(0.394412f).margin(1e-5f));
    CHECK(wow::WowParticleCameraFade(0.0f, inv) == 0.0f);
    CHECK(wow::WowParticleCameraFade(900.0f, inv) == Approx(0.5f).margin(1e-5f));
    CHECK(wow::WowParticleCameraFade(1200.0f, inv) == 0.0f);
    // Emitter flag 0x8000 leaves cb0[6].y at 0: no fade.
    CHECK(wow::WowParticleCameraFade(1.0f, 0.0f) == 1.0f);
}

TEST_CASE("material 0x1000's fade takes the DBOC curve, NaN and all", "[wow][soft]") {
    // The default entry, (2/3, 1.5): 0.75 yards in front of the scene is half way.
    CHECK(wow::WowSoftEdgeFade(10.75f, 10.0f, 2.0f / 3.0f, 1.5f) == Approx(0.353553f).margin(1e-5f));
    CHECK(wow::WowSoftEdgeFade(12.0f, 10.0f, 2.0f / 3.0f, 1.5f) == Approx(1.0f));
    CHECK(wow::WowSoftEdgeFade(9.0f, 10.0f, 2.0f / 3.0f, 1.5f) == 0.0f);
    // `creature/berserkerboss`'s (0, 0), and exponent 0 wherever f is 0: 0 · log2 0.
    CHECK(std::isnan(wow::WowSoftEdgeFade(12.0f, 10.0f, 0.0f, 0.0f)));
    CHECK(std::isnan(wow::WowSoftEdgeFade(9.0f, 10.0f, 1.0f, 0.0f)));
    CHECK(wow::WowSoftEdgeFade(10.5f, 10.0f, 1.0f, 0.0f) == 1.0f);
}

TEST_CASE("p.w is one over the clamped half-size, in renderer units", "[wow][soft][particle]") {
    const f32 unit = 100.0f;
    auto soft = [&](Vector2f size, bool flag) {
        auto d = SpriteDesc(size);
        d->softEdge = flag;
        return SoftScales(d, unit);
    };
    auto all = [](const std::vector<f32>& v, f32 x) {
        for (const f32 s : v)
            if (s != Approx(x).epsilon(1e-5))
                return false;
        return true;
    };

    // The geometric mean of the half extents, in yards.
    CHECK(all(soft({0.5f, 2.0f}, true), 1.0f / (1.0f * unit)));
    CHECK(all(soft({0.25f, 1.0f}, true), 1.0f / (0.5f * unit)));
    // Clamped to [0.01, 2.5] yards.
    CHECK(all(soft({4.0f, 9.0f}, true), 1.0f / (2.5f * unit)));
    CHECK(all(soft({0.001f, 0.004f}, true), 1.0f / (0.01f * unit)));
    // A NaN size takes the floor.
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    CHECK(all(soft({nan, 1.0f}, true), 1.0f / (0.01f * unit)));
    // Without the model flag p.w is 1, whatever the size.
    CHECK(all(soft({4.0f, 9.0f}, false), 1.0f / unit));
}

TEST_CASE("every WoW single-texture emitter takes 12.1's program, soft or not",
          "[wow][soft][particle]") {
    ParticleService svc;
    auto other = SpriteDesc({1.0f, 1.0f});
    auto plain = SpriteDesc({1.0f, 1.0f});
    plain->material.m2Program = true;
    auto soft = SpriteDesc({1.0f, 1.0f});
    soft->material.m2Program = true;
    soft->softEdge = true;
    soft->material.softEdge = true;
    auto multi = SpriteDesc({1.0f, 1.0f});
    multi->material.m2Program = true;
    multi->multiTexture = true;
    multi->material.multiTexture = true;
    AddArmed(svc, 0, other);
    AddArmed(svc, 1, plain);
    AddArmed(svc, 2, soft);
    AddArmed(svc, 3, multi);
    svc.Simulate(kDt);
    for (i32 id : {0, 1, 2, 3}) {
        Emitter2* e = svc.GetEmitter(7, ParticleOutput::Billboard, id)->AsEmitter2();
        REQUIRE(e != nullptr);
        e->SetVisible(true);
        e->Update(kDt, 1.0f);
    }
    const Matrix44f view = Matrix44f::identity();

    auto drawOf = [](const std::vector<EmitterDrawList>& draws, i32 id) {
        for (const auto& dl : draws)
            if (dl.emitterId == id)
                return dl;
        FAIL("no draw for emitter " << id);
        return EmitterDrawList{};
    };

    SECTION("with the stream, both join it as one layer") {
        std::vector<Vertex> verts;
        std::vector<EmitterDrawList> draws;
        MultiTexGeometry multiGeo;
        svc.BuildGeometry(view, {verts, draws, nullptr, &multiGeo});
        REQUIRE(draws.size() == 4);
        for (i32 id : {1, 2}) {
            const EmitterDrawList d = drawOf(draws, id);
            CHECK(d.material.singleLayer);
            CHECK(d.material.Shading() == ParticleShading::MultiTexture);
        }
        const EmitterDrawList m = drawOf(draws, 3);
        CHECK_FALSE(m.material.singleLayer);
        CHECK(m.material.Shading() == ParticleShading::MultiTexture);
        // Another dialect's emitter keeps its own program.
        CHECK(drawOf(draws, 0).material.Shading() == ParticleShading::Bls);
        CHECK(verts.size() == static_cast<usize>(drawOf(draws, 0).vertexCount));
        CHECK(multiGeo.vertices.size() == static_cast<usize>(drawOf(draws, 1).vertexCount +
                                                             drawOf(draws, 2).vertexCount +
                                                             m.vertexCount));
        CHECK(multiGeo.softScale.size() == multiGeo.vertices.size());
        CHECK(multiGeo.extraUV.size() == multiGeo.vertices.size());
    }

    SECTION("without the stream they draw through the shared one") {
        std::vector<Vertex> verts;
        std::vector<EmitterDrawList> draws;
        svc.BuildGeometry(view, {verts, draws});
        for (i32 id : {1, 2}) {
            CHECK_FALSE(drawOf(draws, id).material.singleLayer);
            CHECK(drawOf(draws, id).material.Shading() == ParticleShading::Bls);
        }
    }
}

TEST_CASE("model flag 0x1000 makes emitters soft, except XYQuad and ProjectParticle together",
          "[wow][soft][particle]") {
    auto configs = [](bool global, u32 particleFlags) {
        wm2::Model m = OneEmitterModel();
        if (global)
            m.globalFlags.value = wm2::GlobalFlag::SoftParticles;
        m.particleEmitters[0].flags = static_cast<wm2::ParticleFlag>(particleFlags);
        io::M2ModelAdapter adapter(std::move(m));
        auto cfgs = adapter.GetM2ParticleConfigs();
        REQUIRE(cfgs.size() == 1);
        return cfgs[0];
    };
    const u32 xy = static_cast<u32>(wm2::ParticleFlag::XYQuad);
    const u32 project = static_cast<u32>(wm2::ParticleFlag::ProjectParticle);

    for (const u32 flags : {0u, xy, project}) {
        INFO("particle flags " << flags);
        const auto cfg = configs(true, flags);
        CHECK(cfg.softEdge);
        CHECK_FALSE(cfg.softExempt);
        const auto desc = DescFromM2Config(cfg, false);
        CHECK(desc->softEdge);
        CHECK(desc->material.softEdge);
        CHECK(desc->material.m2Program);
    }

    // The exempt pair keeps its p.w and loses the soft program.
    const auto exempt = configs(true, xy | project);
    CHECK(exempt.softEdge);
    CHECK(exempt.softExempt);
    const auto exemptDesc = DescFromM2Config(exempt, false);
    CHECK(exemptDesc->softEdge);
    CHECK_FALSE(exemptDesc->material.softEdge);

    const auto off = configs(false, 0u);
    CHECK_FALSE(off.softEdge);
    CHECK_FALSE(DescFromM2Config(off, false)->material.softEdge);
    // Soft or not, it is 12.1's program that shades it.
    CHECK(DescFromM2Config(off, false)->material.m2Program);
}

TEST_CASE("a WoW sprite is lit and fogged by its flags and blend", "[wow][particle][light]") {
    namespace particle = whiteout::flakes::renderer::particle;
    using particle::FilterMode;
    particle::ParticleMaterialDesc m;
    m.m2Program = true;
    m.filterMode = FilterMode::Blend;
    CHECK(particle::WowParticleLit(m));
    CHECK(particle::WowParticleFogMode(m) == 1.0f);
    // Flag 0x1 (and multi-texture, refraction) turn the light off; Mod and Mod2x
    // are never lit, and fog toward white and 0.5 grey.
    m.unshaded = true;
    CHECK_FALSE(particle::WowParticleLit(m));
    m.unshaded = false;
    m.filterMode = FilterMode::Modulate;
    CHECK_FALSE(particle::WowParticleLit(m));
    CHECK(particle::WowParticleFogMode(m) == 3.0f);
    m.filterMode = FilterMode::Modulate2X;
    CHECK(particle::WowParticleFogMode(m) == 4.0f);
    // The additive blends, blend 7 among them, fog toward black.
    m.filterMode = FilterMode::PremulBlend;
    CHECK(particle::WowParticleLit(m));
    CHECK(particle::WowParticleFogMode(m) == 2.0f);
    m.filterMode = FilterMode::AddNoAlpha;
    CHECK(particle::WowParticleFogMode(m) == 2.0f);
    // Flag 0x8 leaves it unfogged, and no other game's sprite takes either.
    m.unfogged = true;
    CHECK(particle::WowParticleFogMode(m) == 0.0f);
    m.unfogged = false;
    m.m2Program = false;
    CHECK_FALSE(particle::WowParticleLit(m));
    CHECK(particle::WowParticleFogMode(m) == 0.0f);
}
