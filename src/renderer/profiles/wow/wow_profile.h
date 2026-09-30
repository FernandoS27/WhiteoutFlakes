#pragma once

// WowProfile — the World of Warcraft frame.
//
// Named for the game, not the format, matching Wc3SdProfile / Wc3HdProfile: a
// profile is a *frame*, and one game can ship more than one format over its
// lifetime (WoW alone went `.mdx` → `.m2`) while one format can serve more than
// one game (`.m3` is both StarCraft II and Heroes). The format axis lives on
// the adapter side — M2ModelAdapter, next to MdxModelAdapter.
//
// Reuses Wc3SdProfile's pass list verbatim: gamma, LDR, one colour target, one
// depth target. That is deliberate rather than lazy. At this stage WoW models
// render untextured white through UnlitShading, which needs no G-buffer, no
// GTAO and no tonemap, and picking the *simpler* of the two existing shapes is
// what keeps "the simple case stays simple" an acceptance test for
// IRenderProfile rather than an aspiration. Sc2HeroesProfile takes the HD shape
// (P10), so the two new profiles between them exercise both.
//
// What is genuinely this profile's own is WorldScale. A WoW creature is 2–5
// yards against camera constants sized in the hundreds; without this the model
// is a sub-pixel dot that a golden image cannot tell apart from a load failure.

#include "core/render_profile.h"
#include "renderer/profiles/wow/wow_shadow.h"
#include "renderer/render_settings.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::profiles::wow {

using core::PassEntry;
using core::PassSlot;
using core::TargetBit;
using core::TargetBits;
using core::TargetDesc;
using core::TargetSlot;

class WowProfile final : public core::IRenderProfile {
public:
    // WoW model units → renderer units. One WoW unit is 100 Warcraft III
    // units; StarCraft II and Heroes use the same ratio, which is why
    // Sc2HeroesProfile carries the same number rather than a second measured
    // one.
    //
    // This replaced a *framing* constant of 20, reverse-engineered from corpus
    // bounding boxes so models looked right against WC3's camera defaults
    // (kDefaultDistance = 350). That number made things look plausible and was
    // not the conversion — with auto-framing driving the camera off the actor's
    // own bounds, the real ratio is what belongs here and the framing takes
    // care of itself.
    static constexpr f32 kWowUnitsToRendererUnits = 100.0f;

