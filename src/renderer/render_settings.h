#pragma once

// ============================================================================
// RenderSettings — application-tunable knobs that influence rendering.
//
// Pure data: atomics for things UI/render threads both touch, plain values for
// things only the render path reads. No GPU resources, no scene state, no
// pipeline behavior. The pipeline reads from here every frame; settings never
// reach back into the pipeline.
//
// IBL mode + render mode raise a one-shot dirty flag; the pipeline polls it
// and reacts on the next frame.
// ============================================================================

#include <functional>
#include "render_target.h"             // DisplayFlags, RenderMode, LightingMode, IblMode
#include "whiteout/flakes/gfx_types.h" // gfx::GfxApi
#include "ground_query.h"
#include "whiteout/flakes/types.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <optional>
#include <string>

namespace whiteout::flakes::renderer {

class RenderSettings {
public:
    RenderSettings() = default;

    // ---- Display flags (what to draw) ----
    DisplayFlags GetDisplayFlags() const {
        DisplayFlags df;
        df.showGrid = showGrid_;
        df.showParticles = showParticles_;
        df.showRibbons = showRibbons_;
        df.showCollisions = showCollisions_;
        df.showLights = showLights_;
        df.showEvents = showEvents_;
        df.renderMode = renderMode_;
        return df;
    }
    void SetDisplayFlags(const DisplayFlags& f) {
        showGrid_ = f.showGrid;
        showParticles_ = f.showParticles;
        showRibbons_ = f.showRibbons;
        showCollisions_ = f.showCollisions;
        showLights_ = f.showLights;
        showEvents_ = f.showEvents;
        SetRenderMode(f.renderMode);
    }

    bool ShowGrid() const {
        return showGrid_;
    }
    bool ShowParticles() const {
        return showParticles_;
    }
    bool ShowRibbons() const {
        return showRibbons_;
    }
    bool ShowCollisions() const {
        return showCollisions_;
    }
    bool ShowLights() const {
        return showLights_;
    }
    bool ShowEvents() const {
        return showEvents_;
    }

    // ---- Physics body overlay ----
    //
    // Deliberately *not* in DisplayFlags: that struct is the host-facing display
    // contract, and these are debug views in the same class as HdDebugMode and
    // LodOverride, which take the same direct-setter route.
    bool ShowPhysicsDynamic() const {
        return showPhysicsDynamic_;
    }
    bool ShowPhysicsKinematic() const {
        return showPhysicsKinematic_;
    }
    bool ShowPhysicsStatic() const {
        return showPhysicsStatic_;
    }
    bool ShowAnyPhysicsBodies() const {
        return showPhysicsDynamic_ || showPhysicsKinematic_ || showPhysicsStatic_;
    }
    /// Cloth is its own category rather than a fourth body kind: a cloth
    /// particle is not a rigid body, its constraints are not colliders, and it
    /// draws a mesh of links where the other three draw one shape each. On the
    /// same rig the two overlays sit on top of each other, so they toggle apart.
    /// @brief Subdivide each frame's physics step instead of taking one step
    ///        per rendered frame.
    ///
    /// A simulation setting, not a debug overlay, and on by default: the
    /// shipped one-step-per-frame cadence lets a fast collider pass straight
    /// through cloth, and a game covers that by retuning the numbers in its
    /// data editor rather than by stepping finer. Off reproduces the shipped
    /// cadence. Honoured today by the SC2/Heroes cloth stage.
    bool PhysicsSubstepping() const {
        return physicsSubstepping_;
    }
    void SetPhysicsSubstepping(bool v) {
        physicsSubstepping_ = v;
    }

    /// @brief Whether a solver may rewrite a geoset's vertices for the draw.
    ///
    /// Not an overlay: this one changes the picture. Off falls the deformed
    /// geosets back to their skinning, which is the only way to see a cloth
    /// solver's contribution as a difference rather than as an absolute.
    bool ClothDeform() const {
        return clothDeform_;
    }
    void SetClothDeform(bool v) {
        clothDeform_ = v;
    }

    bool ShowPhysicsCloth() const {
        return showPhysicsCloth_;
    }
    void SetShowPhysicsCloth(bool v) {
        showPhysicsCloth_ = v;
    }
    void SetShowPhysicsDynamic(bool v) {
        showPhysicsDynamic_ = v;
    }
    void SetShowPhysicsKinematic(bool v) {
        showPhysicsKinematic_ = v;
    }
    void SetShowPhysicsStatic(bool v) {
        showPhysicsStatic_ = v;
    }

    // ---- Pose stages (terrain IK, turret) ----
    // On by default. A solver with no world to query has nothing to solve
    // against, but the renderer always has one — the grid plane the physics
    // stages collide with — and against flat ground the foot IK resolves to a
    // no-op, so leaving it on for a model standing on the grid costs nothing.
    // A host with terrain installs its own SetGroundQuery; the byte-identical
    // gates pin the flag themselves rather than lean on this default.
    bool PoseSolversEnabled() const {
        return poseSolvers_;
    }
    void SetPoseSolversEnabled(bool v) {
        poseSolvers_ = v;
    }

    // Host-supplied ground height under a model-space point, for terrain IK.
    // A game host samples its terrain here. Unset means the renderer's own
    // ground — the grid plane the physics stages collide with
    // (physics/ground_plane.h) — so IK and physics never disagree about where
    // the floor is unless the host says otherwise.
    // One declaration for the whole renderer; see ground_query.h. Kept as a
    // member alias because callers spell it `RenderSettings::GroundQuery`.
    using GroundQuery = ::whiteout::flakes::renderer::GroundQuery;
    const GroundQuery& GetGroundQuery() const {
        return groundQuery_;
    }
    void SetGroundQuery(GroundQuery q) {
        groundQuery_ = std::move(q);
        ++groundQueryGeneration_;
    }
    /// Bumped by every SetGroundQuery, so a consumer that installs the query
    /// once and forwards it — the particle service — can tell when to install
    /// it again without comparing two std::functions, which it cannot.
    u32 GroundQueryGeneration() const {
        return groundQueryGeneration_;
    }

    // ---- Render mode (HD vs SD) ----
    // App sets the mode based on what it loaded; pipeline polls the dirty
    // flag to know when to rebuild PSOs / IBL state.
    RenderMode GetRenderMode() const {
        return renderMode_;
    }
    void SetRenderMode(RenderMode m) {
        if (renderMode_ != m) {
            renderMode_ = m;
            MarkRenderModeDirty();
        }
    }
    // ---- Warcraft III art tier ----
    // Unset means "whatever the render mode implies" — Classic for SD,
    // Reforged for HD — which is the behaviour every host had before 3.0.0
    // added Definitive. A host that wants Definitive art says so; nothing
    // infers it, because inferring it would change what every existing HD
    // render resolves to.
    //
    // Marks the render-mode dirty flag: a tier change changes which bytes
    // every path resolves to, so the same re-stage a mode change needs.
    std::optional<Wc3ArtTier> GetArtTier() const {
        const i32 v = artTier_.load();
        return v < 0 ? std::nullopt : std::optional<Wc3ArtTier>(static_cast<Wc3ArtTier>(v));
    }
    void SetArtTier(std::optional<Wc3ArtTier> tier) {
        const i32 v = tier ? static_cast<i32>(*tier) : -1;
        if (artTier_.exchange(v) != v)
            MarkRenderModeDirty();
    }

