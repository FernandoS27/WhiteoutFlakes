#pragma once

// ============================================================================
// D4ModelAdapter — a Diablo IV actor or appearance (D4_SUPPORT_PLAN.md P3.2).
//
// One mesh per LOD-0 sub-object of every chunk, its segments' vertex ranges
// one after another. Space is the game's (+Z up, +X forward, metres), which is
// CoordSpace::Blizzard, so vertices go out as decoded.
//
// Look: an actor's default look, else look 0. A sub-object whose material
// entry is not visible in the look, or names no material, is held back.
//
// Skeleton: node 0 is the model root, which static sub-objects ride; bone i is
// node i + 1. The inverse binds are the bones' `transformSkinningInv` and the
// rest pose is their inverse, so the rest draws the raw buffer (design §3.3:
// in 197 files `transform · transformSkinningInv` would move it by metres).
// Skinned vertices go out through their segment's palette; a segment with an
// empty palette over skinned vertices weighs everything on index 0, and rides
// its sub-object's bone parent. What it plays is D4Animation's: an actor's
// anim sets, or a bare `.ani` on its own appearance.
//
// A player is assembled (d4_player.h): its parts' drawn sub-objects, on one
// skeleton, the body's. Each part's base bones bind to the body's by hash, its
// own (cloth) bones are appended, and its palettes index the merged list.
// ============================================================================

#include "io/d4/d4_effect_resolver.h"
#include "renderer/profiles/diablo4/d4_material_block.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::sno {
enum class SnoGroup : i32;
struct TocEntry;
} // namespace whiteout::sno

namespace whiteout::sno::d4 {
class Game;
struct Actor;
struct Appearance;
struct Cloth;
struct ClothData;
struct Dye;
struct Material;
struct ParticleSystem;
struct Physics;
struct Shader;
struct ShaderMapOverrideDef;
struct SubObject;
} // namespace whiteout::sno::d4

namespace whiteout::flakes::renderer::particle {
struct EmitMesh;
}
namespace whiteout::flakes::renderer::particle::d4 {
struct EmitterDesc;
struct MaterialAnimDesc;
struct RopeDesc;
struct TrailDesc;
} // namespace whiteout::flakes::renderer::particle::d4
namespace whiteout::flakes::renderer::effects {
struct D4LightDesc;
}
namespace whiteout::flakes::renderer::profiles::diablo4 {
struct D4GameLightPrograms;
struct D4GameMaterial;
struct D4GameSkin;
struct D4Persona;
struct D4RigSource;
} // namespace whiteout::flakes::renderer::profiles::diablo4

namespace whiteout::flakes::io {

class D4AssetCache;
class IContentProvider;
class D4Animation;
struct D4Assembly;
struct D4PlayerDesc;
enum class D4Arm : u8;
enum class D4Slot : u8;
enum class D4Form : u8;

/// @brief The baked vertex record GetMeshes uploads: position, normal, UV0,
///        tangent (w the bitangent sign) and UV1, 56 bytes.
std::vector<renderer::model::VertexAttribute> DescribeD4Vertex();

/// @brief Whether @p bytes open as a Diablo IV SNO file: the 0xDEADBEEF magic
///        and after it a format hash, or 0 from 3.2 on (Diablo III has its
///        version there, 15 to 2456).
bool LooksLikeD4(std::span<const u8> bytes);

class D4ModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    /// @brief One emitted geoset: a LOD-0 sub-object of a part.
    struct Geoset {
        u32 part = 0; ///< 0 the actor's own appearance
        u32 chunk = 0;
        u32 subObject = 0;
        /// Into Materials(); -1 when the look holds the sub-object back, and
        /// for a cloth's own mesh.
        i32 material = -1;
        i32 effectGroup = -1; ///< Its SOA's
        i32 dye = -1;         ///< Into Dyes(); -1 for the actor's
        i32 slot = -1;        ///< The D4Slot that showed it, -1 for none
        i32 cloth = -1;       ///< Its SOA's Cloth SNO, -1 for none
        /// Its SOA's dwFlags 0x2: drawn with no culling whatever its pass
        /// says (DrawItem_DrawMesh_q), as a cape's lining is.
        bool twoSided = false;
    };
    /// @brief A dye a slot wears, read with the model.
    struct DyeEntry {
        i32 snoId = -1;
        std::shared_ptr<const sno::d4::Dye> dye;
    };

