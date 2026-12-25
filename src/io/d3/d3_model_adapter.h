#pragma once

// ============================================================================
// D3ModelAdapter — Diablo III actors and appearances.
//
// Named for the format, as the house rule requires; the *profile* is named for
// the game (Diablo3Profile). Sibling to MdxModelAdapter / M2ModelAdapter /
// M3ModelAdapter.
//
// ---------------------------------------------------------------------------
// D3 is the first format where the thing you load is not the thing you draw
//
// An `.acr` (Actor) is a gameplay object: bounds, a tag map, an AnimSet, and a
// weighted list of *look* names. An `.app` (Appearances) is the model: bones,
// geosets, materials, looks. `LoadActor` follows the first to the second and
// keeps the AnimSet; `LoadAppearance` opens one `.app`, uses look 0 and has no
// animations, which is what a model browser wants and what the offline gates
// use.
//
// **Neither calls native::loadActorModel.** That helper resolves snoAppearance
// / snoAnimSet / snoPhysics through a bare AssetProvider, which is a parse per
// reference with no sharing — and sharing is the norm here (594 actors name one
// appearance). So the adapter walks those references itself through D3SnoCache
// and gets the same shape with the parses deduplicated. The helper stays useful
// for a one-shot tool; it is not the renderer's path.
//
// ---------------------------------------------------------------------------
// The two bind poses, which is the highest-risk decision in the format
//
// A BoneStructure carries five PRSTransforms and three of the APP spec's five
// labels are wrong. Measured over Barbarian_Male's 47 bones to 1e-6:
//
//   tTransform0  model-space bind pose A          tTransform1  exact inverse of A
//   tTransform2  LOCAL parent-relative bind pose  tTransform3  model-space bind pose B
//   tTransform4  exact inverse of B
//
// A and B are *not the same pose*: 8.0% of bones over a 400-file sample have
// tTransform3 != tTransform0, deltas up to 19.9 units on a ~7-unit character,
// and 173 of 192 of them carry non-zero skin weight.
// Skeleton_BuildSkinningPaletteAndBounds reads bone+180, which is disk 0xEC —
// tTransform4. So:
//
//   inverseBindMatrices[i]  <-  tTransform4      // NOT tTransform1
//   localBindPose[i]        <-  tTransform2      // seeds an untracked bone
//   attachmentFrame[i]      <-  tTransform1      // hardpoints, trails, particles
//
// The mesh is authored in B's frame and the skeleton animates in A's, so the
// bind-pose palette is A·B-1 and is not identity for those 8%. Substituting
// tTransform1 makes 92% of every model correct and detonates the rest — which
// reads as "the exporter is broken" rather than as a wrong field.
//
// ---------------------------------------------------------------------------
// Rigid first
//
// 3,994 of 4,372 sampled sub-objects carry no vertex weights at all: they are
// positioned by SubObject.nBoneIndex. The rigid path is the common case and
// treating it as a fallback is backwards. Influence bone indices are *global*
// (21,701/21,701 sampled below boneCount) so there is no palette to remap, and
// weights already sum to 1.
//
// No 45-bone draw split. That is a constant-buffer artifact of the original —
// matBones is 135 float4 and the upload truncates past it — and our palette is
// not that buffer. D3's real ceiling is 512.
// ============================================================================

#include "io/d3/d3_sno_cache.h"
#include "io/d3/d3_types.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/content_ref.h"
#include "whiteout/flakes/model_source.h"

#include <whiteout/sno/d3/native/d3_native.h>

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace whiteout::flakes::renderer::profiles::diablo3 {
struct D3ClothPiece;
struct D3Dressing;
}

