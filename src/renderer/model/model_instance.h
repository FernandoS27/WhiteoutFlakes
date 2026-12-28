#pragma once

#include "../gfx/gfx.h"
#include "animation/animation_driver.h"
#include "animation/face_pose_step.h"
#include "effects/event_emitter_pool.h"
#if WDX_ENABLE_D3
#include "effects/d3_attachment_pool.h"
#endif
#include "assets/asset_claim.h"
#include "model/model_template.h"
#include "model/native_stages.h"
#include "core/surface_vocabulary.h"
#include "model/render_model.h"
#include "render_target.h" // RenderMode
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/coordinate_system.h"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <span>
#include <vector>

namespace whiteout::flakes::renderer::animation {
struct ActorEvalContext;
}
#if WDX_ENABLE_D4
namespace whiteout::flakes::renderer::effects {
class D4ActorEffects;
}
#endif

namespace whiteout::flakes::renderer::model {

// Why an actor is in the scene. Determines which simulation path drives its
// transform / lifetime / sequence selection. Units are spawned by the app
// and represent top-level renderable entities; External units are also
// app-spawned but their evaluation is hand-driven by the host (Max plugin
// scrubs Max's timeline). Children are spawned by their parent's effects
// and live in `parent->children`.
// Caps on child-model ("particles that ARE models") spawning. Actor-tree
// policy, enforced where actors are created rather than in the particle sim:
// each instance is a full Actor with GPU resources. Raise with care.
constexpr i32 kMaxChildModelDepth = 3;
constexpr i32 kMaxChildModelInstances = 256;
// The same policy for Diablo III's hardpoint children, which nest for a
// different reason: a spawned `.acr` has its own spawn-message effects and
// those can name another `.acr`. Two deep covers every shipped chain measured
// and stops a cycle in the data from turning into a load that never ends.
constexpr i32 kMaxD3AttachDepth = 2;
// Diablo IV's effect actors nest the same way (a monster's weapon has its own
// creation effects); the same cap, for the same reason.
constexpr i32 kMaxD4AttachDepth = 2;

enum class ActorRole : u8 {
    Unit,       // top-level, app-spawned, normal scene-clock evaluation
    External,   // top-level, host evaluates manually (Max plugin)
    Attachment, // parent owns slot config; transform pushed from parent FrameState
    PE1,        // parent's PE1 sim drives transform + lifetime
    SPN,        // event-spawned, frozen transform, sequence-duration lifetime
    Skinned,    // rides the parent's skeleton: same transform, bones copied per
                // `skinnedParentBone`. See there.
};

/// @brief WoW 12.1's model render state, the block at `model+912`
///        (M2_FLAGS_RE.md §3.2). A host sets an actor's own; the ticker folds in
///        its parent's every frame. Only the `.m2` path reads it.
struct ModelRenderState {
    f32 alpha = 1.0f;  ///< the model's: particles, ribbons and lights read it
    f32 alpha2 = 1.0f; ///< the geometry's; on an actor's own state, the factor on alpha
    f32 fade = 1.0f;
    Vector3f diffuse{1.0f, 1.0f, 1.0f};
    Vector3f emissive{0.0f, 0.0f, 0.0f};
};

/// @brief `0x1418C94F0`: @p own with @p parent's folded in (null for none).
///        Global 0x4 (@p keepOwn) takes nothing from the parent but its fade.
inline ModelRenderState FoldModelRenderState(const ModelRenderState& own,
                                             const ModelRenderState* parent, bool keepOwn) {
    ModelRenderState s = own;
    s.alpha2 = own.alpha * own.alpha2;
    if (!parent)
        return s;
    s.fade *= parent->fade;
    if (keepOwn)
        return s;
    s.alpha *= parent->alpha;
    s.alpha2 *= parent->alpha2;
    s.diffuse = {s.diffuse.x * parent->diffuse.x, s.diffuse.y * parent->diffuse.y,
                 s.diffuse.z * parent->diffuse.z};
    s.emissive = {s.emissive.x + parent->emissive.x, s.emissive.y + parent->emissive.y,
                  s.emissive.z + parent->emissive.z};
    return s;
}

struct Actor {
    u32 handle = 0;
    /// The scene it was spawned in. Handles count from 1 in every scene, so a
    /// service-wide registry tells two actors apart by both.
    u32 scene = 0;

