#pragma once

// Diablo4Profile — the Diablo IV frame (D4_SUPPORT_PLAN.md P3.4).
//
// Diablo II Resurrected's frame with the game's temporal anti-aliasing in its
// SMAA's place (d4_antialiasing.h): the key light's shadow map
// (ShadowRule::D4) while the viewer's shadows are on, a linear float scene,
// one MRT G-buffer pass feeding GTAO, bloom and the game's own display
// transform (design §3.8, core/d4_display.h). The scene is unexposed, as the
// game's is: the tone map applies the exposure.

#include "core/render_profile.h"
#include "renderer/render_settings.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo4 {

using core::PassEntry;
using core::PassSlot;
using core::TargetBit;
using core::TargetBits;
using core::TargetDesc;
using core::TargetSlot;

class Diablo4Profile final : public core::IRenderProfile {
public:
    // Diablo IV metres -> renderer units. A framing constant, as Diablo III's
    // 17 is: the Barbarian (`barM_base00`, look 0) stands 1.7445 m, and 62.5
    // puts him at 109, where Diablo III's Barbarian lands — inside the 90-120
    // band the shared camera is fitted to.
    static constexpr f32 kD4UnitsToRendererUnits = 62.5f;

    explicit Diablo4Profile(RenderSettings& settings) : settings_(settings) {
        targets_ = {
            TargetDesc{TargetSlot::SceneColor, gfx::Format::R11G11B10_FLOAT, 1.0f},
            TargetDesc{TargetSlot::Depth, gfx::Format::D24_UNORM_S8_UINT, 1.0f},
            TargetDesc{TargetSlot::LinearDepth, gfx::Format::R32_FLOAT, 1.0f},
            TargetDesc{TargetSlot::Normal, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            TargetDesc{TargetSlot::ShadowMap, gfx::Format::D32_FLOAT, 1.0f},
            TargetDesc{TargetSlot::AmbientOcclusion, gfx::Format::R8G8B8A8_UNORM, 1.0f},
            TargetDesc{TargetSlot::Bloom, gfx::Format::R11G11B10_FLOAT, 0.5f},
            TargetDesc{TargetSlot::Backbuffer, gfx::Format::R8G8B8A8_UNORM, 1.0f},
        };
        passes_.push_back({PassSlot::ShadowMap,
                           [] { return false; }, // replaced via SetPassPredicate
                           0,
                           0,
                           TargetBit(TargetSlot::ShadowMap)});
        // Its own targets, which no other pass reads yet (P13 lights them).
        passes_.push_back(
            {PassSlot::D4GameGBuffer, [this] { return settings_.D4RouteB() || settings_.D4Module(); }, 0, 0, 0});
        passes_.push_back({PassSlot::GBuffer,
                           nullptr,
                           0,
                           TargetBit(TargetSlot::ShadowMap),
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth,
                                       TargetSlot::LinearDepth, TargetSlot::Normal})});
        passes_.push_back({PassSlot::TransparentScene,
                           nullptr,
                           TargetBit(TargetSlot::Depth),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        passes_.push_back({PassSlot::Gtao,
                           [this] { return settings_.AoEnabled(); },
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal}),
                           0,
                           TargetBits({TargetSlot::AmbientOcclusion, TargetSlot::SceneColor})});
        // Ahead of the distortion, as in the game's frame (`sub_140815090`).
        passes_.push_back({PassSlot::Antialias,
                           [this] { return settings_.GetD4Antialiasing() != RenderSettings::D4Antialiasing::Off; },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        // The effects that move the finished scene (D4GameScreenVectors), on the
        // unexposed colour the bloom and the tone map then read. The module alone
        // draws them.
        passes_.push_back({PassSlot::Distortion,
                           [this] { return settings_.D4Module() && settings_.D3DistortionEnabled(); },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth}),
                           0,
                           TargetBit(TargetSlot::SceneColor)});
        passes_.push_back({PassSlot::Bloom,
                           [this] { return settings_.BloomEnabled(); },
                           TargetBit(TargetSlot::SceneColor),
                           0,
                           TargetBits({TargetSlot::Bloom, TargetSlot::SceneColor})});
        passes_.push_back({PassSlot::Tonemap,
                           nullptr,
                           TargetBit(TargetSlot::SceneColor),
                           0,
                           TargetBit(TargetSlot::Backbuffer)});
        passes_.push_back({PassSlot::ImGui, nullptr, 0, 0, TargetBit(TargetSlot::Backbuffer)});
    }

    const char* Name() const override {
        return "Diablo4";
    }
    std::span<const PassEntry> Passes() const override {
        return passes_;
    }
    std::span<const TargetDesc> TargetSet() const override {
        return targets_;
    }
    gfx::Format SceneColorFormat() const override {
        return gfx::Format::R11G11B10_FLOAT;
    }
    bool LinearShading() const override {
        return true;
    }
    f32 WorldScale() const override {
        return kD4UnitsToRendererUnits;
    }
    core::ShadowRule Shadows() const override {
        return core::ShadowRule::D4;
    }
    core::TonemapRule Tonemap() const override {
        return core::TonemapRule::D4;
    }
    core::UnlitLightingModel UnlitLighting() const override {
        // What a geoset with no surface falls back to: it reads the normal, so
        // a wrong layout description is visible rather than flat white.
        return core::UnlitLightingModel::Lambert;
    }
    CoordSpace SourceSpace() const override {
        // +Z up, +X forward, left at +Y (measured: the Fallen Shaman's mouth
        // ahead of its head at +X, HP_leftHand at +Y), right-handed.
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

} // namespace whiteout::flakes::renderer::profiles::diablo4
