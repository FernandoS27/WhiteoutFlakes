// ============================================================================
// Diablo IV effect instance census (D4_PARTICLE_AUDIT_PLAN.md, A0.3).
//
// `[.d4-fx-census]`, hidden: every actor of the install opens as the viewer
// opens it, plays its creation events and its look's groups for 3 s through
// the real player, and every object it makes is counted by what the viewer
// would do with it: where its link lands (found, or the root), how far
// from the actor's box it sits at the bind, and how its particles draw. The
// groups it reaches whose weight method filters on the actor (they play their
// fallback) are counted with the events they hold back.
//
// The totals print; with WDX_D4_FX_CENSUS_OUT set, one row per object goes to
// that file as tab-separated text. Nothing is checked: it ranks where to look.
// ============================================================================

#include <catch2/catch_test_macros.hpp>

#include "io/d4/d4_asset_cache.h"
#include "io/d4/d4_effect_resolver.h"
#include "io/d4/d4_model_adapter.h"
#include "io/file_content_provider.h"
#include "renderer/effects/d4_effect_light.h"
#include "renderer/effects/d4_effect_player.h"
#include "renderer/particle/d4/d4_emitter.h"
#include "renderer/profiles/diablo4/d4_material_block.h"

#include <whiteout/sno/core_toc.h>
#include <whiteout/sno/d4/appearance.h>
#include <whiteout/sno/d4/game.h>
#include <whiteout/sno/d4/material.h>
#include <whiteout/sno/d4/shader.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace ::whiteout;
using ::whiteout::flakes::ProductId;
using ::whiteout::flakes::usize;
namespace fio = ::whiteout::flakes::io;
namespace fx = ::whiteout::flakes::renderer::effects;
namespace d4p = ::whiteout::flakes::renderer::profiles::diablo4;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

const char* KindName(fio::D4EffectKind k) {
    switch (k) {
    case fio::D4EffectKind::Particle: return "particle";
    case fio::D4EffectKind::Actor: return "actor";
    case fio::D4EffectKind::Light: return "light";
    case fio::D4EffectKind::Trail: return "trail";
    case fio::D4EffectKind::Rope: return "rope";
    case fio::D4EffectKind::Group: return "group";
    }
    return "?";
}

/// How the viewer draws a material through @p program's family.
std::string DrawClass(const fio::D4ModelAdapter& a, i32 material, d4p::D4Family program) {
    if (material < 0)
        return "no-material";
    const auto& m = a.Materials()[static_cast<usize>(material)];
    if (m.block.family == program)
        return "ported";
    // The module's alone, into the G-buffer.
    if (m.block.family == (program == d4p::D4Family::VfxParticle ? d4p::D4Family::GBufferParticle
                                                                 : d4p::D4Family::GBufferTrail))
        return m.game ? "gbuffer" : "skipped";
    // The module's alone, over the G-buffer or the lit scene.
    if (m.block.family == (program == d4p::D4Family::VfxParticle ? d4p::D4Family::Decal : d4p::D4Family::DecalTrail))
        return m.game ? "decal" : "not-drawn";
    // The module's alone, forward; its colour map in its place on layer 1.
    if (m.block.family == (program == d4p::D4Family::VfxParticle ? d4p::D4Family::ModuleParticle
                                                                 : d4p::D4Family::ModuleTrail)) {
        if (m.game)
            return "module";
        return m.block.layer == 1 && m.textures[0] >= 0 ? "sprite" : "not-drawn";
    }
    if (m.block.family == d4p::D4Family::NotDrawn)
        return "not-drawn";
    return m.textures[0] >= 0 ? "sprite" : "skipped";
}

std::string ShaderOf(const fio::D4ModelAdapter& a, i32 material) {
    return material < 0 ? std::string("-") : a.Materials()[static_cast<usize>(material)].shader;
}

struct Census {
    std::map<std::string, usize> counts;
    std::map<std::string, usize> shaders; // class|shader
    FILE* out = nullptr;
    void Add(const std::string& k, usize n = 1) {
        counts[k] += n;
    }
};

