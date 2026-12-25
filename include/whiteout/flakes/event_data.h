#pragma once

/// @file event_data.h
/// @brief POD descriptors for MDX event objects (`SPN` / `SPL` / `UBR` /
///        `SND`) and the global lookup tables they live in.
///
/// SPN spawns a child model. SPL spawns a splat-style projected billboard.
/// UBR spawns an ubersplat (animated splat). SND triggers a sound effect.
/// Each entry type is read from a corresponding game-data SLK and
/// indexed by event id; renderer subsystems + the sound emitter look
/// them up via the `FindXxx` helpers after the host has called
/// `LoadEventDataFiles` once.

#include "types.h"

#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::io {
class IContentProvider;
}

namespace whiteout::flakes::renderer::assets {
class AssetClaim;
class AssetManager;
}
namespace whiteout::flakes::renderer::model {
struct EventObjectConfig;
}

namespace whiteout::flakes::io {

/// @brief SPN — spawn another model as a child of the firing actor.
struct SpnEntry {
    std::string modelPath; ///< MDX/MDL referenced by event id.
};

/// @brief SPL — short-lived projected billboard splat.
struct SplEntry {
    std::string file; ///< Texture (BLP / DDS / TGA).
    f32 scale = 1.0f;
    f32 startC[4] = {1, 1, 1, 1}; ///< RGBA tint at spawn.
    f32 midC[4] = {1, 1, 1, 1};   ///< RGBA tint mid-life.
    f32 endC[4] = {1, 1, 1, 1};   ///< RGBA tint at end of life.
    i32 columns = 1;              ///< Sprite-sheet columns.
    i32 rows = 1;                 ///< Sprite-sheet rows.
    f32 lifespan = 0.0f;          ///< Seconds until decay starts.
    f32 decay = 0.0f;             ///< Seconds spent fading out.
    i32 uvLifeStart = 0;          ///< First sprite frame during lifespan.
    i32 uvLifeEnd = 0;            ///< Last sprite frame during lifespan.
    i32 lifespanRepeat = 1;       ///< Sprite-sheet repeats over lifespan.
    i32 uvDecayStart = 0;         ///< First sprite frame during decay.
    i32 uvDecayEnd = 0;           ///< Last sprite frame during decay.
    i32 decayRepeat = 1;          ///< Sprite-sheet repeats over decay.
    i32 blendMode = 0;            ///< @ref FilterMode.
};

/// @brief UBR — ubersplat (multi-stage projected splat with birth/pause/decay).
struct UbrEntry {
    std::string file;
    f32 scale = 1.0f;
    f32 c[3][4] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}}; ///< RGBA at birth / pause / decay.
    f32 birthTime = 0.0f;
    f32 pauseTime = 0.0f;
    f32 decay = 0.0f;
    i32 blendMode = 0; ///< @ref FilterMode.
};

/// @brief SND — sound effect with random per-fire file selection +
///        distance attenuation.
struct SndEntry {
    std::vector<std::string> filePaths; ///< One is picked at random per fire.
    f32 volume = 1.0f;
    f32 minDistance = 0.0f;    ///< Inside this radius volume = 1.
    f32 maxDistance = 0.0f;    ///< Outside this radius volume = 0.
    f32 distanceCutoff = 0.0f; ///< Beyond this radius the sound isn't played at all.
};

/// @brief The tables an event object's code names a row of.
enum class EventTable : u8 {
    Sound,     ///< Every sound SLK's `AnimationEventCode` rows (`SND`).
    Splat,     ///< `SplatData.slk` (`SPL`, and `FPT` for a footprint).
    UberSplat, ///< `UberSplatData.slk` (`UBR`).
    Spawn,     ///< `SpawnData.slk` (`SPN`).
    Count
};

/// @brief One row of an event table, as a host lists it for picking.
struct EventRow {
    std::string code;       ///< As the table spells it.
    std::string label;      ///< The table's own name for the row; a spawned model's file name.
    std::string asset;      ///< What it shows or plays: a texture, a model, its first sound.
    bool footprint = false; ///< A `SplatData` row its comment calls a footprint.
};

/// @brief Every row of @p table in the active mode's tables, in the table's
///        own order. Whatever the mounted game data holds, so a later patch's
///        rows and a mod's are listed with no list of ours to keep up.
std::vector<EventRow> ListEventRows(EventTable table);

