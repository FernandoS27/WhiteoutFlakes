// ============================================================================
// Diablo IV particles (D4_SUPPORT_PLAN.md P6.8).
//
// Without the game: the path runtime's rules as read from 3.3.0 (the time
// rule's three cases, the node scan, distributions 9 and 10, the easings'
// ends, the colour's 8.8 lerp), and a model piece without a `.phy` thrown up,
// turning as it flies, and at rest on the ground.
//
// `[install]`: a desc for every `.prt` the install ships, 200 billboards with
// their material's flipbooks and vector fields run for 5 s with no NaN and no
// runaway count (the particle program's vertex built from each, some drawing
// with it), a burst, a vector field moving its particles, 100 mesh systems
// birthing, placing and ending their models, and
// `fire_Torch_flames` opened alone as the viewer opens it, its flame's
// flipbook playing. Without an install it skips, and skipped is not passed.
// ============================================================================

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_model_adapter.h"
#include "io/d4/d4_particle_adapter.h"
#include "io/file_content_provider.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/particle/d4/d4_material_anim.h"
#include "renderer/particle/output/particle_draw.h"
#include "renderer/particle/output/particle_geometry.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "whiteout/flakes/content_ref.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/actor.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/particle.h>
#include <whiteout/sno/d4/shader.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ContentRef;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
using ::whiteout::flakes::io::D4AssetCache;
using ::whiteout::flakes::io::D4ModelAdapter;
using ::whiteout::flakes::io::FileContentProvider;
namespace pd4 = ::whiteout::flakes::renderer::particle::d4;
using Catch::Matchers::WithinAbs;