    explicit WowProfile(RenderSettings& settings) : settings_(settings) {
        targets_ = {
            TargetDesc{TargetSlot::SceneColor, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            TargetDesc{TargetSlot::Depth, gfx::Format::D24_UNORM_S8_UINT, 1.0f},
            TargetDesc{TargetSlot::LinearDepth, gfx::Format::R32_FLOAT, 1.0f},
            // 12.1's prepass normals, BGRA8 under the default RenderFormat.
            TargetDesc{TargetSlot::Normal, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            // 12.1's light buffer, RGBA16F at full size.
            TargetDesc{TargetSlot::LightBuffer, gfx::Format::R16G16B16A16_FLOAT, 1.0f},
            TargetDesc{TargetSlot::Backbuffer, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            // 12.1's cascades, a Depth32Float array the shadow service sizes.
            TargetDesc{TargetSlot::ShadowMap, gfx::Format::D32_FLOAT, 1.0f},
            TargetDesc{TargetSlot::ShadowMask, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            // 12.1's AO, R16Unorm at full size.
            TargetDesc{TargetSlot::AmbientOcclusion, gfx::Format::R16_UNORM, 1.0f},
        };
        // 12.1's shadow map, first in its frame. It exists with the prepass, a
        // mode above 0 and shadow mapping on (`CWorld_UpdateLighting`,
        // M2_FLAGS_RE.md §5.1h).
        passes_.push_back({PassSlot::ShadowMap,
                           [&s = settings_] {
                               return s.WowDepthEffects() && WowShadowsEnabled(s.GetWowShadows());
                           },
                           0,
                           0,
                           TargetBit(TargetSlot::ShadowMap)});
        // 12.1's prepass, ahead of its opaque lists: the opaque surfaces lay the
        // depth, their class marks and the normal target (t13).
        passes_.push_back({PassSlot::Normals,
                           [&s = settings_] { return s.WowDepthEffects(); },
                           0,
                           0,
                           TargetBits({TargetSlot::Depth, TargetSlot::Normal})});
        // Its depth copy (t10), which exists while `DepthBasedOpacity` is on
        // (M2_FLAGS_RE.md §5.2). What reads it is soft only when it is there.
        passes_.push_back({PassSlot::DepthCopy,
                           [&s = settings_] { return s.WowDepthEffects(); },
                           TargetBit(TargetSlot::Depth),
                           0,
                           TargetBit(TargetSlot::LinearDepth)});
        // 12.1's ASSAO, after the prepass: only while the shadows are on and
        // `SSAO` is above 0 (`WorldRender_Setup`).
        passes_.push_back({PassSlot::Ssao,
                           [&s = settings_] {
                               return s.WowDepthEffects() &&
                                      WowAoEnabled(s.GetWowShadows(), s.WowSsao());
                           },
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal}),
                           0,
                           TargetBit(TargetSlot::AmbientOcclusion)});
        // 12.1's light buffer (t11): the `.m2` point lights from the copy and the
        // normals.
        passes_.push_back({PassSlot::LightBuffer,
                           [&s = settings_] { return s.WowDepthEffects(); },
                           TargetBits({TargetSlot::Depth, TargetSlot::LinearDepth,
                                       TargetSlot::Normal}),
                           0,
                           TargetBit(TargetSlot::LightBuffer)});
        // 12.1's shadow mask (t12): the cascades over the prepass, while the
        // shadow map exists.
        passes_.push_back({PassSlot::ShadowMask,
                           [&s = settings_] {
                               return s.WowDepthEffects() && WowShadowsEnabled(s.GetWowShadows());
                           },
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal,
                                       TargetSlot::ShadowMap}),
                           TargetBit(TargetSlot::AmbientOcclusion),
                           TargetBit(TargetSlot::ShadowMask)});
        // The opaque lists read the light buffer, the mask and the copy when the
        // prepass made them.
        passes_.push_back({PassSlot::OpaqueColor,
                           nullptr,
                           0,
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::LightBuffer,
                                       TargetSlot::ShadowMask}),
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth})});
        // 12.1's M2 box decals, projected through the copy onto what the
        // opaque pass marked in the stencil; without the copy there are none.
        passes_.push_back({PassSlot::Decals,
                           [&s = settings_] { return s.WowDepthEffects(); },
                           TargetBits({TargetSlot::Depth, TargetSlot::LinearDepth,
                                       TargetSlot::Normal, TargetSlot::LightBuffer}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        passes_.push_back({PassSlot::TransparentScene,
                           nullptr,
                           TargetBit(TargetSlot::Depth),
                           TargetBit(TargetSlot::LinearDepth),
                           TargetBit(TargetSlot::SceneColor)});
        // Refraction. Reads the finished scene colour and the scene depth and
        // writes the scene colour back — the same slot the client puts it in,
        // after opaque and alpha and before anything composites
        // (`CWorldSceneRender::Render` @0x10196d324). Conditional: the pass is
        // skipped outright unless a loaded model carries a refraction emitter,
        // so the predicate below is what keeps a plain scene paying nothing.
        passes_.push_back({PassSlot::Refraction,
                           nullptr,
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth}),
                           TargetBit(TargetSlot::LinearDepth),
                           TargetBit(TargetSlot::SceneColor)});
        passes_.push_back({PassSlot::ImGui, nullptr, 0, 0, TargetBit(TargetSlot::Backbuffer)});
    }

    const char* Name() const override {
        return "WoW";
    }
    std::span<const PassEntry> Passes() const override {
        return passes_;
    }
    std::span<const TargetDesc> TargetSet() const override {
        return targets_;
    }
    gfx::Format SceneColorFormat() const override {
        return gfx::Format::R8G8B8A8_UNORM;
    }
    bool LinearShading() const override {
        return false;
    }
    f32 WorldScale() const override {
        return kWowUnitsToRendererUnits;
    }
    core::UnlitLightingModel UnlitLighting() const override {
        // Per-pixel Blinn-Phong. Not WoW's shading — WoW's is a texture
        // combiner chain this phase has no materials for. It is here because
        // it reads the vertex normal, which is exactly the attribute the
        // pre-MeshBuffer upload path discarded: a wrong layout description
        // shows up as wrong shading, where flat white showed nothing.
        return core::UnlitLightingModel::BlinnPhong;
    }
    core::RibbonBehavior Ribbons() const override {
        // The one place the two ribbon runtimes are asked to differ. Everything
        // the MDX path already did — the interpolation blend, the edge count,
        // the `g*t^2` fall — was measured identical in WoW 6.0.1 and stays
        // shared; see core/ribbon_dialect.h for each divergence this selects.
        return core::RibbonBehavior::Wow();
    }
    core::ParticleBehavior Particles() const override {
        // Same relationship as Ribbons(): WoW's CParticleEmitter2 and WC3's are
        // the same emitter evolved — the emission accumulator, the pool, the
        // squirt burst and the cell math are shared, and only the divergences
        // in core/particle_dialect.h are selected here.
        return core::ParticleBehavior::Wow();
    }
    core::DrawSortRule DrawSort() const override {
        return core::DrawSortRule::M2;
    }
    core::ShadowRule Shadows() const override {
        return core::ShadowRule::Wow;
    }
    CoordSpace SourceSpace() const override {
        // Genuinely identity: World of Warcraft shares Warcraft III's axes
        // (+X forward, +Y left, +Z up), so nothing is rebased. StarCraft II is
        // the one that diverges — see Sc2HeroesProfile.
        return CoordSpace::Blizzard;
    }
    std::span<shading::IShadingModel* const> ShadingModels() const override {
        return models_;
    }
    void SetShadingModels(std::vector<shading::IShadingModel*> models) {
        models_ = std::move(models);
    }
    void SetPassPredicate(PassSlot slot, std::function<bool()> pred) {
        for (auto& e : passes_) {
            if (e.slot == slot)
                e.condition = pred;
        }
    }

private:
    RenderSettings& settings_;
    std::vector<PassEntry> passes_;
    std::vector<TargetDesc> targets_;
    std::vector<shading::IShadingModel*> models_;
};

} // namespace whiteout::flakes::renderer::profiles::wow
