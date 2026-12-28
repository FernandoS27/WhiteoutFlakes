#pragma once

#include "gfx/gfx.h"
#include "types.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/replaceable_paths.h"

#include "animation/actor_eval_context.h"
#include "model/model_instance.h"
#include "render_settings.h"
#include "render_target.h"
#include "scene_manager.h"
#include "whiteout/flakes/model_source.h"
#include "whiteout/flakes/model_types.h"
#include "whiteout/flakes/sound_emitter.h"
#include "effect_inspect.h"

#include <span>

// Tool code (and a few subsystem .cpps) historically reaches DncService /
// ShadowService through this header. The renderer's own private state
// (Pimpl) doesn't need the full types here, but downstream consumers do —
// keep these includes so the public API of RenderService (which returns
// pointers to these services) is usable without each tool adding its own
// transitive include.
#include "dnc/dnc_service.h"
#include "imgui/imgui_renderer.h"
#include "shadow/shadow_service.h"
#include "dof/dof_service.h"
#include "distortion/distortion_service.h"
#include "refraction/refraction_service.h"
#include "gtao/gtao_service.h"
#include "post_process/post_process_service.h"
#if WDX_ENABLE_M3
#include "sc2/m3_deferred_light_service.h"
#endif

#include <array>
#include <memory>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::interfaces {
class WorkerPool;
}

namespace whiteout::flakes::io {
struct ReplaceableScene;
class IContentProvider;
}

namespace whiteout::flakes::renderer {

namespace profiles::wc3 {
struct Wc3PostConfig;
}
class SceneManager;
class FrameTicker;
class RenderPipeline;
struct SceneServices;

// Identifies one scene within a RenderService. A RenderService always has a
// default scene (DefaultSceneId); additional scenes are created via
// CreateScene() and rendered into their own viewports/targets. 0 is reserved
// "none/default".
using SceneId = u32;

namespace assets {
class AssetManager;
class AssetPreload;
enum class AssetKind : u8;
using AssetSubKind = u8; // mirrors asset_manager.h; kept here so the header
                         // still forward-declares rather than includes
class SamplerAssetManager;
class TextureAssetManager;
class ReplaceableTextureManager;
} // namespace assets
namespace model {
class ModelTemplateManager;
struct ModelTemplate;
class ModelLoader;
} // namespace model
namespace debug {
class DebugRenderer;
}
namespace bls {
class BlsShaderCache;
} // namespace bls
namespace effects {
class Sc2EventPlayer;
class SpnSpawner;
class SplatService;
}
namespace particle {
class ParticleService;
} // namespace particle
namespace ribbon {
class RibbonService;
struct ForecastRequest;
struct RibbonForecast;
} // namespace ribbon
namespace corn_effects {
class CornEffectsService;
}

struct LineVertex {
    Vector3f position;
    Vector4f color;
};

/// A geoset's `lod` when it is drawn at every level: the file's -1, and a WEM
/// document's `wem::kAllLods` (model_loader.cpp holds the two equal).
inline constexpr u32 kGeosetAllLods = 0xFFFFFFFFu;

// Pure helpers shared with render_detail.cpp / shadow_pass.cpp.
// Free-standing because they touch no RenderService state.
inline bool GeosetPassesLod(u32 geosetLod, i32 selectedLod) {
    return geosetLod == kGeosetAllLods || (i32)geosetLod == selectedLod;
}

class RenderService {
public:
    explicit RenderService(SceneManager& scene);
    ~RenderService();

    // ---- GPU pipeline (device lifecycle, render targets, frame loop, stats) ----
    // Tools call service.Pipeline().InitDevice / RenderFrame / Present / etc.
    RenderPipeline& Pipeline();
    const RenderPipeline& Pipeline() const;

    // ---- Model loading & state ----
    // Loader() owns model creation, staging, and GPU upload. Hosts compose
    // multi-actor scenes via Loader().SpawnUnit / SpawnUnitFromSource /
    // SpawnChild / DestroyActor / Clear. See model_loader.h.
    model::ModelLoader& Loader();
    const model::ModelLoader& Loader() const;

    // Build the per-frame context an Actor needs to call EvaluateAndApply.
    // The application (Max plugin / editor) hands this to one or more
    // actors; multiple actors can be evaluated independently.
    animation::ActorEvalContext MakeActorEvalContext();