namespace {

pd4::Path Ramp(f32 a, f32 b, f32 loopStart = 0.0f, f32 loopEnd = 1.0f) {
    pd4::Path p;
    p.nodes = {{{a, 0, 0, 0}, {a, 0, 0, 0}, 0.0f}, {{b, 0, 0, 0}, {b, 0, 0, 0}, 1.0f}};
    p.loopStart = loopStart;
    p.loopEnd = loopEnd;
    return p;
}

bool Finite(const Vector3f& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

TEST_CASE("D4 path time rule", "[d4][particle]") {
    pd4::EvalCtx c;
    c.period = 2.0f;
    c.time = 3.0f;
    // Looped over the whole range: the fraction.
    CHECK_THAT(pd4::NormalisedTime(Ramp(0, 1), c), WithinAbs(0.5, 1e-6));
    // Unlooped: past 1, the node scan holds the last segment's end.
    c.looped = false;
    CHECK_THAT(pd4::NormalisedTime(Ramp(0, 1), c), WithinAbs(1.5, 1e-6));
    CHECK_THAT(pd4::EvalFloat(Ramp(0, 10), 0.0f, c), WithinAbs(10.0, 1e-5));
    // A loop window [0.25, 0.75] of 2 s: 3 s wraps into it.
    c.looped = true;
    CHECK_THAT(pd4::NormalisedTime(Ramp(0, 1, 0.25f, 0.75f), c), WithinAbs(0.5, 1e-6));
    // A zero period reads 0.
    c.period = 0.0f;
    CHECK(pd4::NormalisedTime(Ramp(0, 1), c) == 0.0f);
}

TEST_CASE("D4 path node scan and random lane", "[d4][particle]") {
    pd4::Path p;
    p.nodes = {{{0, 0, 0, 0}, {10, 0, 0, 0}, 0.0f}, {{20, 0, 0, 0}, {40, 0, 0, 0}, 0.5f},
               {{0, 0, 0, 0}, {0, 0, 0, 0}, 1.0f}};
    pd4::EvalCtx c;
    c.looped = false;
    c.period = 1.0f;
    c.time = 0.5f; // three nodes: the second segment from t = 0.5
    CHECK_THAT(pd4::EvalFloat(p, 0.5f, c), WithinAbs(30.0, 1e-5));
    c.time = 0.25f;
    CHECK_THAT(pd4::EvalFloat(p, 0.0f, c), WithinAbs(10.0, 1e-5));
    // Flag 8: node 0's lerp, the time ignored.
    p.flags = 8;
    CHECK_THAT(pd4::EvalFloat(p, 0.5f, c), WithinAbs(5.0, 1e-5));
}

TEST_CASE("D4 distributions 9 and 10", "[d4][particle]") {
    pd4::MwcRng a = pd4::MwcRng::Seed(1234u);
    pd4::MwcRng b = a;
    const f32 u = b.NextUnit();
    const f32 u2 = b.NextUnit();
    const f32 r9 = pd4::DrawDistributed(a, 9);
    CHECK(r9 == (u2 >= 0.5f ? 0.8f : u * 0.8f));
    pd4::MwcRng c = pd4::MwcRng::Seed(99u);
    pd4::MwcRng d = c;
    const f32 r10 = pd4::DrawDistributed(c, 10);
    CHECK(r10 == (d.NextUnit() < 0.5f ? 0.0f : 1.0f));
}

TEST_CASE("D4 easings start at 0 and end at 1", "[d4][particle]") {
    for (i32 e = 1; e <= 36; ++e) {
        if (e == 32 || e == 31)
            continue; // the steps: 0 at 0 for 32 only, 1 at 1 for 31 only
        INFO("easing " << e);
        CHECK_THAT(pd4::Ease(e, 0.0f), WithinAbs(0.0, 1e-4));
        if (e != 8)
            CHECK_THAT(pd4::Ease(e, 1.0f), WithinAbs(1.0, 1e-4));
    }
    CHECK(pd4::Ease(31, 1.0f) == 1.0f);
    CHECK(pd4::Ease(32, 0.0f) == 0.0f);
    CHECK(pd4::Ease(33, 0.5f) == 0.0f);
}

TEST_CASE("D4 colour lerps bytes in 8.8", "[d4][particle]") {
    pd4::Path p;
    p.nodes = {{{0, 100, 255, 255}, {255, 0, 255, 255}, 0.0f}};
    pd4::EvalCtx c;
    const auto rgba = pd4::EvalColor(p, 0.5f, c);
    CHECK(rgba[0] == 127); // 0 + (128 * 255) >> 8
    CHECK(rgba[1] == 50);  // 100 + ((128 * -100) & 0xFFFF) >> 8
    CHECK(rgba[2] == 255);
}

// The box the pixel stage projects through and the rows the box is drawn by are
// built apart (`sub_140FEDB10`), so each is the other's check.
TEST_CASE("A D4 decal's box holds what it is projected through", "[d4][particle]") {
    namespace out = ::whiteout::flakes::renderer::particle;
    pd4::DecalRecord d;
    d.pos = {3.0f, -2.0f, 0.5f};
    d.frame = {0.18257418f, 0.36514837f, 0.54772256f, 0.73029674f};
    d.roll = 0.7f;
    d.scale = 2.0f;
    d.axes = {1.5f, 0.75f};
    d.aspect = 1.25f;
    d.depth = 4.0f;
    // @p corner of the drawn box (down, across, out), then in the box's own space.
    const auto projected = [](const out::D4GameDecal& r, const Vector3f& corner) {
        const auto world = [&](const Vector4f& row) {
            return row.x * corner.x + row.y * corner.y + row.z * corner.z + row.w;
        };
        const Vector3f p{world(r.world[0]), world(r.world[1]), world(r.world[2])};
        const auto& m = r.boxFromWorld.data;
        const auto at = [&](i32 k) { return p.x * m[0][k] + p.y * m[1][k] + p.z * m[2][k] + m[3][k]; };
        return Vector3f{at(0), at(1), at(2)};
    };
    for (i32 alignment = 0; alignment <= 8; ++alignment) {
        d.alignment = alignment;
        const out::D4GameDecal r = pd4::MakeDecal(d);
        for (i32 i = 0; i < 8; ++i) {
            const Vector3f corner{i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : -1.0f, i & 4 ? 1.0f : -1.0f};
            const Vector3f box = projected(r, corner);
            INFO("alignment " << alignment << ", corner " << i);
            CHECK_THAT(box.x, WithinAbs(corner.y, 1e-4));
            CHECK_THAT(box.y, WithinAbs(corner.x, 1e-4));
            CHECK_THAT(box.z, WithinAbs(corner.z, 1e-3));
        }
    }

    // Cut to half its frame's height, the box is half as high.
    d.alignment = 0;
    d.trim = {1.0f, 0.5f};
    const out::D4GameDecal cut = pd4::MakeDecal(d);
    const auto height = [](const out::D4GameDecal& r) {
        return std::sqrt(r.world[0].x * r.world[0].x + r.world[1].x * r.world[1].x + r.world[2].x * r.world[2].x);
    };
    CHECK_THAT(height(cut), WithinAbs(2.0 * 1.25 * 0.75 * 0.5 * 0.5, 1e-5));
    CHECK_THAT(projected(cut, {1.0f, 0.0f, 0.0f}).y, WithinAbs(1.0, 1e-4));
}

TEST_CASE("A D4 model piece is thrown, lands and lies still", "[d4][particle]") {
    const auto constant = [](f32 x, f32 y, f32 z) {
        pd4::Path p;
        p.nodes = {{{x, y, z, 0}, {x, y, z, 0}, 0.0f}};
        return p;
    };
    sno::d4::ParticleSystem ps;
    ps.type = 3;
    ps.flags = 0x400;
    ps.systemDuration = 20.0f;
    ps.mass = 0.5f;
    ps.collisionRadius = 0.2f;
    const auto desc = ::whiteout::flakes::io::BuildD4EmitterDesc(ps);
    desc->meshSno = 1;
    desc->particleDuration = constant(20, 0, 0);
    desc->worldVelocity = constant(1, 0, 5);
    desc->initialAngularVelocity = constant(0, 0, 3);
    pd4::Emitter em(desc, 1);
    u32 next = 1;
    em.SetChildOwner(7, 0, [&] { return next++; });
    em.SetVisible(true);
    em.SetPlacement({0, 0, 1}, {});
    f32 top = 0.0f;
    std::vector<Matrix44f> at;
    for (int i = 0; i < 360; ++i) {
        em.Update(1.0f / 60.0f, 1.0f);
        std::vector<::whiteout::flakes::renderer::particle::ChildModelEvent> events;
        em.CollectOutputEvents(events);
        for (const auto& ev : events)
            if (ev.kind == ::whiteout::flakes::renderer::particle::ChildModelEvent::Kind::Transform && ev.childHandle == 1)
                at.push_back(ev.transform);
    }
    REQUIRE(at.size() == 360);
    for (const Matrix44f& m : at)
        top = std::max(top, m.data[3][2]);
    // v^2 / 2g over where it was born, in game metres.
    CHECK_THAT(top, WithinAbs(1.0 + 25.0 / 19.6, 0.1));
    // Turned about the world's up while it flew: 3 rad/s for half a second.
    const auto &from = at[0].data[0], &to = at[30].data[0];
    CHECK_THAT(std::atan2(from[0] * to[1] - from[1] * to[0], from[0] * to[0] + from[1] * to[1]), WithinAbs(1.5, 0.01));
    // Down within the ball's radius of the ground, a little forward, and still.
    const Matrix44f &last = at.back(), &before = at[at.size() - 30];
    CHECK_THAT(last.data[3][2], WithinAbs(0.0, 0.25));
    CHECK(last.data[3][0] > 0.8f);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c)
            CHECK_THAT(last.data[r][c], WithinAbs(before.data[r][c], 0.02));
}

TEST_CASE("Diablo IV particle systems run", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);