namespace whiteout::flakes::io {

// ---------------------------------------------------------------------------
// The canonical texture set
//
// `.m3` had no texture list and needed CollectM3Textures to invent a canonical
// order. D3 has the same problem for the same reason — texture identity is a
// SNO id on a material entry, not an index into a model-level array — so it
// gets the same solution, and the same invariant: `GetTextures()` emits exactly
// this list and BuildD3SurfaceTable indexes into the same call, so the two
// agree by construction rather than by parallel iteration. That invariant broke
// twice on `.m3` before it was written down.
// ---------------------------------------------------------------------------

/// @brief Every texture the chosen look's runtime materials bind, deduped by
///        (SNO id, cube), first-seen order.
///
/// With @p cache the materials are the merged ones (D3RuntimeMaterial) and an
/// entry is live when a pass of either ShaderMap chain declares its type;
/// without one, the embedded material and the slot rule stand in.
std::vector<D3TextureRef> CollectD3Textures(const d3n::Appearances& app, u32 lookIndex,
                                            D3SnoCache* cache);

/// @brief The same list, widened by whatever the per-geoset look overrides
///        reach.
///
/// @p lookByGeoset is parallel to @p emitted and may be shorter or empty; every
/// geoset it does not cover uses @p lookIndex. The uniform prefix is emitted
/// first and unchanged, so a model with no override produces a list identical
/// to the two-argument form — the canonical order is an index space the surface
/// table holds ids into, and permuting it silently rebinds every texture.
std::vector<D3TextureRef> CollectD3Textures(const d3n::Appearances& app, u32 lookIndex,
                                            std::span<const D3SubObjectRef> emitted,
                                            std::span<const u32> lookByGeoset, D3SnoCache* cache);

/// @brief The material serving @p sub under @p lookIndex, or null.
///
/// `SubObject.szName` — *not* `szMaterialName`, whose name lies: it holds a
/// per-instance mesh id. Matched against `AppearanceMaterial.szName`
/// case-insensitively (the runtime compares 4-byte hashes; the disk holds the
/// strings), then `arVariants[lookIndex]` selects the per-look variant.
/// Measured: 2413 of 2413 corpus sub-objects join on szName, 1 on
/// szMaterialName.
const d3n::SubObjectAppearance* D3VariantFor(const d3n::Appearances& app, const d3n::SubObject& sub,
                                             u32 lookIndex);

/// @brief The material a variant draws with, as the engine builds it.
///
/// `Appearance_CreateRuntimeInstance` (Switch 0x71001A5470): with no Material
/// SNO it is the embedded copy; with one, it is the SNO's ShaderMap, colours and
/// entries, and the embedded copy contributes only its entries of the types
/// D3TypeOverlaysMaterial names. The embedded copy is mostly a placeholder
/// where a SNO exists — `a3dun_keep_Walls_A_mstr` embeds [1, 2] against the
/// Material's [1, 4, 5]. Without @p cache the embedded copy stands.
d3n::UberMaterial D3RuntimeMaterial(const d3n::SubObjectAppearance& variant, D3SnoCache* cache);

/// @brief The baked vertex record D3ModelAdapter::GetMeshes uploads.
///
/// 68 bytes: position, normal, both UV sets, tangent + bitangent sign, both
/// vertex colours packed two-to-a-lane, and the raw binormal bytes. Exposed so the geometry test can assert
/// the offsets rather than infer them from a render.
std::vector<renderer::model::VertexAttribute> DescribeD3Vertex();

/// @brief `IModelSource` over a parsed Diablo III appearance.
class D3ModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    /// @brief Open an `.acr`: follow snoAppearance, pick a look, keep the
    ///        AnimSet. @p bytes is the actor file the caller already read.
    static std::shared_ptr<D3ModelAdapter> LoadActor(const ContentRef& ref,
                                                     std::span<const u8> bytes, D3SnoCache& cache,
                                                     bool lazyClips = true);

    /// @brief The same, for an actor named by SNO id rather than by a file.
    ///
    /// A TriggerEvent's group 1 payload is a child model with no path and no
    /// bytes to sniff — the `.acr` comes out of the cache and nothing else is
    /// different. See `io/d3/d3_effect_resolver.h`.
    static std::shared_ptr<D3ModelAdapter> LoadActorBySno(i32 snoActor, D3SnoCache& cache,
                                                          bool lazyClips = true);

    /// @brief Open an `.app` directly. Look 0, no animations.
    static std::shared_ptr<D3ModelAdapter> LoadAppearance(const ContentRef& ref,
                                                          std::span<const u8> bytes,
                                                          D3SnoCache& cache);

    D3ModelAdapter(std::shared_ptr<const d3n::Appearances> app, u32 lookIndex);

    // ---- IModelDataSource ----

    /// @brief One geoset per SubObject across tGeoSet0 then tGeoSet1.
    ///
    /// Parallel arrays, never MeshData::baked: `.m2` and `.m3` bake because
    /// their on-disk blob is already a valid vertex buffer, and D3's is not —
    /// every field but position needs unpacking, so there is no verbatim upload
    /// to preserve.
    std::vector<renderer::model::MeshData> GetMeshes() override;