    Matrix44f worldTransform = Matrix44f::identity();

    // Game units → renderer units, from the profile that owns this actor's
    // product. Stamped once at StageActor, because it is a property of the
    // format the template came from and never changes afterwards.
    //
    // Separate from `worldTransform` because that one belongs to the *host*:
    // the viewer and the Max plugin write it, in game units, and would
    // overwrite a scale folded into it. So it is applied where the renderer
    // consumes the transform, not where the host writes it — see
    // ScaledWorldTransform.
    //
    // 1.0 for Warcraft III, which authors in renderer units already. A World
    // of Warcraft creature is 2–5 yards against camera constants sized in the
    // hundreds, which is the whole reason this exists.
    f32 worldScale = 1.0f;

    // The axis convention the actor's geometry is authored in, from the same
    // profile as `worldScale` and stamped at the same moment.
    //
    // Applied on the transform rather than baked into the vertices, and that
    // is now forced rather than merely tidy: a MeshBuffer is uploaded to the
    // GPU byte for byte, so there is no CPU-side vertex array left to rotate.
    // Bone matrices and particle samples ride the same transform, so one
    // basis change covers all three.
    //
    // Blizzard (== renderer-native) for Warcraft III and World of Warcraft;
    // StarCraft II and Heroes author −Y forward instead of +X.
    CoordSpace sourceSpace = kDefaultCoordSpace;

    // The actor's model-space bounding box, in the same units `worldScale`
    // converts from. Stamped at spawn by both routes, because it is the only
    // thing an actor can be framed by and `sourceTemplate` is null for every
    // actor built from a live IModelSource — which is every `.m2` and `.m3`,
    // and the Max plugin's live scene. Framing through the template alone left
    // those at a hardcoded fallback distance.
    //
    // Invalid when the source reported no usable box; callers fall back rather
    // than trusting a degenerate one.
    ModelBounds bounds;

    // Which shading model draws this actor's surfaces, when it is not the one
    // the active profile selects. `None` means "ask the profile", which is
    // every Warcraft III actor.
    //
    // Per-actor rather than per-scene because a scene can legitimately hold
    // both: the model explorer renders thumbnails of whatever it is pointed
    // at, and P10 adds a third format. An M2 sets this to Unlit because it has
    // no materials at all — handing it to a WC3 model would mean asking for a
    // surface table that was never built.
    core::ShadingModelId shadingModel = core::ShadingModelId::None;

    // The transform the renderer draws and poses with.
    //
    // The identity case returns the host's matrix untouched rather than
    // multiplying by a unit scale. Not an optimisation: `Scale(1) * M` is
    // `M[i][j] + 0 + 0 + 0`, which flips a genuine `-0.0` to `+0.0`, and a
    // rotation matrix has plenty of those. Skipping the multiply is what makes
    // "identity for WC3" a fact about bits rather than an argument about
    // floating point.
    const Matrix44f& ScaledWorldTransform() const {
        const bool rebase = sourceSpace != kDefaultCoordSpace;
        if (worldScale == 1.0f && !rebase && !groundTilted)
            return worldTransform;
        // Basis change first, then scale, then the host's matrix: the first
        // two act on model-space geometry, and the host writes the last one in
        // world space. The scale is uniform so it commutes with the rotation;
        // the order is written the way it reads rather than to matter.
        Matrix44f m = Matrix44f::scaling({worldScale, worldScale, worldScale});
        if (rebase)
            m = CoordinateSystem::BasisChange(sourceSpace, kDefaultCoordSpace) * m;
        if (groundTilted)
            m = m * groundTilt;
        scaledWorld_ = m * worldTransform;
        return scaledWorld_;
    }

    // WoW 12.1's ground alignment (M2_FLAGS_RE.md §3.1): the unit's smoothed
    // ground normal, and the model-space tilt the ticker derives from it each
    // frame. Untilted, the transform is the bits it always was.
    Vector3f groundNormal{0.0f, 0.0f, 1.0f};
    Matrix44f groundTilt = Matrix44f::identity();
    bool groundTilted = false;

