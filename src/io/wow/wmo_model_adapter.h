#pragma once

// ============================================================================
// WmoModelAdapter — World of Warcraft `.wmo`, a world map object.
//
// A root and one file per group, read the way the 12.1 client reads them: the
// groups by the FileDataIDs the root's GFID names (WMO_RE.md A §3.1), which is
// the only route 12.1 has. A model named by path still reads its groups by id
// where the provider can; a loose folder falls back to the listfile's
// `<stem>_NNN.wmo` names.
//
// One geoset per batch the client draws, so a batch's material resolves per
// geoset the way an `.m2` batch does. The per-batch state lives in the WoW
// profile's WmoSurfaceTable, built off SourceModel(); this file is geometry.
// ============================================================================

#include "io/wow/light_tables.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/model_source.h"

#include <whiteout/models/wow/wmo/wmo.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::io {

class M2ModelAdapter;

/// @brief The 68-byte vertex every WMO geoset uploads: 12.1's format 26
///        content (WMO_RE.md B §6.3) in the order this renderer's input
///        layouts need — UV pairs and colours bind as distinct elements.
struct WmoVertex {
    Vector3f position{0.0f, 0.0f, 0.0f};
    Vector3f normal{0.0f, 0.0f, 1.0f};
    Vector2f uv[4] = {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}};
    u32 color0 = 0xFF000000u; ///< RGBA: MOCV set 0 after the load-time fix-ups
    u32 color1 = 0xFF000000u; ///< RGBA: MOCV set 1
    u32 color2 = 0;           ///< RGBA: MOC2
};
static_assert(sizeof(WmoVertex) == 68);

/// @brief One geoset the adapter emitted: which group and batch it draws.
struct WmoBatchRef {
    u32 group = 0;
    u32 batch = 0;    ///< Index into the group's MOBA, or its shadow list for a caster.
    u32 material = 0; ///< Index into the root's MOMT.
    /// A sun-shadow caster (`wmo::shadowBatches`), drawn in no colour pass.
    bool caster = false;
    bool alphaTest = false; ///< A caster keyed on its material's first texture.
    /// The group's liquid (MLIQ), drawn as LiquidType `liquidType` after the
    /// interior remap; `batch` indexes Liquids().
    bool liquid = false;
    /// The LOD level whose group file the geoset comes from.
    u32 lod = 0;
    /// A run of the group's detail doodads (MDDL), drawn instanced; `batch`
    /// indexes DetailDoodads().
    bool detail = false;
};

/// @brief The 36-byte vertex a detail doodad's model uploads: 12.1's format 19
///        (`sub_141AB86D0`), the M2's first skin in bind pose.
struct WmoDetailVertex {
    Vector3f position{0.0f, 0.0f, 0.0f};
    Vector2f uv0{0.0f, 0.0f};
    f32 sway = 0.0f;          ///< clamp(z·2/3, 0, 1) times the kind's sway amplitude
    f32 height = 1.0f;        ///< 1.25/z where that is below 1, else 1
    Vector2f uv1{0.0f, 0.0f}; ///< texture 2's: texture coordinate 1, or 0 under a T1_T1 batch
};
static_assert(sizeof(WmoDetailVertex) == 36);

/// @brief One group's run of detail doodads of one kind (`CDetailDoodadBatch`),
///        a geoset of the kind's model drawn once per instance.
struct WmoDetailRef {
    u32 group = 0;
    u32 doodad = 0; ///< GroundEffectDoodad row
    /// The first batch's material (RE_DETAIL_DOODAD_DRAW §0.3): 0 lit, 1 lit
    /// and unlit by texture 2's red (unlit, Mod, Mod2x), 2 additive.
    u8 mode = 0;
    /// The upright correction: off when the kind or the MDDL aligns to the triangle.
    bool upright = true;
    f32 radius = 0.0f;      ///< the model's bounding sphere, for its draw distance
    f32 detailScale = 1.0f; ///< the MDDL density after WmoMaxScale
    /// Renderer texture ids: the model's texture 0, and texture 1 (-1: white).
    std::array<i32, 2> textures{-1, -1};
    /// The TerrainColorGradingRamp's LUT and distance ramp, -1 without one,
    /// and its log2-distance scale and bias.
    std::array<i32, 2> ramp{-1, -1};
    f32 rampScale = 0.0f;
    f32 rampBias = 0.0f;
    // The texture FileDataIDs GetTextures turns into the ids above.
    std::array<u32, 2> textureFiles{};
    std::array<u32, 2> rampFiles{};
};

/// @brief The 32-byte vertex a liquid geoset uploads: 12.1's format 13
///        (position, colour, UV, colour weight, depth), which magma's
///        format 18 reads less the colour.
struct WmoLiquidVertex {
    Vector3f position{0.0f, 0.0f, 0.0f};
    u32 color = 0xFFFFFFFFu; ///< RGBA: MOMT's diffuse colour indoors, white out
    Vector2f uv{0.0f, 0.0f};
    f32 colorWeight = 0.0f;
    f32 depth = 0.0f;
};
static_assert(sizeof(WmoLiquidVertex) == 32);