    /// @brief One TextureData per CollectD3Textures entry.
    ///
    /// `sharedKey` is `"#<snoId>"` and **not** a scheme-prefixed name: the
    /// staging path parses that field with a fixed convention — a leading '#'
    /// means file id, anything else is a path — so any other spelling resolves
    /// against nothing and every texture sits on the white placeholder with no
    /// error anywhere.
    std::vector<renderer::model::TextureData> GetTextures() override;

    /// @brief Empty by design, M2's and M3's precedent: per-material data does
    ///        not fit MaterialData, and the profile builds D3SurfaceTable
    ///        straight off @ref SourceAppearance.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }

    /// @brief arBones as a node tree, with tTransform4 as the inverse bind.
    ///
    /// `nodePivots` stays empty — a PRSTransform is a complete local transform
    /// with no separate pivot to compose around, exactly as for `.m3`.
    renderer::model::SkeletonData GetSkeleton() override;

    /// @brief Per-geoset influences. Rigid sub-objects get one bone at weight
    ///        1; skinned ones expand three influences into four lanes.
    std::vector<renderer::model::SkinWeightData> GetSkinWeights() override;

    std::vector<renderer::ParticleEmitterConfig> GetParticleConfigs() override {
        return {};
    }
    std::vector<renderer::effects::RibbonEmitterConfig> GetRibbonConfigs() override {
        return {};
    }
    /// @brief The bones' authored collision primitives, at LOD 0.
    ///
    /// Data only — nothing is simulated, and every shape comes back
    /// `CollisionBodyKind::None`. Building them is also the only cheap check of
    /// the shape decode: a sphere read as a box or a capsule whose endpoints
    /// were taken for scales is obvious on screen and invisible to every
    /// numeric gate. See `profiles/diablo3/d3_collision.h`.
    std::vector<renderer::model::CollisionShapeData> GetCollisionShapes() override;

    /// @brief The cloth debug wireframes, one per cloth the stage will build.
    ///
    /// Ordered and filtered identically to the stage's pieces, because the
    /// index is what `FrameState::clothParticles` is keyed by — both go through
    /// @ref ResolveClothPieces and then the same `D3BuildCloth` acceptance.
    /// Empty in a build with physics off, where no stage runs to move them.
    std::vector<renderer::model::ClothOverlayData> GetClothOverlays() override;

    /// @brief Appearances::tBounds, which D3 ships directly. Preferred over the
    ///        interface's union-over-positions default.
    ::whiteout::flakes::ModelBounds GetBounds() override;

    // ---- IAnimationSource ----

    std::vector<renderer::model::SequenceInfo> GetSequences() const override;
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;

    /// @brief A switch blends over the incoming clip's nBlendTicksFromOtherAnim
    ///        from the outgoing pose frozen where it stood
    ///        (`Anim_InitPlaybackState` @0x710033B9D0): Warcraft III's snapshot.
    TransitionPolicy DefaultTransition() const override;

    /// @brief The idle, tag 0x11000: what a character stands in.
    i32 RestSequence() const override {
        return SequenceForTag(0x11000);
    }

    void CreatePoseStages(renderer::animation::PoseStageList& out) const override;

    // ---- physics ----------------------------------------------------------
    //
    // D3 has no model-level "ragdoll now": the client builds the rig on a
    // gameplay event and stops the actor animating in the same call. So the
    // trigger belongs to whatever stands in for gameplay — the host, not the
    // renderer (`feedback_renderer_scope`) — and it is the actor's, not this
    // adapter's: ModelLoader::SetD3Ragdoll.

    /// @brief Whether this appearance has a rig that could collapse at all.
    ///
    /// The same predicate that decides whether a stage is built, so a host
    /// button and the stage cannot disagree about whether there is anything to
    /// press. Pure data — no solver — so it answers honestly in a build with
    /// physics off, where the switch does nothing.
    bool HasPhysicsRig() const;

    // ---- looks ------------------------------------------------------------
    //
    // The choice is the host's. The adapter defaults to the engine's weighted
    // pick with a *fixed* seed so a reload is reproducible; the renderer never
    // randomises behind the user. Census says the pick almost never has a
    // choice to make: weight 0 x 140,044 against 100 x 13,071.