/// Records what the player asks for; makes nothing that ends on its own.
class CensusHost final : public fx::D4EffectHost {
public:
    CensusHost(const sno::d4::Game& game, const fio::D4ModelAdapter& a, const std::string& actor, Census& c)
        : game_(game), a_(a), actor_(actor), c_(c) {
        const sno::d4::Aabb& b = a.Appearance().bounds;
        lo_ = {b.center.x - b.extent.x, b.center.y - b.extent.y, b.center.z - b.extent.z};
        hi_ = {b.center.x + b.extent.x, b.center.y + b.extent.y, b.center.z + b.extent.z};
    }

    u32 Start(const fx::D4EffectSpawn& s) override {
        const fio::D4EffectEvent& e = *s.event;
        c_.Add(std::string("kind ") + KindName(e.kind));
        // Where the link lands, as the host's HardpointOf resolves it, or its
        // AttachHardpointOf for an attached kind on a gizmo of type 23 or 48.
        const bool attach = e.kind != fio::D4EffectKind::Trail && e.kind != fio::D4EffectKind::Rope;
        const bool chest = attach && (a_.GizmoType() == 23 || a_.GizmoType() == 48);
        const u32 fallback = chest ? fio::kD4HardpointChest : fio::kD4HardpointDefault;
        const u32 link = s.link != 0 ? s.link : fallback;
        i32 node = -1;
        Matrix44f hp = Matrix44f::identity();
        std::string where = "found";
        if (!a_.Hardpoint(link, node, hp)) {
            if (chest && link != fallback && a_.Hardpoint(fallback, node, hp)) {
                where = "miss->HP_chest";
            } else {
                where = link != fallback ? "miss->root" : chest ? "no-HP_chest->root" : "no-default->root";
                node = -1;
                hp = Matrix44f::identity();
            }
        }
        if (chest)
            where += " [gizmo]";
        if (s.link == 0)
            where += " (empty)";
        c_.Add("link " + where);
        // The bind: the frame inside its node, the node's rest world.
        Matrix44f m = s.offset * hp;
        if (node >= 0)
            m = m * a_.RestWorld(static_cast<usize>(node));
        const Vector3f o = whiteout::transform_point({0, 0, 0}, m);
        const f32 dx = std::max({lo_.x - o.x, 0.0f, o.x - hi_.x});
        const f32 dy = std::max({lo_.y - o.y, 0.0f, o.y - hi_.y});
        const f32 dz = std::max({lo_.z - o.z, 0.0f, o.z - hi_.z});
        const f32 outside = std::sqrt(dx * dx + dy * dy + dz * dz);
        const char* band = outside <= 0.0f ? "inside" : outside < 0.5f ? "<0.5m" : outside < 2.0f ? "<2m" : ">=2m";
        c_.Add(std::string("bind ") + band);
        if (s.scale != 1.0f)
            c_.Add("scale != 1");
        if (e.flags & 0x10000u)
            c_.Add("flag 0x10000 (no owner scale)");
        if (s.detached)
            c_.Add("detached");
        std::string draw = "-", shader = "-", type = "-";
        u32 defFlags = 0;
        i32 material = -1;
        switch (e.kind) {
        case fio::D4EffectKind::Particle: {
            const i32 i = a_.ParticleIndex(e.sno);
            if (i < 0) {
                draw = "unread";
                break;
            }
            const auto& p = a_.Particles()[static_cast<usize>(i)];
            type = std::to_string(p.desc->type);
            shader = ShaderOf(a_, p.material);
            material = p.material;
            if (p.desc->Meshes())
                draw = p.desc->meshSno < 0 ? "mesh-no-model" : "mesh";
            else if (!p.desc->Billboards())
                draw = "type-not-drawn";
            else
                draw = DrawClass(a_, p.material, d4p::D4Family::VfxParticle);
            c_.Add("particle type " + type);
            // What placement each system asks for (`ParticleSystem_SetTransform`,
            // `ParticleSystem_Update`).
            defFlags = p.desc->flags;
            if (defFlags & 0x100u)
                c_.Add((defFlags & 0x20000000u) ? "particle carried, turned" : "particle carried");
            else if (defFlags & 0x20000000u)
                c_.Add("particle turned only");
            if (defFlags & 0x40000u)
                c_.Add("particle on the camera");
            if (e.flags & 0x8000u)
                c_.Add("particle world turn");
            else if (e.flags & 0x200000u)
                c_.Add("particle actor turn");
            if (e.flags & 0x8000000u)
                c_.Add("particle wind turn");
            break;
        }
        case fio::D4EffectKind::Trail: {
            const auto* t = a_.FindTrail(e.sno);
            draw = t ? DrawClass(a_, t->material, d4p::D4Family::VfxTrail) : "unread";
            if (t) {
                shader = ShaderOf(a_, t->material);
                material = t->material;
            }
            break;
        }
        case fio::D4EffectKind::Rope: {
            const auto* r = a_.FindRope(e.sno);
            draw = r ? DrawClass(a_, r->material, d4p::D4Family::VfxTrail) : "unread";
            if (r) {
                shader = ShaderOf(a_, r->material);
                material = r->material;
            }
            break;
        }
        case fio::D4EffectKind::Light: {
            const auto l = a_.LightDesc(e.sno);
            draw = !l ? "unread" : l->type == 0 ? "directional" : "drawn";
            break;
        }
        default: draw = "payload"; break;
        }
        c_.Add(std::string(KindName(e.kind)) + " draw " + draw);
        // Where the game sorts it: pass 0's layer, and the priority before
        // distance. Read off the game, as a material drawn nowhere has no block.
        i32 layer = -1, sortPri = 0;
        if (const auto& m = material >= 0 ? a_.Materials()[static_cast<usize>(material)].material : nullptr) {
            auto [it, fresh] = passes_.try_emplace(m->shaderMap, -1, 0);
            if (fresh) {
                const auto map = game_.shaderMap(m->shaderMap);
                const auto sh = map ? game_.shader(map->medium) : std::nullopt;
                if (sh && !sh->passes.empty())
                    it->second = {sh->passes[0].layer, sh->passes[0].state.sortPriorityOffset};
            }
            layer = it->second.first;
            sortPri = m->sortPriority + it->second.second;
            c_.Add(std::string(KindName(e.kind)) + " layer " + std::to_string(layer));
            if (sortPri != 0)
                c_.Add(std::string(KindName(e.kind)) + " sort priority " + std::to_string(sortPri));
        }
        if (e.kind == fio::D4EffectKind::Particle || e.kind == fio::D4EffectKind::Trail ||
            e.kind == fio::D4EffectKind::Rope)
            c_.shaders[std::string(KindName(e.kind)) + "\t" + draw + "\t" + shader] += 1;
        if (c_.out) {
            const sno::TocEntry* entry = game_.find(e.sno);
            std::fprintf(c_.out,
                         "%s\t%s\t%s\t%u\t%s\t%d\t%.3f\t%.3f\t%.3f\t%.3f\t%s\t%s\t%s\t%.3f\t%u\t%d\t%u\t%d\t%d\n",
                         actor_.c_str(), KindName(e.kind), entry ? entry->name.c_str() : "?", link, where.c_str(),
                         node, o.x, o.y, o.z, outside, draw.c_str(), shader.c_str(), type.c_str(), s.scale, e.flags,
                         s.detached ? 1 : 0, defFlags, layer, sortPri);
        }
        return ++made_;
    }
    void Outro(u32) override {}
    void Remove(u32) override {}
    void Detach(u32) override {}
    bool Alive(u32) override {
        return true;
    }

private:
    const sno::d4::Game& game_;
    const fio::D4ModelAdapter& a_;
    std::string actor_;
    Census& c_;
    Vector3f lo_{}, hi_{};
    u32 made_ = 0;
    std::map<i32, std::pair<i32, i32>> passes_; ///< by shader map: pass 0's layer and sort offset
};