    // WoW's model render state: the host's (ActorView::SetModelColor /
    // SetModelFade) and this frame's with the parent's folded in (FrameTicker).
    ModelRenderState modelState;
    ModelRenderState renderState;

    // Last frame's origin, for the velocity a WoW vegetation phantom reads off
    // a pusher (FrameTicker).
    Vector3f lastOrigin{0.0f, 0.0f, 0.0f};
    bool hasLastOrigin = false;

    // The animation this frame's clip plays (`M2Sequence.id`), for a child's
    // `.phys` PHAO list (FrameTicker). Empty off the `.m2` path or at rest.
    std::optional<u32> wowAnimationId;

    animation::AnimationDriver animation;

    // Pin this actor at its rest pose: the ticker evaluates it at the bind
    // (`ClipRef{.sequence = -1}`, see pose_request.h) and skips the sequence
    // windowing, whatever the playlist holds.
    //
    // The playlist keeps its own index, so clearing this resumes playback where
    // it was rather than at sequence zero. That is the whole reason this is a
    // flag here and not a host writing -1 into the playlist: the ticker bounds
    // the active index with `seqIdx % seqs.size()`, which for -1 indexes
    // `seqs[-1]`.
    //
    // State, in the same category as `ignoreNonLooping` — the engine drives no
    // policy off it and never knows there is an editor. Deliberately NOT on
    // ActorView: that is a bound header, and a method there pulls the binding
    // generator, the C ABI and the Rust crates in behind a host-only need.
    bool restPose = false;

    // Leave this actor's cloth deform unapplied, whatever the global setting
    // says: a host that pins the pose does not want a solver that is still
    // stepping to drape the mesh under it. Per actor, and in the same category
    // as `restPose`, because the setting is the user's and outlives the pose.
    bool holdClothDeform = false;

    // Draw this actor at this level of detail whatever the frame's selection
    // (zoom, or the viewport's saved override) says; -1 follows the frame.
    // Host state in `restPose`'s category: the editor's Preview level pins the
    // actor it rebuilt with a generated ladder, and never touches the user's
    // saved override (EDIT_MODE_MODELLING_PLAN.md C17).
    i32 lodPin = -1;
    // WoW's skin LOD, chosen every frame by the ticker (M2_FLAGS_RE.md §3.18a):
    // the level drawn, -1 for a model without LDV1 LODs, and the one requested.
    i32 autoLod = -1;
    i32 requestedLod = 0;

    // When set, global-sequence tracks are evaluated at this time instead of
    // the scene clock's. The editor pins them to its playhead, so a moment on
    // a timeline is one picture however long the scene has run. Host policy on
    // engine state, in the same category as `restPose`.
    std::optional<i32> globalClockMs;
    // With the clock pinned: a global sequence it stands at the end of is
    // evaluated at its end, where the wrap alone shows its start
    // (`PoseRequest::holdGlobalEnd`). The editor's still playhead on a global
    // loop's last frame.
    bool globalClockHoldsEnd = false;

    // Where this actor's turrets should point, in model space. Empty releases
    // them back to their animation, which is the resting state and the default.
    // Host-set: nothing in a model file says what a unit is shooting at.
    std::optional<Vector3f> aimTarget;

    // World of Warcraft bone wind's phase pool (12.1 `CM2Model+0x6A8`), per
    // actor and starting at 0; the source advances it (BoneWindInputs).
    f32 windPhase[3] = {0.0f, 0.0f, 0.0f};

    // World of Warcraft ground snap (bone 0x80000): offsets latched on the
    // first frame (12.1 `CM2Model+0x698`/`+0x6A0`), and the projection pad
    // (`+0x740`, default 4 yards) the snap grows and M2 decals project over.
    std::vector<Vector3f> groundSnap;
    bool groundSnapLatched = false;
    f32 projectionPad = 4.0f;
    // A World of Warcraft unit: 12.1 creates the map entity of a unit or a
    // player with flag 0x40, and its three ambients take the character ambient
    // multiplier. The host decides; an attached model follows its root.
    bool wowUnit = false;

