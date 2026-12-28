#pragma once

// OverwatchProfile — the Overwatch frame.
//
// Overwatch is a PBR game whose colour maps are sRGB and whose shading is
// linear, so the frame is a float scene behind the key light's shadow map, then
// bloom and the game's own tonemap. Its solid surfaces go through a G-buffer
// (ow_gbuffer.h), which the scene pass lights before it draws the rest; that pass
// feeds GTAO.

#include "core/render_profile.h"
#include "renderer/render_settings.h"

#include <functional>
#include <vector>

namespace whiteout::flakes::renderer::profiles::overwatch {

using core::PassEntry;
using core::PassSlot;
using core::TargetBit;
using core::TargetBits;
using core::TargetDesc;
using core::TargetSlot;

class OverwatchProfile final : public core::IRenderProfile {
public:
    // Overwatch units (metres) -> renderer units: Tracer, 1.68 m with the
    // hair, stands 101 tall, inside the 90-120 band the shared camera is
    // fitted to.
    static constexpr f32 kMetresToRendererUnits = 60.0f;

    explicit OverwatchProfile(RenderSettings& settings) : settings_(settings) {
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
                           0, 0, TargetBit(TargetSlot::ShadowMap)});
        passes_.push_back({PassSlot::OwGBuffer, nullptr, 0, 0, 0});
        passes_.push_back({PassSlot::GBuffer, nullptr, 0, TargetBit(TargetSlot::ShadowMap),
                           TargetBits({TargetSlot::SceneColor, TargetSlot::Depth,
                                       TargetSlot::LinearDepth, TargetSlot::Normal})});
        passes_.push_back({PassSlot::TransparentScene, nullptr, TargetBit(TargetSlot::Depth), 0,
                           TargetBit(TargetSlot::SceneColor)});
        passes_.push_back({PassSlot::Gtao, [this] { return settings_.AoEnabled(); },
                           TargetBits({TargetSlot::LinearDepth, TargetSlot::Normal}), 0,
                           TargetBits({TargetSlot::AmbientOcclusion, TargetSlot::SceneColor})});
        passes_.push_back({PassSlot::Bloom, [this] { return settings_.BloomEnabled(); },
                           TargetBit(TargetSlot::SceneColor), 0,
                           TargetBits({TargetSlot::Bloom, TargetSlot::SceneColor})});
        passes_.push_back({PassSlot::Tonemap, nullptr, TargetBit(TargetSlot::SceneColor), 0,
                           TargetBit(TargetSlot::Backbuffer)});
        passes_.push_back({PassSlot::ImGui, nullptr, 0, 0, TargetBit(TargetSlot::Backbuffer)});
    }

    const char* Name() const override {
        return "Overwatch";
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
        return core::ShadowRule::Ow;
    }
    core::TonemapRule Tonemap() const override {
        return core::TonemapRule::Ow;
    }
    f32 WorldScale() const override {
        return kMetresToRendererUnits;
    }
    core::UnlitLightingModel UnlitLighting() const override {
        // What a geoset with no surface falls back to: it reads the normal, so
        // a wrong layout description is visible rather than flat white.
        return core::UnlitLightingModel::Lambert;
    }
    CoordSpace SourceSpace() const override {
        // The adapter's basis node turns the game's Y-up into Z-up, +X forward
        // (ow_model_adapter.h).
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

} // namespace whiteout::flakes::renderer::profiles::overwatch