    /// @brief A material under one pass of its shader.
    struct PassEntry {
        u32 pass = 0; ///< Into Shader::passes
        /// What route A draws it with: NotDrawn when the material or its
        /// shader does not read.
        renderer::profiles::diablo4::D4MaterialBlock block;
        /// Each of the block's bindings as an index into GetTextures(), -1 for none.
        std::array<i32, renderer::profiles::diablo4::kD4Bindings> textures{};
        /// Route B's programs, read with D4AssetCache::GamePrograms on; null
        /// when off or when they cannot run (the reason is logged).
        std::shared_ptr<const renderer::profiles::diablo4::D4GameMaterial> game;
        /// The pixel program's texture registers as indices into GetTextures(),
        /// -1 for one that reads no texture SNO; then the vertex program's;
        /// then the same for its depth pre-pass (D4GameMaterial::depthPass).
        std::vector<i32> gameTextures;
        std::vector<i32> gameVsTextures;
        std::vector<i32> gameDepthTextures;
        std::vector<i32> gameDepthVsTextures;
    };
    /// @brief A material the look draws, read once however many sub-objects
    ///        share it: under its shader's pass 0, and in @ref later under the
    ///        others the game always draws.
    struct MaterialEntry : PassEntry {
        i32 snoId = -1;
        std::string name;
        std::string shaderMap;
        std::string shader; ///< The medium shader's name, which names the family
        i32 shaderId = -1;  ///< That shader: its map's, or the base state's swap
        std::shared_ptr<const sno::d4::Material> material;
        /// What moves of it on a mesh, a trail or a rope; null when nothing does.
        std::shared_ptr<const renderer::particle::d4::MaterialAnimDesc> anim;
        bool animRead = false;
        /// The passes after the first that no ShaderFX asks for, in pass order:
        /// the game draws each in its own layer. A mesh's, a trail's or a
        /// rope's (no particle system's shader has one), those the module has
        /// the programs of, and none without D4AssetCache::GamePrograms.
        std::vector<PassEntry> later;
    };

    /// @brief A particle system the source draws: a `.prt` opened alone.
    struct ParticleEntry {
        i32 snoId = -1;
        std::string name;
        std::shared_ptr<const sno::d4::ParticleSystem> system;
        /// Into Materials(), -1 when its material does not read.
        i32 material = -1;
        /// The runtime's desc, its texture animations and their frames read
        /// with the model; the caller binds its draw.
        std::shared_ptr<const renderer::particle::d4::EmitterDesc> desc;
    };
    /// @brief A trail an effect plays, read with the model.
    struct TrailEntry {
        i32 snoId = -1;
        std::string name;
        /// Into Materials(), -1 when its material does not read.
        i32 material = -1;
        /// Its material left for the caller to bind, as a particle's.
        std::shared_ptr<const renderer::particle::d4::TrailDesc> desc;
    };
    /// @brief A rope an effect plays, read with the model and its `.phy`.
    struct RopeEntry {
        i32 snoId = -1;
        std::string name;
        /// Into Materials(), -1 when its material does not read.
        i32 material = -1;
        std::shared_ptr<const renderer::particle::d4::RopeDesc> desc;
    };

    /// @brief Open the actor, appearance, animation or particle system @p ref
    ///        names (`base:meta\Actor\x.acr`, or a loose file by the same
    ///        name) through @p cache's Game; an animation opens on its
    ///        appearance, a particle system on no geometry.
    static std::shared_ptr<D4ModelAdapter> Load(const ContentRef& ref, D4AssetCache& cache);
    /// @brief As @ref Load; a player, a mount or an NPC in @p outfit (null: bare).
    ///        @p restOnly is for a picture: of an actor's animations it reads
    ///        the one it rests in, and only the effects that one shows. A
    ///        player's hundreds bring most of what its load reads.
    static std::shared_ptr<D4ModelAdapter> Load(const ContentRef& ref, D4AssetCache& cache, const D4PlayerDesc* outfit,
                                                bool restOnly = false);
    /// @brief Actor @p snoId of @p game in @p outfit: a restyle, which stays
    ///        with the Game its model was read with.
    static std::shared_ptr<D4ModelAdapter> LoadActor(const std::shared_ptr<const sno::d4::Game>& game, i32 snoId,
                                                     D4AssetCache& cache, const D4PlayerDesc& outfit);
    /// @brief The actor or appearance @p snoId names, as @ref Load opens it:
    ///        a mesh particle's model, or an effect's actor in look
    ///        @p lookHash (0 its default). Null for any other group.
    ///        @p state replaces the actor's own `dwDefaultShaderMapOverride`.
    static std::shared_ptr<D4ModelAdapter> LoadBySno(i32 snoId, D4AssetCache& cache, u32 lookHash = 0,
                                                     std::optional<u32> state = std::nullopt);