    std::span<const std::string> Looks() const {
        return lookNames_;
    }
    u32 LookIndex() const {
        return lookIndex_;
    }
    /// @brief Choose a look. A look change rebuilds the surface table and
    ///        nothing else — the engine's own boundary
    ///        (ActorModel_BuildSubObjectRenderRecords runs once per look
    ///        change) — so the mesh upload survives.
    void SetLookIndex(u32 index);

    // ---- dressing ---------------------------------------------------------
    //
    // A player Appearance carries every armour variant at once — naked, light,
    // medium and heavy, for all four slots, plus the death and skill meshes —
    // and the game decides which of them draw. Nothing in the file says; the
    // rules live in ActorModel_ApplyLook. So the adapter holds the answer and
    // does not compute it: profiles::diablo3::D3CharacterAppearance is the only
    // caller, exactly as WowCharacterAppearance is for M2's geoset selection.

    /// @brief Which emitted geosets are held back. One byte per geoset, empty
    ///        for "all of them draw".
    ///
    /// Empty is the default and the only state a creature or a prop is ever in
    /// — the same reason M2's visible-geoset set defaults to everything rather
    /// than to nothing.
    void SetGeosetHidden(std::vector<u8> hidden) {
        geosetHidden_ = std::move(hidden);
    }
    std::span<const u8> GeosetHidden() const {
        return geosetHidden_;
    }

    /// @brief Per-geoset look override. Empty = every geoset resolves its
    ///        material at @ref LookIndex.
    ///
    /// The look is per *item* in the original — each equipped piece carries its
    /// own look name on tag 0x10401 — and one material serves a whole weight
    /// class, so a heavy chest and heavy boots from two different sets are one
    /// material read at two variant indices. A model-wide index cannot express
    /// that, which is why this is a vector and not a second scalar.
    void SetGeosetLooks(std::vector<u32> lookByGeoset) {
        geosetLooks_ = std::move(lookByGeoset);
        RefreshLookVisibility();
    }
    std::span<const u32> GeosetLooks() const {
        return geosetLooks_;
    }

    /// @brief Per-geoset dye rows (0 undyed, 2..22 a `dye_ramp` row), parallel
    ///        to the emitted geosets like the hidden set and the looks. Flows
    ///        through FrameState; empty = undyed. Dye 1 (hidden) must be
    ///        resolved to the naked look upstream and never lands here.
    void SetGeosetDyes(std::vector<i32> dyes) {
        geosetDyes_ = std::move(dyes);
    }
    std::span<const i32> GeosetDyes() const {
        return geosetDyes_;
    }

    /// A model an outfit hung on this one: its helm, a shoulder, a weapon.
    struct Worn {
        i32 visualSlot = 0;    ///< native::EVisualSlot, or a cosmetic's (d3_cosmetics.h)
        std::string hardpoint; ///< Of this model
        f32 scale = 1.0f;
        std::shared_ptr<const D3ModelAdapter> model;
    };
    /// @brief What it wears now, for an export: the actors are the loader's.
    void SetWornModels(std::vector<Worn> worn) {
        worn_ = std::move(worn);
    }
    std::span<const Worn> WornModels() const {
        return worn_;
    }

    /// @brief The look geoset @p g resolves under, override or not.
    u32 LookForGeoset(usize g) const {
        return (g < geosetLooks_.size()) ? geosetLooks_[g] : lookIndex_;
    }

    /// @brief Geoset @p g's runtime material under its current look
    ///        (D3RuntimeMaterial); empty when its name found no material.
    const d3n::UberMaterial* RuntimeMaterial(usize g) const {
        return g < runtimeMaterials_.size() ? &runtimeMaterials_[g] : nullptr;
    }

    const d3n::Appearances& SourceAppearance() const {
        return *app_;
    }
    /// @brief The `.acr` this was opened from, or null for @ref LoadAppearance.
    ///
    /// Kept for one reason: `arMsgTriggeredEvents` is how a particle system
    /// reaches the model (see `d3_effect_resolver.h`), and nothing downstream
    /// of the appearance can see it.
    const d3n::Actor* SourceActor() const {
        return actor_.get();
    }
    std::shared_ptr<const d3n::Appearances> SharedAppearance() const {
        return app_;
    }
    /// @brief The `.app`'s own SNO id. Half of the drawable cache key.
    i32 AppearanceSno() const {
        return app_ ? app_->dwSnoId : -1;
    }