/// The groups @p roots and @p groups reach, through Group events.
std::set<i32> Reached(const fio::D4EffectPlan& plan, const std::vector<fio::D4EffectEvent>& roots,
                      std::vector<i32> groups) {
    std::set<i32> seen;
    for (const auto& e : roots)
        if (e.kind == fio::D4EffectKind::Group && e.group >= 0)
            groups.push_back(e.group);
    while (!groups.empty()) {
        const i32 g = groups.back();
        groups.pop_back();
        if (g < 0 || !seen.insert(g).second)
            continue;
        const auto& gp = plan.groups[static_cast<usize>(g)];
        const auto walk = [&](const fio::D4EffectItem& item) {
            for (const auto& e : item.events)
                if (e.kind == fio::D4EffectKind::Group && e.group >= 0)
                    groups.push_back(e.group);
        };
        for (const auto& item : gp.items)
            walk(item);
        walk(gp.fallback);
    }
    return seen;
}

} // namespace

TEST_CASE("Diablo IV effect instance census", "[.d4-fx-census]") {
    flakes::io::FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    flakes::io::FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    flakes::io::D4AssetCache cache(&reader);
    // The module's materials, which a G-buffer particle, trail or rope draws by.
    cache.SetGamePrograms(true);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);

    Census c;
    if (const char* path = std::getenv("WDX_D4_FX_CENSUS_OUT"))
        c.out = std::fopen(path, "w");
    if (c.out)
        std::fprintf(c.out, "actor\tkind\tsno\tlink\twhere\tnode\tx\ty\tz\toutside\tdraw\tshader\ttype\tscale\tflags\tdetached\tdefFlags\tlayer\tsortPri\n");
    const char* only = std::getenv("WDX_D4_FX_CENSUS_ONLY");
    usize actors = 0, opened = 0, withEffects = 0;
    for (const auto& entry : game->toc().entriesForGroup(sno::SnoGroup::Actor)) {
        if (only && entry.name.find(only) == std::string::npos)
            continue;
        ++actors;
        const auto a = fio::D4ModelAdapter::LoadBySno(entry.snoId, cache);
        if (!a)
            continue;
        ++opened;
        const auto plan = a->Effects();
        if (!plan)
            continue;
        ++withEffects;
        // What the plan left out, and the groups it reaches that filter on the actor.
        for (const auto& [what, n] : plan->dropped)
            c.Add("dropped " + what, static_cast<usize>(n));
        c.Add("unknown AddObject group", static_cast<usize>(plan->unknown));
        std::vector<i32> clipGroups;
        if (const i32 rest = a->RestSequence(); rest >= 0)
            if (const auto ce = a->ClipEffectOf(rest); ce.group >= 0)
                clipGroups.push_back(ce.group);
        std::vector<i32> start = a->LookGroups();
        start.insert(start.end(), clipGroups.begin(), clipGroups.end());
        for (i32 g : Reached(*plan, a->CreateEvents(), start)) {
            const auto& gp = plan->groups[static_cast<usize>(g)];
            if (gp.weightMethod == 0 || gp.weightMethod == 2)
                continue;
            // The filtering methods draw nothing.
            flakes::renderer::particle::d3::MwcRng rng;
            std::vector<bool> played;
            const fx::D4ItemChoice choice = fx::ChooseD4Items(gp, plan->actor, rng, played);
            usize held = 0;
            for (usize i = 0; i < gp.items.size(); ++i)
                if (std::find(choice.items.begin(), choice.items.end(), i) == choice.items.end())
                    held += gp.items[i].events.size();
            c.Add("group method " + std::to_string(gp.weightMethod) +
                  (choice.fallback ? " (fallback plays)" : " (items play)"));
            c.Add("events held back by a method", held);
            if (!gp.fallback.events.empty())
                c.Add("method group with a non-empty fallback");
        }
        // The viewer's start: creation and the look's groups, then the rest clip's.
        fx::D4EffectPlayer player;
        player.Bind(plan, static_cast<u32>(entry.snoId));
        CensusHost host(*game, *a, entry.name, c);
        player.PlayEvents(a->CreateEvents(), false, host);
        for (i32 g : a->LookGroups())
            player.PlayGroup(g, host);
        if (const i32 rest = a->RestSequence(); rest >= 0) {
            const auto ce = a->ClipEffectOf(rest);
            if (ce.group >= 0)
                player.PlayClipGroup(ce.group, ce.duration, ce.link, ce.speed, host);
        }
        for (f32 t = 0.0f; t < 3.0f; t += kDt)
            player.Tick(kDt, host);
    }
    if (c.out)
        std::fclose(c.out);
    std::printf("[d4 fx census] %zu actors, %zu opened, %zu with effects\n", actors, opened, withEffects);
    for (const auto& [k, n] : c.counts)
        std::printf("  %-48s %zu\n", k.c_str(), n);
    std::printf("[d4 fx census] by draw and shader (instances)\n");
    std::vector<std::pair<usize, std::string>> byShader;
    for (const auto& [k, n] : c.shaders)
        byShader.emplace_back(n, k);
    std::sort(byShader.rbegin(), byShader.rend());
    for (const auto& [n, k] : byShader)
        std::printf("  %6zu  %s\n", n, k.c_str());
}