    /// @brief @p appearance drawn in look @p look, with an actor's variant
    ///        materials for @p variant, its shader maps in base state
    ///        @p state (`dwShaderMapOverride`, -1 none). @p provider reads the
    ///        few small textures a material past the bindings is tested for
    ///        (null: none).
    D4ModelAdapter(const sno::d4::Game& game, sno::d4::Appearance appearance, size_t look, i32 variant,
                   IContentProvider* provider = nullptr, u32 state = 0xFFFFFFFFu);
    /// @brief An assembled player: @p assembly's pieces on one skeleton.
    D4ModelAdapter(const sno::d4::Game& game, D4Assembly assembly, i32 variant, IContentProvider* provider = nullptr,
                   u32 state = 0xFFFFFFFFu);
    ~D4ModelAdapter() override;

    // ---- IModelDataSource ----

    std::vector<renderer::model::MeshData> GetMeshes() override;
    /// @brief Every texture a shown geoset's material block binds, once, by
    ///        its storage path. Each samples in the colour space its file
    ///        declares (the asset manager's D4 branch).
    std::vector<renderer::model::TextureData> GetTextures() override;
    /// @brief Empty: the profile builds D4SurfaceTable from @ref Geosets.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }
    renderer::model::SkeletonData GetSkeleton() override;
    /// @brief Empty for a model with no bones; else per geoset, as nodes.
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
    /// @brief The shown geosets' box at rest.
    ::whiteout::flakes::ModelBounds GetBounds() override;
    /// @brief The box of what D4Slot number @p slot shows, -1 for what no slot
    ///        does: a player's head, under @p pose (FrameState's
    ///        `boneWorldMatrices`), at rest without. Not valid when nothing of
    ///        it shows.
    ::whiteout::flakes::ModelBounds BoundsAt(i32 slot, std::span<const Matrix44f> pose = {}) const;
    /// @brief The ragdoll controller's rig (d4_physics.h), then the shown
    ///        sub-objects' cloth (d4_cloth.h); none without physics.
    void CreatePoseStages(renderer::animation::PoseStageList& out) const override;
    /// @brief Whether the death switch would drop anything.
    bool HasDeathRagdoll() const;
    /// @brief Whether anything of it moves by its physics while it lives: a
    ///        live rig's body or a shown sub-object's cloth.
    bool HasLivePhysics() const;

    // ---- IAnimationSource ----

    /// @brief D4Animation's list; one "Bind" sequence with nothing to play.
    std::vector<renderer::model::SequenceInfo> GetSequences() const override;
    /// @brief The pose D4Animation samples, else the rest pose; the held-back
    ///        geosets hidden.
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;
    TransitionPolicy DefaultTransition() const override;
    /// @brief `AnimKey_Neutral`'s clip (D4Animation::Rest).
    i32 RestSequence() const override;

    /// @brief What it plays; null with nothing to play.
    D4Animation* Animation() const {
        return animation_.get();
    }

    // ---- effects (design §3.10) ----

