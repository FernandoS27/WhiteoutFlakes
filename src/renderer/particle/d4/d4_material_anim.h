#pragma once

// ============================================================================
// What moves of a Diablo IV material: its textures' animations (`ptTexAnim`)
// and the values it stores as a path over time. A particle carries its own
// texture animations; a drawn sub-object, a trail and a rope each run their
// material's here (`sub_140D56470`, `sub_140D56510`).
// ============================================================================

#include "renderer/particle/d4/d4_emitter_desc.h"
#include "renderer/particle/d4/d4_path.h"
#include "renderer/particle/d4/d4_tex_anim.h"

#include <array>
#include <memory>
#include <vector>

namespace whiteout::flakes::renderer::particle::d4 {

struct MaterialAnimDesc {
    /// `tMaterialScalars`' or `tMaterialVectors`' graph.
    struct Value {
        i32 id = -1; ///< The MaterialValue's SNO, which seeds its draw
        bool vector = false;
        Path path;
    };
    std::vector<TexAnim> textures; ///< Every one of the material's, in its order
    std::vector<Value> values;
    f32 duration = 0.0f; ///< +508: the period of a sub-object's paths
    bool looped = false; ///< `dwFlags` 0x800
};

/// A material's moving parts as one frame draws them.
struct MaterialMotion {
    struct Texture {
        i32 slot = -1;
        std::array<f32, 6> rows{1, 0, 0, 0, 1, 0}; ///< @ref TexAnimRows
        /// Its flipbook's cb1 row (@ref FlipbookRow) and the frame it is at.
        Vector4f flipbook{1.0f, 1.0f, 1.0f, 0.0f};
        f32 frame = 0.0f;
    };
    struct Value {
        i32 id = -1;
        Vector4f value{0, 0, 0, 0}; ///< A scalar in x
    };
    std::vector<Texture> textures;
    std::vector<Value> values;

    const Texture* TextureAt(i32 slot) const;
    const Vector4f* ValueOf(i32 id) const;
};

/// One drawn thing's run of its material's animation.
class MaterialAnim {
public:
    MaterialAnim() = default;
    /// @p c is what the scrolls' scalars read at birth; null for a trail,
    /// whose states the game makes without a context.
    MaterialAnim(std::shared_ptr<const MaterialAnimDesc> desc, u32 seed, const EvalCtx* c);

    /// `sub_140D56510`: every texture on by @p dt. @p clock is the game's time.
    /// Returns the second texture's @ref TexAnimStep, as the game does.
    u32 Step(f32 dt, f32 clock, const EvalCtx* c);
    /// The rows and values at @p c.
    void Evaluate(const EvalCtx& c);

    /// Null when the material does not move.
    const MaterialMotion* Motion() const {
        return desc_ ? &motion_ : nullptr;
    }

private:
    std::shared_ptr<const MaterialAnimDesc> desc_;
    u32 seed_ = 0;
    std::vector<TexAnimState> states_;
    MaterialMotion motion_;
};

/// `ShaderParam` 72's row of a flipbook texture: the first frame's far corner,
/// the frame count and 1 where it loops; one whole frame for any other.
Vector4f FlipbookRow(const TexAnim& t);

} // namespace whiteout::flakes::renderer::particle::d4