// Pass 0 of every particle, trail and rope shader: what the game draws each
// family with (layer, sort offset, depth, cull, stencil, blend).
TEST_CASE("Diablo IV particle shaders' pass states", "[.d4-fx-pass-states]") {
    flakes::io::FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    flakes::io::FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    flakes::io::D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);
    std::printf("shader\tpasses\tlayer\tsortOffset\tcull\tzwrite\tzfunc\tbias\tslope\talphaTest\tstencil\tblend\n");
    for (const auto& entry : game->toc().entriesForGroup(sno::SnoGroup::Shader)) {
        std::string name = entry.name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return std::tolower(ch); });
        if (name.find("particle") == std::string::npos && name.find("ropeortrail") == std::string::npos)
            continue;
        const auto sh = game->shader(entry.snoId);
        if (!sh || sh->passes.empty())
            continue;
        const sno::d4::ShaderPass& p = sh->passes[0];
        const sno::d4::RenderState& st = p.state;
        std::string blend = "-";
        if (!st.blend.empty() && st.blend[0].enable)
            blend = std::to_string(st.blend[0].op) + " " + std::to_string(st.blend[0].src) + " " +
                    std::to_string(st.blend[0].dst);
        std::printf("%s\t%zu\t%d\t%d\t%d\t%d\t%d\t%g\t%g\t%d/%d/%d\t%d/%d\t%s\n", entry.name.c_str(),
                    sh->passes.size(), p.layer, st.sortPriorityOffset, st.cull, st.depthWrite ? 1 : 0, st.depthFunc,
                    st.depthBias, st.slopeBias, st.alphaTest ? 1 : 0, st.alphaFunc, st.alphaRef,
                    st.stencil.enable ? 1 : 0, st.stencil.front.func, blend.c_str());
    }
}