    /// @brief The groups an actor's creation, its clips and its look reach,
    ///        and the particle systems in them read with the model; null for
    ///        anything but an actor.
    std::shared_ptr<const D4EffectPlan> Effects() const {
        return effects_;
    }
    /// @brief What message 1000 starts.
    const std::vector<D4EffectEvent>& CreateEvents() const {
        return createEvents_;
    }
    /// @brief The look's material groups, as indices into Effects().
    const std::vector<i32>& LookGroups() const {
        return lookGroups_;
    }
    /// @brief The keys the actor's messages answer (Look ▸ Effects).
    const std::vector<i32>& MessageKeys() const {
        return messageKeys_;
    }
    /// @brief What message @p key starts, resolved at load; null for a key
    ///        the actor does not answer, and for creation's (CreateEvents).
    const std::vector<D4EffectEvent>* MessageEvents(i32 key) const;
    /// @brief What a clip's permutation starts: its group (into Effects()),
    ///        the link that overrides its events' and its length in seconds.
    struct ClipEffect {
        i32 group = -1;
        u32 link = 0;
        f32 duration = 0.0f;
        f32 speed = 1.0f;
    };
    ClipEffect ClipEffectOf(i32 sequence) const;
    /// @brief The particle system @p snoId's entry, read with the model; -1
    ///        when it was not.
    i32 ParticleIndex(i32 snoId) const;
    /// @brief What the systems that emit from a sub-object are born on: every
    ///        part's first chunk, hidden sub-objects too. Null when no system
    ///        of its effects does.
    const std::shared_ptr<const renderer::particle::EmitMesh>& SurfaceMesh() const {
        return surfaceMesh_;
    }
    /// @brief Light @p snoId as the plan read it with the model; null when it
    ///        was not.
    std::shared_ptr<const renderer::effects::D4LightDesc> LightDesc(i32 snoId) const;
    /// @brief Trail @p snoId as the plan read it; null when it was not.
    const TrailEntry* FindTrail(i32 snoId) const;
    /// @brief Rope @p snoId as the plan read it; null when it was not.
    const RopeEntry* FindRope(i32 snoId) const;
    /// @brief A dressed player's weapon or back item, or a mount's trophy: its
    ///        actor, riding node @p node at @p offset inside the node's world
    ///        (as @ref Hardpoint gives it, moved by the worn items' offsets).
    struct Attachment {
        i32 actor = -1;
        i32 node = 0;
        Matrix44f offset = Matrix44f::identity();
        D4Arm arm{};
    };
    const std::vector<Attachment>& Attachments() const {
        return attachments_;
    }
    /// @brief An actor the effects add, in the look they name.
    struct ActorPayload {
        i32 snoId = -1;
        u32 lookHash = 0;
        std::optional<u32> state; ///< As @ref PayloadState gives it
        auto operator<=>(const ActorPayload&) const = default;
    };
    /// @brief The base state an actor @p e adds takes (`Attach_CreateObject`):
    ///        this actor's under trigger flag 0x400000, else the event's
    ///        `dwShaderMapOverride`; nullopt keeps the actor's own.
    std::optional<u32> PayloadState(const D4EffectEvent& e) const;
    /// @brief @p payload as @ref LoadBySno opens it, of @p game.
    static std::shared_ptr<D4ModelAdapter> LoadPayload(const std::shared_ptr<const sno::d4::Game>& game,
                                                       const ActorPayload& payload, D4AssetCache& cache);
    /// @brief The shader maps' base state (`dwShaderMapOverride`), -1 none.
    u32 ShaderMapState() const {
        return shaderMapState_;
    }
    const std::vector<ActorPayload>& ActorPayloads() const {
        return actorPayloads_;
    }
    /// @brief The longest outro of the materials it draws: how long the actor
    ///        winds down before it is deleted, as an effect's.
    f32 OutroSeconds() const;
    /// @brief A `.prt` or an `.efg` opened alone: its systems play at the origin,
    ///        looping. An `.efg`'s are played by its group (Effects).
    bool PlaysParticlesAlone() const {
        return particlesAlone_;
    }
    /// @brief Where hardpoint @p hash rides: its node, and its frame inside the
    ///        node's world (`BoneWorld·transformInv[bone]·hp.transform`). False
    ///        when the appearance has no such hardpoint.
    bool Hardpoint(u32 hash, i32& node, Matrix44f& offset) const;
    /// @brief Where a particle system, light or actor linked to @p link (0
    ///        `default`) rides (`sub_140B93F30`): @p node -1 for the actor's
    ///        origin, as when it has no such hardpoint. On a gizmo of type 23 or
    ///        48 (barrels, sacks, urns) an empty link, or one the model lacks,
    ///        takes `HP_chest` first.
    void AttachPoint(u32 link, i32& node, Matrix44f& offset) const;
    /// @brief Hardpoint @p hash's place at rest, in the model's metres.
    std::optional<Vector3f> HardpointRest(u32 hash) const;

