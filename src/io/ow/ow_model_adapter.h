#pragma once

// ============================================================================
// OwModelAdapter — an Overwatch model with one look, and what it carries.
//
// Space. A model is Y up, facing +Z with its left at +X, in metres. That is
// Diablo II Resurrected's space, and it is brought into the renderer's the same
// way (d2r_model_adapter.h): a basis node above the root bone, folded into the
// vertices and the inverse binds as well.
//
// What is drawn. A look names a material for each key it has, and a submesh
// whose key its look lacks is not part of it: a hero's model also holds the arms
// and weapon its player sees. A model opened bare takes the look the game's maps
// have it in most (OwCatalog::LooksOf), or else a guess, which may cover only
// some of it; the rest is then drawn untextured. What the game only bumps into,
// and what a shader of its own draws that we have none for, is hidden to begin
// with.
//
// Pieces. What an entity carries (ow_assembly.h) is part of the model: its nodes
// follow the body's, under one that stands where it hangs, and its vertices are
// where that puts them at rest. So a weapon is exported with its hero.
//
// Parts. A model says which of its parts each submesh belongs to, and its look
// which of them are shown: Ashe has the hair that goes under her hat and the hair
// she has without it. A person can show and hide each, and any carried piece.
//
// Props. A newer hero's weapons are such groups of its own model. They were
// modelled at its origin, and a clip that does not use one leaves it there or
// does not mention it; the game then hides it by a script that is not read.
// Here such a prop is left out of the pose (Evaluate), which is our rule.
//
// Cloth. Its bones hang under the root and no clip moves them. Each follows the
// bones its particle is skinned to (ClothHold), which is where the simulation
// starts and all there is without one.
//
// Physics. Hair, straps and coat tails with a rigid body swing on what the clip does
// (ow_physics.h), but for the bones a clip says it poses itself. The game turns this on
// for all but a few entities, some of them by a script; here it is on for every rig.
//
// Skinning. A vertex has up to eight bones and the renderer takes four: the
// heaviest, renormalised. A draw takes 256, so a submesh that uses more becomes
// several geosets (OwSplitByBones).
// ============================================================================

#include "io/ow/ow_assembly.h"
#include "io/ow/ow_material.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"

#include <whiteout/models/ow/model.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::io {

class OwAnimation;
class OwAssetCache;

/// @brief The baked vertex GetMeshes uploads: position, normal, UV, tangent
///        (w the bitangent sign) and the other two UV sets, 64 bytes.
std::vector<renderer::model::VertexAttribute> DescribeOwVertex();

/// @brief The up to four nodes a vertex follows; an unused lane weighs 0.
struct OwInfluence {
    i32 nodes[4] = {0, 0, 0, 0};
    f32 weights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

/// @brief @p indices' triangles in lists that use at most @p limit nodes each,
///        in their order; one list when they all fit.
std::vector<std::vector<u32>> OwSplitByBones(std::span<const u32> indices,
                                             std::span<const OwInfluence> influences,
                                             usize limit = 256);

/// @brief A bone's transform as a row-vector matrix: scale, rotation, translation.
Matrix44f OwLocalMatrix(const models::ow::BoneTransform& t);

class OwModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    using Guid = models::ow::Guid;

    using Surface = OwSurface;
    /// @brief A submesh, or a part of one; `geosetId` indexes these.
    struct Geoset {
        u32 piece = 0;
        u32 submesh = 0; ///< Of the piece's model.
        u32 surface = 0; ///< Of the piece's.
        /// Into Parts(): drawn while all of the first are shown, and one of the others
        /// if there are any.
        std::vector<u32> needed;
        std::vector<u32> anyOf;
        std::vector<u32> vertices; ///< Of the submesh, in the geoset's order.
        std::vector<u32> indices;  ///< Into @ref vertices.
    };
    /// @brief Something a person can show and hide: a piece, or a part of its model.
    struct Part {
        u32 piece = 0;
        std::optional<u32> id; ///< Of Model::partIds; none for the whole piece.
        bool shown = true;
        /// Not No: what of the piece is left out for that.
        OwSurface::Left left = OwSurface::Left::No;
        /// What the listfile calls it: the part, or for a whole piece its model. Empty for nothing.
        std::string name;

        bool whole() const {
            return !id && left == OwSurface::Left::No;
        }
    };
    /// @brief OwSurfaceDesc::maps as indices into GetTextures(); -1 for none.
    using GeosetMaps = std::array<i32, OwSurfaceDesc::kMaps>;
    /// @brief The same of what the game's own programs read, by their registers.
    struct GameMap {
        u32 reg = 0;
        i32 texture = -1;
    };