    // "The frame changed, re-stage what depends on it" — which since P5 is a
    // change of *profile*, not only of mode. A scene's ProductId selects the
    // profile directly, so setting it fires this too; the flag keeps its
    // render-mode name because it is bound
    // (whiteout_flakes_FlakesSettingsView_ConsumeRenderModeDirty) and renaming
    // it would break the C ABI for a spelling.
    void MarkRenderModeDirty() {
        renderModeDirty_ = true;
    }
    bool ConsumeRenderModeDirty() {
        return renderModeDirty_.exchange(false);
    }

    // Let the loader settle a scene's RenderMode from the parsed template
    // (SceneManager::SetRenderMode) so every load-time latch — texture-slot
    // colour space, particle/ribbon LinearShading, the provider's HD overlay —
    // captures the mode the model will actually render in, on the FIRST pass.
    // On by default (viewer + explorer behaviour). The gate harnesses turn it
    // off: they force modes explicitly per model and record goldens against
    // exactly that, so an auto-settle would fight the scenario script.
    bool FollowModelRenderMode() const {
        return followModelRenderMode_.load();
    }
    void SetFollowModelRenderMode(bool on) {
        followModelRenderMode_.store(on);
    }

    // Route the SD shading path through the HDR scene target + tonemap
    // instead of straight onto the LDR swap chain. Keeps authentic SD
    // shading (single RTV, no G-buffer/PBR) but lets additive / team-color
    // geosets accumulate in float and roll off through the tonemap rather
    // than clipping to opaque white. Off = classic direct-to-swap-chain SD
    // (pixel-identical to before). HD mode always renders to HDR and ignores
    // this flag.
    bool SceneHdrInSd() const {
        return sceneHdrInSd_.load();
    }
    void SetSceneHdrInSd(bool on) {
        sceneHdrInSd_.store(on);
    }

    // Parse `.m2` models without reading their `.anim` siblings, and read one
    // the first time a sequence is played — what the WoW client does. A
    // character model can ship a hundred `.anim` files and several megabytes of
    // keys, and a viewer showing one animation needs one of them.
    //
    // Read when a model is loaded, so flipping it affects the next load, not
    // the models already in the scene. Off by default: the eager parse is what
    // every byte-identical gate was recorded against, and a lazy load moves
    // file reads onto the frame that first plays a sequence.
    bool M2LazyAnimations() const {
        return m2LazyAnimations_.load();
    }
    void SetM2LazyAnimations(bool on) {
        m2LazyAnimations_.store(on);
    }

    // The same idea for Diablo III, and now **off** by default, for the same
    // reason M2's is: a clip's DURATION is only knowable by reading its `.ani`.
    //
    // `AnimSetTagMapEntry` is 12 bytes — value type, tag id, Anim SNO — and
    // carries no frame count, unlike `.m2`, whose sequence table states every
    // duration in the main file and makes its lazy path free. So a lazy D3
    // clip has to advertise a nominal duration, and the host windows its
    // playback cursor against exactly that: `AnimationDriver::Advance` hands
    // `sequences_` to the playlist, which wraps the cursor at `endMs`.
    //
    // Measured on `43_AD_graveDigger_A`: 34 of 34 clips have a true duration
    // other than the 1 s nominal, spanning 33 ms to 7000 ms. Windowed at 1 s a
    // 7 s clip plays its first seventh and cuts; a 33 ms clip restarts thirty
    // times a cycle. Only an exactly-1 s clip loops cleanly.
    //
    // Eager costs a measured 490-650 ms and 1.25-1.56 MB on a character actor
    // (32-42 reads), not the 5.8 MB the fan-out suggested — the core tag map
    // names far fewer unique clips than the whole AnimSet does. That is the
    // price of a clip that loops where it should, so it is the default; the
    // setting stays for a host that drives its own cursor and never asks us
    // for a duration.
    bool D3LazyAnimations() const {
        return d3LazyAnimations_.load();
    }
    void SetD3LazyAnimations(bool on) {
        d3LazyAnimations_.store(on);
    }

    // The `WindSettings` row World of Warcraft's bone wind (global 0x40000) walks.
    // 12.1 takes it from the zone, and the viewer has none, so the host picks.
    // 12 is the Map wind of the Legion-on maps where the wind models live; 0 is
    // no source, still air.
    u32 WowWindSettingsId() const {
        return wowWindSettingsId_.load();
    }
    void SetWowWindSettingsId(u32 id) {
        wowWindSettingsId_.store(id);
    }

    // Where World of Warcraft models stand, which decides their zone light: a map
    // and a position in game yards (12.1 asks at its camera target, the player).
    // Map 0's origin lies inside ZoneLight 162, which names Light 13.
    struct WowZonePlace {
        i32 mapId = 0;
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
        u32 placeId = 0; ///< the `UiMap` row the host picked it by; 0 for one it was given in numbers

        bool operator==(const WowZonePlace&) const = default;
    };
    const WowZonePlace& GetWowZonePlace() const {
        return wowZonePlace_;
    }
    void SetWowZonePlace(const WowZonePlace& p) {
        wowZonePlace_ = p;
    }
    // The player's state 12.1 also lights by: dead, the weather (`Weather` field
    // 1: 0 the storm, 1 none) and its intensity, the camera under water, in
    // which `LiquidType` and how many yards deep, and the area it stands in.
    struct WowPlayerState {
        bool ghost = false;
        u8 weather = 1;
        f32 weatherIntensity = 0.0f;
        bool underwater = false;
        u32 liquidType = 0;
        f32 liquidDepth = 0.0f;
        u32 areaId = 0; ///< the `AreaTable` row, which sets the units' ambient

        bool operator==(const WowPlayerState&) const = default;
    };
    const WowPlayerState& GetWowPlayerState() const {
        return wowPlayerState_;
    }
    void SetWowPlayerState(const WowPlayerState& s) {
        wowPlayerState_ = s;
    }
    // The `Light` row the host last moved the place to, and the time of day in
    // minutes, which 12.1 takes from the game clock.
    u32 WowLightId() const {
        return wowLightId_.load();
    }
    void SetWowLightId(u32 id) {
        wowLightId_.store(id);
    }
    u32 WowTimeOfDayMinutes() const {
        return wowTimeOfDay_.load();
    }
    void SetWowTimeOfDayMinutes(u32 minutes) {
        wowTimeOfDay_.store(minutes % 1440u);
    }