    // ---- the drawable ----

    std::span<const Geoset> Geosets() const {
        return geosets_;
    }
    std::span<const MaterialEntry> Materials() const {
        return materials_;
    }
    const std::vector<ParticleEntry>& Particles() const {
        return particles_;
    }
    /// @brief The material geoset @p g draws, or null when it is held back.
    const MaterialEntry* MaterialOf(usize g) const;
    /// @brief The dye geoset @p g wears, or null for the actor's.
    const sno::d4::Dye* DyeOf(usize g) const;
    /// @brief Geoset @p g by the game's segments, for route B; null for a
    ///        model with no bones, when route B is off, and for a geoset a
    ///        segment of which spans more bones than a palette holds.
    std::shared_ptr<const renderer::profiles::diablo4::D4GameSkin> GameSkin(usize g) const;
    /// @brief Route B's light programs, the install's; null when route B is off.
    const std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms>& GameLights() const {
        return gameLights_;
    }
    std::span<const DyeEntry> Dyes() const {
        return dyes_;
    }
    /// @brief The actor's own appearance; an assembled player's skeleton is
    ///        the merged one.
    const sno::d4::Appearance& Appearance() const {
        return *appearance_;
    }
    /// @brief Part @p part's appearance (0 the actor's own).
    const sno::d4::Appearance& PartAppearance(u32 part) const;
    /// Take the rest positions of @p geoset into @p bounds.
    void GrowBy(::whiteout::flakes::ModelBounds& bounds, const Geoset& geoset) const;
    /// @brief The parts' appearance ids, 0 first; one entry for a plain model.
    const std::vector<i32>& PartIds() const {
        return partIds_;
    }
    /// @brief An assembled player's slot fallbacks and empty slots.
    const std::vector<std::string>& MissingComponents() const {
        return missing_;
    }
    const std::vector<D4Slot>& EmptySlots() const {
        return emptySlots_;
    }
    /// @brief Whether the model was assembled from a player's parts.
    bool Dressed() const {
        return dressed_;
    }
    size_t Look() const {
        return look_;
    }
    /// @brief The actor's `eType` (1 monster, 2 gizmo, 5 prop, 8 item), -1
    ///        for an appearance or a clip opened alone.
    i32 ActorType() const {
        return actorType_;
    }
    /// @brief The actor's `eActorGizmoType`, -1 when it names none.
    i32 GizmoType() const {
        return gizmoType_;
    }
    /// @brief The actor's `ePlayerClass`, -1 when it is not a player.
    i32 PlayerClass() const {
        return playerClass_;
    }
    /// @brief A player's `eGender` (0 male, 1 female), -1 otherwise.
    i32 Gender() const {
        return gender_;
    }
    /// @brief The druid's form it was dressed in; Human for anything else.
    D4Form Form() const {
        return form_;
    }
    /// @brief The actor's SNO id, -1 for an appearance or a clip opened alone.
    i32 ActorId() const {
        return actorId_;
    }
    /// @brief The Game it was read with; null for one built from parts at hand.
    const std::shared_ptr<const sno::d4::Game>& SharedGame() const {
        return game_;
    }
    /// @brief What a dressed player, mount or NPC wears; null for anything else.
    const std::shared_ptr<const D4PlayerDesc>& Outfit() const {
        return outfit_;
    }
    /// @brief Wear @p outfit's colours: each slot's dye and the body's. In
    ///        everything else it is the outfit the model was read in
    ///        (D4PlayerDesc::SameShape). @ref GetTextures and the surface table
    ///        (RefreshD4Colours) follow.
    void SetColours(const D4PlayerDesc& outfit);
    /// @brief The body's colours; null when the outfit chooses none.
    const std::shared_ptr<const renderer::profiles::diablo4::D4Persona>& Persona() const {
        return persona_;
    }
    /// @brief Their textures as indices into @ref GetTextures, by
    ///        D4PersonaTexture; -1 for none.
    const std::array<i32, 4>& PersonaTextures() const {
        return bodyTextures_.persona;
    }
    /// @brief The skin's own colour textures, as (index of the material's,
    ///        index of the one to draw instead) into @ref GetTextures.
    const std::vector<std::pair<i32, i32>>& SkinTextures() const {
        return bodyTextures_.skin;
    }
    /// @brief The paths of the textures @p outfit's body adds to this model's.
    std::vector<std::string> BodyTexturePaths(const D4PlayerDesc& outfit) const;
    /// @brief Bones + 1: node 0 is the model root.
    usize NodeCount() const {
        return restWorld_.size();
    }
    /// @brief Node @p n's world at rest, the inverse of its skinning inverse.
    const Matrix44f& RestWorld(usize n) const;

private:
    struct Texture {
        std::string path;
    };

