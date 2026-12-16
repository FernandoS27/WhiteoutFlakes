#pragma once

// ============================================================================
// D4EffectLight — one Diablo IV effect light over its life (plan P7.5).
//
// `Light_EvalStateParams` (0x140CB9760) each frame: the state's paths at the
// light's age, the colour linearised (pow 2.2), the intensity normalised by
// the shape's solid angle and flickered. Placement is the owner's; what the
// deferred programs (`gbuffer_light_point`, `_spot`, `_capsule`) do with the
// result is d4_standard.slang's D4LocalLight. See D4_SUPPORT_PLAN.md §9 (P7).
// ============================================================================

#include "renderer/particle/d4/d4_path.h"
#include "whiteout/flakes/types.h"

#include <memory>

namespace whiteout::flakes::renderer::effects {

/// A LightDefinition as the runtime reads it (io::BuildD4LightDesc).
struct D4LightDesc {
    i32 type = 1; ///< 0 directional, 1 point, 2 spot, 3 capsule
    u32 instanceFlags = 0; ///< tInstanceData's dwFlags: 0x800 lives until its outro
    u32 affectsFlags = 0;  ///< dwAffectsFlags: 0x2 keeps the intensity unnormalised
    f32 systemDuration = 0.0f;
    f32 outroDuration = 0.0f;
    f32 flickerAmount[2] = {0.0f, 0.0f}; ///< DT_RANGE: base, spread
    f32 flickerDelay[2] = {0.0f, 0.0f};
    bool inverseSquared = true;
    particle::d4::Path radius, sourceRadius, softRadius, falloffBias, width;
    particle::d4::Path hotspot, falloff, exponent, color, intensity;
};

/// What one light shades with, in metres, before it is placed.
struct D4LightParams {
    i32 type = 1;
    /// Linear, times the intensity, its normalisation and the flicker.
    Vector3f color{0.0f, 0.0f, 0.0f};
    f32 radius = 0.0f;
    f32 sourceRadius = 0.0f;
    f32 softRadius = 0.0f;
    f32 falloffBias = 0.0f;
    f32 halfWidth = 0.0f;
    f32 exponent = 0.0f; ///< 0: the inverse square
    f32 cosOuter = -2.0f;
    f32 cosInner = 1.0f;
};

/// A light's path randoms (`sub_140CB9450`): eleven uniform draws off the
/// game's stream when it is made, six of which the state reads. The
/// exponent's is the constructor's 1.0.
struct D4LightRandoms {
    f32 radius = 0.0f, sourceRadius = 0.0f, softRadius = 0.0f, width = 0.0f, hotspot = 0.0f;
    f32 shared = 0.0f; ///< the falloff bias's, the falloff's, the colour's and the intensity's
};
D4LightRandoms DrawD4LightRandoms(particle::d4::MwcRng& stream);

/// `Light_EvalStateParams`' block (the light's +0x114), as far as the shading
/// reads it.
struct D4LightState {
    f32 radius = 0.0f, sourceRadius = 0.0f, softRadius = 0.0f, falloffBias = 0.0f;
    f32 halfWidth = 0.0f, exponent = 0.0f, hotspot = 0.0f, falloff = 0.0f;
    Vector3f linear{0.0f, 0.0f, 0.0f}; ///< pow(c / 255, 2.2)
    f32 intensity = 0.0f;
};

/// @brief `Light_EvalStateParams` (0x140CB9760) with no light group preset,
///        sun factor, fade mode or gameplay gate: @p d's paths at @p c on
///        @p r, the radii times @p scale, the intensity normalised and times
///        (@p flicker + 1).
D4LightState EvalD4LightState(const D4LightDesc& d, const particle::d4::EvalCtx& c, const D4LightRandoms& r, f32 scale,
                              f32 flicker);

/// @brief Its flicker at scene time @p now: past @p next, a new amount keyed
///        on light @p id and the clock in ms, and a new delay off @p stream;
///        before it, @p flicker decays by 0.9^@p dt.
void StepD4LightFlicker(const D4LightDesc& d, u32 id, f32 now, f32 dt, particle::d4::MwcRng& stream, f32& next,
                        f32& flicker);

/// A light placed in the world, as the shading takes it: its lengths stay in
/// the game's metres, its place is in renderer units.
struct D4WorldLight {
    D4LightParams params;
    Vector3f position{0.0f, 0.0f, 0.0f};
    Vector3f axis{1.0f, 0.0f, 0.0f}; ///< a spot's direction, a capsule's segment
    f32 unitsPerMetre = 1.0f;
};

class D4EffectLight {
public:
    /// The game's `lo` seed for the flicker's hash is the light's id; @p seed
    /// stands for it and for the draws of the global stream. @p scalar is its
    /// event's `vecScalar`, scalar inputs 1 and 2.
    D4EffectLight(std::shared_ptr<const D4LightDesc> desc, u32 seed, Vector2f scalar = {1.0f, 1.0f});

    /// @brief Age by @p dt at scene time @p now (seconds): the flicker's
    ///        redraw and decay, the outro's clock.
    void Tick(f32 dt, f32 now);
    void Outro();
    bool Finished() const;

    /// @brief The state now, its lengths times @p scale (the attachment's).
    D4LightParams Eval(f32 scale) const;

    const D4LightDesc& Desc() const {
        return *desc_;
    }

private:
    particle::d4::EvalCtx Ctx() const;

    std::shared_ptr<const D4LightDesc> desc_;
    u32 seed_ = 0;
    Vector2f scalar_{1.0f, 1.0f};
    particle::d4::MwcRng rng_;
    D4LightRandoms randoms_;
    f32 age_ = 0.0f;
    bool outro_ = false;
    f32 outroAge_ = 0.0f;
    f32 nextFlicker_ = -1.0f;
    f32 flicker_ = 0.0f; ///< minus the drawn amount, decaying toward 0
};

} // namespace whiteout::flakes::renderer::effects
