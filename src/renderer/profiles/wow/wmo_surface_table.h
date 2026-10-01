#pragma once

// ============================================================================
// WmoSurfaceTable — one entry per WMO batch the adapter emitted, its 12.1
// state word and texture slots resolved at load (WMO_RE.md B §3).
//
// Tagged ProductId::Wow like the `.m2` table; the two never meet, because
// every consumer of either routes by the actor's shading model first.
// ============================================================================

#include "core/surface_table.h"
#include "whiteout/flakes/types.h"
#include "wmo_material.h"
#include "wow_light_buffer.h"

#include <whiteout/models/wow/wmo/cull.h>
#include <whiteout/models/wow/wmo/runtime.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::models::wow::wmo {
struct Model;
}

namespace whiteout::flakes::io {
struct WmoBatchRef;
struct WmoLiquidRef;
struct WmoDetailRef;
} // namespace whiteout::flakes::io

namespace whiteout::flakes::renderer::profiles::wow {

/// @brief A WMO material names up to nine textures (MOMT's slots).
inline constexpr u32 kWmoTextureSlots = 9;

struct WmoSurface {
    u32 group = 0;
    u32 lod = 0; ///< The LOD level whose group file it comes from.
    u32 batch = 0;
    u32 material = 0;
    /// 12.1's state word: slot 1, the default a placement draws with, and
    /// slot 0, the interior-fog variant.
    u32 state = 0;
    u32 stateInteriorFog = 0;
    u32 materialFlags = 0; ///< MOMT.flags
    /// Renderer texture ids per slot, -1 for none (12.1 binds a 1×1
    /// transparent black there).
    std::array<i32, kWmoTextureSlots> textureId{-1, -1, -1, -1, -1, -1, -1, -1, -1};
    /// MOMT's self-illumination colour, 0–1, when the material sets 0x10.
    Vector3f sidnColor = {0.0f, 0.0f, 0.0f};
    bool sidn = false;
    /// MOMX's colour, 0–1 RGBA (PS cb2[5], shader 23's base).
    Vector4f extensionColor = {0.0f, 0.0f, 0.0f, 0.0f};
    /// The group's `+1161` flag: the vertex-colour add at full weight.
    bool exteriorAmbient = false;
    /// MOGI flags 0x48 clear (`CMapObjDefGroup+0x10` bit 1): slot 0 while
    /// the eye is in the WMO's interior.
    bool interiorGroup = false;
    /// The material's MOUV scroll speeds, when it has an entry that moves.
    ::whiteout::models::wow::wmo::MaterialUvAnimation uvAnimation;
    bool uvAnimated = false;
    /// A sun-shadow caster (WmoShading::DrawShadowCasters), in no colour
    /// pass; alpha-tested on textureId[0] when `alphaTest`.
    bool caster = false;
    bool alphaTest = false;
    /// A group's liquid (io::WmoLiquidRef): its LiquidType, material, list
    /// and texture frames per LiquidType slot. Its colour is in the vertices.
    bool liquid = false;
    u32 liquidType = 0;
    u8 liquidMaterial = 0;
    bool liquidExterior = false;
    bool liquidTransparent = false;
    std::array<std::vector<i32>, 6> liquidTextures;
    /// A run of the group's detail doodads (io::WmoDetailRef), drawn instanced
    /// from its geoset's instance stream.
    bool detail = false;
    u32 detailDoodad = 0; ///< GroundEffectDoodad row
    u8 detailMode = 0;    ///< 0 lit, 1 lit and unlit by texture 2's red, 2 additive
    bool detailUpright = true;
    bool detailExterior = false; ///< the group's MOGP 0x8: zone light, else the placement's
    f32 detailRadius = 0.0f;
    f32 detailScale = 1.0f;
    std::array<i32, 2> detailTextures{-1, -1};
    std::array<i32, 2> detailRamp{-1, -1};
    Vector2f detailRampScaleBias = {0.0f, 0.0f};
    /// The group's MOGI box, WMO space: the detail doodads' draw-distance test.
    ::whiteout::models::wow::wmo::Box detailBounds;
};

class WmoSurfaceTable final : public core::ISurfaceTable {
public:
    static constexpr core::ProductId kProduct = core::ProductId::Wow;