    /// @brief The SubObjects GetMeshes emits, in emission order. `geosetId`
    ///        indexes into this, and the surface table takes it so the skip
    ///        filter is never derived twice.
    std::span<const D3SubObjectRef> EmittedSubObjects() const {
        return emitted_;
    }
    /// @brief The SubObject behind emitted geoset @p g, or null.
    const d3n::SubObject* SubObjectAt(usize g) const;

    /// @brief The frame hardpoints, trails and particle attachments read —
    ///        tTransform1, which is *not* what the palette inverts. Parallel to
    ///        the skeleton's nodes. Nothing consumes it yet; recovering it later
    ///        would mean re-walking the bones.
    std::span<const Matrix44f> AttachmentFrames() const {
        return attachmentFrames_;
    }

    /// @brief Attach the actor half: the AnimSet's clips and the sequence
    ///        table built from its core tag map.
    void BindAnimations(D3SnoCache& cache, std::shared_ptr<const d3n::AnimSet> animSet,
                        bool lazy);

    /// @brief One `KeyframedAttachment` of a clip, resolved to a time in it.
    ///
    /// The third of the three sites a TriggerEvent is authored at, and the one
    /// keyed on a *frame* rather than on a message: 52,138 attachments over
    /// 10,484 of the 15,258 shipped anims, carrying 4,243 distinct `.prt` and
    /// 549 distinct `.acr`. See `io/d3/d3_effect_resolver.h`.
    struct ClipAttachment {
        /// Where in the clip it fires. `flFrame / (flFramesPerTick * 60)`,
        /// the same conversion the clip's own duration uses.
        i32 timeMs = 0;
        /// Owned by the clip's cached `Anim`, which the adapter holds for its
        /// own lifetime — so this outlives any frame that reads it.
        const d3n::TriggerEvent* event = nullptr;
    };

    /// @brief Sequence @p sequence's keyframed attachments in permutation
    ///        @p variant, in ascending time.
    ///
    /// Resolves the clip if lazy loading has not already. Empty for a clip
    /// with no attachments (4,774 of the shipped anims), for one that does not
    /// resolve, and for a browsed `.app` with no AnimSet at all.
    std::span<const ClipAttachment> ClipAttachments(i32 sequence, u32 variant = 0) const;

    /// @brief Where a play of a sequence stands: which permutation, which lap
    ///        of it, and how far in.
    ///
    /// The client re-picks the permutation on every wrap, weighted by perm+100,
    /// and draws each pick's speed as perm+104 + perm+108 * U (`sub_710041A420`),
    /// so a looping play is a run of laps of different lengths. Walked from the
    /// play's unwrapped elapsed time, off one actor's @p seed, which keeps it a
    /// function of the request: the adapter is shared by every actor wearing
    /// the appearance.
    struct Cursor {
        u32 variant = 0;
        i32 lap = 0;
        f32 frame = 0.0f;     ///< Into the permutation.
        f32 localSec = 0.0f;  ///< Into the lap, at the permutation's rate.
        f32 lengthSec = 0.0f; ///< The permutation's duration.
        /// A lap that swapped permutation fades in over the new one's perm+96
        /// ticks from the last frame of the one before
        /// (`Anim_SampleClipPoseWithCrossfade` @0x7100339E40); -1 when not.
        i32 fromVariant = -1;
        f32 weight = 1.0f;
    };
    Cursor CursorOf(const ClipRef& clip, u32 seed, bool forceLoop) const;

    /// @brief The sequence that plays animation tag @p tagId, or -1. A spawned
    ///        actor plays its event's tag (`TriggerEvent` +0x14C), 0x11000 —
    ///        the idle — on nearly all of them.
    i32 SequenceForTag(i32 tagId) const;
    /// @brief The tag sequence @p sequence plays for, -1 past the list.
    i32 TagOfSequence(i32 sequence) const {
        return sequence >= 0 && static_cast<usize>(sequence) < clips_.size() ? clips_[static_cast<usize>(sequence)].tagId
                                                                             : -1;
    }

