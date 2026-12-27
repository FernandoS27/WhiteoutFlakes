#pragma once

// ============================================================================
// M2ModelAdapter — World of Warcraft `.m2`.
//
// Geometry and textures from the chosen skin profile; per-batch material data
// stays out of `MaterialData` and is built into `M2SurfaceTable` instead (see
// below). Animation is here: the bone hierarchy, the per-sequence track
// sampling, texture transforms, and the animated half of each batch's colour /
// alpha / per-unit weights.
//
// ---------------------------------------------------------------------------
// How the `.skin` arrives — the load route, chosen and stated
//
// The plan offered two: resolve the bundle through AssetManager's needs queue
// and re-Build() when the skin lands, or route the whole thing through
// SpawnUnitFromSource. It also said to pick one and delete the other, because
// the design's justification for the first rested on a claim about
// ModelTemplateManager that turned out to be false.
//
// This picks the second, and for a reason that only became visible once the
// parser was read: `m2::Parser::parse` takes an `interfaces::CascFileSystem`
// and resolves the `.skin` (and `.skel`) siblings *itself*, synchronously, by
// fileDataID. A needs-queue bundle would have to fight that — either
// re-entering the parser once per sibling or reimplementing chunk resolution
// outside it. Handing the parser a CascFileSystem backed by IContentProvider
// is the whole of the work, and it is exactly the id-addressed route P6 built.
//
// The cost is that loading blocks on IO. That is not new: MDX's
// ModelTemplateManager::GetOrLoadSync already does Request+Wait on the same
// thread, so this matches the existing load route rather than inventing a
// second one.
//
// ---------------------------------------------------------------------------
// Two sibling-resolution routes, because there are genuinely two
//
// The parser offers `parse(CascFileSystem&, bytes)` and
// `parse(VirtualPathFileSystem&, path)`, and which one applies is decided by
// how the model was named — the same discriminant ContentRef already carries:
//
//   FileId → CascFileSystem.        Siblings referenced by fileDataID. This is
//                                   how a shipped WoW install stores chunked
//                                   (Legion+) models, and it needs nothing but
//                                   the id route P6 built.
//   Path   → VirtualPathFileSystem. Siblings are files on disk next to the
//                                   model: `foo.m2` + `foo00.skin`. This is
//                                   how extracted corpora are laid out, and it
//                                   is the route the gate runs on.
//
// An earlier pass here implemented only the CASC one, on the assumption that
// id-addressing was the whole story. It is not: a fileDataID cannot be
// resolved out of a shipped install without a listfile, so the corpus — and
// therefore every test and every golden — is path-addressed. Both routes are
// small; having only one made the format untestable.
// ============================================================================

#include "io/m2/m2_animation.h"
#include "io/wow/bone_wind_table.h"
#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/model_source.h"

#include <whiteout/interfaces.h>
#include <whiteout/models/m2/m2.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace whiteout::flakes::io {

/// @brief `interfaces::CascFileSystem` over an `IContentProvider`.
///
/// The adapter between WhiteoutLib's id-addressed model parsers and this
/// renderer's content abstraction. Every read is a `ContentRef::FromFileId`,
/// which the desktop provider resolves through `casc::Storage::readFile(i32)`.
class ContentProviderCascFs final : public ::whiteout::interfaces::CascFileSystem {
public:
    explicit ContentProviderCascFs(IContentProvider* provider) : provider_(provider) {}

    std::vector<::whiteout::u8> readFile(::whiteout::u32 fileId) const override;

    /// @brief Path → fileDataID. Unsupported: resolving one needs a listfile
    ///        or a root-manifest name lookup, neither of which the content
    ///        provider exposes. M2 references its siblings by id, so nothing
    ///        in this phase asks.
    std::optional<::whiteout::u32> reserveFileId(const std::string& path) override {
        (void)path;
        return std::nullopt;
    }

    /// @brief Read-only. The renderer never writes into game storage.
    bool writeFile(::whiteout::u32 fileId, const std::vector<::whiteout::u8>& data) override {
        (void)fileId;
        (void)data;
        return false;
    }

