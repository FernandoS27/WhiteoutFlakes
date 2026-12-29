#pragma once

// ============================================================================
// The Advanced strip: what a StarCraft II or Heroes of the Storm model plays,
// docked under the view, a bar for each track set.
//
// StarCraft II does not play "a sequence". It plays a *bracket*, and one bracket
// expands into one player per sub-track container the sequence spans: the
// Marine's `Cover` is `Cover_full` plus `Cover_Shield`, and the shield shows for
// as long as something holds that second container down. Several brackets run
// at once and blend against a weight budget. The ribbon's animation is one
// bracket; the strip shows it, the ones added to it, and the ones the model
// starts by itself, with what each has running and what buries it. The `.m3a`
// files that bring more of them are attached here too.
// ============================================================================

#include "documents/playback_controller.h"
#include "features/sc2_animation_files.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

class AnimTrackStrip {
public:
    explicit AnimTrackStrip(UiContext& ctx);

    /// Draws nothing unless `ui::TrackStripUp`.
    void Build();

private:
    using LivePlay = PlaybackController::LivePlay;

    /// Where a row's fields stand, from the strip's left edge.
    struct Columns {
        f32 who = 0.0f, whoWidth = 0.0f;
        f32 sequence = 0.0f, sequenceWidth = 0.0f;
        f32 set = 0.0f, setWidth = 0.0f;
        f32 weight = 0.0f, weightWidth = 0.0f;
        f32 loop = 0.0f, loopWidth = 0.0f;
        f32 remove = 0.0f;
        f32 bars = 0.0f;
    };
    /// One animation the strip lists, playing or not.
    struct Entry {
        LivePlay::Owner owner = LivePlay::Owner::Main;
        usize index = 0;
        i32 sequence = 0;
        std::optional<i32> subtrack;
        bool off = false;
        ImU32 colour = 0;
    };
    /// What the stack has of it now.
    struct Running {
        const LivePlay* play = nullptr;
        std::vector<Sc2AnimationFiles::PlayedSet> sets;
    };
    enum class Shown : u8 { Yes, Covered, NoWeight, Ended, Off };
    struct Bar {
        const Entry* entry = nullptr;
        const char* label = "";
        const Sc2AnimationFiles::Subtrack* set = nullptr; ///< For its tooltip.
        i32 timeMs = 0;
        Shown shown = Shown::Yes;
    };

    void BuildResize(ImVec2 at, f32 width);
    void BuildControls(Sc2AnimationFiles& sc2, ImVec2 at, f32 width, f32 height);
    void BuildFiles(Sc2AnimationFiles& sc2);
    void BuildHeader(const Columns& columns, ImVec2 at, f32 width, f32 height);
    void BuildRows(Sc2AnimationFiles& sc2, const Columns& columns, ImVec2 size);
    /// An entry's fields. False when it took its track away, which the caller
    /// must honour before touching the track list again.
    bool BuildFields(const Entry& entry, const std::vector<Sc2AnimationFiles::Subtrack>& sets, const Columns& columns,
                     ImVec2 at);
    void BuildBar(const Bar& bar, ImVec2 lo, ImVec2 hi);
    Columns LayColumns(f32 width) const;

    /// Several at once, from either place: a model's animations are routinely
    /// split across files (`*_RequiredAnims`, `*OptionalAnims`, ...).
    void AttachFromFiles(Sc2AnimationFiles& sc2);
    void AttachFromStorage(Sc2AnimationFiles& sc2);

    UiContext& ctx_;
    /// The last file the attach refused, shown until the next attempt in the
    /// scene it was for: dropping it on the floor leaves the user staring at a
    /// list their file is not in.
    std::string attachError_;
    u32 errorScene_ = 0;

    f32 rowHeight_ = 0.0f;
    bool resizing_ = false;
    f32 resizeFromY_ = 0.0f;
    u32 resizeFromRows_ = 0;
};

} // namespace whiteout::flakes
