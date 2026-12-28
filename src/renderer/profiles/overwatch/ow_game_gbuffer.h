#pragma once

// OwGameGBuffer — Overwatch's solid surfaces and decals, drawn by the game's own
// programs into the targets those are compiled for, and handed to OwGBuffer in its
// own terms; and what its programs draw over the lit scene without a light. The
// reference our shaders are held against, on D3D12 alone
// (specs/OVERWATCH_MATERIAL_PLAN.md M6); the light is ours.

#include "core/vertex_layout.h"
#include "gfx/gfx.h"
#include "gfx/gfx_native.h"
#include "io/ow/ow_game_program.h"
#include "renderer/profiles/overwatch/ow_game_constants.h"
#include "renderer/profiles/overwatch/ow_gbuffer.h"
#include "whiteout/flakes/types.h"

#include <array>
#include <compare>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>

namespace whiteout::flakes::renderer::profiles::overwatch {

class OwGameGBuffer {
public:
    static constexpr u32 kTargets = 4;
    static constexpr std::array<gfx::Format, kTargets> kFormats = {
        gfx::Format::R8G8B8A8_UNORM_SRGB, gfx::Format::R16G16B16A16_FLOAT, gfx::Format::R16G16B16A16_FLOAT,
        gfx::Format::R16G16B16A16_UINT};
    /// In the last one's place for the decals (ow_game_resolve.slang).
    static constexpr gfx::Format kDecalFormat = gfx::Format::R16G16B16A16_FLOAT;

    /// Whether @p device runs the programs at all.
    static bool Runs(gfx::IGFXDevice& device) {
        return device.NativeDxil() != nullptr;
    }

    void Init(gfx::ShaderHandle vsScreen, gfx::ShaderHandle psDecals, gfx::ShaderHandle psResolve) {
        vsScreen_ = vsScreen;
        psDecals_ = psDecals;
        psResolve_ = psResolve;
    }
    /// @brief Destroy every GPU object while @p device is alive.
    void ReleaseGpu(gfx::IGFXDevice& device);

    /// @brief Make what the passes need; false when the device cannot.
    /// @param anisotropy How the repeated textures are filtered; 1 is trilinear.
    bool Prepare(gfx::IGFXDevice& device, i32 width, i32 height, u32 anisotropy);
    /// @brief Open the solid surfaces' pass over @p depth, both cleared.
    void BeginSolids(gfx::IGFXDevice& device, gfx::TextureHandle depth);
    /// @brief After it: open the decals', over what they left.
    void BeginDecals(gfx::IGFXDevice& device, gfx::TextureHandle depth);
    /// @brief Inside OwGBuffer's pass: what the last two left, in its terms.
    void Resolve(gfx::IGFXDevice& device);

    /// @brief The camera of what is drawn next.
    void SetView(gfx::IGFXDevice& device, const OwGameView& view);

    struct Surface {
        const std::shared_ptr<const io::OwGameMaterial>* game = nullptr;
        /// Register and texture.
        std::span<const std::pair<u32, gfx::TextureHandle>> textures;
        std::span<const core::VertexAttribute> attributes; ///< Of @ref vb.
        gfx::BufferHandle vb = gfx::BufferHandle::Invalid;
        u32 stride = 0;
        /// BoneVertex's, where it follows @ref palette.
        gfx::BufferHandle boneVb = gfx::BufferHandle::Invalid;
        std::span<const Matrix44f> palette;
        gfx::BufferHandle ib = gfx::BufferHandle::Invalid;
        u32 indexCount = 0;
        u32 layoutId = 0;
        bool twoSided = false;
        Matrix44f world;
    };
    /// @brief Draw @p surface into the open pass; false, said once on stderr for each
    ///        shader group, when its programs cannot.
    bool Draw(gfx::IGFXDevice& device, const Surface& surface) {
        return Draw(device, surface, nullptr);
    }
    /// @brief The same into the scene's pass, over what is lit.
    bool DrawOver(gfx::IGFXDevice& device, const Surface& surface, const OwGBuffer::SceneTarget& scene) {
        return Draw(device, surface, &scene);
    }

