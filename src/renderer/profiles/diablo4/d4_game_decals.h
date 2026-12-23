#pragma once

// The passes around the module's decal programs (D4_VFX_PLAN.md V7).
//
// A decal is a box its material is projected through, onto the surfaces that
// take one: the scenery's, which mark the G-buffer's stencil 0x4 and 0x8
// (kD4DecalReceivers). An actor's take none.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "whiteout/flakes/types.h"

#include <functional>
#include <map>
#include <span>

namespace whiteout::flakes::renderer::particle {
struct D4GameDecal;
}

namespace whiteout::flakes::renderer::profiles::diablo4 {

/// The stencil bits of a surface that takes decals.
inline constexpr u8 kD4DecalReceivers = 0xC;

/// D4DecalBoxes — the boxes of a system's decals, and the pixels whose surface
/// lies in one: `decal_stencil`'s mark.
class D4DecalBoxes {
public:
    static constexpr u32 kIndices = 36;

    /// @param device the device, asked at each use: it can come and go.
    explicit D4DecalBoxes(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}
    D4DecalBoxes(const D4DecalBoxes&) = delete;
    D4DecalBoxes& operator=(const D4DecalBoxes&) = delete;
    void ReleaseGpu();

    /// @brief Set stencil bit 0 where the depth lies in any of @p boxes, the
    ///        bits clear before; bit 1 is the mark's own. @p targets: the open
    ///        pass's, whose colours it leaves.
    bool Mark(gfx::IGFXCommandList* cmd, std::span<const particle::D4GameDecal> boxes, const Matrix44f& worldToClip,
              const D4ParticleTargets& targets);
    /// @brief Clear both bits over the whole target (`decal_stencil_restore`).
    void Clear(gfx::IGFXCommandList* cmd, const D4ParticleTargets& targets);
    /// @brief Bind the box, [-1, 1] cubed, as the adapter's vertex record:
    ///        kIndices indices, wound counter-clockwise from outside.
    bool BindBox(gfx::IGFXCommandList* cmd);

private:
    /// How a mark's draw tests and writes the stencil.
    enum class Step : u8 { Count, Settle, CountApart, Clear };
    struct Key {
        Step step;
        D4ParticleTargets targets;
        bool operator<(const Key& o) const;
    };
    bool Init();
    gfx::PipelineHandle PipelineFor(Step step, const D4ParticleTargets& targets);

    std::function<gfx::IGFXDevice*()> device_;
    bool initTried_ = false;
    gfx::BufferHandle vb_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle ib_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::ShaderHandle vsBox_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle vsScreen_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    std::map<Key, gfx::PipelineHandle> pipelines_;
};

/// D4DecalGround — the viewer's ground, where a decal has one to draw on
/// [my call]: the game's is terrain, which no actor brings. It lies behind
/// what the G-buffer holds, takes decals, and has no colour: what the decals
/// cover of it is all the scene is given (D4GameLights::Composite), lit as the
/// surfaces are.
class D4DecalGround {
public:
    explicit D4DecalGround(std::function<gfx::IGFXDevice*()> device) : device_(std::move(device)) {}
    D4DecalGround(const D4DecalGround&) = delete;
    D4DecalGround& operator=(const D4DecalGround&) = delete;
    void ReleaseGpu();
    void DestroyTargets();

    /// @brief Make the cover at the frame's size, whole everywhere: it takes
    ///        RT0's place while the decals draw, whose velocity they mask off.
    bool Begin(gfx::IGFXCommandList* cmd, i32 width, i32 height);
    /// @brief Lay the plane z = @p height of @p view's world into the open
    ///        pass, the cover its first target.
    void Lay(gfx::IGFXCommandList* cmd, const Matrix44f& view, const Matrix44f& projection, f32 height);
    /// @brief @p albedo as the decals left it over the ground, into Albedo().
    void Resolve(gfx::IGFXCommandList* cmd, gfx::TextureHandle albedo);

    /// .r where the ground lies, .a how much of a pixel is not the ground's.
    gfx::TextureHandle Cover() const {
        return cover_;
    }
    gfx::TextureHandle Albedo() const {
        return albedo_;
    }

private:
    bool Init();

    std::function<gfx::IGFXDevice*()> device_;
    bool initTried_ = false;
    i32 width_ = 0, height_ = 0;
    gfx::TextureHandle cover_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle albedo_ = gfx::TextureHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    gfx::ShaderHandle vsScreen_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psGround_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psAlbedo_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle groundPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle albedoPso_ = gfx::PipelineHandle::Invalid;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