    // ---- Scene registry (multi-scene) ----
    // A RenderService hosts N independent scenes, each with its own actors,
    // clock, camera set, and effect services (particles/splats/corn/SPN). The
    // ctor registers the passed SceneManager as the default scene; additional
    // scenes are created with CreateScene() (owned by the RenderService).
    //
    // The pass pipeline / ticker / loader read the *active* scene via Scene()
    // and the effect-service accessors below — RenderViewport publishes the
    // viewport's scene as active for the duration of the render, and the ticker
    // publishes the scene it is ticking. Outside those scopes the active scene
    // is the default scene.
    SceneId CreateScene();
    void DestroyScene(SceneId id);
    SceneManager& SceneAt(SceneId id);   // unknown id ⇒ default scene
    SceneManager& DefaultScene();
    SceneId DefaultSceneId() const;
    // Publish/clear the active scene (used by RenderViewport + FrameTicker).
    // SetActiveScene(0) restores the default scene. Activation also imposes
    // the scene's effective HD overlay on the provider it reads through — the
    // single chokepoint that replaced the per-host save/restore dances: every
    // deferred consumer (asset pump, corn respawns, event-data reads, DNC
    // re-resolve) already runs bracketed by an activation.
    void SetActiveScene(SceneId id);

    struct AdvanceOptions {
        /// No sound from events, and the bone palettes written on the last
        /// step only.
        bool silent = false;
        /// Called before each step with its index: where a host that poses
        /// the actors itself places them for the moment the step ends at.
        std::function<void(usize)> beforeStep;
    };
    /// @brief Advance @p scene by @p stepsMs, each a whole number of
    ///        milliseconds, without drawing it: per step its clocks
    ///        (SceneManager::Update), the ticker, and its PopcornFX sim, which
    ///        otherwise runs only inside a render, read through the scene's own
    ///        camera. The caller's active scene is restored. Never call it
    ///        inside an ImGui frame: a tick can spawn actors.
    void AdvanceScene(SceneId id, std::span<const i32> stepsMs, const AdvanceOptions& options);
    // An overload, not `options = {}`: Clang rejects that default while the
    // enclosing class is still incomplete.
    void AdvanceScene(SceneId id, std::span<const i32> stepsMs) { AdvanceScene(id, stepsMs, AdvanceOptions{}); }

    /// @brief Read emitter @p id of @p kind of actor @p actor in scene @p scene
    ///        (E3): its particles as the build places them, its quads as built
    ///        for @p worldToView, a ribbon's edges, a PopcornFX effect's live
    ///        count, the bounds — whatever @p what (`InspectWhat`) asks for.
    ///        Never switches the active scene. False for an unknown scene or
    ///        emitter: a dead id is never read as the default scene.
    bool InspectEmitter(SceneId scene, u32 actor, EffectKind kind, i32 id, const Matrix44f& worldToView, u32 what,
                        EffectInspect& out);
    /// @brief Forecast StarCraft II trail @p ribbonId of actor @p actor in scene
    ///        @p scene (EDIT_MODE_SC2_EFFECTS_PLAN.md X8): its live desc replayed
    ///        over @p request's window, posed by the actor's own sampler at each
    ///        past step, with the scene's force fields and ground as they stand.
    ///        The window ends on the live emitter's clock, read once before the
    ///        replay. Reads and never writes. False for an unknown scene, actor
    ///        or trail.
    bool ForecastRibbon(SceneId scene, u32 actor, i32 ribbonId, ribbon::ForecastRequest request,
                        ribbon::RibbonForecast& out);
    /// @brief Scene @p scene's ribbons keep what a forecast needs to start
    ///        mid-run, over their last @p ticks ticks (0: nothing).
    void KeepRibbonHistory(SceneId scene, u32 ticks);
    /// @brief Scene @p scene's StarCraft II map gravity scale and graphics
    ///        quality (EDIT_MODE_SC2_EFFECTS_PLAN.md X9, E-S2, E-S3): 1 and 4
    ///        unless set, as every scene is.
    void SetSceneWorldSc2(SceneId scene, f32 gravityScale, i32 quality);
    /// The scene Scene() and the spawn paths act on.
    SceneId ActiveSceneId() const;
    void SetActiveScene(SceneManager& scene); // by-reference overload
    SceneManager& ActiveScene();