    // World of Warcraft's `physicsLevel`: 0 no unit touches cloth or plants, 1
    // (the game's default) only the local player does, and the viewer has no
    // player, 2 every unit does, the scene's other models standing in for units.
    u32 WowPhysicsLevel() const {
        return wowPhysicsLevel_.load();
    }
    void SetWowPhysicsLevel(u32 level) {
        wowPhysicsLevel_.store(level > 2u ? 2u : level);
    }

    // Let `.m2` point lights light the scene, as 12.1's light buffer and forward
    // clusters carry them. Off leaves only the zone's light, which is what a
    // scene with no lights sees anyway — so this only changes torches, braziers,
    // glowing creatures and spell effects.
    bool M2ModelLights() const {
        return m2ModelLights_.load();
    }
    void SetM2ModelLights(bool on) {
        m2ModelLights_.store(on);
    }

    // The zone's fog, as 12.1 lays it. Off is a viewer's choice the game never
    // makes, and it takes the fog-less light's null record: a model bigger than
    // the fog's end (at most 1000 yards from the eye) is then seen whole.
    bool WowZoneFog() const {
        return wowZoneFog_.load();
    }
    void SetWowZoneFog(bool on) {
        wowZoneFog_.store(on);
    }

    // World of Warcraft's `DepthBasedOpacity` ("Soft Edge Effect"), registered
    // "1": the scene depth copy and prepass, and what exists only with them —
    // soft particles, material 0x1000's soft edges, M2 decals and the light
    // buffer (M2_FLAGS_RE.md §5.2, §5.1e). The viewer has no water, the prepass's
    // other source.
    bool WowDepthEffects() const {
        return wowDepthEffects_.load();
    }
    void SetWowDepthEffects(bool on) {
        wowDepthEffects_.store(on);
    }

    // World of Warcraft 12.1's shadow CVars (M2_FLAGS_RE.md §5.1f). 12.1
    // registers them off; the viewer starts at its Shadow Quality Ultra
    // (WOW_LIGHT_PLAN.md decision 1). Plain fields like the display flags.
    struct WowShadows {
        u32 mode = 3;             ///< `shadowMode`, 0-4
        u32 textureSize = 2048;   ///< `shadowTextureSize`: 512, 1024 or 2048
        bool soft = true;         ///< `shadowSoft`
        bool blendCascades = true; ///< `shadowBlendCascades`
        u32 numCascades = 3;      ///< `shadowNumCascades`, 1-4
        bool useShadowMapping = true;

        bool operator==(const WowShadows&) const = default;
    };
    const WowShadows& GetWowShadows() const {
        return wowShadows_;
    }
    // Out-of-range values take 12.1's limits: the mode and the cascades clamp,
    // and a size other than its three falls back to 1024, the registered one.
    void SetWowShadows(const WowShadows& s) {
        wowShadows_ = s;
        wowShadows_.mode = s.mode > 4u ? 4u : s.mode;
        wowShadows_.numCascades = s.numCascades < 1u ? 1u : (s.numCascades > 4u ? 4u : s.numCascades);
        if (s.textureSize != 512u && s.textureSize != 1024u && s.textureSize != 2048u)
            wowShadows_.textureSize = 1024u;
    }
    // 12.1's ground-clutter CVars (RE_DETAIL_DOODAD_DRAW §8): a WMO's detail
    // doodads draw `density`/256 of what they generate, out to a distance from
    // `dist` yards and `fade` percent of the model's size. Registered 16, 70, 70.
    struct WowGroundEffect {
        u32 density = 16; ///< `groundEffectDensity`, 16-256
        f32 dist = 70.0f; ///< `groundEffectDist`, 40-500
        u32 fade = 70;    ///< `groundEffectFade`, percent

        bool operator==(const WowGroundEffect&) const = default;
    };
    const WowGroundEffect& GetWowGroundEffect() const {
        return wowGroundEffect_;
    }
    void SetWowGroundEffect(const WowGroundEffect& g) {
        wowGroundEffect_ = g;
        wowGroundEffect_.density = g.density < 16u ? 16u : (g.density > 256u ? 256u : g.density);
        wowGroundEffect_.dist = g.dist < 40.0f ? 40.0f : (g.dist > 500.0f ? 500.0f : g.dist);
    }
    // 12.1's `SSAO`, 0 (off) to 4 (Ultra): registered 0, the viewer starts at
    // Ultra (decision 1). `SSAOType` is not held: its CACAO is not built, and
    // 12.1 runs ASSAO wherever CACAO is refused.
    u32 WowSsao() const {
        return wowSsao_.load();
    }
    void SetWowSsao(u32 level) {
        wowSsao_.store(level > 4u ? 4u : level);
    }
    // 12.1's `waterDetail`, 0 to 3: registered 0. Liquids draw levels 0 and 1
    // so far, so it holds at most 1.
    u32 WowWaterDetail() const {
        return wowWaterDetail_.load();
    }
    void SetWowWaterDetail(u32 level) {
        wowWaterDetail_.store(level > 1u ? 1u : level);
    }

    // ---- Debug visualization ----

    // Route every odd-indexed geoset through UnlitShading instead of the
    // active WC3 model, so one frame contains draws from two shading models.
    //
    // Not a "render everything unlit" switch, and the difference matters. A
    // global one keeps exactly one model live per frame, which leaves
    // SurfacePass's open/close transition never taken twice and the
    // `key.model` sort term a no-op — the multi-model seam would ship
    // unexercised. Per-geoset is what actually proves it, and it is why this
    // is a debug toggle rather than a mode.
    //
    // Off by default: on, it changes what the frame draws, so every
    // byte-identical gate is recorded and checked with it off.
    bool DebugUnlitOddGeosets() const {
        return debugUnlitOddGeosets_.load();
    }
    void SetDebugUnlitOddGeosets(bool on) {
        debugUnlitOddGeosets_.store(on);
    }

    DebugView GetDebugView() const {
        return debugView_.load();
    }
    void SetDebugView(DebugView v) {
        debugView_.store(v);
    }
    // The integer the debug view used to be. 0-9 are the same values, so this
    // is a cast; anything that is not a DebugView turns the view off.
    i32 HdDebugMode() const {
        return static_cast<i32>(debugView_.load());
    }
    void SetHdDebugMode(i32 m) {
        const bool known = m >= 0 && m <= static_cast<i32>(DebugView::UvChecker2);
        debugView_.store(known ? static_cast<DebugView>(m) : DebugView::Off);
    }

