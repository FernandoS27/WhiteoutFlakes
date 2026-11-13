#pragma once

// ============================================================================
// The Workshop's Track Sets: named groups of a model's channels that clips
// play on layers of their own — StarCraft II's split-body animation, as its
// Art Tools author it (a set, its tracks, and per animation a priority).
//
// The sets and each clip's use of them are WEM data (`Model::trackSets`,
// `Clip::trackSets`); the `.m3` export splits container 0 by them
// (`wem::LayeredContainers`), so every other workspace keeps editing one
// container. The undo step keeps all of it whole either side: it is short.
// Device-free.
// ============================================================================

#include "edit/anim_channels.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// A model's track sets and every clip's use of them, at one moment.
struct TrackSetState {
    std::vector<wem::TrackSet> sets;
    /// Per document clip: its `trackSets`, and container 0's priority (the
    /// default set's). Another model's clip holds empty and 0.
    std::vector<std::vector<wem::ClipTrackSet>> uses;
    std::vector<i32> defaults;
};

/// The journal's entry. `appended` are the channels an include declared (a
/// track nothing keyed yet): dropped on undo, re-added with their ids on redo.
struct TrackSetEdit {
    TrackSetState before;
    TrackSetState after;
    std::vector<wem::AnimChannel> appended;
    /// Set by `FinishTrackSets`, which compares; nothing else can.
    bool changed = false;

    bool empty() const {
        return !changed;
    }
};

TrackSetState CaptureTrackSets(const wem::Document& document, u32 model);

/// The edit from @p before to what the document holds now.
TrackSetEdit FinishTrackSets(const wem::Document& document, u32 model, TrackSetState before,
                             std::vector<wem::AnimChannel> appended = {});

// Inline, so every target that links the journal need not link the edits.
inline void WriteTrackSets(wem::Document& document, const TrackSetState& state, u32 model) {
    if (model >= document.models.size())
        return;
    document.models[model].trackSets = state.sets;
    for (usize c = 0; c < document.clips.size() && c < state.uses.size(); ++c) {
        wem::Clip& clip = document.clips[c];
        if (clip.model != model)
            continue;
        clip.trackSets = state.uses[c];
        if (!clip.containers.empty() && c < state.defaults.size())
            clip.containers.front().priority = state.defaults[c];
    }
}
inline void Undo(wem::Document& document, const TrackSetEdit& edit, u32 model) {
    WriteTrackSets(document, edit.before, model);
    if (model >= document.models.size())
        return;
    std::vector<wem::AnimChannel>& channels = document.models[model].animChannels.channels;
    for (const wem::AnimChannel& made : edit.appended)
        std::erase_if(channels, [&](const wem::AnimChannel& c) { return c.id == made.id; });
}
inline void Redo(wem::Document& document, const TrackSetEdit& edit, u32 model) {
    if (model >= document.models.size())
        return;
    for (const wem::AnimChannel& made : edit.appended)
        if (!document.models[model].animChannels.find(made.id))
            document.models[model].animChannels.add(made);
    WriteTrackSets(document, edit.after, model);
}

// ---- The changes -------------------------------------------------------------------

/// Appends a set named @p name (made unique), returning its index.
u32 AddTrackSet(wem::Document& document, u32 model, std::string_view name);
void RenameTrackSet(wem::Document& document, u32 model, u32 set, std::string_view name);
/// Removes @p set and every clip's use of it, renumbering the uses past it.
void RemoveTrackSet(wem::Document& document, u32 model, u32 set);

/// Puts @p rows in @p set (or takes them out). An included row no channel
/// animates yet is declared, and returned so the edit can take it back.
std::vector<wem::AnimChannel> SetTrackSetRows(wem::Document& document, u32 model, u32 set,
                                              std::span<const TrackRow> rows, bool include);

/// Whether @p clip plays @p set, and at what priority. `SetClipTrackSet` adds or
/// drops the use; the priority only matters when it is added.
const wem::ClipTrackSet* ClipTrackSetUse(const wem::Document& document, u32 clip, u32 set);
void SetClipTrackSet(wem::Document& document, u32 model, u32 clip, u32 set, bool used, i32 priority);
void SetClipTrackSetPriority(wem::Document& document, u32 clip, u32 set, i32 priority);
/// A use transparent (@p concurrent: a channel it does not key falls through)
/// or opaque, as the file's `runsConcurrent` says.
void SetClipTrackSetConcurrent(wem::Document& document, u32 clip, u32 set, bool concurrent);

/// The lowest priority a use of @p set in @p clip may take: above everything it
/// splits from under a Warcraft III main profile (`wem::TrackSetFloor`), and
/// anything at all under a game that layers. Both setters clamp to it, and
/// the default is kept below the sets its clip plays.
i32 LowestTrackSetPriority(const wem::Document& document, u32 clip, u32 set);

/// Container 0's priority: what the default set plays at.
i32 ClipDefaultPriority(const wem::Document& document, u32 clip);
void SetClipDefaultPriority(wem::Document& document, u32 clip, i32 priority);

/// One rule of a game's `animpriorities.txt`: an expression a name is matched
/// against without case (`^`, `.`, `*` and literals, all the file uses), and
/// the priority the first match gives.
struct NamePriorityRule {
    std::string pattern;
    i32 priority = 0;
};

/// The rules of an `animpriorities.txt`, one `"<expression>" <priority>` a line.
std::vector<NamePriorityRule> ParseAnimPriorities(std::string_view text);

/// Where @p profile's game keeps its `animpriorities.txt`; empty outside
/// StarCraft II and Heroes.
std::string AnimPrioritiesPath(wem::ProfileId profile);

/// The priority the first of @p rules @p clipName matches gives it: the game's
/// own when read (EDIT_MODE_SC2_PROFILE_PLAN.md S6.2), else the StarCraft II
/// Art Tools' appendix, which the game's file matches: Walk 5, Attack 9, GL
/// loops 12, ...
i32 Sc2NamePriority(std::string_view clipName, std::span<const NamePriorityRule> rules = {});

/// Every clip of @p model's default set at its `Sc2NamePriority`. Returns how
/// many changed.
u32 ApplySc2NamePriorities(wem::Document& document, u32 model, std::span<const NamePriorityRule> rules = {});

/// How many of @p model's clips play @p set.
u32 TrackSetUses(const wem::Document& document, u32 model, u32 set);

} // namespace whiteout::flakes::edit