    /// @brief How the actor holds its weapons (the engine's 28 weapon classes,
    ///        in the order of `d3n::AnimSet`'s maps); -1 for the core map alone.
    ///
    /// The class's clips take the places of the core ones of their tags, so a
    /// sequence number goes on meaning what it did; the tags only the class has
    /// come after them. False when nothing changed.
    bool SetWeaponClass(i32 weaponClass);
    /// @brief Whether the model has clips of its own for @p weaponClass.
    bool HasWeaponClass(i32 weaponClass) const;
    i32 WeaponClass() const {
        return weaponClass_;
    }

    /// @brief What `D3CharacterAppearance` dressed this model in, kept with it:
    ///        two of one character wear their own.
    std::shared_ptr<renderer::profiles::diablo3::D3Dressing>& Dressing() const {
        return dressing_;
    }

private:
    /// @brief The half `LoadActor` and `LoadActorBySno` share: resolve the
    ///        appearance, pick a look, keep the physics and the AnimSet.
    ///        @p what names the actor in the diagnostics.
    static std::shared_ptr<D3ModelAdapter> FromActor(std::shared_ptr<const d3n::Actor> actor,
                                                     D3SnoCache& cache, bool lazyClips,
                                                     const std::string& what);

    /// @brief Decide which SubObjects are drawable, once, so every per-geoset
    ///        accessor takes the same skips and `geosetId` means one thing.
    void BuildEmittedSubObjects();
    void BuildClips();
    void BuildSkeletonCache();

    /// @brief The model's cloth pieces with `geoset` and `clothSno` filled in,
    ///        plus the `.clt` each one resolved to.
    ///
    /// Shared by the stage and the overlay so the two cannot disagree about
    /// which cloth is which: the look is per geoset here, not per model, so the
    /// `.clt` has to be re-resolved against the look the geoset actually draws.
    /// Returns false when there is no cloth or no cache to read one through.
    bool ResolveClothPieces(
        std::vector<renderer::profiles::diablo3::D3ClothPiece>& pieces,
        std::vector<std::shared_ptr<const d3n::Cloth>>& cloths) const;

    /// @brief One permutation of a clip, resolved once the Anim lands.
    struct Variant {
        f32 fps = 0.0f;
        f32 durationSec = 0.0f; ///< (frames - 1) / fps
        u32 weight = 0;         ///< dwSelectionWeight, perm+100
        f32 speed = 1.0f;       ///< flSpeedScalar, perm+104
        f32 speedJitter = 0.0f; ///< flUnknown6C, perm+108
        f32 swapBlendSec = 0.0f; ///< nBlendTicksSamePermSwap / 60
        /// @brief Permutation bone -> our node; -1 for one this appearance lacks.
        std::vector<i32> boneMap;
        std::vector<ClipAttachment> attachments;
    };

    /// @brief One playable clip: a tag and the Anim it names.
    struct Clip {
        i32 tagId = 0;
        i32 animSno = -1;
        std::string name;
        /// @brief Permutation 0's duration: the sequence's window.
        mutable f32 durationSec = 0.0f;
        /// @brief Permutation 0's nBlendTicksFromOtherAnim, clamped to the clip.
        mutable i32 blendInMs = 0;
        /// @brief The loop mode, `Anim::dwFlags2`: 2 loops, 0 plays once and
        ///        holds (10,932 of 15,235 shipped clips; nothing else occurs).
        mutable bool loops = true;
        /// @brief `vMovementVelocity.x * 60`, D3 units a second.
        mutable f32 moveSpeed = 0.0f;
        /// @brief Parsed clip. Null until first play when lazy loading is on.
        mutable std::shared_ptr<const d3n::Anim> anim;
        mutable std::vector<Variant> variants;
        mutable bool resolved = false;
    };

    /// @brief Write @p clip's pose at @p cursor over @p t / @p r / @p s, which
    ///        hold the bind (or an older clip) for bones it does not drive.
    void SampleClip(const Clip& clip, const Cursor& cursor, std::vector<Vector3f>& t,
                    std::vector<Quaternion>& r, std::vector<f32>& s) const;
    void SampleVariant(const Clip& clip, u32 variant, f32 frame, std::vector<Vector3f>& t,
                       std::vector<Quaternion>& r, std::vector<f32>& s) const;

    /// @brief Fetch @p clip's Anim if it is not already in hand, and bind its
    ///        bones by name. Const because sampling is const and lazy loading
    ///        is the whole point; the members it fills are mutable.
    bool EnsureClip(const Clip& clip) const;