    bool fileExists(::whiteout::u32 fileId) const override;

private:
    IContentProvider* provider_ = nullptr;
};

/// @brief `interfaces::VirtualPathFileSystem` over an `IContentProvider`.
///
/// The path counterpart of ContentProviderCascFs, for models whose `.skin` and
/// `.anim` siblings sit next to them on disk rather than behind fileDataIDs.
class ContentProviderPathFs final : public ::whiteout::interfaces::VirtualPathFileSystem {
public:
    explicit ContentProviderPathFs(IContentProvider* provider) : provider_(provider) {}

    std::vector<::whiteout::u8> readFile(const std::string& path) const override;
    bool fileExists(const std::string& path) const override;

    /// @brief Read-only, like its CASC twin.
    bool writeFile(const std::string& path, const std::vector<::whiteout::u8>& data) override {
        (void)path;
        (void)data;
        return false;
    }

    /// @brief Not needed: the parser resolves siblings by constructing their
    ///        names from the model's, never by listing a directory.
    std::vector<::whiteout::interfaces::DirectoryEntry> listDirectory(
        const std::string& path) const override {
        (void)path;
        return {};
    }

private:
    IContentProvider* provider_ = nullptr;
};

/// @brief One runtime-built sheet for a texture slot the model leaves blank.
///
/// A character's body texture has no file: the game composites it. See
/// io::wow::ComposeCharacter, which builds these, and the WoW profile, which
/// hands them over before Build().
struct M2ComposedTexture {
    u32 textureType = 0; ///< The `M2Texture::type` this fills.
    u32 width = 0, height = 0;
    std::vector<u8> rgba;
};

/// @brief Geometry-only `IModelSource` over `whiteout::m2::Model`.
class M2ModelAdapter final : public ::whiteout::flakes::renderer::model::IModelSource {
public:
    /// @brief Parse the `.m2` @p ref names, resolving its `.skin` siblings
    ///        through @p provider by whichever route @p ref's discriminant
    ///        selects. @p bytes is the already-read model, so the caller's
    ///        magic sniff is not repeated.
    ///
    /// Returns null when the parse fails or no skin profile resolved — the
    /// latter meaning the siblings could not be found, which is a
    /// configuration problem rather than a malformed model.
    ///
    /// With @p lazyAnimations, the parse skips the `.anim` siblings and
    /// Evaluate reads one the first time a sequence is played. The adapter
    /// keeps the filesystem wrapper alive for that, which is why @p provider
    /// then has to outlive the adapter — as it already does, being the scene's.
    static std::shared_ptr<M2ModelAdapter> Load(const ContentRef& ref,
                                                std::span<const ::whiteout::u8> bytes,
                                                IContentProvider* provider,
                                                bool lazyAnimations = false);

    /// @p fsKeepAlive is the filesystem wrapper the model was parsed through.
    /// A lazily parsed model reads its `.anim` siblings through it for the life
    /// of the adapter, so the adapter has to own it; the exact type does not
    /// matter here, only that it stays alive. Null for an eager parse.
    explicit M2ModelAdapter(::whiteout::m2::Model model,
                            std::shared_ptr<void> fsKeepAlive = nullptr);

    // ---- IModelDataSource ----
    std::vector<renderer::model::MeshData> GetMeshes() override;

    /// @brief One entry per M2 texture, keyed by its index in the model's
    ///        texture list — which is also what the batch combo tables resolve
    ///        to, so a resolved combo value *is* a renderer texture id.
    ///
    /// Nothing is decoded here: a named texture ships only its `sharedKey` and
    /// the AssetManager fetches it, so a model with 30 textures does not block
    /// the load thread 30 times. Textures with `type != 0` name no file of
    /// their own — the game fills them — so they bind whatever
    /// SetReplaceableTextures was given, and the white default otherwise.
    std::vector<renderer::model::TextureData> GetTextures() override;

    /// @brief What fills the model's replaceable slots, indexed by
    ///        `M2Texture::type`. Each entry is a texture key — `#<fileDataID>`
    ///        or a path. An empty entry, or a type past the end, keeps the
    ///        white default.
    ///
    /// Set before Build(). The renderer resolves this per spawn rather than per
    /// model — see profiles::wow::WowReplaceableTextures, which picks the file
    /// the same way the client does.
    void SetReplaceableTextures(std::vector<std::string> byTextureType) {
        replaceableByType_ = std::move(byTextureType);
    }