/// @brief One group's liquid as `CMapObjGroup_CreateLiquid` 0x141B15640
///        makes it.
struct WmoLiquidRef {
    u32 group = 0;
    u32 type = 0; ///< LiquidType, after the interior remap
    bool exterior = false;
    u8 material = 0;          ///< LiquidType.MaterialID: 1/3 water, 2/4 magma, ...
    bool transparent = false; ///< LiquidMaterial Flags 1: the transparent list
    /// Renderer texture ids per LiquidType slot, a frame each.
    std::array<std::vector<i32>, 6> textures;
};

class WmoModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    /// @brief Parse the root in @p bytes and its groups at LOD 0. Null when
    ///        the root does not load (12.1's own failures: version, overrun,
    ///        no MOHD) or when not one group could be read.
    static std::shared_ptr<WmoModelAdapter> Load(const ContentRef& ref,
                                                 std::span<const ::whiteout::u8> bytes,
                                                 IContentProvider* provider);

    explicit WmoModelAdapter(::whiteout::models::wow::wmo::Model model);

    // ---- IModelDataSource ----
    std::vector<renderer::model::MeshData> GetMeshes() override;
    /// @brief One entry per distinct texture the materials name, keyed
    ///        `#<fileDataID>` (or the MOTX name); MaterialTextures() maps each
    ///        material's slots onto these ids.
    std::vector<renderer::model::TextureData> GetTextures() override;
    /// @brief Empty: the per-batch state is the WoW profile's WmoSurfaceTable.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }
    /// @brief A world map object has no bones.
    renderer::model::SkeletonData GetSkeleton() override;
    std::vector<renderer::model::SkinWeightData> GetSkinWeights() override {
        return {};
    }
    std::vector<renderer::ParticleEmitterConfig> GetParticleConfigs() override {
        return {};
    }
    std::vector<renderer::effects::RibbonEmitterConfig> GetRibbonConfigs() override {
        return {};
    }
    std::vector<renderer::model::CollisionShapeData> GetCollisionShapes() override {
        return {};
    }
    /// @brief MOHD's box.
    ::whiteout::flakes::ModelBounds GetBounds() override;

    // ---- IAnimationSource ----
    std::vector<renderer::model::SequenceInfo> GetSequences() const override {
        return {};
    }
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;

    const ::whiteout::models::wow::wmo::Model& SourceModel() const {
        return model_;
    }

    /// @brief Per emitted geoset, in GetMeshes order. Empty until it has run.
    const std::vector<WmoBatchRef>& Batches() const noexcept {
        return batches_;
    }

    /// @brief Per material, the texture id bound to each of its nine slots,
    ///        -1 where the slot names nothing. Filled with GetTextures.
    const std::vector<std::array<i32, 9>>& MaterialTextures() const noexcept {
        return materialTextures_;
    }

    /// @brief The shader each material draws with, after 12.1's
    ///        missing-texture fallback (`effectiveShader`).
    u32 MaterialShader(u32 material) const;

    /// @brief The tables GetMeshes and GetTextures read the group liquids'
    ///        types and textures and the detail doodads' kinds from; without
    ///        them neither is made.
    void SetWowTables(const io::wow::LightTables* tables) noexcept {
        tables_ = tables;
    }
    /// @brief Per liquid geoset, in GetMeshes order; textures after GetTextures.
    const std::vector<WmoLiquidRef>& Liquids() const noexcept {
        return liquids_;
    }
    /// @brief Per detail doodad geoset, in GetMeshes order; textures after GetTextures.
    const std::vector<WmoDetailRef>& DetailDoodads() const noexcept {
        return details_;
    }

    /// @brief The root's FileDataID, 0 when nothing could name it; 12.1 keys
    ///        a few hard-coded rules on it.
    u32 RootFileId() const noexcept {
        return rootFileId_;
    }

    /// @brief What the loader placed: the doodad sets on besides set 0, and per
    ///        MODD entry the `.m2` it resolved, null where none did. An export
    ///        reads them, so it writes what is on screen.
    void SetPlacedDoodads(std::vector<u16> sets, std::vector<std::shared_ptr<M2ModelAdapter>> models) {
        doodadSets_ = std::move(sets);
        doodadModels_ = std::move(models);
    }
    std::span<const u16> DoodadSets() const noexcept {
        return doodadSets_;
    }
    M2ModelAdapter* DoodadModel(u32 index) const noexcept {
        return index < doodadModels_.size() ? doodadModels_[index].get() : nullptr;
    }
    /// @brief What the root, its groups and its detail doodads were read through.
    IContentProvider* Provider() const noexcept {
        return provider_;
    }

private:
    // The texture key a slot value names: `#<fileDataID>`, or the MOTX name.
    std::string TextureKey(u32 value) const;

    ::whiteout::models::wow::wmo::Model model_;
    std::vector<WmoBatchRef> batches_;
    std::vector<std::array<i32, 9>> materialTextures_;
    // The detail doodads' geosets (MDDL), appended to @p out.
    void EmitDetailDoodads(std::vector<renderer::model::MeshData>& out);

    const io::wow::LightTables* tables_ = nullptr;
    std::vector<WmoLiquidRef> liquids_;
    std::vector<WmoDetailRef> details_;
    u32 rootFileId_ = 0;
    // What the detail doodads' models load through.
    IContentProvider* provider_ = nullptr;
    std::vector<u16> doodadSets_;
    std::vector<std::shared_ptr<M2ModelAdapter>> doodadModels_;
};

} // namespace whiteout::flakes::io