    // Per-node blend modificator and its absolute bit (PoseRequest::nodeWeights):
    // World of Warcraft's helmet scaling and cloak dampening write these. Empty
    // leaves every node at 1.
    std::vector<f32> nodeWeights;
    std::vector<u8> nodeAbsoluteWeights;

    // Bones a pose stage took over, collected after the stages run and fed into
    // the NEXT frame's PoseRequest so the sampler skips them.
    //
    // Empty for both current stages by design — IK and the turret compose a
    // delta onto the animation rather than replacing it, and StarCraft II marks
    // IK chains with a bit that explicitly does not suppress sampling. It
    // exists because ragdoll is the stage that will claim bones, and the thing
    // ragdoll actually needs is a writer for `PoseRequest::overrides` that is
    // not the host. That writer is the part worth building early; the storage
    // is one vector.
    std::vector<NodeOverride> stageOverrides;

    // A host's own overrides, merged into the request beside the stages': the
    // editor writes the dragged nodes' matrices here while a key drag is in
    // flight, so the mesh follows the drag before the rebuild. State, not
    // policy — the renderer is never told a drag is happening.
    std::vector<NodeOverride> hostOverrides;
    // A host's face, written into the sampled bones before the pose stages
    // (FACE_PLAYER_DESIGN.md §3). Kept until the host replaces or clears it.
    std::optional<FacePose> facePose;
    animation::FacePoseScratch faceScratch;
    // A host's own deforms, uploaded beside the source's (`FrameState::
    // geosetDeforms`): the editor's cloth hands the geosets its faces draw
    // here. The spans point at storage the host keeps until the next frame.
    std::vector<FrameState::GeosetDeform> hostDeforms;
    // The model's own stages a host has paused, bits of `NativeStage`: the
    // editor's Physics workspace simulates the bodies itself and feeds their
    // bones as `hostOverrides`. A paused stage claims nothing, and resumes
    // with its bodies on their bones, at rest.
    u8 pausedNativeStages = 0;
    // What `pausedNativeStages` was at the last run, so a cleared bit reseeds
    // its stage. The ticker's.
    u8 nativeStagesHeld = 0;
    // A host's wind and blasts for the model's own cloth.
    HostClothWorld hostClothWorld;

    // A host's colour and alpha for whole geosets, applied after the source's
    // (ApplyFrameState): the editor writes them while a colour drag is held, so
    // the view follows it before the rebuild. By geoset id. They do not reach
    // the adapter's bone gate, so a gated node follows only at the rebuild.
    std::vector<GeosetTintOverride> geosetTintOverrides;
    /// Multiplied in after them, every frame: the editor's colour for the
    /// geosets of a mesh that wears no material. By geoset id.
    std::vector<GeosetColorScale> geosetColorScales;
    // A host's texture matrices for whole layers, in place of the source's
    // (ApplyFrameState): the editor writes them while a texture animation
    // drag is held, so the view follows it before the rebuild. By the file's
    // material and layer, so one reaches a layer with no texture animation.
    std::vector<LayerUvOverride> layerUvOverrides;

    // ActorRole::Skinned only: which of the *parent's* nodes drives each of
    // this actor's, or -1 for one it poses itself. Indexed by this actor's node.
    //
    // A rig that rides another is not the same rig: World of Warcraft's
    // collections models — a Dracthyr's horns — carry thirteen bones against
    // the character's two hundred and fifty-five, and 12.1 pairs them by bone
    // name CRC (profiles::wow::BindCollectionsPiece). So the pairing is
    // resolved once at spawn and the per-frame job is a copy. An entry left at
    // -1 still composes onto its parent chain normally; an empty list rides the
    // parent's origin on the actor's own animation.
    std::vector<i32> skinnedParentBone;