    /// @brief The keys set above, so an exporter can write what the *spawn*
    ///        resolved rather than what the file said.
    ///
    /// A creature names none of its own skins: `felstalker.m2` ships four
    /// texture slots and two of them are types 11/12, which the game fills from
    /// the display record. A WEM written from the parsed model alone therefore
    /// carries a model whose visible texture is nothing at all.
    std::span<const std::string> ReplaceableTextures() const {
        return replaceableByType_;
    }

    /// @brief What the skin says this model's recolourable emitters look like.
    ///
    /// The colour half of the same answer SetReplaceableTextures gives: a
    /// `ParticleColor` row, resolved from the display record. Every emitter
    /// whose `particleColorIndex` claims a slot takes that slot's three
    /// colours *in place of its own*, keeping its own key times and its own
    /// alpha — see M2_SKIN_RECOLOR_DESIGN.md.
    ///
    /// Set before Build(), beside the textures. Clearing it restores the
    /// model's own colours, which is what makes stepping through variations
    /// symmetric.
    void SetParticleColorOverride(const renderer::M2ParticleColorOverride& colors) {
        particleColors_ = colors;
        hasParticleColors_ = true;
    }
    void ClearParticleColorOverride() {
        hasParticleColors_ = false;
    }

    /// @brief The sway parameters of a bone-wind model (global 0x40000), from
    ///        `BoneWindModifiers` by the model's FileDataID. The defaults stand
    ///        until a host sets them, as they do for most wind models.
    void SetBoneWind(const wow::BoneWindParams& params) {
        windParams_ = params;
    }
    bool HasBoneWind() const noexcept {
        return boneWind_;
    }
    /// @brief The non-root bones a frame evaluates, in 12.1's order; each one
    ///        advances the wind phase once.
    const std::vector<u32>& WindEvaluationOrder() const noexcept {
        return windBones_;
    }

    /// @brief The model's own per-bone blend modificators (12.1 `bone+0x80`),
    ///        as the game's per-model calls set them — helmet scaling on a
    ///        character body. A host's PoseRequest::nodeWeights wins over them.
    void SetBlendModificators(std::vector<f32> modificators) {
        blendModificators_ = std::move(modificators);
    }
    const std::vector<f32>& BlendModificators() const noexcept {
        return blendModificators_;
    }

    /// @brief Draw only the submeshes whose `skinSectionId` is in @p ids.
    ///
    /// A character `.m2` ships every hairstyle, every beard and every armour
    /// variant as its own submesh and expects the game to pick one per group —
    /// `CCharacterComponent::GeosRenderPrep` (0x10033fa00) does it with
    /// `CM2Model::SetGeometryVisible(first, last, on)` over ranges of
    /// `skinSectionId`. Drawing them all is what makes `humanmale_hd` render as
    /// 26 overlapping hairstyles. See io::wow::CharacterGeosets for the rules
    /// that produce this set.
    ///
    /// Not called at all for a creature or a doodad, which is why the default
    /// is "everything draws" rather than an empty set.
    void SetVisibleGeosets(std::vector<u16> skinSectionIds);
    /// The set above, sorted; null when it was never set and everything draws.
    const std::vector<u16>* VisibleGeosets() const noexcept {
        return hasVisibleSet_ ? &visibleSections_ : nullptr;
    }
    /// Whether particle emitter @p emitter plays under that set: one tied to a
    /// geoset (PGD1) is switched with it (`sub_1418BED50`).
    bool EmitterVisible(usize emitter) const;

    /// @brief Close the right or the left hand, whatever the body plays.
    ///
    /// 12.1 starts HandsClosed on the fingers' key bones when it puts a weapon
    /// in a hand (`sub_1402EDFD0`), and each keeps a clock of its own from then.
    void SetClosedHands(std::array<bool, 2> closed);
    /// The sequence id a closed hand plays.
    static constexpr u16 kHandsClosed = 15;
    /// The finger bones that play it; what hangs from them follows.
    const std::vector<i32>& ClosedFingers() const noexcept {
        return closedFingers_;
    }

