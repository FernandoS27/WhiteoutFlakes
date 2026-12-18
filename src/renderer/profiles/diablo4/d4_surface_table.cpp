#include "renderer/profiles/diablo4/d4_surface_table.h"

#include "io/d4/d4_model_adapter.h"

namespace whiteout::flakes::renderer::profiles::diablo4 {

std::unique_ptr<D4SurfaceTable> BuildD4SurfaceTable(const io::D4ModelAdapter& adapter) {
    auto table = std::make_unique<D4SurfaceTable>();
    const usize count = adapter.Geosets().size();
    table->Surfaces().reserve(count);
    for (usize g = 0; g < count; ++g) {
        D4Surface s;
        s.textures.fill(-1);
        // Held back by the look when there is no material.
        if (const io::D4ModelAdapter::MaterialEntry* m = adapter.MaterialOf(g)) {
            // The particle and trail programs read the effect's record, which a mesh has not.
            s.family = D4ReadsEffectRecord(m->block.family) ? D4Family::NotDrawn : m->block.family;
            s.data = m->block.data;
            s.textures = m->textures;
            s.shader = m->shader;
            // DrawItem_DrawMesh_q: the look entry's bit turns culling off
            // whatever the pass says, and [my call] route A's back faces then
            // flip their normal, as a two-sided pass's do.
            s.lookTwoSided = adapter.Geosets()[g].twoSided;
            s.twoSided = m->block.cull == 1 || s.lookTwoSided;
            if (s.lookTwoSided)
                s.data.family.z = 1.0f;
            s.passBlend = m->block.blend;
            s.depthWrite = m->block.depthWrite;
            s.plane = D4TransparentPlane(m->block);
            s.moduleOnly =
                (s.family == D4Family::Vfx && m->block.layer != 1) || s.family == D4Family::GBufferBlend;
            s.castsShadow = m->block.castsShadow;
            if (s.family == D4Family::Vfx)
                s.blend = core::BlendClass::Transparent;
            else if (s.data.family.y >= 0.0f)
                s.blend = core::BlendClass::AlphaKey;
            s.game = m->game;
            s.gameTextures = m->gameTextures;
            s.gameVsTextures = m->gameVsTextures;
            s.gameDepthTextures = m->gameDepthTextures;
            s.gameDepthVsTextures = m->gameDepthVsTextures;
            s.gameSkin = adapter.GameSkin(g);
        }
        if (const sno::d4::Dye* dye = adapter.DyeOf(g))
            s.dye = D4ActorAppearance::FromDye(*dye);
        table->Surfaces().push_back(std::move(s));
    }
    // The game lights only the pixels `stencil_actor` marked (0x20) with its
    // hero lights, and monsters (0x80) with weather's monster lights, which
    // weather_default leaves at zero. A player, an item as worn and a part
    // opened alone (a player's) take the hero's [inferred: who is marked].
    constexpr i32 kMonster = 1, kItem = 8;
    const bool hero = adapter.PlayerClass() >= 0 || adapter.ActorType() == kItem || adapter.ActorType() < 0;
    table->SetHeroLights(hero);
    // Route B marks the same pixels [inferred: eType 1 is what stencil_actor calls a monster].
    table->SetActorStencil(hero ? 0x20 : adapter.ActorType() == kMonster ? 0x80 : 0);
    table->SetDruidForm(static_cast<u8>(adapter.Form()));
    table->SetGameLights(adapter.GameLights());
    return table;
}

} // namespace whiteout::flakes::renderer::profiles::diablo4