    /// @brief Open @p ref, whose bytes the caller has read: a hero, in which
    ///        case the entity played in a match; an entity; or a model. Null,
    ///        with the reason on stderr, when that draws nothing.
    static std::shared_ptr<OwModelAdapter> Load(const ContentRef& ref, std::span<const u8> bytes,
                                                OwAssetCache& cache);

    explicit OwModelAdapter(OwAssembly assembly);
    /// @brief @p model alone, drawn with @p surfaces, one for each of its material keys.
    OwModelAdapter(models::ow::Model model, std::vector<Surface> surfaces);
    ~OwModelAdapter() override;

    // ---- IModelDataSource ----
    std::vector<renderer::model::MeshData> GetMeshes() override;
    /// @brief Every map a drawn geoset reads, once, keyed by its storage path.
    std::vector<renderer::model::TextureData> GetTextures() override;
    /// @brief Empty: the profile builds OwSurfaceTable from @ref Geosets.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }
    /// @brief The basis node and the body's bones in their order; then for each
    ///        piece it carries the node it hangs on and its bones.
    renderer::model::SkeletonData GetSkeleton() override;
    std::vector<renderer::model::SkinWeightData> GetSkinWeights() override;
    std::vector<renderer::ParticleEmitterConfig> GetParticleConfigs() override {
        return {};
    }
    std::vector<renderer::effects::RibbonEmitterConfig> GetRibbonConfigs() override {
        return {};
    }
    std::vector<renderer::model::CollisionShapeData> GetCollisionShapes() override {
        return {};
    }
    /// @brief Of what is shown.
    ::whiteout::flakes::ModelBounds GetBounds() override;
    /// @brief The model posed at @p sequence's first frame: at rest its arms are out.
    ::whiteout::flakes::ModelBounds GetFramingBounds(i32 sequence) override;

    // ---- IAnimationSource ----

    /// @brief The clips of every entity that draws the model; one "Bind"
    ///        sequence without any.
    std::vector<renderer::model::SequenceInfo> GetSequences() const override;
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;
    TransitionPolicy DefaultTransition() const override;
    i32 RestSequence() const override;
    /// @brief What swings on every piece, then its cloth; none without physics.
    void CreatePoseStages(renderer::animation::PoseStageList& out) const override;
    /// @brief Whether that makes any.
    bool HasCloth() const;

    // ---- the drawable ----

    std::span<const Geoset> Geosets() const {
        return geosets_;
    }
    const Surface& SurfaceOf(usize g) const {
        return pieces_[geosets_[g].piece].surfaces[geosets_[g].surface];
    }
    GeosetMaps MapsOf(usize g) const {
        return nodes_[geosets_[g].piece].maps[geosets_[g].surface];
    }
    /// @brief The cube a geoset's surface brings along, as MapsOf has its maps.
    i32 CubeOf(usize g) const {
        return nodes_[geosets_[g].piece].cubes[geosets_[g].surface];
    }
    /// @brief OwGraphDesc::maps, as MapsOf has its maps.
    using GraphMaps = std::array<i32, OwGraphDesc::kMaps>;
    const GraphMaps& GraphMapsOf(usize g) const {
        return nodes_[geosets_[g].piece].graphMaps[geosets_[g].surface];
    }
    std::span<const GameMap> GameMapsOf(usize g) const {
        return nodes_[geosets_[g].piece].gameMaps[geosets_[g].surface];
    }
    /// @brief The model as the catalog knows it, and the look it wears; 0 for neither.
    Guid ModelGuid() const {
        return model_;
    }
    Guid LookGuid() const {
        return look_;
    }
    /// @brief The skin it wears, and what OwAssembly says beside that; 0 for none.
    Guid SkinGuid() const {
        return skin_;
    }
    Guid SkinModelGuid() const {
        return skinModel_;
    }
    Guid OpenedGuid() const {
        return opened_;
    }
    /// @brief The body, then what it carries.
    std::span<const OwPiece> Pieces() const {
        return pieces_;
    }
    /// @brief The node of the first bone of piece @p p; its others follow.
    i32 FirstNode(usize p) const {
        return nodes_[p].first;
    }
    usize NodeCount() const {
        return parents_.size();
    }
    /// @brief Node @p n's world at the bind, in the renderer's space.
    const Matrix44f& RestWorld(usize n) const {
        return worldBinds_[n];
    }
    /// @brief The one node that all of geoset @p g's vertices follow, or -1.
    i32 OnlyNodeOf(usize g) const;
    /// @brief The body's skeleton.
    const models::ow::Skeleton& Skeleton() const {
        return pieces_[0].model.skeleton;
    }
    /// @brief What the body plays; null without a clip.
    OwAnimation* Animation() const {
        return pieces_[0].animation.get();
    }