    /// A model that stands with this one: an item it wears or holds, a horn of
    /// a character's own, what glows on a blade.
    struct Worn {
        std::shared_ptr<M2ModelAdapter> model;
        std::string name;
        /// Posed bone for bone from this one: by its bone, ours.
        bool onSkeleton = false;
        std::vector<i32> parentBone;
        /// Else the id of our attachment it hangs at, or our origin, and the
        /// frame between the two.
        std::optional<i32> attachment;
        Matrix44f pose = Matrix44f::identity();
        bool mirrored = false; ///< @ref pose is a mirror too, across y.
    };
    /// @brief What it wears now, for an export: the actors are the loader's.
    void SetWornModels(std::vector<Worn> worn) {
        worn_ = std::move(worn);
    }
    const std::vector<Worn>& WornModels() const noexcept {
        return worn_;
    }

    /// @brief Fill blank texture slots with sheets built at load time.
    ///
    /// Keyed by `M2Texture::type`, like SetReplaceableTextures — but these
    /// carry pixels rather than a key, because no file holds them. Set before
    /// Build(); GetTextures hands them to the staging path, which uploads a
    /// texture with no `sharedKey` from its own bytes.
    void SetComposedTextures(std::vector<M2ComposedTexture> byType) {
        composed_ = std::move(byType);
    }

    /// @brief The sheets set above, so a collections model can bind the same
    ///        ones the character it rides was dressed in.
    ///
    /// Its type 1 / 9 / 20 slots *are* the character's body, horn and jewelry
    /// composites — the horn colour is a layer of the character's layout, not
    /// a texture of its own — so sharing the list is the whole of dressing it.
    const std::vector<M2ComposedTexture>& ComposedTextures() const noexcept {
        return composed_;
    }

    /// @brief `skinSectionId` per submesh, in the order GetMeshes emits them.
    ///        Empty until GetMeshes has run.
    const std::vector<u16>& EmittedSkinSections() const noexcept {
        return emittedSections_;
    }

    /// @brief Empty by design. M2's per-batch material data does not fit
    ///        `MaterialData` — see M2SurfaceTable, which the WoW profile builds
    ///        straight off `SourceModel()`.
    std::vector<renderer::model::MaterialData> GetMaterials() override {
        return {};
    }
    /// @brief The bone list, flat, in file order — which is also topological
    ///        order, since the client asserts `parentIndex < boneIndex`.
    ///
    /// `inverseBindMatrices` are all identity, and that is not a stub: an M2
    /// bone matrix maps model space to *animated* model space because the pivot
    /// is folded into it (`T(-pivot) · S · R · T(pivot + t)`), so there is no
    /// separate bind-pose inverse to undo. `CM2Model::GetBonePositionByIndex`
    /// confirms it — it reads the bone's pivot straight through the bone matrix
    /// with nothing in between.
    renderer::model::SkeletonData GetSkeleton() override;

    /// @brief One entry per submesh, weights from the `.m2` vertex record.
    ///
    /// Bone indices are rebased onto a per-submesh subset rather than shipped
    /// global. The renderer's palette layout wants that shape (it is what
    /// `subsetNodeIndices` means), and it is also what keeps a rig with more
    /// than 256 bones drawable: the per-actor palette is capped at 256 slots
    /// and only a per-geoset subset fits under it.
    std::vector<renderer::model::SkinWeightData> GetSkinWeights() override;