    std::shared_ptr<const d3n::Appearances> app_;
    std::shared_ptr<const d3n::Actor> actor_;
    std::shared_ptr<const d3n::AnimSet> animSet_;
    /// @brief Non-owning; the cache outlives every adapter it built (it is a
    ///        ModelLoader member and adapters die with their actors).
    D3SnoCache* cache_ = nullptr;
    /// @brief The bone each collision shape rides, in the order
    ///        @ref GetCollisionShapes returned them, so `Evaluate` can fill
    ///        `FrameState::collisionTransforms` alongside.
    std::vector<i32> collisionBones_;
    /// @brief `Actor::snoPhysics`, or -1. The rig's material, damping and
    ///        density class, one per actor — a `LoadAppearance` adapter has no
    ///        actor and so takes the registered defaults.
    i32 physicsSno_ = -1;
    bool lazyClips_ = true;

    u32 lookIndex_ = 0;
    std::vector<std::string> lookNames_;
    std::vector<D3SubObjectRef> emitted_;
    /// @brief Parallel to `emitted_`; both empty until something dresses this.
    std::vector<u8> geosetHidden_;
    std::vector<u32> geosetLooks_;
    std::vector<i32> geosetDyes_;
    std::vector<Worn> worn_;
    /// @brief Parallel to `emitted_`: the FILE's own per-look answer, as
    ///        opposed to `geosetHidden_`, which is the host's.
    ///
    /// `ActorModel_BuildSubObjectRenderRecords` opens with
    /// `record[0] = subObjectAppearance[0] & 1`, so bit 0 of the variant a look
    /// selects is that sub-object's draw bit under that look. Refreshed on a
    /// look change rather than per frame because it costs a name join per
    /// geoset; `Evaluate` publishes the union of the two.
    std::vector<u8> lookHidden_;
    /// @brief Parallel to `emitted_`: each geoset's D3RuntimeMaterial under its
    ///        look, rebuilt with @ref lookHidden_ — the pose path reads it every
    ///        frame and must not redo the `.mat` merge there.
    std::vector<d3n::UberMaterial> runtimeMaterials_;
    /// @brief Parallel to each runtime material's `arTextures`: a flip-book
    ///        entry's frame table (UV mode 3), null for any other. Resolved
    ///        with the materials, off the pose path's threads.
    std::vector<std::vector<std::shared_ptr<const D3TextureAtlas>>> uvFrames_;
    /// @brief The bones UV modes 5 and 6 follow, `uvAnim` and `uvAnim2`
    ///        (`Anim_FindBoneIndexByName`), or -1.
    i32 uvAnimBones_[2] = {-1, -1};

    /// @brief Recompute @ref lookHidden_ and @ref runtimeMaterials_ for the
    ///        current look selection.
    void RefreshLookVisibility();

    /// @brief Fill @p fs's texture-animation palette for the UV slots that
    ///        scroll or spin. 60.8% of shipped material variants have one.
    void PublishUvAnimation(const PoseRequest& req, renderer::model::FrameState& fs) const;

    /// @brief Composed once at build: the local bind pose (tTransform2) as a
    ///        matrix per bone, and the attachment frame (tTransform1).
    std::vector<Matrix44f> localBind_;
    std::vector<Matrix44f> attachmentFrames_;
    /// @brief tTransform2 as TRS, for seeding a bone no curve drives. Scale is
    ///        one float — a Vector3f would silently disagree with
    ///        Skeleton_ComposeWorldPose.
    struct BindTrs {
        Vector3f translation{0.0f, 0.0f, 0.0f};
        Quaternion rotation{};
        f32 scale = 1.0f;
    };
    std::vector<BindTrs> localBindTrs_;

    mutable std::shared_ptr<renderer::profiles::diablo3::D3Dressing> dressing_;

    i32 weaponClass_ = -1;
    std::vector<Clip> clips_;
    std::vector<renderer::model::SequenceInfo> sequences_;

    /// @brief Where @ref CursorOf last found a play, per (seed, sequence): the
    ///        lap and the elapsed second it began at. Mutable like the clips'
    ///        lazy halves, and for the same single-threaded evaluation.
    struct LapMark {
        f64 startSec = 0.0;
        i32 lap = 0;
    };
    mutable std::unordered_map<u64, LapMark> lapMarks_;
};

} // namespace whiteout::flakes::io