    // A child that rides one of its PARENT's bones with a fixed frame inside
    // it, rather than being placed by the parent's FrameState. Diablo III's
    // hardpoint attachments: a `.acr` a TriggerEvent named is a whole second
    // model, and where it sits is `hardpointFrame * parentBone * parentWorld`
    // — there is no attachment node and no per-frame track, so the two halves
    // are stamped once at spawn and composed every frame.
    //
    // `attachParentBone` of -1 with a non-identity offset is legitimate: it
    // means the model origin, which is what `Default` resolves to.
    bool ridesParentBone = false;
    i32 attachParentBone = -1;
    Matrix44f attachParentOffset = Matrix44f::identity();

    // Cache for ScaledWorldTransform; never read unless worldScale != 1.
    mutable Matrix44f scaledWorld_ = Matrix44f::identity();

    // Per-actor playback clock. The host calls Advance(dt) every frame; the
    // method scales dt by playbackSpeed and feeds the actor's animation
    // cursor. Two actors of the same MDX can run at totally different rates
    // (e.g., one paused at speed=0, one at 2x), or have their cursors set
    // explicitly via animation.SetTimeMs (Max plugin scrubs the timeline).
    //
    // `cursor` is the actor-local clock and nothing else. The sequence
    // bookkeeping that used to sit beside it — start stamp, previous index,
    // wrap counter — moved into `animation.Playlist()`, which needs it per
    // play rather than per actor. Hosts shouldn't touch this;
    // AncestorActorTimeMs() is the read API.
    f32 playbackSpeed = 1.0f;
    struct Cursor {
        i32 actorTimeMs = 0;
        /// The frames' time the whole-ms steps have not taken yet.
        f32 carryMs = 0.0f;
    };
    Cursor cursor;

    // Advance this actor's playback clock by dt seconds and update its
    // animation cursor (sequence wrapping / non-looping clamp). Only meaningful
    // for Unit actors driven by the renderer's clock; External actors set the
    // cursor directly, and PE1/SPN children derive it from wall clock - birth.
    void Advance(f32 dtSec);

    bool ignoreNonLooping = false;

    // Team color, packed 0x00BBGGRR (so byte 0 = red, byte 1 = green,
    // byte 2 = blue, alpha implicit 0xFF). Default is red (team 1).
    // Children inherit the parent's color at spawn time. Use SetTeamColor
    // to mutate at runtime — it sets teamColorDirty so the
    // ReplaceableTextureManager re-bakes this actor's slots on the next
    // frame. Direct writes to the field are allowed but bypass the rebake.
    u32 teamColor = 0x000000FFu;
    bool teamColorDirty = false;

    void SetTeamColor(u8 r, u8 g, u8 b) {
        teamColor = (u32)r | ((u32)g << 8) | ((u32)b << 16);
        teamColorDirty = true;
    }

    // ---- Tree position ----
    ActorRole role = ActorRole::Unit;
    u32 parent = 0;            // 0 for top-level (Unit/External)
    i32 treeDepth = 0;         // top-level = 0; children = parent.treeDepth + 1
    std::vector<u32> children; // canonical owner list of child handles

    // What in the parent produced this child: the PE1 emitter id, or the
    // attachment slot index. `handle` alone is not an identity a recording can
    // be keyed on — AllocActorId() hands out numbers in spawn order, and the
    // spawn walks iterate hash maps — so the draw trace records these instead.
    i32 spawnEmitterId = -1;
    i32 spawnSlotIndex = -1;

    bool IsChild() const {
        return role != ActorRole::Unit && role != ActorRole::External;
    }

    struct AttachmentSlot {
        AttachmentConfig config;
        // The child MDX. Acquired on first poll and held for the actor's
        // lifetime; the slot's payload swaps from null → parsed
        // ModelTemplate when the host pump finishes the fetch.
        assets::AssetClaim asset;
        u32 childModelHandle = 0; // also present in `children`; this is the slot's own ref
        bool loaded = false;
        bool wasVisible = false;
    };
    std::vector<AttachmentSlot> attachmentSlots;

    /// A model ModelLoader::AttachChild hung, any number at one place. It goes
    /// on with the clip it has, where one the model names itself (the slot's)
    /// draws a clip each time it shows.
    struct HungModel {
        u32 handle = 0;
        i32 slot = -1; ///< Of @ref attachmentSlots, or -1 for the origin.
        /// Between it and the place, and whether that mirrors it.
        Matrix44f pose = Matrix44f::identity();
        bool mirrored = false;
    };
    std::vector<HungModel> hungModels;