    const auto entries = game->toc().entriesForGroup(sno::SnoGroup::Particle);
    REQUIRE(entries.size() > 1000);
    usize read = 0, ran = 0, unread = 0, absent = 0, bursts = 0, fields = 0;
    std::vector<usize> billboards;
    for (usize i = 0; i < entries.size(); ++i) {
        auto ps = game->particleSystem(entries[i].snoId);
        if (!ps) {
            // 163 entries on 3.3.0 have blank names and no file at all.
            ++(game->read(entries[i]) ? unread : absent);
            continue;
        }
        ++read;
        const auto desc = flakes::io::BuildD4EmitterDesc(*ps);
        if (desc->Billboards())
            billboards.push_back(i);
        const auto& b = desc->systemBurst.nodes;
        bursts += std::any_of(b.begin(), b.end(), [](const pd4::PathNode& n) { return n.max.x > 0.0f; });
        fields += ps->vectorField >= 0;
    }
    // A flipbook's frames, from its texture's meta as the model adapter reads them.
    const auto frames = [&](i32 texture) -> std::optional<flakes::io::D4TextureFrames> {
        const sno::TocEntry* toc = game->find(texture);
        const auto meta = toc ? sno::d4::Game::path(sno::SnoGroup::Texture, toc->name) : std::nullopt;
        const auto bytes = meta ? reader.ReadFile(*meta) : std::nullopt;
        return bytes ? flakes::io::ReadD4TextureFrames(game->reader(), *bytes) : std::nullopt;
    };
    // Whether a material draws with the particle program, as the model adapter decides it.
    const auto particleProgram = [&](const sno::d4::Material& material) {
        const auto map = game->shaderMap(material.shaderMap, nullptr);
        const auto shader = map ? game->shader(map->medium, nullptr) : std::nullopt;
        const sno::TocEntry* toc = shader && !shader->passes.empty() ? game->find(shader->snoId) : nullptr;
        return toc && flakes::renderer::profiles::diablo4::D4FamilyOf(toc->name, shader->passes[0], material) ==
                          flakes::renderer::profiles::diablo4::D4Family::VfxParticle;
    };
    const Matrix44f view = Matrix44f::identity();
    flakes::renderer::particle::BuildGeometryInput in;
    in.worldToView = &view;
    std::vector<flakes::renderer::particle::D4ParticleVertex> d4Verts;
    in.d4 = &d4Verts;
    usize flipbooks = 0, programs = 0, fieldsRun = 0;
    const usize stride = std::max<usize>(1, billboards.size() / 200);
    for (usize j = 0; j < billboards.size() && ran < 200; j += stride) {
        const usize i = billboards[j];
        auto ps = game->particleSystem(entries[i].snoId);
        auto desc = flakes::io::BuildD4EmitterDesc(*ps);
        if (ps->vectorField >= 0)
            if (auto field = game->vectorField(ps->vectorField)) {
                desc->vectorField = flakes::io::BuildD4VectorField(*field);
                ++fieldsRun;
            }
        if (ps->material >= 0)
            if (auto material = game->material(ps->material)) {
                flakes::io::AddD4TexAnims(*desc, *material, frames);
                programs += particleProgram(*material);
            }
        flipbooks += std::any_of(desc->texAnims.begin(), desc->texAnims.end(), [](const pd4::TexAnim& t) {
            return t.kind >= pd4::TexAnimKind::FrameByFrame && !t.frames.empty();
        });
        pd4::Emitter em(desc, 0x1234u + static_cast<u32>(i));
        em.SetRestartWhenDone(true);
        em.SetPlacement({0, 0, 0}, {});
        usize peak = 0;
        bool finite = true;
        for (i32 f = 0; f < 150; ++f) {
            em.Update(1.0f / 30.0f, 1.0f);
            peak = std::max(peak, em.Particles().size());
            for (const pd4::Particle& p : em.Particles()) {
                finite = finite && Finite(p.pos) && std::isfinite(p.scale) && std::isfinite(p.alpha);
                for (const pd4::TexAnimState& s : p.tex)
                    finite = finite && !std::isnan(s.frame);
            }
            // The particle program's vertex, every UV set and the dissolve.
            if (f % 30 == 29) {
                d4Verts.clear();
                std::vector<flakes::renderer::Vertex> unused;
                em.BuildGeometry(in, unused);
                for (const auto& v : d4Verts) {
                    const f32* w = &v.position.x;
                    constexpr usize floats = offsetof(flakes::renderer::particle::D4ParticleVertex, dissolve) / 4 + 1;
                    for (usize k = 0; k < floats; ++k)
                        finite = finite && std::isfinite(w[k]);
                }
            }
        }
        INFO(entries[i].name);
        CHECK(finite);
        CHECK(peak <= 4096);
        ++ran;
    }
    std::printf("[d4] particle systems: %zu read, %zu unread, %zu absent, %zu bursting, %zu with a vector field, "
                "%zu run (%zu with a flipbook, %zu with the particle program, %zu with a vector field)\n",
                read, unread, absent, bursts, fields, ran, flipbooks, programs, fieldsRun);
    CHECK(flipbooks > 0);
    CHECK(programs > 0);
    CHECK(unread == 0);
    CHECK(ran == 200);
}

