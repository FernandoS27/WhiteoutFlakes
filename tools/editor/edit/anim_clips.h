#pragma once

// The Animations workspace (anim_edits.h): the clip verbs.

#include "edit/anim_entries.h"

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/anim/clip.h>
#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

// ---- Clips (§7) ---------------------------------------------------------------------

/// The longest an animation is made, in milliseconds: ten minutes, as the
/// commands take. A file that brings a longer one keeps it.
inline constexpr u32 kLongestClipMs = 600000;

struct NewClip {
    std::string name;
    f32 duration = 1.0f; ///< Seconds; written as a whole millisecond.
    bool globalLoop = false;
    bool looping = true;
};

/// A new clip for @p model, appended: one opaque container at priority 0 (the
/// shape every Warcraft III clip has), no window and no keys (§7.3). An
/// animation blends in as the model's do under Warcraft III, which has one
/// time for them all, and over the play default elsewhere.
ClipAddEdit AddClip(wem::Document& document, u32 model, const NewClip& spec);

/// A copy of @p clip named @p name, appended (§7.4): its sub-tracks, events and
/// native values except the window, taken off the timeline exactly as a detach
/// takes them. Refused for a global loop, whose channels would then run on a
/// second clock.
ClipAddEdit DuplicateClip(wem::Document& document, u32 model, u32 clip, const std::string& name);

/// @p clip removed (§7.6). The channels it keyed stay in the table.
ClipRemoveEdit RemoveClip(wem::Document& document, u32 model, u32 clip);

AnimEdit SetClipName(wem::Document& document, u32 model, u32 clip, const std::string& name);
AnimEdit SetClipLooping(wem::Document& document, u32 model, u32 clip, bool looping);
AnimEdit SetClipMoveSpeed(wem::Document& document, u32 model, u32 clip, f32 speed);
AnimEdit SetClipRarity(wem::Document& document, u32 model, u32 clip, f32 rarity);

/// Warcraft III's one blend time (the `.mdx` `BlendTime`), on every animation
/// of @p model: what `wem::ModelBlendIn` reads back. One entry, which only
/// the blends change (`AnimEdit::blendsOnly`).
AnimEdit SetModelBlend(wem::Document& document, u32 model, u32 ms);

/// StarCraft II's sequence fields beside move speed and looping
/// (EDIT_MODE_SC2_PROFILE_PLAN.md S6.4), as the `.m3` export writes them.
struct Sc2SequenceFields {
    /// SEQS 0x2: started with the model, held through a state change, timed
    /// off the world clock (`ClipFlags` AutoPlay, Persistent, WorldClocked).
    bool alwaysGlobal = false;
    bool globalInPreviewer = false; ///< SEQS 0x8.
    /// SEQS `blendTime` (`wem::ClipBlendIn`), which the preview blends a
    /// switch into the sequence over.
    u32 blendInMs = wem::kDefaultClipBlendMs;
    /// What the preview fades the sequence out over when it ends or another
    /// takes over (`wem::ClipBlendOut`). The game takes it from the actor, and
    /// the `.m3` has no field for it: only the document keeps it.
    u32 blendOutMs = wem::kDefaultClipBlendMs;
    /// SEQS `frequency`: how often the game picks this of the sequences that
    /// share a name. A clip that states none writes its rarity, else 100.
    u32 frequency = 100;
    u32 replayStart = 1;
    u32 replayEnd = 1;
};
Sc2SequenceFields Sc2FieldsOf(const wem::Clip& clip);
/// Writes the fields that differ from what @p clip holds; an entry that
/// changes the two blends alone is `blendsOnly`.
AnimEdit SetClipSc2Fields(wem::Document& document, u32 model, u32 clip, const Sc2SequenceFields& fields);

/// What a new duration does to the keys (§7.5).
enum class DurationMode : u8 {
    Extend,  ///< They keep their times.
    Stretch, ///< Every time scales with the length.
    Repeat,  ///< The clip plays again past its old end, as often as the new one holds.
};

/// A new duration for @p clip (§7.5), every sub-track and event of it along.
/// Stretch: every time scales by new length ÷ old, rounded to the millisecond,
/// and keys of one sub-track that land on one millisecond merge, the earlier
/// kept. Repeat, to a longer duration: the keys and events of `[0, old]` again
/// from each multiple of the old length, the last pass cut at the new end by
/// the exact split; a pass that ends on the value the next starts on shares
/// that key with it, and otherwise the next starts a millisecond on. Extend,
/// and Repeat to a shorter duration: keys keep their times; a shorter duration
/// first keys the new end with the curve's value there, by the exact split,
/// and then erases what lies past it. Detaches an animation first.
/// With @p trim off, and Extend, only the duration changes: keys past the new
/// end stay, and never play (MCP_NEXT_PLAN.md 7.8).
AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, DurationMode mode,
                         bool trim = true);
inline AnimEdit SetClipDuration(wem::Document& document, u32 model, u32 clip, f32 seconds, bool stretch,
                                bool trim = true) {
    return SetClipDuration(document, model, clip, seconds, stretch ? DurationMode::Stretch : DurationMode::Extend,
                           trim);
}

/// The keys of @p clip after its end, as validate counts them: a key past the
/// duration by more than a tenth of a millisecond.
u32 KeysPastEnd(const wem::Clip& clip);

/// @p clip and @p with exchange places (7.6): each slot keeps its name, and
/// takes the other's keys, events, length and settings. What names a clip by
/// index (an animation set's tag, a test pose) or by name (a bake's *Comes
/// from*) stays with the slot. Empty for one clip, a clip of another model, or
/// a global loop paired with an animation.
AnimEdit SwapClips(wem::Document& document, u32 model, u32 clip, u32 with);

/// @p order names each of @p model's clips once, first to last: its
/// animations fill again the places the animations hold among the document's
/// clips, in the order @p order gives them, and its global loops the loops'
/// places. Other models' clips keep theirs. Empty when @p order is not the
/// model's clips, or keeps their order.
ClipOrderEdit ReorderClips(wem::Document& document, u32 model, std::span<const u32> order);

/// @p list with @p moving taken out and put back as one run, in @p list's
/// order, where `list[at]` was (`at == list.size()`: at the end) — a drop
/// between two rows.
std::vector<u32> MovedOrder(std::span<const u32> list, std::span<const u32> moving, usize at);
/// @p list with each of @p moving one place up (@p step −1) or down (+1),
/// past the row beside it that is not moving; a run already at that end
/// stays.
std::vector<u32> NudgedOrder(std::span<const u32> list, std::span<const u32> moving, i32 step);

/// What `SetClipDuration` would erase or merge, asked before it does (§7.5).
struct DurationEffect {
    u32 erased = 0;
    u32 merged = 0;
};
DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                               DurationMode mode, bool trim = true);
inline DurationEffect PreviewDuration(const wem::Document& document, u32 model, u32 clip, f32 seconds,
                                      bool stretch, bool trim = true) {
    return PreviewDuration(document, model, clip, seconds, stretch ? DurationMode::Stretch : DurationMode::Extend,
                           trim);
}

/// @p clip played backwards: every key and event at `duration − t`, each
/// curve the same shape mirrored, and a held value holding over the mirror of
/// the span it held. The key selection follows the keys. Detaches an animation
/// first; a global loop is reversed in place.
AnimEdit ReverseClip(wem::Document& document, u32 model, u32 clip);

/// Whether another of @p model's clips is called @p name (§7.5): allowed, and
/// worth a warning.
bool ClipNameTaken(const wem::Document& document, u32 model, u32 clip, const std::string& name);

} // namespace whiteout::flakes::edit