    // ---- Per-scene render state, resolved ----
    // A scene's mode / SD-HDR opt-in override the global RenderSettings when
    // set (SceneManager::SetRenderMode / SetSceneHdrInSdOverride); unset falls
    // back to the global, which keeps single-scene hosts that only drive
    // Settings() behaving as before. Everything frame- and load-time reads
    // THESE, never the globals directly: the active scene is the loading scene
    // during a load and the rendered scene during a frame, so both get the
    // right answer from one rule.
    RenderMode EffectiveRenderMode();
    RenderMode EffectiveRenderMode(const SceneManager& scene);
    // Which Warcraft III art tier a scene reads through. Resolved the same way
    // and for the same reason, with one extra step: a scene with no tier of its
    // own and no global setting falls back to the tier its render mode implies,
    // so a host that has never heard of Definitive keeps reading Reforged art
    // for HD. See SceneManager::ImpliedArtTier.
    Wc3ArtTier EffectiveArtTier();
    Wc3ArtTier EffectiveArtTier(const SceneManager& scene);
    bool EffectiveSceneHdrInSd();
    bool EffectiveSceneHdrInSd(const SceneManager& scene);

    // Tick every scene's actors/clock/effect services once this frame (the
    // multi-scene per-frame entry; single-scene hosts can keep calling
    // Ticker().Tick(dt)).
    void TickScenes(f32 dt);

    // ---- Transport (of the ACTIVE scene) ----
    // Pause / play is a flag on the SceneManager; these are the two operations
    // that need the effect services as well, which only the service can reach.
    //
    // Drop live splat / SPN state and restart every particle, ribbon and corn-fx
    // emitter. Forward simulations have no seek, so a host that moves the clock
    // itself calls this to make them replay from where the cursor now is.
    void DropTransientEffects();
    // Rewind: scene clock to zero, every actor's cursor, playlist and birth
    // time with it, then DropTransientEffects. Leaves the transport state
    // alone — the caller decides whether a rewind plays or holds.
    void RewindScene();

    // ---- Scene & asset accessors ----
    // Scene() returns the ACTIVE scene (default outside a render/tick scope).
    SceneManager& Scene();
    const SceneManager& Scene() const;
    assets::TextureAssetManager& Textures();
    assets::SamplerAssetManager& Samplers();
    assets::ReplaceableTextureManager& Replaceables();
    /// Shows every Warcraft III scene in @p tileset: the files the tileset
    /// decides are read again (ReplaceableTextureManager::SetTileset), and a
    /// light rig and an environment that follow it change.
    void SetTileset(io::Tileset tileset);
    /// How @p scene shows a model's replaceable textures, for what shows or
    /// writes one outside the renderer; the caller fills in the model.
    io::ReplaceableScene ReplaceablesOf(const SceneManager& scene);
    /// @brief Unified push-based asset registry (slots + needs queue +
    ///        Apply pipeline). Phase-1 skeleton; later phases route
    ///        texture / .pkb / child-MDX through this in place of the
    ///        per-kind caches.
    assets::AssetManager& Assets();
    const assets::AssetManager& Assets() const;

    /// @brief Load the Warcraft III lookup tables (terrain / replaceable
    ///        paths, splat, ubersplat, spawn, sound SLKs) if they are not
    ///        loaded already, and prefetch the asset slots they name.
    ///
    /// Call from every path that loads Warcraft III content — that is the
    /// whole contract. The tables live in that game's archives, so this is
    /// what opens a Warcraft III install, and doing it at device init opened
    /// one for every session including the ones that only ever show a WoW or
    /// StarCraft II model. Cheap to call repeatedly: it early-returns once the
    /// tables are populated.
    void EnsureWc3GameData();
    /// @brief Warcraft III's post-processing values for the active scene: the
    ///        install's, under those of the map its model lies in. The shipped
    ///        ones before EnsureWc3GameData read any.
    const profiles::wc3::Wc3PostConfig& Wc3Post() const;