TEST_CASE("A Diablo IV burst spawns its particles", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);
    // A burst of 15 at time 0, with no spawn rate: all of it in the first step, then none.
    const sno::TocEntry* toc = game->find(sno::SnoGroup::Particle, "barbarian_savageRage_cast_ringOfDust");
    REQUIRE(toc != nullptr);
    auto ps = game->particleSystem(toc->snoId);
    REQUIRE(ps);
    pd4::Emitter em(flakes::io::BuildD4EmitterDesc(*ps), 0x1234u);
    em.SetPlacement({0, 0, 0}, {});
    em.Update(1.0f / 30.0f, 1.0f);
    CHECK(em.Particles().size() == 15);
    em.Update(1.0f / 30.0f, 1.0f);
    CHECK(em.Particles().size() <= 15);
}

TEST_CASE("A Diablo IV item's shells scroll and follow their curves", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);
    const auto animOf = [&](const char* name) {
        const sno::TocEntry* toc = game->find(sno::SnoGroup::Material, name);
        REQUIRE(toc != nullptr);
        const auto material = game->material(toc->snoId);
        REQUIRE(material);
        return flakes::io::BuildD4MaterialAnim(*material, [](i32) { return std::nullopt; });
    };
    // Confession Beacon's smoke: its noise runs up V at 0.4 a second.
    const auto smoke = animOf("offHandFocus_stor063_flames_shell");
    REQUIRE(smoke);
    CHECK(smoke->looped);
    pd4::EvalCtx c;
    c.looped = smoke->looped;
    c.period = smoke->duration;
    pd4::MaterialAnim run(smoke, 1, &c);
    REQUIRE(run.Motion()->TextureAt(97));
    const f32 from = run.Motion()->TextureAt(97)->rows[5];
    c.time = 1.0f;
    run.Step(1.0f, 1.0f, &c);
    run.Evaluate(c);
    CHECK_THAT(run.Motion()->TextureAt(97)->rows[5] - from, WithinAbs(0.2 * 0.4, 1e-4));

    // Its motion blur's strength is a curve over ten seconds, not the 6 stored.
    const auto blur = animOf("ofHandFocus_stor063_fxShell_motionBlur");
    REQUIRE(blur);
    CHECK(blur->duration == 10.0f);
    CHECK(blur->values.size() == 3);
}

