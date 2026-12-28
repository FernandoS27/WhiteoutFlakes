#pragma once

// Sc2HeroesProfile — the StarCraft II / Heroes of the Storm frame.
//
// One profile, two games, because they ship the same format through the same
// frame. Named for the games rather than the format for the same reason
// WowProfile is: a profile is a *frame*, and the format name belongs on the
// adapter (M3ModelAdapter, next to M2ModelAdapter and MdxModelAdapter).
//
// Reuses Wc3HdProfile's shape — linear shading, an HDR scene target, one MRT
// G-buffer pass, and a tonemap that is not optional — where WowProfile copies
// SD's. That split is the point: between them the two new profiles exercise
// both existing frame shapes, so "the abstraction fits a second game" is
// checked against the complicated case as well as the simple one.
//
// Consequence, stated up front because it changes what the gate asserts: the
// P10 golden is *tonemapped* white, not #FFFFFF. A scene value of 1.0 through
// the tonemap and bloom chain does not land at 1.0. That is why the definition
// of done says "flat untextured constant colour" rather than "white".

#include "core/render_profile.h"
#include "renderer/render_settings.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

using core::PassEntry;
using core::PassSlot;
using core::TargetBit;
using core::TargetBits;
using core::TargetDesc;
using core::TargetSlot;

class Sc2HeroesProfile final : public core::IRenderProfile {
public:
    // SC2 model units → renderer units. One SC2 unit is 100 Warcraft III
    // units — the same ratio World of Warcraft uses, so this is deliberately
    // the same number as WowProfile::kWowUnitsToRendererUnits rather than an
    // independently measured one.
    //
    // Replaced a framing constant of 30 that had been fitted to corpus
    // bounding boxes (Zealot 1.59 units, Marine 4.06, Thor 12.08) so infantry
    // landed near WC3's 90–120 range. That made models look right against a
    // fixed camera and was not the conversion.
    static constexpr f32 kSc2UnitsToRendererUnits = 100.0f;

    /// The game's. R11G11B10_FLOAT steps by whole display levels in the dark
    /// half of this gamma-space scene, so gradients band and a background
    /// colour does not come back.
    static constexpr gfx::Format kSceneFormat = gfx::Format::R16G16B16A16_FLOAT;