    /// Reads GlobalData's states when @p state names one; before any material.
    void SetShaderMapState(const sno::d4::Game& game, u32 state);
    /// @ref Load past the name: @p entry of @p group, @p what naming it in the log.
    static std::shared_ptr<D4ModelAdapter> LoadEntry(const std::shared_ptr<const sno::d4::Game>& shared,
                                                     sno::SnoGroup group,
                                                     const sno::TocEntry& entry, D4AssetCache& cache,
                                                     const std::string& what, u32 lookHash = 0,
                                                     const D4PlayerDesc* outfit = nullptr,
                                                     std::optional<u32> state = std::nullopt, bool restOnly = false);
    void BuildNodes();
    void BuildGeosets(const sno::d4::Game& game, i32 variant, IContentProvider* provider);
    /// Append each part's own bones to the body's skeleton in @p assembly.
    void MergeSkeletons(D4Assembly& assembly);
    i32 DyeIndex(const sno::d4::Game& game, i32 snoId);
    /// The node part @p part's bone @p bone is, 0 (the root) when out of range.
    i32 NodeOf(u32 part, i32 bone) const;
    /// The entry of particle system @p snoId, read once; -1 when it does not read.
    i32 AddParticleSystem(const sno::d4::Game& game, i32 snoId, IContentProvider* provider, const std::string& what);
    void BuildEffects(const sno::d4::Game& game, const sno::d4::Actor& actor, IContentProvider* provider,
                      const std::string& what, bool createOnly);
    /// Play @p effectGroup as an actor's creation would. False when it does not read.
    bool PlayEffectAlone(const sno::d4::Game& game, i32 effectGroup, IContentProvider* provider,
                         const std::string& what);
    /// Everything @p plan and the actor's own events start.
    void ReadEffects(const sno::d4::Game& game, std::shared_ptr<D4EffectPlan> plan, IContentProvider* provider,
                     const std::string& what);
    void BuildSurfaceMesh();
    /// Read the shown geosets' Cloth SNOs and @p actor's physics definitions.
    void ResolvePhysics(const sno::d4::Game& game, const sno::d4::Actor* actor, const std::string& what);
    const sno::d4::Cloth* ClothDef(i32 snoId) const;
    /// @p g's cooked cloth; null for a geoset the game simulates none for.
    const sno::d4::ClothData* ClothDataOf(const Geoset& g) const;
    renderer::profiles::diablo4::D4RigSource RigSource() const;
    i32 TextureFor(const sno::d4::Game& game, i32 snoId);
    /// A persona's textures, listed after @ref textures_, and what draws them.
    struct BodyTextures {
        std::vector<std::string> paths;
        std::array<i32, 4> persona{-1, -1, -1, -1};
        std::vector<std::pair<i32, i32>> skin;
    };
    BodyTextures BodyTexturesOf(const renderer::profiles::diablo4::D4Persona* persona) const;
    /// @p outfit's body on @p actor. Once every other texture is listed.
    void SetPersona(const sno::d4::Actor& actor, const D4PlayerDesc& outfit);
    /// Materials() index of @p materialId, read and its block built on first use.
    /// @p particle: a particle system's, whose particles animate its textures
    /// themselves; any other has MaterialEntry::anim read.
    i32 MaterialIndex(const sno::d4::Game& game, i32 materialId, IContentProvider* provider, bool particle = false);
    /// Read @p entry's shader and build its block.
    void BuildBlock(const sno::d4::Game& game, MaterialEntry& entry, IContentProvider* provider);
    /// @p out's block: @p entry's material under pass @p out.pass of @p shader.
    void BuildPassBlock(const sno::d4::Game& game, const MaterialEntry& entry, const sno::d4::Shader& shader,
                        renderer::profiles::diablo4::D4Family family, IContentProvider* provider, PassEntry& out);
    /// The texture indices of @p entry's programs.
    void ResolveGameTextures(const sno::d4::Game& game, PassEntry& entry);
    /// Route B's programs for every material, its later passes, and each
    /// geoset's segments.
    void BuildGamePrograms(const sno::d4::Game& game, IContentProvider* provider, const std::string& what);
    /// Up to four nodes and weights for vertex @p v of a segment whose palette
    /// is @p palette, read from @p indices / @p weights (empty for a rigid one).
    void InfluenceOf(u32 part, const sno::d4::SubObject& so, const std::vector<i32>& palette,
                     const std::array<u8, 4>* indices, const std::array<u8, 4>* weights,
                     i32 (&nodes)[4], f32 (&w)[4]) const;