    /// @brief Re-queue every asset that failed to load (still on the placeholder)
    ///        so the next provider pump re-fetches it. Hosts call this after the
    ///        content provider's sources change (an IO-settings edit) to refresh
    ///        textures that couldn't be found before, without a restart.
    ///        Forwards to AssetManager::RetryUnloaded so hosts needn't pull in
    ///        the asset-manager (and its engine-internal) headers.
    void RetryUnloadedAssets();

    /// @brief Where a texture path stands in the asset registry, over every
    ///        slot that serves it: Loaded by any; Missing when the host could
    ///        not fetch or decode it (the white placeholder stands in);
    ///        Pending while it is fetched; Unrequested when nothing drawn
    ///        has asked for it. What a host reports beside a texture's path.
    enum class TextureFetch : u8 { Unrequested, Pending, Loaded, Missing };
    TextureFetch TextureFetchState(std::string_view path) const;

    /// @brief A monotonic summary of asset-registry activity: acquires +
    ///        applies + outstanding needs. The regression harnesses settle by
    ///        pumping until this stops moving, which is the one axis a fixed
    ///        dt / camera / LOD cannot pin — the IO worker count varies with
    ///        the machine, and BuildDrawLists skips geosets whose VB hasn't
    ///        landed, so the live actor set at frame N is otherwise
    ///        timing-dependent. Counting activity rather than asserting
    ///        "every slot loaded" is deliberate: an asset that genuinely
    ///        cannot be resolved never loads, and must not block the settle.
    ///        Same rationale as RetryUnloadedAssets for living here rather
    ///        than making hosts include the asset-manager headers.
    u64 AssetActivityCounter() const;

    /// @brief The arrival half of the counter above: applies plus outstanding
    ///        needs, with acquires excluded. A harness watches this *during*
    ///        capture, where re-acquiring an already-resident path (every PE1
    ///        birth does) is benign but a fresh apply or an unresolved need
    ///        means the frame a texture lands on was decided by the disk.
    u64 AssetArrivalCounter() const;

    /// @brief Pin @p refs in the asset registry until the returned bundle
    ///        dies. The assets are queued on the needs list like any other
    ///        Acquire, so the host's usual pump (PumpAssetsViaProvider on
    ///        desktop, the JS drain on web) fetches them — the bundle only
    ///        guarantees they stay resident afterwards.
    assets::AssetPreload PreloadAssets(assets::AssetKind kind, assets::AssetSubKind subKind,
                                       std::span<const ContentRef> refs);

    /// @brief Same, for every file of @p kind the active content provider
    ///        lists under @p directory (filtered by the extensions that
    ///        kind can decode). Enumerating an archive is not cheap —
    ///        call this once per directory, not per frame. Returns an
    ///        empty bundle when the provider can't enumerate.
    ///
    /// Path-only, and stays that way: enumerating a directory is inherently
    /// a path concept. An id-addressed root manifest has no directories to
    /// walk.
    assets::AssetPreload PreloadAssetDirectory(assets::AssetKind kind,
                                               assets::AssetSubKind subKind,
                                               std::string_view directory, bool recursive);

    debug::DebugRenderer& Debug();
    dnc::DncService* GetDncService();
    const dnc::DncService* GetDncService() const;
    shadow::ShadowService* GetShadowService();
    const shadow::ShadowService* GetShadowService() const;
    gtao::GtaoService* GetGtaoService();
    const gtao::GtaoService* GetGtaoService() const;
    dof::DofService* GetDofService();
    const dof::DofService* GetDofService() const;
    refraction::RefractionService* GetRefractionService();
    const refraction::RefractionService* GetRefractionService() const;

    /// Diablo III's screen-space distortion. Null until a D3 frame asks for it.
    distortion::DistortionService* GetDistortionService();
    const distortion::DistortionService* GetDistortionService() const;
    post_process::PostProcessService* GetPostProcessService();
    const post_process::PostProcessService* GetPostProcessService() const;
#if WDX_ENABLE_M3
    sc2::M3DeferredLightService* GetM3DeferredLightService();
    const sc2::M3DeferredLightService* GetM3DeferredLightService() const;
#endif

