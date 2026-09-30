#pragma once

// ============================================================================
// WowSunQueryService — World of Warcraft 12.1's sun query
// (`SkyCelestial_RunOcclusionQuery` 0x1434856D0, M2_FLAGS_RE.md §5.1f): how
// much of a square at the sky's sun body nothing was drawn over. The gfx layer
// has no occlusion query, so a compute pass counts it over the depth copy
// (`wow_sun_count.slang`), read back through a ring a few frames late, where
// 12.1 takes its query's result whenever it is ready.
// ============================================================================

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <array>

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief The query's square on screen: its corners in pixels, in 12.1's draw
///        order ((−½, ½), (½, ½), (−½, −½), (½, −½) of the body's size), and
///        its measure `|Δx₀₁·Δy₀₂|`. Not valid while a corner is behind the eye.
struct WowSunQuad {
    std::array<Vector2f, 4> corner{};
    f32 area = 0.0f;
    bool valid = false;
};

/// @brief The square for the sun body 12 yd from @p eye along @p direction
///        (WowSunBodyDirection), @p size yards across (WowSunBodySize) and
///        facing along the view's forward axis. @p view is world → view and
///        @p viewProj world → clip, in renderer units, for a target of @p width
///        × @p height.
WowSunQuad WowSunQuadFor(const Matrix44f& view, const Matrix44f& viewProj, const Vector3f& eye,
                         f32 unitsPerYard, const Vector3f& direction, f32 size, i32 width, i32 height);

/// @brief The raw visibility of a count: @p passed over @p area, at most 1, and
///        0 for an area of a pixel or less.
f32 WowSunVisibilityOf(u32 passed, f32 area);

class WowSunQueryService {
public:
    /// Frames between a count and its read.
    static constexpr u32 kRing = 4;

    WowSunQueryService() = default;
    WowSunQueryService(const WowSunQueryService&) = delete;
    WowSunQueryService& operator=(const WowSunQueryService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// @brief Counts @p quad's pixels of @p depthCopy at or past @p farDepth,
    ///        outside any render pass, or records a frame with nothing on
    ///        screen. Returns the raw visibility of the count @ref kRing frames
    ///        old: 0 before there is one, and on a device that cannot count.
    f32 Run(gfx::IGFXCommandList* cmd, const WowSunQuad& quad, gfx::TextureHandle depthCopy, f32 farDepth,
            i32 width, i32 height);

private:
    struct Slot {
        gfx::BufferHandle readback = gfx::BufferHandle::Invalid;
        f32 area = 0.0f; ///< 0: nothing was counted
    };
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle cs_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle params_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle count_ = gfx::BufferHandle::Invalid;
    std::array<Slot, kRing> ring_{};
    u32 cursor_ = 0;
};

} // namespace whiteout::flakes::renderer::profiles::wow
