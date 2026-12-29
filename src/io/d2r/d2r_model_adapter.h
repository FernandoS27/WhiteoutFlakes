#pragma once

// ============================================================================
// D2rModelAdapter — Diablo II Resurrected models.
//
// Named for the format's game, as D3ModelAdapter is; the profile is
// Diablo2rProfile. One adapter is one drawable: a single `.model`, or a unit
// (d2r_unit_assembly) — the unit skeleton, every variant of every part slot and
// every attached item, one variant per slot shown through the per-geoset
// hidden set (D3's `geosetHidden_`). So the adapter is built from a list of
// parts, and every accessor answers for all of them.
//
// Space. A model is Maya's: Y up, feet, facing +Z with its left at +X
// (measured on `fallen1.skeleton`: L_hand at +X, the jaw ahead of the head at
// +Z). One basis node above every root bone turns that into the renderer's
// Z up, +X forward (CoordSpace::Blizzard), so the profile needs no space of
// its own and a clip drives the Maya-space locals below it unchanged. The
// basis is also folded into the vertices and the inverse binds, so the vertex
// buffer, the bounds and the sort centroids are in the space that is drawn.
//
// Bind pose. A bone's bind world is the inverse of its stored inverse world,
// not the composition of its locals: a part's skeleton is a subset whose root
// carries no placement (Fallen's torso roots at spine_01 with a scale and
// nothing else, and composing its locals misses the stored binds by 2.9 ft).
//
// A unit binds as D2R.exe does: every part's mesh to the UNIT skeleton alone
// (sub_14090FB10 makes each binding with the unit skeleton as both source and
// target), so the unit's inverse binds are the ones used — the 21 parts whose
// own differ never show theirs — and a mesh bone the unit lacks binds to its
// first bone, `root`, as Granny's failed lookup leaves it. An attached item is
// a graft: a node under its attach bone holding the attachment transform, and
// below it the item's own skeleton, against which the item's meshes bind the
// same way.
// ============================================================================

#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::models::d2r {
struct ColorTransform;
struct ItemTransforms;
struct Material;
struct ModelFile;
struct Skeleton;
} // namespace whiteout::models::d2r

namespace whiteout::flakes::io {

class D2rAnimation;
class D2rAssetCache;
struct D2rHairTable;
struct D2rOutfit;
struct D2rUnitLayout;

/// @brief The baked vertex record GetMeshes uploads: position, normal, UV and
///        tangent (w the bitangent sign), 48 bytes. Exposed so the geometry
///        test can assert the offsets.
std::vector<renderer::model::VertexAttribute> DescribeD2rVertex();

class D2rModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    /// @brief One model a drawable is made of, by the storage path it came from.
    struct Part {
        std::string path;
        std::shared_ptr<const models::d2r::ModelFile> model;
        /// The graft it rides, an index into the grafts; -1 for the unit itself.
        i32 graft = -1;
    };

    /// @brief Something placed on a unit bone: an attached item, or a model
    ///        entity with a target bone.
    struct Graft {
        std::string bone; ///< The unit bone; one the unit lacks places it at the origin.
        /// Scale, rotation, translation, in the bone's space (Maya's, row vectors).
        Matrix44f transform = Matrix44f::identity();
        /// The item's own skeleton; null grafts its parts' model skeletons instead.
        std::shared_ptr<const models::d2r::Skeleton> skeleton;
        std::string name; ///< What the graft node is called: the item's file stem.
    };

    /// @brief One emitted geoset: a triangle group of one part's mesh, with
    ///        the material it draws. `geosetId` indexes this.
    struct Geoset {
        u32 part = 0;
        u32 mesh = 0;
        u32 group = 0;
        /// Into the part's ModelFile::materials, or ~0 when the mesh names none.
        u32 material = ~0u;
        /// A copy an object effect draws with its own material (its tracked
        /// mesh): the effect's index; -1 for the model's own geoset.
        i32 fxEffect = -1;
    };

    /// @brief An effect (`.particles`) the unit plays: a `VfxDefinitionComponent`
    ///        on a bone, or an `ObjectEffectDefinitionComponent`, which draws
    ///        over its entity's model as well.
    struct Effect {
        std::string path;  ///< Storage path.
        std::string bone;  ///< The node it rides; empty for its graft's node, or the basis.
        i32 graft = -1;    ///< The graft it belongs to; -1 for the unit's own.
        Matrix44f local = Matrix44f::identity(); ///< Its entity's transform, in the node's (Maya) space.
        i32 part = -1;     ///< An object effect's model; -1 for a VFX.
        i32 node = 0;      ///< Resolved by SetEffects.
        /// A timeline event's (`SpawnVFX`): D2rAnimation::TimelineKey of the
        /// clips that fire it, when into them (ms), and whether it rides the
        /// bone after. Empty: always on, a component's.
        std::string timeline;
        i32 eventMs = 0;
        bool follows = true;
    };