    // Engine-side Dear ImGui adapter. Returns nullptr when WDX_ENABLE_IMGUI
    // is off at compile time, or before InitBlsShaders has had a chance to
    // call EnsureImGui (e.g. during early service construction). The host
    // is responsible for ImGui::CreateContext / ImGui::NewFrame /
    // ImGui::Render — the engine only consumes the resulting ImDrawData
    // inside RenderFrame.
    dear_imgui::ImGuiRenderer* ImGui();
    const dear_imgui::ImGuiRenderer* ImGui() const;
    // Lazily build the adapter once a device is available. Idempotent.
    void EnsureImGui(gfx::IGFXDevice& gfx, bls::BlsShaderCache& shaderCache, gfx::Format rtvFormat,
                     gfx::Format dsvFormat);
    // Tear down before the gfx device goes away.
    void ShutdownImGui();

    // ---- Per-actor effect services (of the ACTIVE scene) ----
    particle::ParticleService& Particles();
    effects::SplatService& Splats();
    ribbon::RibbonService& Ribbons();
    corn_effects::CornEffectsService& CornEffects();
    effects::SpnSpawner& Spn();
    effects::Sc2EventPlayer& Sc2Events();

    // The corn-fx GPU backend init (device + BLS program + asset hooks) is built
    // by RenderPipeline once the device is up. It must reach EVERY scene's corn
    // service — including scenes created later. The pipeline registers an applier
    // here; RenderService runs it for all existing scenes immediately and for
    // each new scene at CreateScene time.
    void SetCornBackendInitApplier(std::function<void(corn_effects::CornEffectsService&)> fn);
    /// Where every scene, now and later, spreads a frame's work. The host's,
    /// which keeps it as long as the service; without one a frame is one thread's.
    void SetWorkers(interfaces::WorkerPool* workers);
    // Run `fn` for each scene's corn service (used by GPU teardown paths that
    // must Clear()/ReleaseGpuResources() every scene before the device dies).
    void ForEachCornService(const std::function<void(corn_effects::CornEffectsService&)>& fn);
    // Run `fn` for each scene (used by GPU teardown paths that must release
    // every scene's actor GPU state + template caches before the device dies).
    void ForEachScene(const std::function<void(SceneManager&)>& fn);

    // World-space AABB of a corn-fx emitter's live particle cloud (game units),
    // or false if it has no live particles. Host-facing convenience so tools can
    // frame a standalone .pkb effect without pulling the cornflakes interface
    // headers (the corn↔game scale and packet layout stay inside the renderer).
    bool ComputeEffectWorldBounds(u32 actor, i32 emitterId, Vector3f& outMin, Vector3f& outMax);

    // Which debug-view family describes an actor's materials: PBR for a Warcraft
    // III actor drawn in HD with a Reforged (HD or Crystal) layer, legacy for
    // everything else. Hosts pick the debug menu with it.
    DebugViewFamily DebugFamilyOf(u32 actor) const;

    // The slot tables one actor's weight views resolve through, built from its
    // skinning data; `MarkWeightSlots` rewrites the view's bone alone.
    void BuildWeightSlots(model::RenderModel& model);
    void MarkWeightSlots(model::RenderModel& model);

    // What the wireframe views mark on one geoset (DEBUG_VIEW_DESIGN.md §9):
    // `ids` are the geoset's own vertex or triangle numbers, and `flags` land
    // under `mask` (core::MeshElementFlag). False when the actor has no such
    // uploaded geoset. The seam a model editor's selection writes through.
    bool SetMeshElementFlags(u32 actor, i32 geosetId, core::MeshElementKind kind,
                             std::span<const u32> ids, u8 mask, u8 flags);
    // Clears `mask` from every element of every geoset of the actor.
    void ClearMeshElementFlags(u32 actor, u8 mask);
    /// Temporary viewport mask, indexed by drawn triangle. Empty restores the full index buffer.
    /// A geoset still to be uploaded goes up with it, so none is drawn whole for a frame.
    bool SetHiddenTriangles(u32 actor, i32 geosetId, std::span<const u32> hidden);

    // ---- The modelling levels' display (EDIT_MODE_MODELLING_DESIGN.md §6.2) ----