    explicit Sc2HeroesProfile(RenderSettings& settings) : settings_(settings) {
        targets_ = {
            TargetDesc{TargetSlot::SceneColor, kSceneFormat, 1.0f},
            TargetDesc{TargetSlot::Depth, gfx::Format::D24_UNORM_S8_UINT, 1.0f},
            TargetDesc{TargetSlot::LinearDepth, gfx::Format::R32_FLOAT, 1.0f},
            TargetDesc{TargetSlot::Normal, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            // The M3 sidecar's fourth attachment. Declaring this slot is what
            // makes SceneExtraRtvFormats answer 3 for this profile — the WC3
            // frames never declare it and keep their attachment count.
            TargetDesc{TargetSlot::GBufferDiffuse, gfx::Format::R32G32_FLOAT, 1.0f},
            TargetDesc{TargetSlot::AmbientOcclusion, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            TargetDesc{TargetSlot::Bloom, gfx::Format::R16G16B16A16_FLOAT, 0.25f},
            TargetDesc{TargetSlot::ShadowMap, gfx::Format::D32_FLOAT, 1.0f},
            // (key shadow, AO): the screen mask the M3 material reads at t12.
            TargetDesc{TargetSlot::ShadowMask, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            TargetDesc{TargetSlot::Backbuffer, gfx::Format::R8G8B8A8_UNORM, 1.0f},
        };
        // The G-buffer pass declares all five attachments even though only
        // M3StandardShading's MRT permutation fills the last three — the
        // declaration describes the *pass*, and Emits is where "this model
        // fills them" is stated per model. That is why an unlit fallback
        // actor coexists: its PSO declares the same attachment count and
        // masks the extra writes.
        // The prepass and the screen mask (SC2_RENDER_PLAN.md D7): the opaque
        // surfaces' depth and normal, the game's AO from them (in Gtao's slot),
        // the key light's cascade, and the mask both reach the material
        // through. The game computes AO and shadow ahead of its forward pass,
        // so they scale the ambient, fill and key lights alone. The predicates
        // are the pipeline's.
        passes_.push_back({PassSlot::Normals,
                           [] { return false; },
                           0,
                           0,
                           TargetBits({TargetSlot::Depth, TargetSlot::LinearDepth,
                                       TargetSlot::Normal})});
        passes_.push_back({PassSlot::Gtao,
                           [] { return false; },
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal}),
                           0,
                           TargetBit(TargetSlot::AmbientOcclusion)});
        passes_.push_back({PassSlot::ShadowMap,
                           [] { return false; },
                           0,
                           0,
                           TargetBit(TargetSlot::ShadowMap)});
        passes_.push_back({PassSlot::ShadowMask,
                           [] { return false; },
                           TargetBit(TargetSlot::LinearDepth),
                           TargetBits({TargetSlot::AmbientOcclusion, TargetSlot::ShadowMap}),
                           TargetBit(TargetSlot::ShadowMask)});
        passes_.push_back({PassSlot::GBuffer,
                           nullptr,
                           0,
                           TargetBit(TargetSlot::ShadowMask),
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth,
                                       TargetSlot::LinearDepth, TargetSlot::Normal,
                                       TargetSlot::GBufferDiffuse})});
        passes_.push_back({PassSlot::TransparentScene,
                           nullptr,
                           TargetBit(TargetSlot::Depth),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // The M3 deferred local-light pass (M3_SIMPLE_MATERIAL_DESIGN §4):
        // reads the sidecar, adds onto SceneColor. Unconditional in the
        // declaration — the dispatch self-gates on collected lights — which
        // also keeps ValidateProfile's conditional-writer rule trivially
        // satisfied. The scene pass runs the lights in its break after the
        // opaques (SC2_RENDER_PLAN.md D5), so the transparents never take the
        // opaque surface's light, and this slot then has nothing left; it
        // lights only on a backend that cannot resume the pass.
        passes_.push_back({PassSlot::DeferredLights,
                           nullptr,
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal,
                                       TargetSlot::GBufferDiffuse}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // A DIS_ (heat haze) bends the finished scene through D3's distortion
        // buffer and resolve. The predicate is the pipeline's.
        passes_.push_back({PassSlot::Distortion,
                           [] { return false; },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // A model camera's lens (psdof.fx). The predicate is the pipeline's.
        passes_.push_back({PassSlot::Dof,
                           [] { return false; },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::LinearDepth}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // Nothing to draw without a lit flare, which the pass finds out itself.
        passes_.push_back({PassSlot::LensFlares,
                           nullptr,
                           TargetBit(TargetSlot::SceneColor),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // hdr.fx's, ahead of the tone curve. The predicate is the pipeline's.
        passes_.push_back({PassSlot::Bloom,
                           [this] { return settings_.Sc2BloomEnabled(); },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::LinearDepth}),
                           0,
                           TargetBit(TargetSlot::Bloom)});
        passes_.push_back({PassSlot::Tonemap,
                           nullptr,
                           TargetBit(TargetSlot::SceneColor),
                           0,
                           TargetBit(TargetSlot::Backbuffer)});
        passes_.push_back({PassSlot::ImGui, nullptr, 0, 0, TargetBit(TargetSlot::Backbuffer)});
    }

    const char* Name() const override {
        return "Sc2Heroes";
    }
    std::span<const PassEntry> Passes() const override {
        return passes_;
    }
    std::span<const TargetDesc> TargetSet() const override {
        return targets_;
    }
    gfx::Format SceneColorFormat() const override {
        return kSceneFormat;
    }
    bool LinearShading() const override {
        return true;
    }
    // The game shades in gamma space (SC2_RENDER_PLAN.md U1): CorrectGamma is
    // off on every shipped rig, no shipped .fx decodes sRGB, and the Filmic
    // operator linearises its own input.
    bool DecodesSrgbColors() const override {
        return false;
    }
    f32 WorldScale() const override {
        return kSc2UnitsToRendererUnits;
    }
    core::DrawSortRule DrawSort() const override {
        return core::DrawSortRule::Sc2;
    }
    core::TonemapRule Tonemap() const override {
        return core::TonemapRule::Sc2;
    }
    core::ShadowRule Shadows() const override {
        return core::ShadowRule::Sc2;
    }
    core::BloomRule Bloom() const override {
        return core::BloomRule::Sc2;
    }
    core::UnlitLightingModel UnlitLighting() const override {
        // Per-pixel Lambert — the diffuse half of WoW's Blinn-Phong, chosen
        // so the two profiles are distinguishable at a glance. Same purpose:
        // it reads the normal, so the `.m3` layout description is either
        // right or visibly wrong. Not SC2's shading model.
        return core::UnlitLightingModel::Lambert;
    }
    CoordSpace SourceSpace() const override {
        // The one profile that is not renderer-native. StarCraft II and Heroes
        // author −Y forward / +X left (3ds Max's axes, which their exporter
        // kept), where Warcraft III and WoW use +X forward / +Y left — a 90°
        // yaw. Applied on the actor transform, not baked into the vertices,
        // because an `.m3` reaches the GPU as a verbatim MeshBuffer with no
        // CPU-side copy left to rotate.
        return CoordSpace::Sc2;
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

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
