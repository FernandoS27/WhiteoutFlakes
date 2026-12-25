#pragma once

// D4SurfaceTable — what each Diablo IV geoset draws with (P5.3).
//
// One surface per geoset (a LOD-0 sub-object), its index the geoset's: the
// block of the material its look draws (d4_material_block.h), which the adapter
// builds, with the block's bindings as texture indices. After them all, one for
// each later pass the game draws a geoset's material with, in pass order.

#include "core/surface_table.h"
#include "core/surface_vocabulary.h"
#include "renderer/profiles/diablo4/d4_actor_appearance.h"
#include "renderer/particle/d4/d4_material_anim.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/profiles/diablo4/d4_persona.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {
class D4ModelAdapter;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4GameLightPrograms;
struct D4GameMaterial;
struct D4GameSkin;

struct D4Surface {
    D4Family family = D4Family::NotDrawn;
    D4MaterialData data{};
    /// D4MaterialBlock::uvSlots.
    std::array<i32, kD4MapCount + 1> uvSlots{};
    /// Its material's animation (D4SurfaceTable::MotionOf); -1 for one at rest.
    i32 motion = -1;
    /// Each binding's texture as an index into the adapter's GetTextures(); -1 for none.
    std::array<i32, kD4Bindings> textures{};
    core::BlendClass blend = core::BlendClass::Opaque;
    /// This surface is a geoset's material under a later pass of its shader.
    bool later = false;
    /// A geoset's own surface: those of its later passes, as a run of the table.
    u32 laterBegin = 0, laterCount = 0;
    /// The VFX family's own blend and depth write.
    D4Blend passBlend;
    bool depthWrite = true;
    /// Its place in the transparent queue (D4TransparentPlane), and for one
    /// that sorts from its actor's place (D4MaterialBlock::fromActor), its order
    /// among the actor's: by shader, then by pass.
    i32 plane = 0;
    bool fromActor = false;
    i16 order = 0;
    /// The vectors its pass draws instead of a colour; None for a surface of the scene.
    D4VectorLayer vectors = D4VectorLayer::None;
    /// A VFX pass in layer 0, 2, 27 or a vector layer, a later VFX one, or a GBufferBlend one: the
    /// module (or, for GBufferBlend, the game's programs) draws it or nothing does.
    bool moduleOnly = false;
    /// Another pass of its geoset draws in the game's units (forward, or in a
    /// blend layer) and tests against its depth: LESS under the hair, EQUAL or
    /// LESS_EQUAL over a body. The G-buffer pass then lays it in them too, since
    /// the viewer's round to another depth.
    bool inGameUnits = false;
    /// Its shader casts (D4MaterialBlock::castsShadow): a GBufferBlend surface
    /// enters the shadow maps only then.
    bool castsShadow = false;
    /// Drawn with no culling: its pass's, or its look entry's.
    bool twoSided = false;
    /// The look entry's two-sided bit (SOA dwFlags 0x2), which route B's
    /// programs also read (CBAppearance [10].y).
    bool lookTwoSided = false;
    std::string shader;
    /// A player piece's slot dye (P8.5); none draws with the actor's.
    std::optional<D4ActorAppearance> dye;
    /// Route B's programs, and its pixel then vertex program's textures as
    /// indices into GetTextures(); null when route A draws the surface.
    std::shared_ptr<const D4GameMaterial> game;
    std::vector<i32> gameTextures;
    std::vector<i32> gameVsTextures;
    /// The same for its depth pre-pass.
    std::vector<i32> gameDepthTextures;
    std::vector<i32> gameDepthVsTextures;
    /// The geoset by the game's segments; null when a palette passes 128 bones.
    std::shared_ptr<const D4GameSkin> gameSkin;
};