    /// @brief Empty: `.m2` particles are not MDX PE2 emitters and describe a
    ///        different machine. They come out of GetM2ParticleConfigs.
    std::vector<renderer::ParticleEmitterConfig> GetParticleConfigs() override {
        return {};
    }
    /// @brief One config per `M2Particle`. Simulation is shared with the MDX
    ///        path (see core/particle_dialect.h); this reports the static half.
    std::vector<renderer::M2ParticleEmitterConfig> GetM2ParticleConfigs() override;
    /// @brief One config per `M2Ribbon`. Ribbon *simulation* is shared with the
    ///        MDX path (see core/ribbon_dialect.h); this only reports the
    ///        static half — rate, lifespan, gravity, sprite grid, material.
    std::vector<renderer::effects::RibbonEmitterConfig> GetRibbonConfigs() override;
    /// @brief One slot per `M2Attachment`, keyed by its id. An `.m2` names no
    ///        model for any of them: the game hangs items there, and so can a
    ///        host (ModelLoader::AttachChild).
    std::vector<renderer::model::AttachmentConfig> GetAttachmentConfigs() override;
    /// @brief The `.phys` rigid bodies, as wireframes for the Collisions view.
    ///
    /// `.m2` has no CLID chunk, so this slot was empty — and a ragdoll is exactly what it is
    /// for. Reusing it means the physics bodies draw through the existing View > Collisions
    /// toggle with no new rendering path and no new UI.
    ///
    /// It earns its place: a skinned mesh cannot tell "the bodies are in the wrong place" from
    /// "the bodies are right and the skinning is wrong", and several rounds of this were lost
    /// to inferring solver behaviour from screenshots of stretched cloth. Drawing the bodies
    /// where the solver actually put them settles that in one look.
    ///
    /// Populated only when physics is compiled in; `physicsShapeBones_` records which bone each
    /// entry rides so `Evaluate` can fill `collisionTransforms` alongside them.
    std::vector<renderer::model::CollisionShapeData> GetCollisionShapes() override;

    /// @brief The model's own bounding box, which `.m2` stores directly —
    ///        better than the default's union over mesh positions because it
    ///        covers the animated extent, and it is what camera framing needs
    ///        to not render a 2-yard creature as a sub-pixel dot.
    ::whiteout::flakes::ModelBounds GetBounds() override;

    /// @brief The sequence's own box, which fits the body where the header's
    ///        does not: a character's header box is 3.6 times its size,
    ///        centred in front of it. The header's, then the vertices', when
    ///        the sequence carries none (a particle-only model's is inverted).
    ///
    /// `GetBounds` stays the header's: the WMO doodad cull and the doodad light
    /// read it as 12.1 does.
    ::whiteout::flakes::ModelBounds GetFramingBounds(i32 sequence) override;

    /// @brief The portrait and character-info cameras, at their first key.
    std::vector<renderer::model::CameraPreset> GetCameraPresets() override;

    /// @brief `globalLoops`, the periods every global-sequence track runs on.
    std::vector<u32> GetGlobalSequences() override;

    // ---- IAnimationSource ----
    /// @brief One entry per `M2Sequence`, named from the client's
    ///        `AnimationData` table and timed `[0, duration)`.
    ///
    /// Aliases are kept rather than resolved: an alias entry is a real index a
    /// host can select, and the track sampler already falls back to sub-array 0
    /// for a sequence with no keys of its own — which is what an alias is.
    std::vector<renderer::model::SequenceInfo> GetSequences() const override;

    /// @brief World of Warcraft blends a switch over the incoming sequence's
    ///        `blendTimeIn`, with the outgoing one still playing beneath it.
    ///
    /// `blendTimeIn`, not `blendTimeOut`: the pre-Legion `u32 blendTime` the
    /// 6.0.1 client reads is `blendTimeIn` whenever `blendTimeOut` is zero, and
    /// it is zero on 98% of the corpus's Legion+ sequences.
    TransitionPolicy DefaultTransition() const override;

    /// @brief Sample the whole model at one pose: bone matrices, texture
    ///        transforms, and per-batch colour / alpha / weights.
    ///
    /// On a lazily parsed model this is also where a sequence's `.anim` sibling
    /// gets read — the first frame that plays it, and no earlier. Same place
    /// the client does it: CM2Model::LoadSequence runs off SetBoneSequence, not
    /// off the model load.
    renderer::model::FrameState Evaluate(const PoseRequest& req) const override;

    /// @brief The `.phys` ragdoll, when the model carries one and physics is
    ///        compiled in. Empty otherwise — including in a build without
    ///        WDX_ENABLE_PHYSICS, where the stage does not exist at all.
    void CreatePoseStages(renderer::animation::PoseStageList& out) const override;