// Every shader pass that tests or writes the stencil, by layer: the forward
// layers' ops and masks (D4_VFX_PLAN.md V3), in D3D12's enums.
TEST_CASE("Diablo IV shader passes' stencil states", "[.d4-fx-stencil]") {
    flakes::io::FileContentProvider probe;
    const std::string root = probe.GamePath(ProductId::D4);
    if (root.empty())
        SKIP("no Diablo IV install found");
    flakes::io::FileContentProvider reader;
    reader.SetGame(ProductId::D4);
    reader.SetInstallPath(root);
    flakes::io::D4AssetCache cache(&reader);
    const sno::d4::Game* game = cache.Game();
    REQUIRE(game != nullptr);
    std::map<std::string, std::pair<usize, std::string>> states; // state -> shader passes, an example
    std::printf("shader\tpass\tlayer\tref\tread\twrite\tfront func/fail/zfail/pass\tback func/fail/zfail/pass\n");
    for (const auto& entry : game->toc().entriesForGroup(sno::SnoGroup::Shader)) {
        const auto sh = game->shader(entry.snoId);
        if (!sh)
            continue;
        for (usize i = 0; i < sh->passes.size(); ++i) {
            const sno::d4::ShaderPass& p = sh->passes[i];
            const sno::d4::StencilState& s = p.state.stencil;
            if (!s.enable)
                continue;
            char line[160];
            std::snprintf(line, sizeof line, "%d\t%d\t%#x\t%#x\t%d/%d/%d/%d\t%d/%d/%d/%d", p.layer, s.ref, s.readMask,
                          s.writeMask, s.front.func, s.front.fail, s.front.depthFail, s.front.pass, s.back.func,
                          s.back.fail, s.back.depthFail, s.back.pass);
            std::printf("%s\t%zu\t%s\n", entry.name.c_str(), i, line);
            auto& [n, example] = states[line];
            if (n++ == 0)
                example = entry.name + " pass " + std::to_string(i);
        }
    }
    std::printf("[d4 stencil] distinct states (layer ref read write front back): passes, e.g.\n");
    for (const auto& [line, v] : states)
        std::printf("  %s\t%zu\t%s\n", line.c_str(), v.first, v.second.c_str());
}