    /// @brief The maps the shading reads, as indices into GetTextures(); -1 for
    ///        a map the material does not name.
    struct GeosetMaps {
        i32 albedo = -1;
        i32 normal = -1;
        i32 orm = -1;
        /// A StandardHair material's: its HRT and flow maps, and its lighting
        /// table once LoadHairTables found it.
        i32 hrt = -1;
        i32 flow = -1;
        std::shared_ptr<const D2rHairTable> hairTable;
        /// A player's: where an item's colour goes (LoadItemColours).
        i32 mask = -1;
    };

    /// @brief Open one `.model` the caller already read. @p ref is its
    ///        storage path.
    static std::shared_ptr<D2rModelAdapter> LoadModel(const ContentRef& ref,
                                                      std::span<const u8> bytes,
                                                      D2rAssetCache& cache);

    /// @brief A drawable from @p parts. With @p unitSkeleton its bones come
    ///        first and the unit's parts bind to it alone; without, the parts'
    ///        skeletons merge by name. @p grafts follow, each a node under its
    ///        bone and the graft's skeleton below it. @p rootTransform places
    ///        the whole unit (its root entity's transform, in Maya space).
    explicit D2rModelAdapter(std::vector<Part> parts,
                             std::shared_ptr<const models::d2r::Skeleton> unitSkeleton = nullptr,
                             std::vector<Graft> grafts = {},
                             const Matrix44f& rootTransform = Matrix44f::identity());
    ~D2rModelAdapter() override;

    // ---- IModelDataSource ----

    /// @brief One geoset per triangle group, its vertices compacted. Baked
    ///        (DescribeD2rVertex) with the basis applied.
    std::vector<renderer::model::MeshData> GetMeshes() override;

    /// @brief The canonical texture list: every map a geoset's material names
    ///        that the shading reads, once, keyed by its storage path. The
    ///        normal and ORM maps are flagged linear.
    std::vector<renderer::model::TextureData> GetTextures() override;

    /// @brief Empty: the profile builds D2rSurfaceTable from @ref Geosets.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }

    /// @brief The basis node, then the bones, parents first.
    renderer::model::SkeletonData GetSkeleton() override;

    /// @brief Per-geoset influences as global node indices. A rigid mesh
    ///        follows its one bone at weight 1.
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
    /// @brief One emitter per effect, simulated in D2R's own (Maya) axes.
    std::vector<renderer::model::CornEmitterInit> GetCornEmitterInits() override;

    /// @brief The unit's effects, each resolved to its node.
    void SetEffects(std::vector<Effect> effects);
    std::span<const Effect> Effects() const {
        return effects_;
    }

    /// @brief The bind-pose box of the geosets not held back: what is shown
    ///        frames the view and fits the shadow, not the whole wardrobe. A
    ///        unit of effects alone has one around where they play.
    ::whiteout::flakes::ModelBounds GetBounds() override;
    /// @brief The shown geosets posed at @p sequence's first frame: a unit's
    ///        bind pose stands with its arms out, which no state plays.
    ::whiteout::flakes::ModelBounds GetFramingBounds(i32 sequence) override;

    // ---- IAnimationSource ----

    /// @brief A unit's states for its weapon class (D2rAnimation); one
    ///        "Bind" sequence for a lone model, or a unit with nothing to play.
    std::vector<renderer::model::SequenceInfo> GetSequences() const override;
    /// @brief The unit skeleton posed by the plays, the grafts in their bind
    ///        locals under their bones, the basis above all.
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;
    TransitionPolicy DefaultTransition() const override;
    /// @brief `Neutral` (D2rAnimation::Rest).
    i32 RestSequence() const override;

    // ---- the drawable ----

    std::span<const Part> Parts() const {
        return parts_;
    }
    std::span<const Geoset> Geosets() const {
        return geosets_;
    }
    /// @brief The material geoset @p g draws, or null.
    const models::d2r::Material* MaterialOf(usize g) const;
    /// @brief The maps geoset @p g samples.
    GeosetMaps MapsOf(usize g) const;
    /// @brief Find each hair material's lighting table through @p cache.
    void LoadHairTables(D2rAssetCache& cache);
    /// @brief Read what a player's items need to be coloured: the materials'
    ///        masks, after every other texture, and the settings of each colour.
    void LoadItemColours(D2rAssetCache& cache);

    /// @brief What this player wears, its own; null for a unit that shows its
    ///        file's choices.
    const D2rOutfit* Outfit() const {
        return outfit_.get();
    }
    /// @brief Its items are not looked at: they are what it was assembled with.
    void SetOutfit(std::shared_ptr<const D2rOutfit> outfit) {
        outfit_ = std::move(outfit);
    }
    /// @brief The colour geoset @p g's item has; null for none. The body
    ///        armour's is every slot's.
    const models::d2r::ColorTransform* TintOf(usize g) const;

    /// @brief Which geosets are held back, one byte each; empty draws them all.
    void SetGeosetHidden(std::vector<u8> hidden) {
        geosetHidden_ = std::move(hidden);
    }
    std::span<const u8> GeosetHidden() const {
        return geosetHidden_;
    }
    /// @brief Which effects are held back (a variant not worn), one byte
    ///        each; empty plays them all.
    void SetEffectHidden(std::vector<u8> hidden) {
        effectHidden_ = std::move(hidden);
    }

