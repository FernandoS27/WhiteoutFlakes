#pragma once

// The UV workspace's panel (EDIT_MODE_UV_REDESIGN.md §6.2), top-down in order of
// use: what just happened, what is wrong, the three verbs, a whole-model start,
// then the steps as one row each -- Cut, Unwrap, Straighten, Arrange, Pack,
// Check -- with their options folded, and the UV sets last. Every button runs
// the same command its ribbon button, its key and its wheel sector do, through
// the overlay, so a notice reads the same wherever it came from.

#include "edit/uv_edits.h"

#include <functional>
#include <optional>
#include <string>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;
class MaterialPanel;
namespace shots {
struct UvShots;
}

class UvPanel {
public:
    UvPanel(UiContext& ctx, UvOverlay& overlay, MaterialPanel& materials);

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
    void BuildProblems(edit::EditSession& session);
    void BuildVerbs(edit::EditSession& session);
    void BuildQuickUnwrap(edit::EditSession& session);
    void BuildCards(edit::EditSession& session);
    void BuildSets(edit::EditSession& session);
    void BuildQuestions(edit::EditSession& session);
    /// One step's row: its number and name, then @p body's buttons, then its
    /// status at the right and a `>` that unfolds @p options.
    void Card(u32 step, const char* key, bool warn, const std::string& status, bool& open,
              const std::function<void()>& body, const std::function<void()>& options);

    /// What the rows' statuses read, made again only when the document, the
    /// selection or the set moved.
    struct Stats {
        u32 islands = 0;
        u32 touched = 0;
        u32 marks = 0;
        f32 stretchMean = 0.0f;
        f32 stretchWorst = 0.0f;
        f32 density = 0.0f;
        std::string image;
        u32 imageIndex = ~0u;
        u64 key = ~0ull;
    };
    const Stats& StatsOf(edit::EditSession& session);

    UiContext& ctx_;
    UvOverlay& overlay_;
    MaterialPanel& materials_;
    Stats stats_;
    std::string report_;
    bool open_[6] = {};
    f32 setDensity_ = 0.0f;
    // What the questions ask, answered in the panel's own window.
    std::optional<edit::UvPreset> askPreset_;
    bool askStartOver_ = false;
    bool askShipped_ = false;
    u32 askCount_ = 0;
    /// `edit-uv-layout`'s (harness/shots/shots_uv.cpp): every card unfolded,
    /// the panel scrolled to its end.
    bool scrollEnd_ = false;
};

} // namespace whiteout::flakes
