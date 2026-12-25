#pragma once

// The UV workspace's panel (EDIT_MODE_UV_REDESIGN.md §6.2), top-down in order of
// use: what just happened, what is wrong, a whole-model start, then a section a
// step -- Cut, Unwrap, Straighten, Pack -- each verb beside the amounts it goes
// by, and the UV sets last. What has no amount -- Orient, Flip, Align -- is the
// ribbon's alone. Every button runs the same command its ribbon button, its key
// and its wheel sector do, through the overlay, so a notice reads the same
// wherever it came from.

#include "edit/uv_edits.h"
#include "icon.h"

#include <optional>
#include <string>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;
namespace shots {
struct UvShots;
}

class UvPanel {
public:
    UvPanel(UiContext& ctx, UvOverlay& overlay);

    void Build();

    /// Add, Delete and Occlusion, the sets' three: the ribbon and the wheel
    /// call them here, where the report lives.
    void AddSet();
    void DeleteSet();
    void Occlusion();
    /// Quick unwrap (§8), asking first when nothing is selected and it would
    /// replace what the file placed.
    void AskPreset(edit::UvPreset preset);
    /// Start over: the set cleared, asked first.
    void AskStartOver();
    /// A check row's islands, selected (Select, the wheel's Problems ring).
    void SelectProblem(edit::UvCheckRow row);
    /// A check row's Fix; an overlap the file made itself is asked about first.
    void Fix(edit::UvCheckRow row);

private:
    friend struct shots::UvShots;

    void BuildHeader(edit::EditSession& session);
    void BuildCheck(edit::EditSession& session);
    void BuildQuickUnwrap();
    void BuildCut(edit::EditSession& session);
    void BuildUnwrap(edit::EditSession& session);
    void BuildStraighten(edit::EditSession& session);
    void BuildPack(edit::EditSession& session);
    void BuildSets(edit::EditSession& session);
    void BuildQuestions(edit::EditSession& session);
    /// A step's section, @p status after its name when it has one to give.
    bool Step(const char* key, ui::Icon icon, const std::string& status = {}, bool open = true);

    /// What the rows' statuses read, made again only when the document, the
    /// selection or the set moved, or the islands' measures landed.
    struct Stats {
        u32 islands = 0;
        u32 touched = 0;
        u32 marks = 0;
        edit::UvSummary of;
        std::string image;
        u32 imageIndex = ~0u;
        u64 key = ~0ull;
        /// The generation `of` was measured at, and that it has been another one
        /// for a while: its numbers are drawn dim.
        std::optional<u32> measured;
        bool late = false;
    };
    void Measure(edit::EditSession& session);

    UiContext& ctx_;
    UvOverlay& overlay_;
    Stats stats_;
    std::string report_;
    f32 setDensity_ = 0.0f;
    // What the questions ask, answered in the panel's own window.
    std::optional<edit::UvPreset> askPreset_;
    bool askStartOver_ = false;
    bool askShipped_ = false;
    u32 askCount_ = 0;
    /// `edit-uv-layout`'s (harness/shots/shots_uv.cpp): every section open, the
    /// panel scrolled to its end.
    bool scrollEnd_ = false;
};

} // namespace whiteout::flakes
