#pragma once

// ============================================================================
// DepthCopyService — World of Warcraft 12.1's scene depth copy (`t10`).
//
// 12.1 keeps a copy of the scene's linear view depth while `DepthBasedOpacity`
// is on (M2_FLAGS_RE.md §5.2), and three things read it: soft particles,
// material 0x1000's soft edges and M2 decals. Here it is one full-screen pass
// after the prepass, from the depth buffer into the target's `linearDepth`. The grid stands in for the terrain,
// which 12.1's copy holds: with the grid shown, the ground plane is in it.
// ============================================================================

#include "gfx/gfx.h"
#include "renderer/types.h"
#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer {

/// @brief What the copy pass's constant buffer holds; see depth_copy.slang.
struct DepthCopyConstants {
    f32 proj[4] = {};         ///< (P22, P32, P23, P33) of the row-vector projection
    Matrix44f invViewProj;    ///< transposed for upload
    f32 cameraPos[4] = {};    ///< .w = 1 with a ground plane
    f32 cameraForward[4] = {}; ///< .w = the ground's height
    f32 viewport[4] = {};      ///< .xy size; .z = 1 copies DEVICE depth, not linear
};
static_assert(sizeof(DepthCopyConstants) == 128, "DepthCopyConstants must match DepthCopyCB");

/// @brief The axis the copy measures along: a world point's copy depth is
///        `dot(p, xyz) + w`, and xyz is the unit view direction.
Vector4f DepthCopyViewAxis(const Matrix44f& view, const Matrix44f& proj, const Vector3f& cameraPos);

/// @brief The copy's inputs for a camera. @p ground is whether the grid's
///        plane (at @p groundZ) is in the copy.
DepthCopyConstants MakeDepthCopyConstants(const Matrix44f& view, const Matrix44f& proj,
                                          const Vector3f& cameraPos, bool ground, f32 groundZ,
                                          i32 width, i32 height);

/// @brief The shader's value for device depth @p d without the ground: the
///        distance along the view axis, in renderer units.
f32 LinearDepthFromDevice(const DepthCopyConstants& c, f32 d);

/// @brief The scene pass a pipeline drawing into it must declare.
struct DepthCopySceneTarget {
    gfx::Format rtv = gfx::Format::Unknown;
    gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
    u32 extraCount = 0;
    gfx::Format dsv = gfx::Format::Unknown;

    bool operator==(const DepthCopySceneTarget&) const = default;
};

class DepthCopyService {
public:
    DepthCopyService() = default;
    DepthCopyService(const DepthCopyService&) = delete;
    DepthCopyService& operator=(const DepthCopyService&) = delete;

    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    bool IsReady() const {
        return gfx_ != nullptr && vs_ != gfx::ShaderHandle::Invalid &&
               ps_ != gfx::ShaderHandle::Invalid;
    }

    /// @brief @p depth into @p dst, outside any render pass. False when the
    ///        service could not run, in which case @p dst holds nothing new.
    bool Run(gfx::IGFXCommandList* cmd, gfx::TextureHandle depth, gfx::TextureHandle dst,
             const DepthCopyConstants& constants);

    /// @brief Inside the scene pass: terrain's stencil mark (0x02) wherever the
    ///        ground plane at @p groundZ is the nearest surface, as 12.1's
    ///        terrain writes it. The camera must be above the plane.
    void MarkGround(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj, f32 groundZ,
                    const DepthCopySceneTarget& target);
    /// @brief Inside the prepass normal pass: the terrain's normal, @p packed,
    ///        wherever the ground plane at @p groundZ is the nearest surface.
    void GroundNormal(gfx::IGFXCommandList* cmd, const Matrix44f& viewProj, f32 groundZ,
                      const Vector4f& packed, gfx::Format rtv, gfx::Format dsv);

private:
    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle pso_ = gfx::PipelineHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;

    gfx::ShaderHandle markVs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle markPs_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle markCb_ = gfx::BufferHandle::Invalid;
    // One pipeline per scene target drawn into: two views in one frame can
    // differ, and a cache of one would rebuild at every switch.
    struct MarkPso {
        DepthCopySceneTarget target;
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    };
    std::vector<MarkPso> markPsos_;
    struct NormalPso {
        gfx::Format rtv = gfx::Format::Unknown;
        gfx::Format dsv = gfx::Format::Unknown;
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    };
    std::vector<NormalPso> normalPsos_;
};

} // namespace whiteout::flakes::renderer