TEST_CASE("A Diablo IV vector field moves its particles", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    REQUIRE(cache.Game() != nullptr);
    // A 5x5x5 field scrolled at 3 a second, its magnitude 2.
    const auto path = sno::d4::Game::path(sno::SnoGroup::Particle, "goatman_sorcerer_infection_cast_flies");
    REQUIRE(path.has_value());
    auto adapter = D4ModelAdapter::Load(ContentRef::FromPath(*path), cache);
    REQUIRE(adapter != nullptr);
    REQUIRE(adapter->Particles().size() == 1);
    const auto& desc = adapter->Particles()[0].desc;
    REQUIRE(desc != nullptr);
    REQUIRE(desc->vectorField != nullptr);
    CHECK(desc->vectorField->samples.size() == 125);
    CHECK(desc->vectorFieldAddressMode == 1);

    // The same system without its field spawns the same particles, elsewhere.
    auto plain = std::make_shared<pd4::EmitterDesc>(*desc);
    plain->vectorField = nullptr;
    pd4::Emitter with(desc, 0x1234u), without(plain, 0x1234u);
    with.SetPlacement({0, 0, 0}, {});
    without.SetPlacement({0, 0, 0}, {});
    for (i32 f = 0; f < 30; ++f) {
        with.Update(1.0f / 30.0f, 1.0f);
        without.Update(1.0f / 30.0f, 1.0f);
    }
    REQUIRE(with.Particles().size() == without.Particles().size());
    REQUIRE_FALSE(with.Particles().empty());
    f32 apart = 0.0f;
    for (usize i = 0; i < with.Particles().size(); ++i) {
        const Vector3f a = with.Particles()[i].pos, b = without.Particles()[i].pos;
        CHECK(Finite(a));
        apart += std::fabs(a.x - b.x) + std::fabs(a.y - b.y) + std::fabs(a.z - b.z);
    }
    CHECK(apart > 0.0f);
}