    std::shared_ptr<const sno::d4::Game> game_;
    std::shared_ptr<const D4PlayerDesc> outfit_;
    std::unique_ptr<const sno::d4::Appearance> appearance_;
    /// Parts 1..n of an assembled player.
    std::vector<std::unique_ptr<const sno::d4::Appearance>> parts_;
    /// Per part (0 empty: the identity), its bones' indices in the merged skeleton.
    std::vector<std::vector<i32>> partBones_;
    std::vector<i32> partIds_;
    std::vector<DyeEntry> dyes_;
    std::vector<std::string> missing_;
    std::vector<D4Slot> emptySlots_;
    bool dressed_ = false;
    size_t look_ = 0;
    i32 actorId_ = -1;
    i32 actorType_ = -1;
    i32 gizmoType_ = -1;
    u32 shaderMapState_ = 0xFFFFFFFFu;
    /// GlobalData's states, read when @ref shaderMapState_ names one.
    std::vector<sno::d4::ShaderMapOverrideDef> shaderMapStates_;
    i32 playerClass_ = -1;
    i32 gender_ = -1;
    D4Form form_{};
    std::vector<Geoset> geosets_;
    std::vector<MaterialEntry> materials_;
    std::vector<std::shared_ptr<const renderer::profiles::diablo4::D4GameSkin>> gameSkins_;
    std::shared_ptr<const renderer::profiles::diablo4::D4GameLightPrograms> gameLights_;
    std::vector<ParticleEntry> particles_;
    std::shared_ptr<const renderer::particle::EmitMesh> surfaceMesh_;
    std::vector<std::pair<i32, std::shared_ptr<const renderer::effects::D4LightDesc>>> lights_;
    std::vector<TrailEntry> trails_;
    std::vector<RopeEntry> ropes_;
    std::vector<ActorPayload> actorPayloads_;
    std::vector<Attachment> attachments_;
    std::vector<Texture> textures_;
    std::shared_ptr<const renderer::profiles::diablo4::D4Persona> persona_;
    BodyTextures bodyTextures_;
    std::vector<Matrix44f> inverseBind_;
    std::vector<Matrix44f> restWorld_;
    std::vector<i32> nodeParent_;
    std::shared_ptr<D4Animation> animation_;
    bool particlesAlone_ = false;
    std::shared_ptr<const D4EffectPlan> effects_;
    std::vector<D4EffectEvent> createEvents_;
    std::vector<i32> lookGroups_;
    std::vector<i32> messageKeys_;
    std::map<i32, std::vector<D4EffectEvent>> messageEvents_;
    /// Unconditional, so the layout never depends on WDX_HAS_PHYSICS.
    std::vector<std::pair<i32, std::shared_ptr<const sno::d4::Cloth>>> cloths_;
    std::shared_ptr<const sno::d4::Physics> livePhysics_;
    std::shared_ptr<const sno::d4::Physics> deathPhysics_;
    i32 physicsMaterial_ = 0;
    f32 ragdollFollow_ = 0.5f;
};

} // namespace whiteout::flakes::io