    /// @brief 12.1's spawn table with this model as a bone emitter's source:
    ///        every bone a batch's section references, less the 0x800 ones,
    ///        at `pivot · bone · world`, with rest-pose scatter axes.
    bool BoneSpawnTable(std::span<const Matrix44f> bones, const Matrix44f& world,
                        std::vector<renderer::model::FrameState::BoneSpawn>& out) const override;

    /// @brief What 12.1's entity LOD reads off the file (M2_FLAGS_RE.md §3.18a):
    ///        how many LOD skins loaded (1: none), LDV1's flags, `D` and `λ`, and
    ///        the Stand sequence's bounds.
    struct LodInfo {
        u32 levels = 1;
        u16 flags = 0;
        f32 lodDistance = 0.0f;
        f32 lambda = 1.0f;
        f32 radius = 0.0f;
        Vector3f center{0.0f, 0.0f, 0.0f};
    };
    const LodInfo& Lod() const noexcept {
        return lodInfo_;
    }

    bool KeepsOwnRenderState() const override {
        return hasFlag(model_.globalFlags.value, ::whiteout::m2::GlobalFlag::NoParentRenderState);
    }

    /// @brief The model's `globalFlags & 3`, and the clip's sequence record from
    ///        whichever table plays it.
    bool GroundAlignment(const ClipRef& clip,
                         renderer::model::GroundAlignInfo& out) const override;

    /// @brief How many submeshes the chosen profile contributed. What the
    ///        geometry test asserts against.
    std::size_t SubmeshCount() const {
        return submeshCount_;
    }

    const ::whiteout::m2::Model& SourceModel() const {
        return model_;
    }

    /// @brief The SKPD parent's sequences this model plays, as indices into its
    ///        table, in the order GetSequences lists them after the model's own.
    std::vector<u32> ParentSequencesPlayed() const {
        std::vector<u32> out;
        for (const SequenceRef& ref : sequenceTable_) {
            if (ref.parent)
                out.push_back(ref.index);
        }
        return out;
    }

    /// @brief Which `skinProfiles` entry GetMeshes read. The surface table has
    ///        to be built against the same one — batches are per profile.
    std::size_t ProfileIndex() const {
        return profileIndex_;
    }

private:
    /// One entry per sequence GetSequences lists: the model's own, then those of
    /// its `.skel`'s SKPD parent that 12.1 would play from there.
    struct SequenceRef {
        bool parent = false;
        u32 index = 0;
    };
    void BuildSequenceTable();
    const ::whiteout::m2::Sequence* SequenceOf(const SequenceRef& ref) const;

    void EvaluateBones(const M2Clocks& clocks, const PoseRequest& req,
                       renderer::model::FrameState& fs) const;
    void EvaluateTextureTransforms(const M2Clocks& clocks, renderer::model::FrameState& fs) const;
    /// The bone whose clock texture transform @p index runs on.
    usize TextureTransformClock(usize index) const;
    /// @p at is the model-track time (defaults under a parent clip); @p boneAt
    /// is the clip's own, which PADC's parent texture weights are sampled at.
    void EvaluateSurfaces(const M2AnimTime& at, const M2AnimTime& boneAt, bool bindPose,
                          renderer::model::FrameState& fs) const;
    // Each element on the clock of its own bone's owner.
    void EvaluateLights(const M2Clocks& clocks, const Matrix44f& world,
                        renderer::model::FrameState& fs) const;
    void EvaluateRibbons(const M2Clocks& clocks, const Matrix44f& world,
                         renderer::model::FrameState& fs) const;
    void EvaluateAttachments(const M2Clocks& clocks, const Matrix44f& world,
                             renderer::model::FrameState& fs) const;
    void EvaluateParticles(const M2Clocks& clocks, const Matrix44f& world, u32 requestedLod,
                           renderer::model::FrameState& fs) const;
    M2Clocks BuildClocks(const PoseRequest& req) const;
    // One LOD skin's share of GetMeshes, GetSkinWeights and EvaluateSurfaces.
    void AppendSkinMeshes(const ::whiteout::m2::SkinProfile& skin, u32 lod,
                          std::vector<renderer::model::MeshData>& out);
    void AppendSkinWeights(const ::whiteout::m2::SkinProfile& skin, u32 lod,
                           std::vector<renderer::model::SkinWeightData>& out) const;
    void EvaluateSkinSurfaces(const ::whiteout::m2::SkinProfile& skin, i32 surfaceBase,
                              const M2AnimTime& at, const M2AnimTime& boneAt,
                              renderer::model::FrameState& fs) const;
    /// Re-derive `geosetHidden_` from the id set and the emission order. Both
    /// arrive independently — the set from the host, the order from GetMeshes —
    /// so whichever lands second rebuilds.
    void RebuildGeosetVisibility();