TEST_CASE("Diablo IV mesh systems birth and place their models", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);

    using flakes::renderer::particle::ChildModelEvent;
    std::vector<i32> meshes;
    for (const auto& e : game->toc().entriesForGroup(sno::SnoGroup::Particle)) {
        const auto ps = game->particleSystem(e.snoId);
        if (ps && (ps->type == 1 || ps->type == 3 || ps->type == 9))
            meshes.push_back(e.snoId);
    }
    REQUIRE(meshes.size() > 1000);
    // Every model a system births is its SNO's, each transform addresses a
    // live one, and every death one that was born.
    usize ran = 0, births = 0, deaths = 0, transforms = 0, offset = 0;
    u32 next = 1;
    const usize stride = meshes.size() / 100;
    for (usize j = 0; j < meshes.size() && ran < 100; j += stride, ++ran) {
        const auto ps = game->particleSystem(meshes[j]);
        auto desc = flakes::io::BuildD4EmitterDesc(*ps);
        if (ps->actor >= 0)
            if (const auto actor = game->actor(ps->actor))
                flakes::io::AddD4MeshActor(*desc, *actor);
        REQUIRE(desc->Meshes());
        pd4::Emitter em(desc, 0x5678u + static_cast<u32>(j));
        em.SetRestartWhenDone(true);
        em.SetPlacement({0, 0, 0}, {});
        em.SetChildOwner(7, 0, [&] { return next++; });
        std::vector<u32> live;
        bool ok = true;
        for (i32 f = 0; f < 90; ++f) {
            em.Update(1.0f / 30.0f, 1.0f);
            std::vector<ChildModelEvent> events;
            em.CollectOutputEvents(events);
            for (const ChildModelEvent& ev : events) {
                ok = ok && ev.route == ChildModelEvent::Route::D4Actor && ev.owner == 7;
                const auto at = std::find(live.begin(), live.end(), ev.childHandle);
                if (ev.kind == ChildModelEvent::Kind::Birth) {
                    ok = ok && at == live.end() && ev.snoActor == desc->meshSno;
                    live.push_back(ev.childHandle);
                    ++births;
                } else if (ev.kind == ChildModelEvent::Kind::Death) {
                    ok = ok && at != live.end();
                    if (at != live.end())
                        live.erase(at);
                    ++deaths;
                } else {
                    ok = ok && at != live.end();
                    for (const auto& row : ev.transform.data)
                        for (const f32 v : row)
                            ok = ok && std::isfinite(v);
                    ++transforms;
                }
            }
            ok = ok && live.size() == em.Particles().size();
            for (const pd4::Particle& p : em.Particles())
                offset += p.alignOff.x != 0.0f || p.alignOff.y != 0.0f || p.alignOff.z != 0.0f;
        }
        INFO(ps->snoId);
        CHECK(ok);
    }
    std::printf("[d4] mesh systems: %zu, %zu run: %zu births, %zu deaths, %zu transforms, %zu offset\n",
                meshes.size(), ran, births, deaths, transforms, offset);
    CHECK(births > 0);
    CHECK(deaths > 0);
}

TEST_CASE("A Diablo IV particle system opens alone", "[d4][particle][install]") {
    FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    D4AssetCache cache(&reader);
    REQUIRE(cache.Game() != nullptr);
    const auto path = sno::d4::Game::path(sno::SnoGroup::Particle, "fire_Torch_flames");
    REQUIRE(path.has_value());
    auto adapter = D4ModelAdapter::Load(ContentRef::FromPath(*path), cache);
    REQUIRE(adapter != nullptr);
    REQUIRE(adapter->Particles().size() == 1);
    const auto& entry = adapter->Particles()[0];
    REQUIRE(entry.material >= 0);
    // The VFX family's colour map is bound, and loads with the model.
    const auto& material = adapter->Materials()[static_cast<usize>(entry.material)];
    CHECK(material.textures[0] >= 0);
    CHECK(adapter->GetTextures().size() >= 1);

    // Its flame is a four-frame flipbook on slot 108, which plays.
    REQUIRE(entry.desc != nullptr);
    const auto& anims = entry.desc->texAnims;
    const auto flame = std::find_if(anims.begin(), anims.end(), [](const pd4::TexAnim& t) { return t.slot == 108; });
    REQUIRE(flame != anims.end());
    CHECK(flame->kind == pd4::TexAnimKind::FrameByFrame);
    CHECK(flame->frames.size() == 4);
    const usize k = static_cast<usize>(flame - anims.begin());

    pd4::Emitter em(entry.desc, 7u);
    em.SetPlacement({0, 0, 0}, {});
    i32 lo = 4, hi = -1;
    for (i32 f = 0; f < 60; ++f) {
        em.Update(1.0f / 30.0f, 1.0f);
        for (const pd4::Particle& p : em.Particles()) {
            lo = std::min(lo, p.tex[k].frameInt);
            hi = std::max(hi, p.tex[k].frameInt);
        }
    }
    CHECK(em.Particles().size() > 0);
    CHECK(lo >= 0);
    CHECK(hi <= 3);
    CHECK(hi > lo);

    // With the game's programs read, it carries them as an actor's systems do,
    // and the light programs its G-buffer pass takes.
    cache.SetGamePrograms(true);
    auto programmed = D4ModelAdapter::Load(ContentRef::FromPath(*path), cache);
    REQUIRE(programmed != nullptr);
    const i32 m = programmed->Particles()[0].material;
    REQUIRE(m >= 0);
    CHECK(programmed->Materials()[static_cast<usize>(m)].game != nullptr);
    CHECK(programmed->GameLights() != nullptr);
}