    core::ProductId Product() const override {
        return kProduct;
    }
    usize Count() const override {
        return surfaces_.size();
    }

    const WmoSurface* Surface(u32 index) const {
        return index < surfaces_.size() ? &surfaces_[index] : nullptr;
    }
    std::vector<WmoSurface>& Surfaces() {
        return surfaces_;
    }
    const std::vector<WmoSurface>& Surfaces() const {
        return surfaces_;
    }

    /// @brief The placement's ambient triple (sky, horizon, ground), 0–1: what
    ///        an interior batch lights by (`CMapObj_ComputeAmbientColors`).
    const std::array<Vector3f, 3>& Ambient() const noexcept {
        return ambient_;
    }
    void SetAmbient(const std::array<Vector3f, 3>& ambient) noexcept {
        ambient_ = ambient;
    }

    /// @brief While the camera stands in this WMO, the ambient its interior
    ///        batches take instead (WowCameraWmo); none otherwise. Set per frame.
    const std::optional<std::array<Vector3f, 3>>& CameraAmbient() const noexcept {
        return cameraAmbient_;
    }
    void SetCameraAmbient(const std::optional<std::array<Vector3f, 3>>& ambient) noexcept {
        cameraAmbient_ = ambient;
    }

    /// @brief The eye stands in a group of this WMO without MOGI 0x40, so its
    ///        interior groups draw their slot-0 state (the cull's +0x180 bit
    ///        2). Set per frame.
    bool InteriorFogSlot() const noexcept {
        return interiorFogSlot_;
    }
    void SetInteriorFogSlot(bool on) noexcept {
        interiorFogSlot_ = on;
    }

    /// @brief The doodad sets the placement turned on besides set 0, which the
    ///        ambient and the doodads were built for.
    const std::vector<u16>& DoodadSets() const noexcept {
        return doodadSets_;
    }
    void SetDoodadSets(std::vector<u16> sets) {
        doodadSets_ = std::move(sets);
    }

    /// @brief The placement's lights as its groups gather them through the
    ///        doodad sets (`wmo::gatherLights`), in group order.
    const std::vector<::whiteout::models::wow::wmo::GatheredLight>& Lights() const noexcept {
        return lights_;
    }
    void SetLights(std::vector<::whiteout::models::wow::wmo::GatheredLight> lights) {
        lights_ = std::move(lights);
    }

    /// @brief The placement's LOD (WMO_RENDER_RE.md part 6): 12.1's context,
    ///        the level each group draws, the placement's own level, and the
    ///        group fade distance. Stepped per frame (StepWmoLod).
    struct LodState {
        ::whiteout::models::wow::wmo::LodContext context;
        std::vector<u32> current; ///< per group
        u32 wmoLod = 0;
        u16 sdfd = 0xFFFF;
        bool cameraInside = false;
        bool started = false;
        u32 frame = 0;
    };
    LodState& Lod() noexcept {
        return lod_;
    }
    const LodState& Lod() const noexcept {
        return lod_;
    }
    /// @brief Whether @p surface's level is the one its group draws: from
    ///        outside at the far proxy's level, only the first exterior group's
    ///        proxy; else each group at its current level, liquids at LOD 0.
    bool LodVisible(const WmoSurface& surface) const;

    /// @brief One light 12.1 keeps from frame to frame (`WorldLight`,
    ///        `CMapObj_SubmitWorldLight` 0x141B05F00): the record latched when
    ///        first gathered, its place refreshed by every later gather.
    struct LiveLight {
        ::whiteout::models::wow::wmo::GatheredLight light;
        f32 fade = 1.0f;
        bool gathered = false; ///< this frame (WorldLight flag 0x80)
        bool alive = false;    ///< by the last frame's step (0x100)
    };
    std::vector<LiveLight>& LiveLights() noexcept {
        return liveLights_;
    }