    i32 LodOverride() const {
        return lodOverride_.load();
    }
    void SetLodOverride(i32 l) {
        lodOverride_.store(l);
    }

    // ---- Ambient occlusion (GTAO) ----
    // Gates the HD-mode GTAO pass between the G-buffer close and the
    // tonemap. Off skips both the main and apply draws — the AO buffer
    // is allocated either way (cheap, 1 byte per pixel) so the flip is
    // free of resize work. SD mode ignores this flag.
    bool AoEnabled() const {
        return aoEnabled_.load();
    }
    void SetAoEnabled(bool on) {
        aoEnabled_.store(on);
    }

    // GTAO quality preset — index into gtao::Quality (Low=0, Medium=1,
    // High=2). The pipeline forwards this into the service each frame
    // so the user can A/B presets without a restart.
    u32 AoQuality() const {
        return aoQuality_.load();
    }
    void SetAoQuality(u32 q) {
        aoQuality_.store(q);
    }

    // Which AO a Warcraft III HD frame draws; the other games have their own.
    // The switch above turns off either.
    AoMethod GetAoMethod() const {
        return aoMethod_.load();
    }
    void SetAoMethod(AoMethod method) {
        aoMethod_.store(method);
    }

    // ASSAO at any distance as strong as far away: the game weakens its own
    // towards the camera (`FadeOutFrom` 1300, `FadeOutTo` 0).
    bool AoFullUpClose() const {
        return aoFullUpClose_.load();
    }
    void SetAoFullUpClose(bool on) {
        aoFullUpClose_.store(on);
    }