    gfx::TextureHandle Target(u32 i) const {
        return targets_[i];
    }

private:
    enum Code : u32 { kPixel, kVertex, kSkinned };
    /// What a material's programs read that never changes.
    struct Material {
        std::weak_ptr<const io::OwGameMaterial> of;
        gfx::BufferHandle constants = gfx::BufferHandle::Invalid;
        /// Where a register's are, by Code; none for one that reads zeros.
        static constexpr u32 kNone = ~0u;
        std::array<std::array<u32, kOwGameConstantRegs>, 3> offsets{};
        gfx::BufferHandle runtime = gfx::BufferHandle::Invalid;
    };
    struct PsoKey {
        u64 vs = 0;
        u64 ps = 0;
        u32 layoutId = 0;
        bool twoSided = false;
        io::OwGameProgram::Pass pass = io::OwGameProgram::Pass::Solid;
        u32 blend = 0; ///< The group's flags that say how it goes over.
        std::array<gfx::Format, 5> scene{}; ///< Colour, extras and depth, over the lit scene.
        auto operator<=>(const PsoKey&) const = default;
    };

    void DestroyTargets(gfx::IGFXDevice& device);
    void DropPipelines(gfx::IGFXDevice& device);
    void CoverTargets(gfx::IGFXDevice& device) const;
    void DropDeadMaterials(gfx::IGFXDevice& device);
    const Material& MaterialOf(gfx::IGFXDevice& device, const std::shared_ptr<const io::OwGameMaterial>& game);
    gfx::ShaderHandle ShaderOf(gfx::IGFXDevice& device, gfx::ShaderStage stage, const io::OwGameCode& code);
    /// @p scene for one that goes over the lit scene.
    bool Draw(gfx::IGFXDevice& device, const Surface& surface, const OwGBuffer::SceneTarget* scene);
    gfx::PipelineHandle PipelineOf(gfx::IGFXDevice& device, const Surface& surface, const io::OwGameCode& vertex,
                                   const OwGBuffer::SceneTarget* scene, const char*& why);
    /// @p textures from pixel register 0 on, for one triangle over all of the pass.
    static void FullScreen(gfx::IGFXDevice& device, gfx::PipelineHandle pso,
                           std::span<const gfx::TextureHandle> textures);

    gfx::ShaderHandle vsScreen_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psDecals_ = gfx::ShaderHandle::Invalid;
    gfx::ShaderHandle psResolve_ = gfx::ShaderHandle::Invalid;
    gfx::PipelineHandle decalsPso_ = gfx::PipelineHandle::Invalid;
    gfx::PipelineHandle resolvePso_ = gfx::PipelineHandle::Invalid;

    std::array<gfx::TextureHandle, kTargets> targets_{};
    gfx::TextureHandle decalTarget_ = gfx::TextureHandle::Invalid;
    i32 width_ = 0;
    i32 height_ = 0;
    bool decals_ = false; ///< The open pass is theirs.

    gfx::NativeLayoutHandle layout_ = gfx::NativeLayoutHandle::Invalid;
    u32 anisotropy_ = 1; ///< Of @ref layout_.
    std::unordered_map<u64, gfx::ShaderHandle> shaders_; ///< By the program's file.
    std::map<PsoKey, gfx::PipelineHandle> psos_;
    std::map<const io::OwGameMaterial*, Material> materials_;
    std::set<u64> refused_; ///< Shader groups said not to draw.

    OwGameView view_;
    gfx::BufferHandle camera_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle frame_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle object_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle bones_ = gfx::BufferHandle::Invalid;
    gfx::BufferHandle zeros_ = gfx::BufferHandle::Invalid; ///< For registers nothing fills.
};

} // namespace whiteout::flakes::renderer::profiles::overwatch