/// @brief A Warcraft III dialogue row (`UI\SoundInfo\Dialogue*Base.slk`): a
///        voice line and the face it plays (FACE_PLAYER_DESIGN.md §6.1).
struct DialogueRow {
    std::string label; ///< `DialogueLabel`.
    std::string voice; ///< `Filepath`, as `SND` sounds name a file.
    std::string set;   ///< `FacialAnimationSetFilepath`: `X.SD.animset`, whose last
                       ///< extension the game replaces.
    std::string group; ///< `FacialAnimationGroupLabel`.
    std::string line;  ///< `FacialAnimationLabel`.
};

/// @brief Every dialogue row that names a face, in the tables' order, from the
///        active mode's tables.
std::vector<DialogueRow> ListDialogueRows();

/// @brief Moves whenever the tables `ListEventRows` reads may have: a parse,
///        or a change of render mode. A host's cached list is stale once it does.
u64 EventDataRevision();

/// @brief One-shot load of the event-data SLKs (UnitData, SplatData, etc.).
///
/// The tables are cached per render mode — the SLKs and the texture paths in
/// them resolve through the HD/SD overlay, so each mode gets its own set and
/// `cp->HdMode()` selects which one every call (and every `FindXxx`) sees.
/// @param cp     Content provider used to read the SLKs.
/// @param force  When `true`, re-load even if a prior call succeeded. Applies
///               to the mode `cp` is serving; the other mode's tables stand.
void LoadEventDataFiles(IContentProvider* cp, bool force = false);

/// @name Event-id → entry lookups (`nullptr` if not found)
/// @{
const SpnEntry* FindSpn(std::string_view id);
const SplEntry* FindSpl(std::string_view id);
const UbrEntry* FindUbr(std::string_view id);
const SndEntry* FindSnd(std::string_view id);
/// @}

/// @brief Walk every cached SPL / UBR texture path and every SPN child-
///        model path, acquiring an AssetManager slot for each. The slots
///        are held by the event-data cache for the lifetime of the
///        renderer, so the host pump fetches them eagerly the moment
///        SLK parse completes — no placeholder frame when the splat /
///        ubersplat / SPN event first fires, and the texture survives
///        across animation switches. Idempotent: releases any prior
///        set first so a `force=true` re-parse can re-bind cleanly.
void PrefetchEventAssetSlots(renderer::assets::AssetManager& assets);

/// @brief Per-actor variant: claims on the entries actually
///        referenced by the given event-object configs (SPL/UBR for
///        splat+footprint textures, SPN for child-model spawns). Use
///        this from a spawn path to avoid the global PrefetchEventAssetSlots
///        round-trip cost — relevant on web, where every Acquire that
///        hasn't fired yet is a Hive fetch the user pays for. The actor
///        holds what comes back, so it goes with the actor.
std::vector<renderer::assets::AssetClaim> PrefetchEventAssetSlotsForEvents(
    renderer::assets::AssetManager& assets,
    const std::vector<renderer::model::EventObjectConfig>& events);

/// @brief Release every slot held by PrefetchEventAssetSlots. Called by
///        LoadEventDataFiles ahead of a force re-parse, and exposed to
///        hosts that want to drop event-data assets on teardown.
void ReleaseEventAssetSlots();

/// @brief Follow `cp` into its current render mode: hand the AssetManager
///        prefetch over from the outgoing mode to the incoming one, parsing
///        the incoming tables only if the session has never been in that mode.
///
/// A host flips the mode by calling `IContentProvider::SetHdMode` and then
/// this; it is a no-op when the tables are already on `cp`'s mode. The caller
/// is responsible for killing live splats first — each one holds a refcount on
/// a slot keyed by the old-mode texture, and the release below cannot take
/// that slot to zero while they are alive.
void SyncEventDataMode(IContentProvider* cp, renderer::assets::AssetManager& assets);

/// @name "Has the cache for this entry-kind been populated yet?"
///
/// Used by the event-emitter pool to decide whether a `Find* == nullptr`
/// is a *permanent* miss (cache fully loaded but no row for this id) or
/// a *transient* miss (cache still loading — web build SLKs arrive async
/// via the JS lazy drain). The pool latches `resolutionFailed = true` on
/// permanent misses to avoid log spam; transient misses let the event
/// re-attempt on subsequent fires.
/// @{
bool IsSpnCachePopulated();
bool IsSplCachePopulated();
bool IsUbrCachePopulated();
bool IsSndCachePopulated();
/// @}

} // namespace whiteout::flakes::io

namespace whiteout::flakes {
using ::whiteout::flakes::io::SndEntry;
using ::whiteout::flakes::io::SplEntry;
using ::whiteout::flakes::io::SpnEntry;
using ::whiteout::flakes::io::UbrEntry;
} // namespace whiteout::flakes