    // Mutable because Evaluate is const and a lazily parsed model fills its
    // tracks in on first play. Nothing a caller can observe changes: the keys
    // that arrive are the ones the eager parse would already have read.
    /// Which bone each entry of @ref GetCollisionShapes rides, so `Evaluate` can place them.
    /// Parallel to the returned vector and filled by the same walk.
    mutable std::vector<i32> physicsShapeBones_;
    /// The frame each shape sits in on its bone. Only a `BOXS` has a non-identity
    /// one — a box is the single `.phys` kind whose orientation lives outside its
    /// vertices — but it is kept per shape so the placement stays one multiply.
    mutable std::vector<Matrix44f> physicsShapeLocals_;

    mutable ::whiteout::m2::Model model_;
    // The parse-time filesystem wrapper, held only for a lazy parse. See the
    // constructor.
    std::shared_ptr<void> fsKeepAlive_;
    // Indexed by M2Texture::type; empty until the WoW profile resolves them.
    std::vector<std::string> replaceableByType_;
    renderer::M2ParticleColorOverride particleColors_;
    bool hasParticleColors_ = false;
    // Runtime-built sheets, by M2 texture type. Empty for everything but a
    // character model with the client databases in reach.
    std::vector<M2ComposedTexture> composed_;
    // `skinSectionId` per emitted mesh, filled by GetMeshes.
    std::vector<u16> emittedSections_;
    // The visible id set, sorted; `hasVisibleSet_` separates "nothing visible"
    // from "no selection made", which are opposite answers.
    std::vector<u16> visibleSections_;
    bool hasVisibleSet_ = false;
    // The two above, joined: one flag per emitted mesh. Empty when no selection
    // is in force, which is what keeps Evaluate silent.
    std::vector<u8> geosetHidden_;
    // SetClosedHands: the finger bones that play HandsClosed, and its place in
    // sequenceTable_.
    std::vector<i32> closedFingers_;
    i32 handsClosed_ = -1;
    std::vector<Worn> worn_;
    // Which entry of `skinProfiles` GetMeshes reads. Index 0 is the highest
    // detail level; the plan takes one LOD and no more.
    std::size_t profileIndex_ = 0;
    std::size_t submeshCount_ = 0;
    // `globalLoops` flattened at construction. Evaluate is const and needs the
    // periods every frame; GetGlobalSequences hands the same list to the loader.
    std::vector<u32> globalLoops_;
    std::vector<SequenceRef> sequenceTable_;
    bool boneWind_ = false;
    // Any bone carries 0x80000 and the model takes AnimateBoneMT, the only path
    // that snaps (an external skeleton's AnimateBoneST has none).
    bool groundSnap_ = false;
    wow::BoneWindParams windParams_;
    std::vector<u32> windBones_;
    std::vector<f32> blendModificators_;
    // 12.1's one-bone fast path: bone 0 is identity and never animates.
    bool rootFastPath_ = false;
    // The static half of BoneSpawnTable, which the client builds once per file.
    struct BoneSpawnSource {
        u16 bone = 0;
        i16 parent = -1;
        Vector3f axisA{1, 0, 0};
        Vector3f axisB{0, 0, 1};
    };
    std::vector<BoneSpawnSource> boneSpawnSources_;
    LodInfo lodInfo_;
    void BuildBoneSpawnSources();
};

} // namespace whiteout::flakes::io