    // What else this actor holds for the duration of its lifetime —
    // typically the PE1 child-MDX paths from the template's pe1Configs,
    // prefetched once at StageActor time, which would otherwise be read
    // again on every prefetch attempt.
    std::vector<assets::AssetClaim> assetClaims;
    /// What its event objects name, for a host that prefetches them per actor
    /// (`AssetsView::PrefetchEventAssetsForActor`).
    std::vector<assets::AssetClaim> eventAssets;

    /// Lets go of every asset, for a device going down: the next one's
    /// manager numbers its slots anew.
    void DropAssets() {
        for (AttachmentSlot& slot : attachmentSlots)
            slot.asset.Drop();
        assetClaims.clear();
        eventAssets.clear();
    }

    f32 parentVisibility = 1.0f;
    // An SC2 model particle's pose tint, multiplied into the child's material
    // after its vertex colour. White for everything else.
    Vector3f materialTint{1.0f, 1.0f, 1.0f};

    // Draw this actor with the winding reversed. `CM2Model::SetMirrored` is the
    // client's only caller of SetReverseCulling, and that walks the child list —
    // so a mirrored actor flips culling on everything attached to it too, which
    // is what the propagation in ApplyAttachmentStates reproduces. A weapon in
    // the hand it was not made for is mirrored (HungModel::mirrored).
    bool mirrored = false;

    std::shared_ptr<ModelTemplate> sourceTemplate;

    RenderModel render;

    /// Not seen by the viewport being drawn (a profile's view cull, such as a
    /// WMO's doodads behind closed portals): left out of its main passes.
    bool viewCulled = false;
    /// Not a sun-shadow caster this frame (a profile's shadow gather, such as
    /// a WMO doodad only interior groups name): left out of the shadow pass.
    /// With `viewCulled` too, it is not animated at all this frame.
    bool shadowCulled = false;
    /// Its bone palette holds this tick's pose (FrameTicker::UploadPalette).
    bool paletteFresh = false;

    /// Its geoset buffers are a template's or a shared source's, never to be
    /// rewritten or freed through this actor.
    bool SharesGeometry() const {
        return sourceTemplate || render.sharedGeometry;
    }

    effects::EventEmitterPool events;
    /// What the model's StarCraft II `Evt_Light` and `Evt_Fade` keys leave the
    /// scene this frame (`FrameState::sc2Light*`, `screenFade`), which the frame
    /// ticker gathers over the scene's actors.
    std::string sc2LightFrom;
    std::string sc2LightTo;
    f32 sc2LightBlend = 1.0f;
    Vector4f screenFade = {0.0f, 0.0f, 0.0f, 0.0f};
    /// The `CLight` a StarCraft II portrait's catalog entry lights it with.
    std::string sc2PortraitLight;
#if WDX_ENABLE_D3
    // Keyframed attachments — the TriggerEvents an `.ani` fires at a frame.
    // Empty until ModelLoader::SetupD3Actor binds it, which is every non-D3
    // actor.
    effects::D3AttachmentPool d3Attachments;

    /// @brief Texture SNO -> texture id, for the textures a `.prt` on this
    ///        actor binds.
    ///
    /// A particle's material is resolved per emitter and its textures are not
    /// in the model's own list, so they take ids from
    /// `kD3ParticleTextureIdBase` rather than from the end of it: a look change
    /// re-stages the model's textures and can change how many there are, and an
    /// id derived from that count would then alias one. Also the dedupe — two
    /// emitters naming the same `.tex` stage it once.
    std::unordered_map<i32, i32> d3ParticleTextures;
#endif
#if WDX_ENABLE_D4
    /// What a Diablo IV actor's creation, clips and look play; null for any
    /// other actor (ModelLoader binds it).
    std::shared_ptr<effects::D4ActorEffects> d4Effects;
#endif

    RenderModel& Render() {
        return render;
    }
    const RenderModel& Render() const {
        return render;
    }

