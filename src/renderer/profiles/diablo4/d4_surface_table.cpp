#include "renderer/profiles/diablo4/d4_surface_table.h"

#include "io/d4/d4_model_adapter.h"
#include "renderer/profiles/diablo4/d4_game_programs.h"

#include <whiteout/sno/d4/common.h>

#include <algorithm>
#include <utility>

namespace whiteout::flakes::renderer::profiles::diablo4 {

namespace {

// What geoset @p g draws with, under @p m's pass @p p.
void FillSurface(D4Surface& s, const io::D4ModelAdapter& adapter, usize g, const io::D4ModelAdapter::MaterialEntry& m,
                 const io::D4ModelAdapter::PassEntry& p) {
    // The particle and trail programs read the effect's record, which a mesh has not.
    s.family = D4ReadsEffectRecord(p.block.family) ? D4Family::NotDrawn : p.block.family;
    s.data = p.block.data;
    s.uvSlots = p.block.uvSlots;
    s.textures = p.textures;
    s.shader = m.shader;
    // DrawItem_DrawMesh_q: the look entry's bit turns culling off
    // whatever the pass says, and [my call] route A's back faces then
    // flip their normal, as a two-sided pass's do.
    s.lookTwoSided = adapter.Geosets()[g].twoSided;
    s.twoSided = p.block.cull == 1 || s.lookTwoSided;
    if (s.lookTwoSided)
        s.data.family.z = 1.0f;
    s.passBlend = p.block.blend;
    s.depthWrite = p.block.depthWrite;
    s.plane = D4TransparentPlane(p.block);
    s.fromActor = p.block.fromActor;
    if (s.family == D4Family::Vfx)
        s.vectors = D4VectorLayerOf(p.block.layer);
    s.later = p.pass > 0;
    s.moduleOnly =
        (s.family == D4Family::Vfx && (s.later || p.block.layer != 1)) || s.family == D4Family::GBufferBlend;
    s.castsShadow = p.block.castsShadow;
    if (s.family == D4Family::Vfx)
        s.blend = core::BlendClass::Transparent;
    else if (s.data.family.y >= 0.0f)
        s.blend = core::BlendClass::AlphaKey;
    s.game = p.game;
    s.gameTextures = p.gameTextures;
    s.gameVsTextures = p.gameVsTextures;
    s.gameDepthTextures = p.gameDepthTextures;
    s.gameDepthVsTextures = p.gameDepthVsTextures;
    s.gameSkin = adapter.GameSkin(g);
}

// `sub_140C97940` after the depth: by shader, then an actor's passes in order.
void OrderFromActor(std::vector<D4Surface>& surfaces) {
    std::vector<std::pair<i32, u32>> passes;
    const auto keyOf = [](const D4Surface& s) { return std::pair(s.game->shaderSno, s.game->pass); };
    for (const D4Surface& s : surfaces)
        if (s.fromActor && s.game)
            passes.push_back(keyOf(s));
    std::sort(passes.begin(), passes.end());
    passes.erase(std::unique(passes.begin(), passes.end()), passes.end());
    for (D4Surface& s : surfaces)
        if (s.fromActor && s.game)
            s.order = static_cast<i16>(std::lower_bound(passes.begin(), passes.end(), keyOf(s)) - passes.begin());
}

} // namespace

i32 D4SurfaceTable::AddAnimation(const std::shared_ptr<const particle::d4::MaterialAnimDesc>& desc) {
    if (!desc)
        return -1;
    const auto it = std::find_if(animations_.begin(), animations_.end(), [&](const auto& a) { return a.desc == desc; });
    if (it != animations_.end())
        return static_cast<i32>(it - animations_.begin());
    animations_.push_back({desc, {desc, 0, nullptr}});
    return static_cast<i32>(animations_.size() - 1);
}

void D4SurfaceTable::Animate(u32 seed, f32 clock) {
    const bool start = !animClock_ || clock < *animClock_;
    if (start)
        animStart_ = clock;
    const f32 dt = start ? 0.0f : clock - *animClock_;
    animClock_ = clock;
    if (!start && dt == 0.0f)
        return;
    for (Animation& a : animations_) {
        // `sub_1407C5560`: a sub-object's context, its age over its material's duration.
        particle::d4::EvalCtx c;
        c.looped = a.desc->looped;
        c.time = clock - animStart_;
        c.period = a.desc->duration;
        if (start)
            a.run = particle::d4::MaterialAnim(a.desc, seed, &c);
        else
            a.run.Step(dt, clock, &c);
        a.run.Evaluate(c);
    }
}

std::unique_ptr<D4SurfaceTable> BuildD4SurfaceTable(const io::D4ModelAdapter& adapter) {
    auto table = std::make_unique<D4SurfaceTable>();
    std::vector<D4Surface>& surfaces = table->Surfaces();
    const usize count = adapter.Geosets().size();
    surfaces.resize(count);
    for (usize g = 0; g < count; ++g) {
        D4Surface own;
        own.textures.fill(-1);
        if (const sno::d4::Dye* dye = adapter.DyeOf(g))
            own.dye = D4ActorAppearance::FromDye(*dye);
        // Held back by the look when there is no material.
        if (const io::D4ModelAdapter::MaterialEntry* m = adapter.MaterialOf(g)) {
            own.laterBegin = static_cast<u32>(surfaces.size());
            own.laterCount = static_cast<u32>(m->later.size());
            FillSurface(own, adapter, g, *m, *m);
            own.motion = table->AddAnimation(m->anim);
            const auto gameUnits = [](const io::D4ModelAdapter::PassEntry& p) {
                return D4DrawsForward(p.block.family) || p.block.family == D4Family::GBufferBlend;
            };
            own.inGameUnits = gameUnits(*m) || std::any_of(m->later.begin(), m->later.end(), gameUnits);
            for (const io::D4ModelAdapter::PassEntry& p : m->later) {
                D4Surface later;
                later.dye = own.dye;
                later.inGameUnits = own.inGameUnits;
                FillSurface(later, adapter, g, *m, p);
                later.motion = own.motion;
                surfaces.push_back(std::move(later));
            }
        }
        surfaces[g] = std::move(own);
    }
    OrderFromActor(surfaces);
    // The game lights only the pixels `stencil_actor` marked (0x20) with its
    // hero lights, and monsters (0x80) with its monster lights. A player, an
    // item as worn and a part opened alone (a player's) take the hero's
    // [inferred: who is marked].
    constexpr i32 kMonster = 1, kItem = 8;
    const bool hero = adapter.PlayerClass() >= 0 || adapter.ActorType() == kItem || adapter.ActorType() < 0;
    table->SetHeroLights(hero);
    // Route B marks the same pixels [inferred: eType 1 is what stencil_actor calls a monster].
    table->SetActorStencil(hero ? 0x20 : adapter.ActorType() == kMonster ? 0x80 : 0);
    // The point light a player carries, where the skeleton hangs it; a part
    // opened alone has no such place and takes a player's [my call].
    if (adapter.PlayerClass() >= 0 || adapter.ActorType() < 0)
        table->SetPlayerLight(adapter.HardpointRest(sno::d4::hashLowerColon("HP_light")).value_or(kD4PlayerLightPlace));
    table->SetDruidForm(static_cast<u8>(adapter.Form()));
    table->SetGameLights(adapter.GameLights());
    table->SetPersona(adapter.Persona(), adapter.PersonaTextures(), adapter.SkinTextures());
    return table;
}

void RefreshD4Colours(D4SurfaceTable& table, const io::D4ModelAdapter& adapter) {
    std::vector<D4Surface>& surfaces = table.Surfaces();
    for (usize g = 0; g < adapter.Geosets().size() && g < surfaces.size(); ++g) {
        const sno::d4::Dye* dye = adapter.DyeOf(g);
        D4Surface& own = surfaces[g];
        own.dye = dye ? std::optional(D4ActorAppearance::FromDye(*dye)) : std::nullopt;
        for (u32 l = own.laterBegin; l < own.laterBegin + own.laterCount && l < surfaces.size(); ++l)
            surfaces[l].dye = own.dye;
    }
    table.SetPersona(adapter.Persona(), adapter.PersonaTextures(), adapter.SkinTextures());
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
