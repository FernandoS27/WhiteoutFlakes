#pragma once

/// @file display.h
/// @brief Display flags, camera-preset descriptors, sequence metadata,
///        and frame-stats value types used by the renderer pipeline +
///        settings surface.

#include "enums.h"
#include "shadow_params.h"
#include "types.h"

#include <functional>
#include <string>

namespace whiteout::flakes {

/// @brief Opaque handle for a swap-chain or off-screen render target.
using RenderTargetId = u32;

/// @brief Toggles for what the renderer draws each frame.
///
/// Persisted by the host as a single block; defaults shown match the
/// out-of-the-box viewer experience.
/// @bind value_object
struct DisplayFlags {
    bool showGrid = true;                   ///< Reference grid on the ground plane.
    bool showParticles = true;              ///< MDX particle emitters.
    bool showRibbons = true;                ///< MDX ribbon emitters.
    bool showCollisions = false;            ///< Debug overlay for collision shapes.
    bool showLights = false;                ///< Debug overlay for light positions.
    bool showEvents = true;                 ///< MDX event objects (SPN / SPL / SND).
    RenderMode renderMode = RenderMode::SD; ///< Material path (SD vs HD).
};

/// @brief Per-frame statistics aggregated by the pipeline.
///
/// Names mirror the internal `RenderPipeline::GetFrameStats` out
/// parameters. Hosts surface these in title-bar / overlay HUDs.
/// @bind value_object
struct FrameStats {
    i32 geosets = 0;
    i32 textures = 0;
    i32 nodes = 0;
    /// Live legacy (PE2) particles. Does **not** include corn effects — that
    /// is a separate simulation, counted by @ref cornParticles.
    i32 particles = 0;
    i32 segments = 0;
    /// Live corn-effects particles across every registered emitter. Separate
    /// from @ref particles because the two are different simulations with
    /// different lifetimes, and a host watching one learns nothing about
    /// the other.
    i32 cornParticles = 0;
};

/// @brief What a Warcraft III 3.0 camera adds to its pose at one instant: its
///        visibility (KCVS) and depth of field (IDUF/ELAF/PTSF), read the way
///        the game's `AnimateCamera` reads them.
struct CameraPresetLens {
    /// False where the visibility keys 0. The game then stops updating the
    /// camera, so a host holds the last pose it applied.
    bool visible = true;
    /// Scene units in focus; 0 is no depth of field.
    f32 focusDistance = 0.0f;
    /// The depth-of-field pass's focus scale, focalLength² / fStop / 2, as the
    /// game hands a model camera's lens to it. 0 unless all three are keyed.
    f32 focusScale = 0.0f;
};

/// @brief A StarCraft II camera's depth of field (`CAM_`), its distances in
///        scene units from the eye.
struct CameraFocus {
    /// `CAM_`'s own numbers for the depth-of-field type.
    enum class Kind : u8 { Usual = 0, Soft = 1, Bokeh = 2, None = 3 };
    Kind kind = Kind::None;
    f32 distance = 0.0f; ///< In focus; the ranges run from here.
    f32 farStart = 0.0f; ///< Past it: where the blur sets in, and is full.
    f32 farEnd = 0.0f;
    f32 nearStart = 0.0f; ///< Before it; the far pair where the start is 0.
    f32 nearEnd = 0.0f;
    f32 amount = 0.0f; ///< How far out of focus the end of a range is.
};

/// @brief When a `CameraPreset` is sampled.
struct CameraPresetClock {
    i32 timeMs = 0;   ///< The focus actor's animation time.
    i32 seqStart = 0; ///< The active sequence's range.
    i32 seqEnd = 0;
    /// The clock a track on a global sequence loops on: time since the model
    /// spawned. Negative samples those tracks at `timeMs`.
    i32 globalTimeMs = -1;
};

/// @brief Scripted camera the host may select for a loaded model.
///
/// Mirrors the engine's MDX camera-chunk semantics: a static pose
/// (`position` / `target` / FoV / clip planes / roll) plus an optional
/// per-frame animator that overrides them based on the active sequence's
/// time cursor.
/// @bind value_object
struct CameraPreset {
    /// UTF-8 preset name as authored by the artist (used by host UI
    /// dropdowns); was `std::wstring` historically but normalised to UTF-8
    /// so the same string flows from the MDX adapter through the UI
    /// without per-platform wide-char roundtrips.
    std::string name;