    // The geosets whose element display draws in every view, over the frame's
    // style: the cage, the dots, the diagonals, x-ray. Replaces the actor's set;
    // cheap to call every frame with the same set.
    void SetGeosetElementDisplay(u32 actor, std::span<const core::GeosetElementDisplay> display);
    // Per drawn triangle of `geosetId`, the WEM face it belongs to. Held by
    // geoset id and applied when the geoset packs, so a set that arrives before
    // the upload still lands; a change repacks that geoset. An edge whose two
    // triangles share a face is a Diagonal, and a hovered face is matched by id.
    void SetGeosetFaceIds(u32 actor, i32 geosetId, std::span<const u32> triangleFaces);
    // Per drawn triangle of `geosetId`, the group it is tinted as under a
    // display with `groups` set: a colour per number, 0 untinted. Held and
    // applied as the face ids are; empty drops it.
    void SetGeosetFaceGroups(u32 actor, i32 geosetId, std::span<const u32> triangleGroups);
    // Per vertex of `geosetId`, the share of a move a soft selection gives it,
    // drawn under a display with `soft` set. Held and applied as the face ids
    // are; empty drops it.
    void SetGeosetSoftWeights(u32 actor, i32 geosetId, std::span<const f32> weights);
    // The elements under the pointer, drawn Hovered by the overlay's vertex
    // stage: vertices and edges by the geoset's own ids, a face by its face id,
    // up to core::kMeshHoverMax. Empty `ids` clears. Held in the overlay's
    // constant buffer: a change writes the constant, never the element buffer.
    // `outline`: edges of the same geoset drawn Hovered beside them, as many as
    // fit after the ids: a hovered polygon's own, which a tint alone can lose.
    void SetMeshHover(u32 actor, i32 geosetId, core::MeshElementKind kind, std::span<const u32> ids,
                      std::span<const u32> outline = {});
    // The renderer's own edge list for `geosetId`, in the numbering Edge flags
    // and edge hovers use; empty for an actor or geoset it lacks.
    std::vector<core::MeshEdge> GeosetOverlayEdges(u32 actor, i32 geosetId) const;

    // The geosets the host hides from view, by geoset id, on top of what the
    // source hides (FrameState::geosetHidden): a display option, never written
    // to the model. Replaces the actor's previous set; an id the actor lacks is
    // kept and simply matches nothing. Cheap to call every frame with the same set.
    void SetGeosetsViewHidden(u32 actor, std::span<const i32> geosetIds);
    // The geosets the host shows see-through: each drawn as a ghost — the
    // See-Through view's shaded faces, translucent — where it would have drawn
    // its surfaces, and still under any element display the host gave it. A
    // display option like the one above, by geoset id, replacing the actor's
    // previous set; cheap to call every frame with the same set. Warcraft III's.
    void SetGeosetsSeeThrough(u32 actor, std::span<const i32> geosetIds);

    // Whole-geoset states the overlay draws in every view (EDIT_MODE_MESH_DESIGN
    // §4.1): the element flags' vocabulary, one value per geoset id. Replaces the
    // actor's set. Read by id at draw time, so a set that arrives before the
    // geosets upload still lands, and a change repacks nothing. Cheap to call
    // every frame with the same set.
    void SetGeosetMarks(u32 actor, std::span<const core::GeosetMark> marks);
    // Draw the geosets the source hides — an alpha at or under the draw
    // threshold — as ghosts rather than skipping them (§4.3). Warcraft III's.
    void SetGhostHiddenGeosets(u32 actor, bool ghost);
    /// Seed every particle emitter and PopcornFX effect of @p actor from
    /// @p seed and its own id, and start them again: one draw of a random
    /// effect, the same on every run.
    void SeedEffects(u32 actor, u32 seed);

    // ---- Weights on screen (EDIT_MODE_SKIN_DESIGN.md §4, §11.6) ----

    // Which weight picture the overlay draws for `actor`, in every geometry
    // mode. State, not policy: the renderer resolves `view.node` into each
    // palette's slot table and is never told why.
    void SetWeightView(u32 actor, const core::WeightView& view);
    core::WeightView GetWeightView(u32 actor) const;

