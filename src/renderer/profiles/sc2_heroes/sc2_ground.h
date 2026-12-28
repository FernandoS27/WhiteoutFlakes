#pragma once

// The ground under a StarCraft II model (sc2_ground.slang): a level floor that
// takes the key's shadow, the AO and the local lights, and is otherwise not
// there.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes::renderer::profiles::sc2_heroes {

/// What one ground draw takes from its frame.
struct Sc2GroundView {
    Matrix44f viewProj = Matrix44f::identity();
    Vector3f center{0.0f, 0.0f, 0.0f}; ///< Its height is the ground's.
    f32 halfExtent = 1.0f;
    Vector4f lens;      ///< Sc2GroundLens of the pass's view.
    i32 width = 1;      ///< The target's size.
    i32 height = 1;
    Vector4f normal;    ///< The world's up, packed as the G-buffer has it.
    // The scene light on a level floor (the scene draw alone).
    Vector3f ambient{1.0f, 1.0f, 1.0f};
    f32 aoDistance = 1.0f; ///< The AO on it fades out past this, gone at twice it.
    Vector3f key{0.0f, 0.0f, 0.0f};
    Vector3f rest{0.0f, 0.0f, 0.0f};
    gfx::TextureHandle mask = gfx::TextureHandle::Invalid;
};

/// The linear depth of a floor at @p height over each pixel, as sc2_ground.slang
/// reads it: v = x * ndc.x + y * ndc.y + z, the depth itself in a parallel view
/// (.w 1) and one over it in a perspective one.
Vector4f Sc2GroundLens(const Matrix44f& view, const Matrix44f& proj, const Vector3f& eye, f32 height);

class Sc2Ground {
public:
    void Init(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    void Shutdown();

    /// The attachments of the pass a draw is made in.
    struct Target {
        gfx::Format color = gfx::Format::Unknown;
        gfx::Format extra[3] = {gfx::Format::Unknown, gfx::Format::Unknown, gfx::Format::Unknown};
        u32 extraCount = 0;
        gfx::Format depth = gfx::Format::Unknown;
        bool operator==(const Target&) const = default;
    };
    /// @brief Its depth and normal, inside the SC2 prepass.
    void DrawPrepass(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target);
    /// @brief The ground itself, inside the scene pass, after the opaques.
    void Draw(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target);

private:
    struct Pipeline {
        Target target;
        gfx::PipelineHandle pso = gfx::PipelineHandle::Invalid;
    };
    void DrawWith(gfx::IGFXCommandList* cmd, const Sc2GroundView& view, const Target& target, Pipeline& kept,
                  gfx::ShaderHandle ps, bool scene);

    gfx::IGFXDevice* gfx_ = nullptr;
    gfx::ShaderHandle vs_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psPrepass_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle ps_ = gfx::ShaderHandle::Invalid;
    gfx::BufferHandle cb_ = gfx::BufferHandle::Invalid;
    Pipeline prepass_, scene_;
};

} // namespace whiteout::flakes::renderer::profiles::sc2_heroes