    /// @brief This frame's lights for the buffer and the clusters (StepWmoLights).
    const std::vector<WowPointLight>& FrameLights() const noexcept {
        return frameLights_;
    }
    void SetFrameLights(std::vector<WowPointLight> lights) {
        frameLights_ = std::move(lights);
    }

    /// @brief One doodad the placement spawned, as the view cull reads it
    ///        (`CMapDoodadDef`, WMO_RENDER_RE.md part 14): its actor and MODD
    ///        entry, and its distance fade, kept from frame to frame.
    struct DoodadCull {
        u32 actor = 0;
        u32 index = 0; ///< into MODD
        /// MODD 0x20, or a set-0 doodad of one of 12.1's listed roots: it
        /// takes the placement's fade, never a distance one.
        bool keepsFade = false;
        bool ready = false; ///< its model has drawn; the fade starts from 0 then
        u16 fade = 0;
        u32 fadeMs = 0;
        /// Its world box in yards, kept until the actor moves or its model's
        /// own box arrives.
        ::whiteout::models::wow::wmo::Box box;
        Matrix44f boxedWith = Matrix44f::identity();
        bool boxed = false;
        bool boxedFromModel = false;
    };
    std::vector<DoodadCull>& CullDoodads() noexcept {
        return cullDoodads_;
    }
    /// Per group, the doodads its MODR names: indices into CullDoodads().
    std::vector<std::vector<u32>>& GroupDoodads() noexcept {
        return groupDoodads_;
    }
    /// Per MOPT, the portal cull's records.
    std::vector<::whiteout::models::wow::wmo::PortalRecord>& Portals() noexcept {
        return portals_;
    }
    /// Per group, its world box in yards grown by its doodads' (`CMapObjDefGroup`
    /// +76) as the last view cull found it; the shadow pass tests it against
    /// each cascade. Empty before the first cull.
    std::vector<::whiteout::models::wow::wmo::Box>& GroupWorldBoxes() noexcept {
        return groupWorldBoxes_;
    }
    const std::vector<::whiteout::models::wow::wmo::Box>& GroupWorldBoxes() const noexcept {
        return groupWorldBoxes_;
    }
    /// A new key for the portal records: each cull of a view is its own frame.
    u32 NextCullFrame() noexcept {
        return ++cullFrame_;
    }

private:
    std::vector<WmoSurface> surfaces_;
    std::array<Vector3f, 3> ambient_{};
    std::optional<std::array<Vector3f, 3>> cameraAmbient_;
    bool interiorFogSlot_ = false;
    std::vector<u16> doodadSets_;
    std::vector<::whiteout::models::wow::wmo::GatheredLight> lights_;
    std::vector<LiveLight> liveLights_;
    LodState lod_;
    std::vector<WowPointLight> frameLights_;
    std::vector<DoodadCull> cullDoodads_;
    std::vector<std::vector<u32>> groupDoodads_;
    std::vector<::whiteout::models::wow::wmo::PortalRecord> portals_;
    std::vector<::whiteout::models::wow::wmo::Box> groupWorldBoxes_;
    u32 cullFrame_ = 0;
};

/// @brief One surface per @p batches entry, in order. @p materialTextures maps
///        each material's slots onto renderer texture ids; @p rootFileId feeds
///        12.1's hard-coded list of roots whose exterior groups light as
///        interiors. @p activeDoodadSets picks the ambient triple; @p liquids
///        are the adapter's, one per liquid geoset.
std::unique_ptr<WmoSurfaceTable> BuildWmoSurfaceTable(
    const ::whiteout::models::wow::wmo::Model& model, std::span<const io::WmoBatchRef> batches,
    std::span<const std::array<i32, 9>> materialTextures, u32 rootFileId,
    std::span<const u16> activeDoodadSets, std::span<const io::WmoLiquidRef> liquids,
    std::span<const io::WmoDetailRef> details);

} // namespace whiteout::flakes::renderer::profiles::wow