    // True if this actor's template prefers the HD pipeline. The application
    // is responsible for calling Settings().SetRenderMode() based on this —
    // the renderer no longer flips render mode automatically on load.
    RenderMode PreferredRenderMode() const {
        return sourceTemplate ? sourceTemplate->PreferredRenderMode() : RenderMode::SD;
    }

    // ---- Per-frame evaluation ----
    // Evaluates this actor's animation source and applies the result. Owns
    // bone matrix application, particle/ribbon/PE1 frame state forwarding,
    // attachment updates, and event firing. Caller (RenderService::Tick or
    // Max plugin) supplies a context built via RenderService::MakeActorEvalContext.
    void EvaluateAndApply(const animation::ActorEvalContext& ctx);

    // Apply a pre-computed FrameState to this actor. RenderService::Tick uses
    // this when it batches Evaluate() calls and applies them in a second pass.
    void ApplyFrameState(const FrameState& state, i32 localTimeMs,
                         const animation::ActorEvalContext& ctx);

    void ReleaseGPU(gfx::IGFXDevice& gfx) {
        const bool freeShared = !SharesGeometry();
        for (auto& g : render.gpuGeosets)
            g.Release(gfx, freeShared);
        render.gpuGeosets.clear();
        render.sharedGeometry.reset();
        render.overlay.Release(gfx);
        if (render.textures)
            render.textures->Clear();
        render.surfaceTable.reset();
        render.surfaces.clear();
        gfx.Destroy(render.ribbonVB);
        render.ribbonVB = gfx::BufferHandle::Invalid;
        gfx.Destroy(render.ribbonSc2VB);
        render.ribbonSc2VB = gfx::BufferHandle::Invalid;
        render.ribbonVBSize = 0;
        render.ribbonSc2VBSize = 0;
        gfx.Destroy(render.splatSc2VB);
        render.splatSc2VB = gfx::BufferHandle::Invalid;
        render.splatSc2VBSize = 0;
        // Retained upload bytes for the deformed geosets, which the geosets
        // they belong to have just been released.
        render.deformStaging.clear();
        render.pendingDeforms.clear();

        // Per-actor bone palette CB (Path A). Invalid for Path B
        // actors so Destroy is a no-op there. Always owned by this
        // actor instance even when SkinningData is shared via a
        // template — the buffer is per-instance state.
        gfx.Destroy(render.skinning.ActorPaletteCb());
        render.skinning.SetActorPaletteCb(gfx::BufferHandle::Invalid);
        // Path B's structured palette, per instance for the same reason.
        gfx.Destroy(render.skinning.BoneBuffer());
        render.skinning.SetBoneBuffer(gfx::BufferHandle::Invalid, {});

        sourceTemplate.reset();
    }
};

/// @brief Where a child whose @ref Actor::ridesParentBone is set sits, given
///        its parent and the parent's node matrices.
///
/// `hardpointFrame * parentBone * parentScaledWorld`, with the child's own
/// scale-and-basis divided back out — it re-applies that to its own geometry,
/// and taking it twice is a model at a hundred times the right distance.
/// @p parentBones may be empty, which places the child at the parent's origin.
Matrix44f BoneRidingTransform(const Actor& parent, std::span<const Matrix44f> parentBones,
                              const Actor& child);

/// @brief A WoW bone emitter's source (12.1, M2_FLAGS_RE.md §3.6), with its
///        spawn table in @p table.
///
/// Never @p actor itself: with global 0x100 (@p relinks) the nearest ancestor
/// whose model can be a source, without it only the direct parent. Null, and
/// @p table empty, when there is none. @p find looks an actor up by handle.
///
/// The table is in the source's game units. 12.1 places a spawn with the
/// source's world and then applies that world again, as the emitter's frame;
/// dividing the renderer's scale out of the first placement keeps it to one.
const Actor* ResolveBoneEmitterSource(const Actor& actor, bool relinks,
                                      const std::function<const Actor*(u32)>& find,
                                      std::vector<FrameState::BoneSpawn>& table);

} // namespace whiteout::flakes::renderer::model