    /// @brief Node @p n's name; the basis node is node 0.
    const std::string& NodeName(usize n) const;
    usize NodeCount() const {
        return nodes_.size();
    }
    /// @brief Node @p n's parent; -1 for the basis.
    i32 NodeParent(usize n) const {
        return n < nodes_.size() ? nodes_[n].parent : -1;
    }
    /// @brief Node @p n's bind local, relative to its parent.
    const Matrix44f& NodeLocalBind(usize n) const;
    /// @brief What a vertex bound to node @p n moves by at bind: its inverse
    ///        bind times its bind world, one matrix for all of a skeleton's nodes.
    const Matrix44f& BindPalette(usize n) const;
    /// @brief Every node's local for @p req, which Evaluate composes.
    std::vector<Matrix44f> PoseLocals(const PoseRequest& req) const;
    /// @brief The graft node @p n belongs to, or -1 for the unit's own: the
    ///        basis, then the unit skeleton (a clip's `root` group drives
    ///        those by name and nothing else). A graft's first node is the
    ///        attachment transform, its skeleton follows.
    i32 NodeGraft(usize n) const {
        return n < nodes_.size() ? nodes_[n].graft : -1;
    }
    std::span<const Graft> Grafts() const {
        return grafts_;
    }

    /// @brief The unit's own mesh bones bound to its skeleton's first bone
    ///        because it lacks them, as D2R.exe binds them (an item's always
    ///        are, and are not counted); and bones nothing could bind.
    u32 BonesBoundToRoot() const {
        return bonesToRoot_;
    }
    u32 UnresolvedBones() const {
        return unresolvedBones_;
    }

    /// @brief What a unit's assembly made of each part; null for a lone model.
    const D2rUnitLayout* UnitLayout() const {
        return layout_.get();
    }
    void SetUnitLayout(std::shared_ptr<const D2rUnitLayout> layout) {
        layout_ = std::move(layout);
    }

    /// @brief What the unit plays; null for a lone model. The host's choices
    ///        (weapon class, clip, root motion) go through it.
    D2rAnimation* Animation() const {
        return animation_.get();
    }
    /// @brief Plays @p animation on the unit skeleton @p skeleton, which this
    ///        adapter was built from: its bones drive the unit's own nodes.
    void SetAnimation(std::shared_ptr<D2rAnimation> animation,
                      const models::d2r::Skeleton& skeleton);

    /// @brief Maya Y-up, +Z forward, to the renderer's Z-up, +X forward: a
    ///        proper rotation, (x, y, z) -> (z, x, y).
    static Matrix44f MayaToRenderer();

private:
    struct Node {
        std::string name;
        i32 parent = -1;
        i32 graft = -1;
        Matrix44f inverseBind = Matrix44f::identity(); ///< In renderer space.
        Matrix44f localBind = Matrix44f::identity();   ///< Relative to its parent.
    };
    struct Texture {
        std::string key; ///< D2rGamePathKey
        bool linear = false;
    };

    void BuildNodes(const models::d2r::Skeleton* unitSkeleton, const Matrix44f& rootTransform);
    void BuildGeosets();
    /// Vertex @p v of part @p p's mesh @p m: up to four nodes and weights.
    void InfluenceOf(usize p, usize m, u32 v, i32 (&nodes)[4], f32 (&weights)[4]) const;
    i32 TextureFor(const std::string& gamePath, bool linear);
    /// Among the nodes of @p graft (-1 the unit's), by exact name, then
    /// ignoring case when @p anyCase.
    i32 NodeOf(std::string_view bone, i32 graft, bool anyCase) const;

    std::vector<Part> parts_;
    std::vector<Graft> grafts_;
    std::vector<Effect> effects_;
    std::vector<Node> nodes_;
    std::vector<Geoset> geosets_;
    std::vector<GeosetMaps> maps_;
    std::vector<Texture> textures_;
    std::vector<u8> geosetHidden_;
    std::vector<u8> effectHidden_;
    /// Per part, per mesh: each binding's node.
    std::vector<std::vector<std::vector<i32>>> meshBones_;
    /// Per part: the node a mesh with no binding rides.
    std::vector<i32> rigidNode_;
    /// Per node: inverse bind times bind world, what a vertex bound to it moves by at bind.
    std::vector<Matrix44f> bindPalette_;
    /// Per geoset: its bind-pose box in the renderer's space.
    std::vector<::whiteout::flakes::ModelBounds> geosetBounds_;
    std::shared_ptr<const D2rUnitLayout> layout_;
    std::shared_ptr<D2rAnimation> animation_;
    std::shared_ptr<const D2rOutfit> outfit_;
    std::shared_ptr<const models::d2r::ItemTransforms> itemTransforms_;
    /// Per unit skeleton bone: its node.
    std::vector<i32> animNodes_;
    u32 bonesToRoot_ = 0;
    u32 unresolvedBones_ = 0;
};

} // namespace whiteout::flakes::io