    // Give `actor` its own skinning data and CPU-writable bone streams, so
    // `SetGeosetSkin` can rewrite them. Every actor of a template shares one
    // `SkinningData` and one immutable bone buffer, so an editable actor needs
    // copies of both; every other actor keeps the shared ones. False when the
    // actor has nothing to skin.
    //
    // Idempotent, and meant to be asked AGAIN: only a geoset the loader has
    // already uploaded has a stream to copy, and an actor is enabled at the
    // spawn that precedes every upload. Each call converts what has arrived
    // since and leaves what it converted before untouched, so a caller that
    // is about to write asks first rather than assuming.
    bool EnableLiveSkin(u32 actor);
    bool HasLiveSkin(u32 actor) const;

    // Replace the influences of `geosetId`'s vertices on `actor`, in the
    // geoset's own vertex order, until the actor is rebuilt. Each influence
    // names a renderer hierarchy node. Refused when the actor has no live skin,
    // when the geoset is not its, when the count disagrees, or — on palette
    // Path B — when a node is outside the geoset's subset: the caller then
    // waits for the rebuild.
    bool SetGeosetSkin(u32 actor, i32 geosetId, std::span<const model::VertexInfluence> influences);

    // ---- Live geometry (EDIT_MODE_MODELLING_DESIGN.md §6.1) ----

    /// One geoset's vertex data for `SetGeosetGeometry`, in its own vertex
    /// order and count.
    struct GeosetVertices {
        std::span<const Vector3f> positions;
        std::span<const Vector3f> normals;
        std::span<const Vector4f> tangents;
        /// UV sets by index. A WC3 geoset reads [0], and [1] as its second
        /// slot; a baked one each set its layout holds, keeping the uploaded
        /// bytes of a set left empty.
        std::array<std::span<const Vector2f>, 5> uvs;
    };

    // Rewrite one geoset's vertex data, in its own vertex order and count.
    //
    // A WC3 geoset's records are rebuilt from these spans as the no-template
    // upload builds them (colour white), so nothing needs retaining. A baked
    // geoset's are its retained upload bytes (`MeshData::deformable`) with the
    // attributes the spans carry packed over them, each by its layout's
    // `VertexEncoding` (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.1): skin, colour
    // and the sets left empty stay as uploaded, and the packed record is kept
    // as the new upload.
    //
    // The first write swaps in the actor's own CPU-writable base, tangent and
    // (when the geoset has one) UV1 buffers, each with a ring of 4 slots; a
    // stream the geoset lacks is never made, and its span is ignored. Every
    // write rewrites them whole, and a host writes at most once per geoset per
    // frame. The overlay's copy of the positions is rewritten in place (its
    // edges kept) and the geoset repacks alone. False for an unknown actor or
    // geoset, a template's actor (its geosets are shared), a baked geoset with
    // no retained bytes or an attribute it cannot encode, one not yet
    // uploaded, or a count that differs.
    bool SetGeosetGeometry(u32 actor, i32 geosetId, const GeosetVertices& vertices);
    bool SetGeosetGeometry(u32 actor, i32 geosetId, std::span<const Vector3f> positions,
                           std::span<const Vector3f> normals, std::span<const Vector4f> tangents,
                           std::span<const Vector2f> uvs, std::span<const Vector2f> uvs1 = {});

    // Replace geoset `mesh.geosetId` of `actor` with @p mesh -- one geoset of
    // a fresh conversion of the actor's own source, of any vertex and index
    // count -- and its @p skin, as the upload would have built them
    // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3, T1). Nothing else of the actor
    // changes: its clock, its other geosets, its textures. The new buffers
    // are the actor's own and CPU-writable, so a live write reaches them, and
    // the overlay repacks the geoset alone.
    //
    // The new geoset must be drawn as the old one was: the same material and
    // level, the same streams (WC3) or record layout (baked), and a skin its
    // palette holds -- Path B's subset, or a baked region's window, takes the
    // new bones in its own order or refuses. A group average (SD's pseudo
    // slot) is refused. False, and the actor untouched, for any of these, for
    // an unknown or shared actor, or for a geoset a deform is drawing.
    bool ReplaceGeoset(u32 actor, const model::MeshData& mesh, const model::SkinWeightData* skin);

    // ---- App-tunable knobs ----
    RenderSettings& Settings();
    const RenderSettings& Settings() const;

    // ---- Per-frame scene update orchestrator ----
    FrameTicker& Ticker();

