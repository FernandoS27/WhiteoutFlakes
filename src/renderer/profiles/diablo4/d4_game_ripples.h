#pragma once

// D4GameRipples — the rings on the water (D4_VFX_PLAN.md V9).
//
// The game keeps no simulation of them. Each frame it clears a field of
// heights ("WaterSimRT") and draws layer 5's particles into it from straight
// above ("Ripple layer", `sub_140C90970`), over a square of ground around the
// view's focus point. The water then reads the field (engine slot 20, placed by
// CBStatic 33) and differences it into a normal.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "whiteout/flakes/types.h"

#include <functional>

namespace whiteout::flakes::renderer::profiles::diablo4 {

class D4GameRipples {
public:
    /// The field's side in game units (`sub_14070C2D0`), and its texels at
    /// WaterSimQuality 1, the game's default.
    static constexpr f32 kSide = 24.0f;
    static constexpr i32 kTexels = 2048;

    /// @param device the device, asked at each use: it can come and go.
    explicit D4GameRipples(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}
    D4GameRipples(const D4GameRipples&) = delete;
    D4GameRipples& operator=(const D4GameRipples&) = delete;

    /// @brief Destroy the field while the device is alive.
    void ReleaseGpu();

    /// @brief The camera the field is drawn by, in game units: above @p focus,
    ///        looking straight down with +y up, orthographic.
    static void CameraOver(const Vector3f& focus, Matrix44f& view, Matrix44f& projection);
    /// @brief CBStatic 33 of the field around @p focus: a texel's step in uv,
    ///        one over the side, and the centre.
    static Vector4f PlaceOf(const Vector3f& focus) {
        return {1.0f / static_cast<f32>(kTexels), 1.0f / kSide, focus.x, focus.y};
    }

    /// @brief Open the field, cleared flat; false, with no pass begun, when it
    ///        cannot.
    bool Begin();
    /// @brief What a draw between Begin and End writes to.
    static D4ParticleTargets Targets() {
        return {.rtv = kFormat};
    }
    void End();
    /// The field as the last Begin and End left it.
    gfx::TextureHandle Field() const {
        return field_;
    }

private:
    static constexpr gfx::Format kFormat = gfx::Format::R8_UNORM;

    std::function<gfx::IGFXDevice*()> device_;
    gfx::TextureHandle field_ = gfx::TextureHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