    // Bent-normal IBL boost strength. 0 = pass disabled (no-op). Tiny
    // values (~0.05) recover some of the indirect-light energy lost when
    // GTAO darkens cavities; bigger values overdrive the model. Stored
    // as raw bits in an atomic<u32> because std::atomic<f32> isn't a
    // standard specialisation pre-C++20 across all our toolchains.
    f32 AoBentBoost() const {
        const u32 bits = aoBentBoost_.load();
        f32 v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    void SetAoBentBoost(f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        aoBentBoost_.store(bits);
    }

    // ---- M3 deferred local lights (Sc2Heroes profile) ----
    // Gates the DeferredLights pass. The pass also self-disables when the
    // frame collected no lights, so leaving this on costs nothing for a
    // model without any.
    bool DeferredLightsEnabled() const {
        return deferredLightsEnabled_.load();
    }
    void SetDeferredLightsEnabled(bool on) {
        deferredLightsEnabled_.store(on);
    }

    // Scripted debug point light, fed straight into the DeferredLights pass
    // beside the collected M3 lights. Exists for the render gate: corpus
    // models rarely ship lights (shipped M3 data is mostly empty), so the
    // scenario needs a light it fully controls. Position and range are in
    // renderer units (post-WorldScale).
    bool DebugPointLightEnabled() const {
        return dbgPointLightOn_.load();
    }
    Vector3f DebugPointLightPos() const {
        return {loadF32(dbgPointLightPosX_), loadF32(dbgPointLightPosY_),
                loadF32(dbgPointLightPosZ_)};
    }
    Vector3f DebugPointLightColor() const {
        return {loadF32(dbgPointLightColR_), loadF32(dbgPointLightColG_),
                loadF32(dbgPointLightColB_)};
    }
    f32 DebugPointLightRange() const {
        return loadF32(dbgPointLightRange_);
    }
    void SetDebugPointLight(bool on, const Vector3f& pos, const Vector3f& color, f32 range) {
        storeF32(dbgPointLightPosX_, pos.x);
        storeF32(dbgPointLightPosY_, pos.y);
        storeF32(dbgPointLightPosZ_, pos.z);
        storeF32(dbgPointLightColR_, color.x);
        storeF32(dbgPointLightColG_, color.y);
        storeF32(dbgPointLightColB_, color.z);
        storeF32(dbgPointLightRange_, range);
        dbgPointLightOn_.store(on);
    }

    // ---- Bloom (HD-only) ----
    // Master enable. Off ⇒ PostProcessService::RunBloom is a no-op.
    bool BloomEnabled() const {
        return bloomEnabled_.load();
    }
    void SetBloomEnabled(bool on) {
        bloomEnabled_.store(on);
    }
    // Threshold + intensity + saturation float bits stored in atomic<u32>
    // — same trick as AoBentBoost (std::atomic<f32> isn't portable).
    f32 BloomThreshold() const {
        const u32 bits = bloomThreshold_.load();
        f32 v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    void SetBloomThreshold(f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        bloomThreshold_.store(bits);
    }
    f32 BloomIntensity() const {
        const u32 bits = bloomIntensity_.load();
        f32 v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    void SetBloomIntensity(f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        bloomIntensity_.store(bits);
    }
    f32 BloomSaturation() const {
        const u32 bits = bloomSaturation_.load();
        f32 v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    void SetBloomSaturation(f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        bloomSaturation_.store(bits);
    }

    // Warcraft III's own switch. Unset, it is the shared one.
    bool Wc3BloomEnabled() const {
        const i32 own = wc3BloomEnabled_.load();
        return own < 0 ? BloomEnabled() : own != 0;
    }
    void SetWc3BloomEnabled(bool on) {
        wc3BloomEnabled_.store(on ? 1 : 0);
    }

    // Warcraft III's own three. Unset, below zero, is what the game's file says
    // (profiles/wc3/wc3_post_config.h).
    static constexpr f32 kWc3BloomFromGame = -1.0f;
    f32 Wc3BloomThreshold() const {
        return std::bit_cast<f32>(wc3BloomThreshold_.load());
    }
    void SetWc3BloomThreshold(f32 v) {
        wc3BloomThreshold_.store(std::bit_cast<u32>(v));
    }
    f32 Wc3BloomIntensity() const {
        return std::bit_cast<f32>(wc3BloomIntensity_.load());
    }
    void SetWc3BloomIntensity(f32 v) {
        wc3BloomIntensity_.store(std::bit_cast<u32>(v));
    }
    f32 Wc3BloomSaturation() const {
        return std::bit_cast<f32>(wc3BloomSaturation_.load());
    }
    void SetWc3BloomSaturation(f32 v) {
        wc3BloomSaturation_.store(std::bit_cast<u32>(v));
    }

    // ---- Tone curve (Warcraft III HD) ----
    // The game has the curve and ships it off, so its scene goes out as lit and
    // is cut at 1. On, tonemap.bls rolls the bright end off instead.
    bool Wc3ToneCurve() const {
        return wc3ToneCurve_.load();
    }
    void SetWc3ToneCurve(bool on) {
        wc3ToneCurve_.store(on);
    }

    // ---- Anti-aliasing (Warcraft III HD) ----
    // The game's CMAA over the finished scene. It ships off there too.
    bool Wc3Antialiasing() const {
        return wc3Antialiasing_.load();
    }
    void SetWc3Antialiasing(bool on) {
        wc3Antialiasing_.store(on);
    }

    // The scene's size in percent of the window's, 100 to 200. The game's final
    // copy averages it back down (`GBuffer::CopyToBackbuffer`).
    i32 Wc3Supersampling() const {
        return wc3Supersampling_.load();
    }
    void SetWc3Supersampling(i32 percent) {
        wc3Supersampling_.store(std::clamp(percent, 100, 200));
    }

    // ---- Refraction particles (WoW) ----
    // On by default, unlike every other post-process toggle here: a refraction
    // emitter draws nothing at all without the pass, so off is not a cheaper
    // look but a missing effect. 439 emitters across 366 shipped `.m2` carry it.
    bool RefractionEnabled() const {
        return refractionEnabled_.load();
    }
    void SetRefractionEnabled(bool on) {
        refractionEnabled_.store(on);
    }
    // Draw the distortion buffer instead of the distorted scene. The client has
    // the same switch (`showRefractionBuffer`); it is the only way to tell an
    // empty mask from a mask whose gradient happens to be flat.
    bool RefractionDebugMask() const {
        return refractionDebugMask_.load();
    }
    void SetRefractionDebugMask(bool on) {
        refractionDebugMask_.store(on);
    }

    // ---- Screen-space distortion (Diablo III) ----
    // On by default, and more load-bearing than refraction's switch: 26 of the
    // 45 shipped distortion shaders have NO scene pass, so off does not fall
    // back to an undistorted look — those surfaces disappear. The 19 that also
    // have a scene pass keep it and lose only the shimmer.
    bool D3DistortionEnabled() const {
        return d3DistortionEnabled_.load();
    }
    void SetD3DistortionEnabled(bool on) {
        d3DistortionEnabled_.store(on);
    }
    // Draw the distortion buffer instead of the bent scene. Ours, not the
    // engine's: a buffer of zero offsets and an empty buffer are the same
    // picture once the resolve has run. Raw, never amplified — see
    // DistortionParams::debugShowBuffer.
    bool D3DistortionDebugBuffer() const {
        return d3DistortionDebugBuffer_.load();
    }
    void SetD3DistortionDebugBuffer(bool on) {
        d3DistortionDebugBuffer_.store(on);
    }

    // ---- Texture filtering ----
    // Taps for the samplers whose content asks for anisotropic filtering
    // (a Diablo III stage's filter 4 or 6). 1 turns it off.
    u32 TextureAnisotropy() const {
        return textureAnisotropy_.load();
    }
    void SetTextureAnisotropy(u32 taps) {
        textureAnisotropy_.store(taps < 1 ? 1 : (taps > 16 ? 16 : taps));
    }

    // ---- Bloom (Diablo III) ----
    // The game's own alpha-masked bloom (render::post_process, D3 rule). On by
    // default: it is part of the retail frame, and every glow pass writes the
    // scene alpha for it. Separate from BloomEnabled, which is Reforged's.
    bool D3BloomEnabled() const {
        return d3BloomEnabled_.load();
    }
    void SetD3BloomEnabled(bool on) {
        d3BloomEnabled_.store(on);
    }

    // ---- Bloom and shadows (StarCraft II, Heroes of the Storm) ----
    // The games' own, at the light's threshold and penumbra. On by default:
    // both are part of every frame the games draw. Separate from BloomEnabled
    // and the shadow service's switch, which are Warcraft III's.
    bool Sc2BloomEnabled() const {
        return sc2BloomEnabled_.load();
    }
    void SetSc2BloomEnabled(bool on) {
        sc2BloomEnabled_.store(on);
    }
    bool Sc2Shadows() const {
        return sc2Shadows_.load();
    }
    void SetSc2Shadows(bool on) {
        sc2Shadows_.store(on);
    }
    /// The game's FXAA over the finished picture.
    bool Sc2Antialiasing() const {
        return sc2Antialiasing_.load();
    }
    void SetSc2Antialiasing(bool on) {
        sc2Antialiasing_.store(on);
    }
    /// The height fog of the map the chosen light belongs to.
    bool Sc2Fog() const {
        return sc2Fog_.load();
    }
    void SetSc2Fog(bool on) {
        sc2Fog_.store(on);
    }
    /// The map covered in creep: rocks, floors and drifts take it on where their
    /// material lets it grow.
    bool Sc2Creep() const {
        return sc2Creep_.load();
    }
    void SetSc2Creep(bool on) {
        sc2Creep_.store(on);
    }
    /// A level floor under the model that shows only what falls on it: the
    /// shadow, the local lights and the AO.
    bool Sc2Ground() const {
        return sc2Ground_.load();
    }
    void SetSc2Ground(bool on) {
        sc2Ground_.store(on);
    }

    // ---- Anti-aliasing (Diablo II Resurrected) ----
    // The game's Anti Aliasing setting, numbered as it is; its 1 (FXAA) is not
    // ported. SmaaT2x is the game's default.
    enum class D2rAntialiasing : u8 { Off = 0, Smaa = 2, SmaaT2x = 3 };
    D2rAntialiasing GetD2rAntialiasing() const {
        return d2rAntialiasing_.load();
    }
    void SetD2rAntialiasing(D2rAntialiasing mode) {
        d2rAntialiasing_.store(mode);
    }

    // ---- Anti-aliasing (Diablo IV) ----
    // The game's temporal anti-aliasing at its two qualities; it has no Off.
    // High is its default.
    enum class D4Antialiasing : u8 { Off = 0, Low = 1, High = 2 };
    D4Antialiasing GetD4Antialiasing() const {
        return d4Antialiasing_.load();
    }
    void SetD4Antialiasing(D4Antialiasing mode) {
        d4Antialiasing_.store(mode);
    }

    // ---- Route B (Diablo IV) ----
    // Off by default: the game's G-buffer, filled and lit by the game's own
    // programs on D3D12 (D4_ROUTE_B_PLAN.md), the reference. A model reads
    // them at load.
    bool D4RouteB() const {
        return d4RouteB_.load();
    }
    void SetD4RouteB(bool on) {
        d4RouteB_.store(on);
    }
    // Off by default: Overwatch's surfaces drawn by the game's own programs on
    // D3D12 wherever those run (OVERWATCH_MATERIAL_PLAN.md M6), as D4RouteB.
    bool OwRouteB() const {
        return owRouteB_.load();
    }
    void SetOwRouteB(bool on) {
        owRouteB_.store(on);
    }
    // On by default: the same G-buffer and frame through our exact programs
    // wherever the module holds a material's slots, route A drawing the rest
    // (D4_EXACT_SHADERS_PLAN.md P22). Off is route A alone, for an A/B run.
    bool D4Module() const {
        return d4Module_.load();
    }
    void SetD4Module(bool on) {
        d4Module_.store(on);
    }

    // ---- Retail programs (Diablo III) ----
    // On by default: a pass draws through its reconstructed retail programs
    // where the bundles carry them. Off draws every pass through
    // D3StandardShading's own shader, the A/B a render gate needs to tell an
    // input problem from a program one.
    bool D3RetailProgramsEnabled() const {
        return d3RetailPrograms_.load();
    }
    void SetD3RetailProgramsEnabled(bool on) {
        d3RetailPrograms_.store(on);
    }

    // ---- Multi-texture particles (WoW) ----
    // On by default, and for the same reason refraction is: 23 253 emitters
    // across 5 239 shipped `.m2` combine three textures, and off is not a
    // cheaper look but their first layer alone at half the brightness. Kept as
    // a switch because that fallback is the only A/B the render gate has —
    // nothing else can tell "the combiner ran" from "the combiner ran and
    // happened to look like one layer".
    bool MultiTexParticlesEnabled() const {
        return multiTexParticlesEnabled_.load();
    }
    void SetMultiTexParticlesEnabled(bool on) {
        multiTexParticlesEnabled_.store(on);
    }

    // ---- Depth of field (HD-only) ----
    // Master enable. Off (and a focal distance of 0) ⇒ DofService::Run is a
    // no-op. Mirrors WC3's per-camera GetDepthOfFieldEnabled gate.
    bool DofEnabled() const {
        return dofEnabled_.load();
    }
    void SetDofEnabled(bool on) {
        dofEnabled_.store(on);
    }
    // Float bits in atomic<u32>, same trick as the bloom knobs above.
    //   FocusDistance — linear view-Z (scene units) kept in focus; 0 disables.
    //   FocusScale    — circle-of-confusion ramp (WC3 CameraSetDepthOfFieldScale).
    //   MaxBlurSize   — max gather radius in px (WC3 default 10).
    //   RadiusScale   — spiral ring spacing / sample density (WC3 default 1).
    f32 DofFocusDistance() const {
        return loadF32(dofFocusDistance_);
    }
    void SetDofFocusDistance(f32 v) {
        storeF32(dofFocusDistance_, v);
    }
    f32 DofFocusScale() const {
        return loadF32(dofFocusScale_);
    }
    void SetDofFocusScale(f32 v) {
        storeF32(dofFocusScale_, v);
    }
    f32 DofMaxBlurSize() const {
        return loadF32(dofMaxBlurSize_);
    }
    void SetDofMaxBlurSize(f32 v) {
        storeF32(dofMaxBlurSize_, v);
    }
    f32 DofRadiusScale() const {
        return loadF32(dofRadiusScale_);
    }
    void SetDofRadiusScale(f32 v) {
        storeF32(dofRadiusScale_, v);
    }
    bool DofFarFieldOnly() const {
        return dofFarFieldOnly_.load();
    }
    void SetDofFarFieldOnly(bool on) {
        dofFarFieldOnly_.store(on);
    }
    // Whether a camera's own depth of field (a Warcraft III 3.0 model camera's,
    // `Camera::SetDepthOfField`) runs, whatever DofEnabled says — the game's
    // graphics option for the same thing.
    bool DofFromCamera() const {
        return dofFromCamera_.load();
    }
    void SetDofFromCamera(bool on) {
        dofFromCamera_.store(on);
    }

    // ---- Lighting / clear color ----
    LightingMode GetLightingMode() const {
        return static_cast<LightingMode>(lightingMode_.load());
    }
    void SetLightingMode(LightingMode m) {
        lightingMode_.store(static_cast<u8>(m));
    }
    // The tileset light StarCraft II / Heroes shades with under InGame, per
    // game: a CLight id, of Sc2LightRigs::Tilesets or a portrait's. Empty is the
    // game's default: the light a portrait names, else DefaultTileset.
    const std::string& Sc2TilesetLight(bool heroes) const {
        return sc2TilesetLight_[heroes ? 1 : 0];
    }
    void SetSc2TilesetLight(bool heroes, std::string id) {
        sc2TilesetLight_[heroes ? 1 : 0] = std::move(id);
    }
    /// The time the few of those lights that change over the day are taken at,
    /// in minutes. A game starts at six.
    u32 Sc2TimeOfDayMinutes() const {
        return sc2TimeOfDay_;
    }
    void SetSc2TimeOfDayMinutes(u32 minutes) {
        sc2TimeOfDay_ = minutes % 1440u;
    }

    // What lights a Diablo IV scene: a `Weather` by name (empty is
    // weather_default) and the time of day in minutes; and a Diablo III one
    // (empty is the viewer's own rig).
    const std::string& D4Weather() const {
        return d4Weather_;
    }
    void SetD4Weather(std::string name) {
        d4Weather_ = std::move(name);
    }
    u32 D4TimeOfDayMinutes() const {
        return d4TimeOfDay_;
    }
    void SetD4TimeOfDayMinutes(u32 minutes) {
        d4TimeOfDay_ = minutes % 1440u;
    }
    const std::string& D3Weather() const {
        return d3Weather_;
    }
    void SetD3Weather(std::string name) {
        d3Weather_ = std::move(name);
    }

    u32 BackgroundColorRaw() const {
        return backgroundColor_.load();
    }
    void SetBackgroundColor(u8 r, u8 g, u8 b) {
        backgroundColor_.store(u32(r) | (u32(g) << 8) | (u32(b) << 16));
    }

    // ---- Mesh overlay marks ----
    // What a selected element is drawn in, and the one under the pointer: the
    // host's to choose (a viewer's colour theme), packed as the background is.
    // kOverlayColorUnset leaves the overlay its own (core::MeshOverlayColors).
    static constexpr u32 kOverlayColorUnset = 0xFF000000u;
    u32 MeshSelectedColorRaw() const {
        return meshSelectedColor_.load();
    }
    u32 MeshHoveredColorRaw() const {
        return meshHoveredColor_.load();
    }
    void SetMeshMarkColors(u32 selectedRgb, u32 hoveredRgb) {
        meshSelectedColor_.store(selectedRgb);
        meshHoveredColor_.store(hoveredRgb);
    }

    // ---- Grid axes ----
    // The ground's two lines through the origin, along X and along Y: a host's
    // to choose, as the marks above are and packed the same way.
    // kOverlayColorUnset leaves the grid's own red and green.
    u32 GridAxisXColorRaw() const {
        return gridAxisXColor_.load();
    }
    u32 GridAxisYColorRaw() const {
        return gridAxisYColor_.load();
    }
    void SetGridAxisColors(u32 xRgb, u32 yRgb) {
        gridAxisXColor_.store(xRgb);
        gridAxisYColor_.store(yRgb);
    }

    // ---- IBL ----
    // Pipeline polls ConsumeIblModeDirty() each frame; if set, it reloads
    // probe textures based on GetIblMode().
    IblMode GetIblMode() const {
        return iblMode_;
    }
    void SetIblMode(IblMode m) {
        iblMode_ = m;
        MarkIblModeDirty();
    }
    // Ask for a reload of the current mode's probes without changing it. The
    // probes are Warcraft III environment maps, so the first apply waits for a
    // session to load that game's content — see RenderService::
    // EnsureWc3GameData, which is what calls this.
    void MarkIblModeDirty() {
        iblModeDirty_ = true;
    }
    bool ConsumeIblModeDirty() {
        return iblModeDirty_.exchange(false);
    }

    // ---- World fog (WC3 3.0.0 HD and SD banks) ----
    // A viewer choice: the game takes fog from the map, and a model viewer has
    // none, so it is off until the host sets it. `mode` is the shader's (see
    // bls::FogParams); distances are world units, the colour 8-bit sRGB.
    // Plain fields like the display flags: a torn read costs one frame.
    struct WorldFog {
        i32 mode = 0;
        u8 color[3] = {128, 128, 128};
        f32 start = 1000.0f;
        f32 end = 4000.0f;
        f32 density = 0.5f;
        f32 heightTop = 500.0f;
        f32 heightBottom = 0.0f;
        f32 radialInner = 1000.0f;
        f32 radialOuter = 3000.0f;
        f32 radialStrength = 0.5f;
        bool everywhere = false;
    };
    const WorldFog& GetWorldFog() const {
        return worldFog_;
    }
    void SetWorldFog(const WorldFog& fog) {
        worldFog_ = fog;
    }

    // ---- Tonemap ----
    f32 GetTonemapExposure() const {
        return tonemapExposure_;
    }
    void SetTonemapExposure(f32 e) {
        tonemapExposure_ = e;
    }

    // ---- Graphics debug ----
    // Mirrored as an init-time flag: read once at device creation in
    // RenderPipeline::InitDevice and passed into gfx::CreateDevice,
    // which routes it to the per-backend validation layer (Vulkan
    // VK_LAYER_KHRONOS_validation, d3d11 DEBUG flag, d3d12 debug layer
    // + InfoQueue break-on-error). Changing it mid-run has no effect
    // until the next process start — the host persists it to .ini so
    // the next launch picks the new value up.
    bool GraphicsDebug() const {
        return graphicsDebug_;
    }
    void SetGraphicsDebug(bool v) {
        graphicsDebug_ = v;
    }

    // ---- Default GFX backend ----
    // The host (editor) reads this when no `--backend` argument
    // was given on the command line. RenderSettings stores it so the
    // existing INI save/load + Settings-window infrastructure can be
    // reused; the renderer itself never inspects it (its backend is
    // already fixed by the time RenderPipeline::InitDevice runs).
    gfx::GfxApi DefaultBackend() const {
        return defaultBackend_;
    }
    void SetDefaultBackend(gfx::GfxApi b) {
        defaultBackend_ = b;
    }

    // ---- Preferred GFX device ----
    // Exact-match name of the physical adapter the host wants the
    // selected backend to open (compared verbatim against the names
    // returned by gfx::EnumerateDevices). Empty (the default) means
    // "let the backend pick — highest VRAM / discrete over integrated".
    // Plumbed in InitDevice via gfx::SetPreferredDevice before
    // gfx::CreateDevice. Takes effect on the next process launch.
    const std::string& PreferredDevice() const {
        return preferredDevice_;
    }
    void SetPreferredDevice(std::string name) {
        preferredDevice_ = std::move(name);
    }

private:
    // Bit-cast helpers for the float-in-atomic<u32> knobs (atomic<f32> isn't
    // portable). Used by the depth-of-field accessors above.
    static f32 loadF32(const std::atomic<u32>& a) {
        const u32 bits = a.load();
        f32 v;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    static void storeF32(std::atomic<u32>& a, f32 v) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        a.store(bits);
    }

    // Display flags — plain bools; readers tolerate single-byte tearing.
    bool showGrid_ = true;
    bool showParticles_ = true;
    bool showRibbons_ = true;
    bool showCollisions_ = false;
    bool showLights_ = false;
    bool showEvents_ = true;
    bool showPhysicsDynamic_ = false;
    bool showPhysicsKinematic_ = false;
    bool showPhysicsStatic_ = false;
    bool showPhysicsCloth_ = false;
    bool clothDeform_ = true;
    bool physicsSubstepping_ = true;
    bool poseSolvers_ = true;
    WorldFog worldFog_;
    WowShadows wowShadows_;
    WowGroundEffect wowGroundEffect_;
    WowZonePlace wowZonePlace_;
    WowPlayerState wowPlayerState_;
    std::atomic<u32> wowSsao_{4};
    std::atomic<u32> wowWaterDetail_{0};
    GroundQuery groundQuery_;
    u32 groundQueryGeneration_ = 0;

    // Render mode + dirty flag.
    RenderMode renderMode_ = RenderMode::SD;
    std::atomic<bool> renderModeDirty_{false};
    // -1 for "unset"; otherwise a Wc3ArtTier. An optional<> would do the same
    // job with no atomic to hold it @EM@ the settings object is read from the
    // render thread and written from the host's.
    std::atomic<i32> artTier_{-1};
    std::atomic<bool> followModelRenderMode_{true};
    std::atomic<bool> sceneHdrInSd_{false};
    std::atomic<bool> m2LazyAnimations_{false};
    std::atomic<bool> d3LazyAnimations_{false};
    std::atomic<u32> wowWindSettingsId_{12};
    std::atomic<u32> wowPhysicsLevel_{1};
    std::atomic<u32> wowLightId_{1};
    std::atomic<u32> wowTimeOfDay_{720};
    std::atomic<bool> m2ModelLights_{true};
    std::atomic<bool> wowZoneFog_{true};
    std::atomic<bool> wowDepthEffects_{true};

    // Debug + LOD.
    std::atomic<DebugView> debugView_{DebugView::Off};
    std::atomic<bool> debugUnlitOddGeosets_{false};
    std::atomic<i32> lodOverride_{0};

    // Ambient occlusion (HD-mode GTAO). On by default — the user can
    // disable from the settings menu if they don't want the pass.
    std::atomic<bool> aoEnabled_{true};

    // Quality preset (Low=0, Medium=1, High=2). High by default — the
    // extra slice/step taps comfortably fit the budget on every backend
    // we ship, and the lower presets exist mainly as a fallback.
    std::atomic<u32> aoQuality_{2};

    std::atomic<AoMethod> aoMethod_{AoMethod::Gtao};
    std::atomic<bool> aoFullUpClose_{false};

    // Bent-normal IBL boost (float bits in u32 — atomic<f32> isn't
    // portable). 0 disables the boost pass.
    std::atomic<u32> aoBentBoost_{0};

    // M3 deferred local lights + the gate's scripted debug point light.
    // Float knobs as raw bits, same as everything above.
    std::atomic<bool> deferredLightsEnabled_{true};
    std::atomic<bool> dbgPointLightOn_{false};
    std::atomic<u32> dbgPointLightPosX_{0};
    std::atomic<u32> dbgPointLightPosY_{0};
    std::atomic<u32> dbgPointLightPosZ_{0};
    std::atomic<u32> dbgPointLightColR_{0x3F800000u}; // 1.0f
    std::atomic<u32> dbgPointLightColG_{0x3F800000u}; // 1.0f
    std::atomic<u32> dbgPointLightColB_{0x3F800000u}; // 1.0f
    std::atomic<u32> dbgPointLightRange_{0x42C80000u}; // 100.0f

    // Bloom — defaults match the engine's RegisterBloom (BL_BLOOM_D=0
    // off, threshold=1.0, intensity=1.25, saturation=1.0). Floats stored
    // as raw bits in an atomic<u32>; helper bit-casts are below.
    std::atomic<bool> bloomEnabled_{false};
    std::atomic<u32> bloomThreshold_{0x3F800000u}; // 1.0f
    std::atomic<u32> bloomIntensity_{0x3FA00000u}; // 1.25f
    std::atomic<u32> bloomSaturation_{0x3F800000u}; // 1.0f
    std::atomic<i32> wc3BloomEnabled_{-1};
    std::atomic<u32> wc3BloomThreshold_{std::bit_cast<u32>(kWc3BloomFromGame)};
    std::atomic<u32> wc3BloomIntensity_{std::bit_cast<u32>(kWc3BloomFromGame)};
    std::atomic<u32> wc3BloomSaturation_{std::bit_cast<u32>(kWc3BloomFromGame)};
    std::atomic<bool> wc3ToneCurve_{false};
    std::atomic<bool> wc3Antialiasing_{false};
    std::atomic<i32> wc3Supersampling_{100};

    // Depth of field — off by default (the host supplies a focal distance).
    // Defaults mirror WC3: maxBlurSize=10, radiusScale=1, focusScale=1.
    std::atomic<bool> refractionEnabled_{true};
    std::atomic<bool> refractionDebugMask_{false};
    std::atomic<bool> d3DistortionEnabled_{true};
    std::atomic<bool> d3DistortionDebugBuffer_{false};
    std::atomic<bool> d3BloomEnabled_{true};
    std::atomic<bool> sc2BloomEnabled_{true};
    std::atomic<bool> sc2Shadows_{true};
    std::atomic<bool> sc2Ground_{false};
    std::atomic<bool> sc2Fog_{false};
    std::atomic<bool> sc2Creep_{false};
    std::atomic<bool> sc2Antialiasing_{false};
    std::atomic<D2rAntialiasing> d2rAntialiasing_{D2rAntialiasing::SmaaT2x};
    std::atomic<D4Antialiasing> d4Antialiasing_{D4Antialiasing::High};
    std::atomic<bool> d4RouteB_{false};
    std::atomic<bool> owRouteB_{false};
    std::atomic<bool> d4Module_{true};
    std::atomic<bool> d3RetailPrograms_{true};
    std::atomic<u32> textureAnisotropy_{16};
    std::atomic<bool> multiTexParticlesEnabled_{true};
    std::atomic<bool> dofEnabled_{false};
    std::atomic<u32> dofFocusDistance_{0};            // 0.0f — disables the pass
    std::atomic<u32> dofFocusScale_{0x3F800000u};     // 1.0f
    std::atomic<u32> dofMaxBlurSize_{0x41200000u};    // 10.0f
    std::atomic<u32> dofRadiusScale_{0x3F800000u};    // 1.0f
    std::atomic<bool> dofFarFieldOnly_{false};
    std::atomic<bool> dofFromCamera_{true};

    // Lighting + clear color.
    std::atomic<u8> lightingMode_{static_cast<u8>(LightingMode::InGame)};
    std::string sc2TilesetLight_[2];
    u32 sc2TimeOfDay_ = 360;
    std::string d4Weather_, d3Weather_;
    u32 d4TimeOfDay_ = 720;
    std::atomic<u32> backgroundColor_{0x00453A35u};
    std::atomic<u32> meshSelectedColor_{kOverlayColorUnset};
    std::atomic<u32> meshHoveredColor_{kOverlayColorUnset};
    std::atomic<u32> gridAxisXColor_{kOverlayColorUnset};
    std::atomic<u32> gridAxisYColor_{kOverlayColorUnset};

    // IBL. The world default has to be the day/night pair, not the portrait
    // probe: `CWorldFrameWar3` loads `[DayEnvironmentMap]`/`[NightEnvironmentMap]`
    // for the map's tileset, while `[PortraitEnvironmentMap]` belongs to
    // `CPortraitButton` alone. It also matters more than it looks — the HD DNC
    // rigs carry `ambientIntensity = 0`, so on the plain-HD shader this probe
    // is the entire ambient term, and the portrait probe is ~30% dimmer than
    // Lordaeron Summer's day map (mean luma 0.17 vs 0.25) and never varies
    // with time of day.
    IblMode iblMode_ = IblMode::DayNight;
    // Starts clean: the first apply is triggered by the Warcraft III content
    // gate, not by device init (see MarkIblModeDirty).
    std::atomic<bool> iblModeDirty_{false};

    // Tonemap exposure.
    f32 tonemapExposure_ = 1.0f;

    // Graphics-debug (validation layers). Off by default — turning it
    // on costs frame time and noise. Set before InitDevice runs.
    bool graphicsDebug_ = false;

    // Host-only: default backend when --backend is not on the command
    // line. D3D12 matches the long-standing test_main default on
    // Windows; macOS prefers Metal (D3D12 isn't available there);
    // every other platform falls back to Vulkan (which is the only
    // backend the gfx_factory builds elsewhere).
#if defined(_WIN32)
    gfx::GfxApi defaultBackend_ = gfx::GfxApi::D3D12;
#elif defined(__APPLE__)
    gfx::GfxApi defaultBackend_ = gfx::GfxApi::Metal;
#else
    gfx::GfxApi defaultBackend_ = gfx::GfxApi::Vulkan;
#endif

    // Host-only: preferred physical device name. Empty = default pick.
    std::string preferredDevice_;
};

} // namespace whiteout::flakes::renderer