    /// `true` if this preset should drive the camera every frame (i.e.
    /// the user can't free-orbit while it's active).
    bool isLive = false;

    Vector3f position{0.f, 0.f, 0.f}; ///< World-space camera position.
    Vector3f target{0.f, 0.f, 0.f};   ///< World-space look-at point.
    f32 fovDiagonal = 0.95f;          ///< Diagonal field of view (radians).
    /// Above 0, a vertical field of view (radians) that holds at every aspect,
    /// in place of `fovDiagonal`: a Warcraft III 3.0 `CAM_` camera's.
    f32 fovVertical = 0.0f;
    f32 zNear = 1.0f;     ///< Near clip plane.
    f32 zFar = 10000.0f;  ///< Far clip plane.
    /// Roll about the line of sight (radians), turning the up vector away from
    /// the right as Warcraft III 3.0's `CCineCamera` does.
    f32 staticRoll = 0.0f;

    /// @name Derived orbital pose
    /// @{ Convenience values populated by the MDX adapter for free-camera
    /// fallback (`pitch`/`yaw` in radians, `distance` from `target`).
    f32 pitch = 0.0f;
    f32 yaw = 0.0f;
    f32 distance = 100.0f;
    /// @}

    /// Optional animator: when set, the host calls it every frame and the
    /// animator mutates `pos` / `target` / `roll` in place.
    std::function<void(Vector3f& pos, Vector3f& target, f32& roll, const CameraPresetClock& clock)>
        animator;

    /// Optional, called like `animator`: fills the camera's visibility and
    /// depth of field. Unset for a camera that keys neither.
    std::function<void(CameraPresetLens& lens, const CameraPresetClock& clock)> lensAnimator;
};

/// @brief Description of one animation sequence (`SEQS` chunk entry).
///
/// Times are in milliseconds (matches MDX's internal unit). `moveSpeed`
/// is the artist-authored locomotion speed in world-units / second,
/// used by hosts to drive walk-cycle drift along the camera axis.
/// @bind value_object
struct SequenceInfo {
    std::string name;
    i32 startMs = 0;
    i32 endMs = 0;
    f32 moveSpeed = 0.0f;
    f32 rarity = 0.0f;
    bool nonLooping = false;
    /// @brief The source plays this one by itself, continuously, alongside
    ///        whatever the host asked for.
    ///
    /// StarCraft II's global loops — the `GLstand` / `GLbirth` sequences that
    /// keep a radar dish turning or a warning light blinking while the unit
    /// stands, walks and attacks. `M3AnimState::Init` walks the whole sequence
    /// table and starts every one of these before the actor has asked for
    /// anything (SC2 4.8 `sub_10288B3C0`), so it is a property of the *model*
    /// rather than a request. Never set by Warcraft III or World of Warcraft.
    bool alwaysPlays = false;
    /// @brief Every one of this sequence's sub-tracks abstains on the
    ///        properties it does not key, so playing it *layers over* what is
    ///        already running instead of burying it.
    ///
    /// `STC.runsConcurrent` aggregated over the containers the sequence spans,
    /// and the answer to "may the covered-play cull retire the stack under
    /// this?". Conservative on a mixed sequence: one opaque container is enough
    /// to bury, because in StarCraft II that container's player does exactly
    /// that to the players below it. Never set by Warcraft III or World of
    /// Warcraft, whose sequences always drive the whole skeleton.
    bool concurrent = false;
    /// @brief The priority of this sequence's highest opaque sub-track, and of
    ///        its highest sub-track of any kind.
    ///
    /// StarCraft II culls per sub-track: a settled opaque one buries only the
    /// sub-tracks at or below its priority, so a Walk whose legs outrank an
    /// Attack's body keeps its legs. Both 0 for Warcraft III and World of
    /// Warcraft, which have one layer per sequence.
    i32 coverPriority = 0;
    i32 topPriority = 0;
};

} // namespace whiteout::flakes
