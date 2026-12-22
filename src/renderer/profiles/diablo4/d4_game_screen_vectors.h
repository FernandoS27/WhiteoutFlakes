#pragma once

// D4GameScreenVectors — the effects that move the finished scene instead of
// covering it (D4_VFX_PLAN.md V6): layer 23's motion blur and layer 4's
// distortion, as `sub_140812C10` runs them.
//
// Each layer's surfaces, particles, trails and ropes draw into a target of its
// own over the scene's depth (D4GameForward), a vector a pixel; a distortion
// also marks the stencil. Then, after the transparent scene and before the
// bloom and the tone map, the module's `PostFX` programs move the scene:
// distorted where the stencil is marked, then smeared along the dilated motion.
// A layer that drew nothing costs nothing.

#include "gfx/gfx.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "renderer/profiles/diablo4/d4_particle_shading.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <functional>
#include <map>

namespace whiteout::flakes::renderer::profiles::diablo4 {

struct D4GameLightPrograms;
struct D4GameScreenProgram;
class D4RetailPrograms;

class D4GameScreenVectors {
public:
    /// The finished scene: its colour (moved in place) and its depth, whose
    /// stencil's first bit is clear.
    struct Scene {
        gfx::TextureHandle color = gfx::TextureHandle::Invalid;
        gfx::TextureHandle depth = gfx::TextureHandle::Invalid;
        gfx::Format colorFormat = gfx::Format::Unknown;
        gfx::Format depthFormat = gfx::Format::Unknown;
        i32 width = 0;
        i32 height = 0;
    };

    /// @param device the device, asked at each use: it can come and go.
    /// @param module the module's slots, D4GameGBuffer's.
    D4GameScreenVectors(std::function<gfx::IGFXDevice*()> device, D4RetailPrograms& module);
    ~D4GameScreenVectors();
    D4GameScreenVectors(const D4GameScreenVectors&) = delete;
    D4GameScreenVectors& operator=(const D4GameScreenVectors&) = delete;

    /// @brief Destroy every GPU object while the device is alive.
    void ReleaseGpu();

    /// @brief Whether the module carries the passes that move the scene by
    ///        @p layer's vectors.
    bool Carries(D4VectorLayer layer, const D4GameLightPrograms& programs);

    /// @brief Open @p layer's target over the scene's depth, cleared to no
    ///        vector; false, with no pass begun, when it cannot.
    bool Begin(D4VectorLayer layer, const Scene& scene);
    /// @brief What a draw between Begin and End writes to.
    D4ParticleTargets Targets() const {
        return targets_;
    }
    void End();

    /// @brief Move @p scene by every layer drawn since the last Apply.
    void Apply(const D4GameLightPrograms& programs, const Scene& scene);

private:
    enum class Step : u8 { Distort, Copy, Dilate, Blur };
    /// What a step's draw does to the distortion's mark in the stencil.
    enum class Mark : u8 {
        Ignored,
        Consumed, ///< draw where it is set, and clear it
        Excluded, ///< draw where it is not
    };

    bool Init();
    bool MakeTargets(const Scene& scene);
    gfx::Format VectorFormat(D4VectorLayer layer) const;
    gfx::TextureHandle& Vectors(D4VectorLayer layer) {
        return layer == D4VectorLayer::Distortion ? distortion_ : motion_;
    }
    gfx::SamplerHandle SamplerFor(i32 engineId);
    static const D4GameScreenProgram& ProgramOf(Step step, const D4GameLightPrograms& programs);
    gfx::PipelineHandle PipelineFor(Step step, Mark mark, const D4GameLightPrograms& programs, gfx::Format color,
                                    gfx::Format depth);
    /// Draw @p step over the open pass, from @p source (engine slot 1) and
    /// @p vectors (slot 6), @p row its CBCommon 0.
    bool Draw(Step step, Mark mark, const D4GameLightPrograms& programs, const Scene& scene, gfx::Format color,
              gfx::TextureHandle source, gfx::TextureHandle vectors, const Vector4f& row);
    void Dilate(const D4GameLightPrograms& programs, const Scene& scene);
    /// Open @p target whole, its texels kept, over @p depth (Invalid: none).
    void Open(gfx::TextureHandle target, gfx::TextureHandle depth, i32 width, i32 height);

    std::function<gfx::IGFXDevice*()> device_;
    D4RetailPrograms& module_;
    bool initTried_ = false;
    i32 width_ = 0;
    i32 height_ = 0;
    gfx::Format pingFormat_ = gfx::Format::Unknown;
    /// The layers' targets, the scene's other half, and the motion dilated at
    /// half size ("Dilate", "Dilate Ping").
    gfx::TextureHandle distortion_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle motion_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle ping_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle dilate_ = gfx::TextureHandle::Invalid;
    gfx::TextureHandle dilatePing_ = gfx::TextureHandle::Invalid;
    D4ParticleTargets targets_;
    /// By D4VectorLayer: drawn since the last Apply.
    std::array<bool, 3> drawn_{};
    gfx::BufferHandle cbStatic_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle cbDraw_ = gfx::BufferHandle::Invalid;
    struct PsoKey {
        Step step{};
        Mark mark{};
        gfx::Format color{}, depth{};

        auto operator<=>(const PsoKey&) const = default;
    };
    std::map<PsoKey, gfx::PipelineHandle> pipelines_;
    std::map<i32, gfx::SamplerHandle> samplers_;
};

} // namespace whiteout::flakes::renderer::profiles::diablo4
