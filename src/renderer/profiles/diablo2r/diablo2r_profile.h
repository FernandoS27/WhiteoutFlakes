#pragma once

// Diablo2rProfile — the Diablo II Resurrected frame.
//
// Named for the game, as Diablo3Profile is; the format axis lives on the
// adapter (D2rModelAdapter). Shaped on Wc3HdProfile: D2R is a PBR game whose
// colour maps are sRGB (texture format 62) and whose shading is linear, so the
// frame is HD's — a float scene, one MRT G-buffer pass feeding GTAO, bloom and
// a tonemap — behind the game's key-light shadow map (ShadowRule::D2r), which
// the scene pass samples while the viewer's shadows are on.

#include "core/render_profile.h"
#include "renderer/render_settings.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo2r {

using core::PassEntry;
using core::PassSlot;
using core::TargetBit;
using core::TargetBits;
using core::TargetDesc;
using core::TargetSlot;

class Diablo2rProfile final : public core::IRenderProfile {
public:
    // Diablo II Resurrected units (feet) -> renderer units. A framing constant,
    // as Diablo III's 17 is: the Barbarian stands 7.57 ft (the lowest vertex of
    // `legs_hvy` to the top of `head`), and 14.4 puts him at 109, where Diablo
    // III's 6.4-unit Barbarian lands at 17 — inside the 90-120 band the shared
    // camera is fitted to.
    static constexpr f32 kD2rUnitsToRendererUnits = 14.4f;

    explicit Diablo2rProfile(RenderSettings& settings) : settings_(settings) {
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
        // The game's SMAA, where it runs: after the transparents, before bloom.
        passes_.push_back({PassSlot::Antialias,
                           [this] {
                               return settings_.GetD2rAntialiasing() !=
                                      RenderSettings::D2rAntialiasing::Off;
                           },
                           TargetBits({TargetSlot::SceneColor, TargetSlot::LinearDepth}),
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
        return "Diablo2r";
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
    core::ShadowRule Shadows() const override {
        return core::ShadowRule::D2r;
    }
    core::TonemapRule Tonemap() const override {
        // The game's own SDR display transform, not Reforged's ACES fit, which
        // lifts a mid grey by half again (d2r_tonemap.slang).
        return core::TonemapRule::D2r;
    }
    f32 WorldScale() const override {
        return kD2rUnitsToRendererUnits;
    }
    core::UnlitLightingModel UnlitLighting() const override {
        // What a geoset with no surface falls back to: it reads the normal, so
        // a wrong layout description is visible rather than flat white.
        return core::UnlitLightingModel::Lambert;
    }
    CoordSpace SourceSpace() const override {
        // The adapter's basis node turns Maya's Y-up into Z-up, +X forward, so
        // the vertices arrive in Warcraft III's own axes (d2r_model_adapter.h).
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

} // namespace whiteout::flakes::renderer::profiles::diablo2r