    // ---- Sound ----
    // Volume / mute lives on the emitter itself: callers use Sound().SetVolume(v).
    // SwapSoundEmitter installs a different backend (e.g., the viewer + Max
    // plugin plug in CubebSoundEmitter at startup) and carries over the
    // previous volume.
    ISoundEmitter& Sound();
    const ISoundEmitter& Sound() const;
    void SwapSoundEmitter(std::unique_ptr<ISoundEmitter> emitter);

    /// @brief Drain the AssetManager needs queue and feed each entry
    ///        through the content provider of the scene that acquired
    ///        it (the active one's, once that scene is gone), several at
    ///        once on the workers (SetWorkers), then commit the decoded
    ///        results. On the desktop this is the synchronous equivalent of
    ///        the web build's JS-driven pump: the textures are ready by the
    ///        time the next render frame runs. No-op on Emscripten — the JS
    ///        host owns the drain there.
    void PumpAssetsViaProvider();

    // ---- Pipeline-coordination hooks ----
    // RenderService owns the asset managers; RenderPipeline drives their
    // lifecycle as it brings the GPU device up and down.
    bool HasDeviceAssetManagers() const;
    void CreateDeviceAssetManagers(gfx::IGFXDevice& gfx);
    void ResetDeviceAssetManagers();
    // Ensures the ACTIVE scene's DNC exists, is bound to that scene's provider,
    // and resolves `Auto` against that scene's render mode. Call after
    // publishing a scene, before anything samples GetDncService().
    dnc::DncService& EnsureDncService();
    void ReadWc3Post(io::IContentProvider& provider);
    // Default scene's DNC, or null before it is built. New scenes inherit its
    // knobs so a fresh tab matches what the host has configured.
    dnc::DncService* DefaultSceneDnc();
    shadow::ShadowService& EnsureShadowService(gfx::IGFXDevice& gfx);
    gtao::GtaoService& EnsureGtaoService(gfx::IGFXDevice& gfx, gfx::GfxApi api);
#if WDX_ENABLE_M3
    sc2::M3DeferredLightService& EnsureM3DeferredLightService(gfx::IGFXDevice& gfx,
                                                              gfx::GfxApi api);
#endif
    dof::DofService& EnsureDofService(gfx::IGFXDevice& gfx, gfx::GfxApi api,
                                      bls::BlsShaderCache& cache, gfx::BufferHandle spriteVb);
    refraction::RefractionService& EnsureRefractionService(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    distortion::DistortionService& EnsureDistortionService(gfx::IGFXDevice& gfx, gfx::GfxApi api);
    post_process::PostProcessService& EnsurePostProcessService(gfx::IGFXDevice& gfx,
                                                               gfx::GfxApi api,
                                                               bls::BlsShaderCache& cache,
                                                               gfx::BufferHandle spriteVb);

private:
    // ---- Per-scene service initialization (current + future scenes) ----
    // A scene's SceneServices bundle needs device-dependent wiring (corn-fx GPU
    // backend, splat→AssetManager hook) that only becomes available once the
    // device is up. The inputs arrive at different times (assets at
    // CreateDeviceAssetManagers, corn backend at InitBlsShaders), and scenes can
    // be created before OR after either — so a single one-off configure() would
    // miss whichever side isn't ready yet, and every scene but the active one.
    // InitSceneServices is the one place that applies all currently-available
    // wiring to one bundle; InitAllSceneServices re-applies to every live scene
    // whenever a new input becomes available. Both steps are idempotent.
    void InitSceneServices(SceneServices& svc);
    void InitAllSceneServices();

    // `SetGeosetGeometry`'s arm for a baked geoset.
    bool WriteBakedGeometry(model::RenderModel& rm, model::GPUGeoset& geo, const GeosetVertices& vertices);
    // A CPU-writable vertex buffer of @p bytes, filled: what a replaced
    // geoset's streams are, so a live write reaches them.
    gfx::BufferHandle MakeLiveBuffer(std::span<const u8> bytes, u32 ringSlots);

    // ---- Pimpl: all instance state lives here. ----
    // Subsystems reach RenderService state through the public accessors above
    // (Scene/Textures/Samplers/Replaceables/Particles/Splats/Spn/Settings/
    //  Pipeline/Loader/Ticker/Sound). No friend declarations needed.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whiteout::flakes::renderer