    /// @brief For each piece the whole of it, then those of its model's parts that
    ///        something drawn belongs to, then what of it is left out.
    std::span<const Part> Parts() const {
        return parts_;
    }
    /// @brief Takes effect on the next Evaluate.
    void SetPartShown(usize part, bool shown);
    bool Shown(usize g) const {
        const auto shown = [this](u32 part) { return parts_[part].shown; };
        const Geoset& geoset = geosets_[g];
        return std::all_of(geoset.needed.begin(), geoset.needed.end(), shown) &&
               (geoset.anyOf.empty() ||
                std::any_of(geoset.anyOf.begin(), geoset.anyOf.end(), shown));
    }

private:
    struct Texture {
        /// What is made of it (ow_texture.h).
        enum class Form : u8 { Plain, Pile, Numbers, Cube };
        Guid guid = 0; ///< 0 for a stack,
        bool linear = false;
        std::vector<Guid> stack; ///< of these.
        Form form = Form::Plain;
    };
    /// What the adapter made of a piece.
    struct PieceNodes {
        i32 first = 1;
        i32 root = 0;                 ///< What its root bones hang under.
        std::vector<GeosetMaps> maps; ///< Per surface.
        std::vector<i32> cubes;       ///< The same, OwOwnLightDesc's; -1 for none.
        std::vector<std::vector<GameMap>> gameMaps; ///< The same.
        std::vector<GraphMaps> graphMaps;           ///< The same.
        /// Per submesh with a geoset, per vertex.
        std::vector<std::vector<OwInfluence>> influences;
    };

    void BuildNodes();
    void BuildGeosets();
    void FindProps();
    /// @brief Marks in @p away the props that @p world, a clip's pose, has no use for.
    void FindIdleProps(std::span<const Matrix44f> world, std::vector<u8>& away) const;
    /// @brief Collapses the props that any of @p plays has no use for.
    void PutAwayProps(std::span<const ClipRef> plays, std::vector<Matrix44f>& world) const;
    i32 TextureFor(Guid guid, bool linear, Texture::Form form = Texture::Form::Plain);
    i32 StackFor(const std::vector<Guid>& layers);
    std::vector<GameMap> GameMapsFor(const OwGameMaterial& game);
    std::vector<OwInfluence> InfluencesOf(usize piece, const models::ow::Submesh& submesh) const;
    const models::ow::Submesh& SubmeshOf(const Geoset& geoset) const {
        return pieces_[geoset.piece].model.submeshes[geoset.submesh];
    }
    /// @brief The box of geoset @p g's vertices, each carried by @p palette.
    ::whiteout::flakes::ModelBounds PosedBounds(usize g, std::span<const Matrix44f> palette) const;
    std::vector<Matrix44f> PaletteOf(i32 sequence, i32 timeMs) const;
    /// @brief The shown parts of piece @p p, a bit for each of its model's.
    u64 ShownPartsOf(usize p) const;

    Guid model_ = 0;
    Guid look_ = 0;
    Guid opened_ = 0;
    Guid skin_ = 0;
    Guid skinModel_ = 0;
    std::string locale_; ///< OwAssembly's.
    std::vector<OwPiece> pieces_;
    std::vector<PieceNodes> nodes_; ///< Per piece.
    std::vector<Geoset> geosets_;
    std::vector<::whiteout::flakes::ModelBounds> geosetBounds_;
    std::vector<Part> parts_;
    /// A bone that carries a prop, and the one that hangs the prop from the body.
    struct Prop {
        i32 node = 0;
        i32 hook = 0;
        bool hookIsAway = false; ///< At rest the prop is not where it is held.
    };
    std::vector<Prop> props_;
    std::vector<Texture> textures_;
    /// Per node, the basis first.
    std::vector<i32> parents_;
    std::vector<Matrix44f> inverseBinds_;
    std::vector<Matrix44f> worldBinds_;
    std::vector<Matrix44f> localBinds_;
};

} // namespace whiteout::flakes::io