class D4SurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::D4;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }
    const D4Surface* Surface(u32 i) const {
        return i < surfaces_.size() ? &surfaces_[i] : nullptr;
    }
    std::vector<D4Surface>& Surfaces() {
        return surfaces_;
    }
    /// The actor's dyes, which every surface without its own draws with.
    const D4ActorAppearance& Appearance() const {
        return appearance_;
    }
    /// What surface @p s draws with: its slot's dye, else the actor's.
    const D4ActorAppearance& AppearanceOf(const D4Surface& s) const {
        return s.dye ? *s.dye : appearance_;
    }
    /// Have @p desc run on this actor: its D4Surface::motion. Surfaces of one
    /// material share it.
    i32 AddAnimation(const std::shared_ptr<const particle::d4::MaterialAnimDesc>& desc);
    /// Its materials' animations on to @p clock, the scene's seconds. A clock
    /// that ran back starts them over; @p seed is the actor's.
    void Animate(u32 seed, f32 clock);
    /// What moves of @p s's material this frame; null for one at rest.
    const particle::d4::MaterialMotion* MotionOf(const D4Surface& s) const {
        return s.motion >= 0 ? animations_[static_cast<usize>(s.motion)].run.Motion() : nullptr;
    }
    void SetAppearance(const D4ActorAppearance& a) {
        appearance_ = a;
    }
    /// Whether the weather's hero direct lights reach the actor.
    bool HeroLights() const {
        return heroLights_;
    }
    void SetHeroLights(bool on) {
        heroLights_ = on;
    }
    /// Whether its monster direct lights do.
    bool MonsterLights() const {
        return (actorStencil_ & 0x80) != 0;
    }
    /// Where the point light a player carries hangs, in the model's metres;
    /// nullopt for an actor that carries none.
    const std::optional<Vector3f>& PlayerLight() const {
        return playerLight_;
    }
    void SetPlayerLight(const Vector3f& place) {
        playerLight_ = place;
    }
    /// The bits route B's draws add to their stencil reference: 0x20 a hero,
    /// 0x80 a monster, 0 anything else (D4_ROUTE_B_PLAN.md §10.1).
    u8 ActorStencil() const {
        return actorStencil_;
    }
    void SetActorStencil(u8 bits) {
        actorStencil_ = bits;
    }
    /// A druid's form (0 human, 1 bear, 2 wolf), which CBActor [62].x carries.
    u8 DruidForm() const {
        return druidForm_;
    }
    void SetDruidForm(u8 form) {
        druidForm_ = form;
    }
    /// A mesh particle's values (ChildModelEvent::d4Values, d4Fade): instance
    /// rows 16 and 17. Any other actor keeps ActorGfx_Init_q's.
    const Vector4f& EffectValues() const {
        return effectValues_;
    }
    const Vector4f& EffectFade() const {
        return effectFade_;
    }
    void SetEffect(const Vector4f& values, const Vector4f& fade) {
        effectValues_ = values;
        effectFade_ = fade;
    }
    /// A player's body colours, over every surface's rows; null for none.
    const D4Persona* Persona() const {
        return persona_.get();
    }
    /// Its texture @p t as an index into the adapter's GetTextures(); -1 for none.
    i32 PersonaTexture(D4PersonaTexture t) const {
        return t == D4PersonaTexture::None ? -1 : personaTextures_[static_cast<usize>(t)];
    }
    /// The texture to draw where a program reads the adapter's @p index: the
    /// skin's own colour in place of its material's.
    i32 SkinTexture(i32 index) const {
        for (const auto& [from, to] : skinTextures_)
            if (from == index)
                return to;
        return index;
    }
    void SetPersona(std::shared_ptr<const D4Persona> persona, const std::array<i32, kD4PersonaTextures>& textures,
                    std::vector<std::pair<i32, i32>> skin) {
        persona_ = std::move(persona);
        personaTextures_ = textures;
        skinTextures_ = std::move(skin);
    }
    /// Route B's light programs, the install's (P13); null when route B is off.
    const std::shared_ptr<const D4GameLightPrograms>& GameLights() const {
        return gameLights_;
    }
    void SetGameLights(std::shared_ptr<const D4GameLightPrograms> lights) {
        gameLights_ = std::move(lights);
    }

private:
    struct Animation {
        std::shared_ptr<const particle::d4::MaterialAnimDesc> desc;
        particle::d4::MaterialAnim run;
    };
    std::vector<D4Surface> surfaces_;
    std::vector<Animation> animations_;
    f32 animStart_ = 0.0f;           ///< The clock their age counts from
    std::optional<f32> animClock_;   ///< The clock they stand at; none before the first frame
    D4ActorAppearance appearance_ = D4ActorAppearance::Off();
    bool heroLights_ = false;
    std::optional<Vector3f> playerLight_;
    u8 actorStencil_ = 0;
    u8 druidForm_ = 0;
    Vector4f effectValues_{1.0f, 1.0f, 1.0f, 0.0f};
    Vector4f effectFade_{1.0f, 1.0f, 1.0f, 0.0f};
    std::shared_ptr<const D4GameLightPrograms> gameLights_;
    std::shared_ptr<const D4Persona> persona_;
    std::array<i32, kD4PersonaTextures> personaTextures_{-1, -1, -1, -1};
    std::vector<std::pair<i32, i32>> skinTextures_;
};

/// @brief One surface per geoset of @p adapter, in geoset order, then their later passes'.
/// Where a player's light hangs on a model with no `HP_light`, in metres.
inline constexpr Vector3f kD4PlayerLightPlace{0.0f, 0.0f, 2.5f};

std::unique_ptr<D4SurfaceTable> BuildD4SurfaceTable(const io::D4ModelAdapter& adapter);

/// @brief @p adapter's colours again (D4ModelAdapter::SetColours): each slot's
///        dye and the body's, on the table built from it.
void RefreshD4Colours(D4SurfaceTable& table, const io::D4ModelAdapter& adapter);

} // namespace whiteout::flakes::renderer::profiles::diablo4
