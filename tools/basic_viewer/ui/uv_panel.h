#pragma once

// The UV workspace's panel (EDIT_MODE_UV_DESIGN.md §10.4): Sets, Selection,
// Seams, Unwrap, Layout and Occlusion, in the right panel's frame. Every
// button runs the same command its ribbon button and its key do, through the
// overlay, so a refusal reads the same wherever it came from.

#include "edit/uv_transfer.h"

#include <string>

namespace whiteout::flakes {

struct UiContext;
class UvOverlay;

class UvPanel {
public:
    UvPanel(UiContext& ctx, UvOverlay& overlay);

    void Build();

    /// Add, Delete, Transfer and Occlusion, the Sets group's four: the ribbon
    /// and the wheel call them here, where the plan and the report live.
    void AddSet();
    void DeleteSet();
    void Transfer();
    void Occlusion();

    /// `edit-uv-layout`: the panel scrolled to its end, where Layout is.
    void ScrollToEndForShot() {
        scrollEnd_ = true;
    }

private:
    void BuildSets(edit::EditSession& session);
    void BuildSelection(edit::EditSession& session);
    void BuildSeams(edit::EditSession& session);
    void BuildUnwrap(edit::EditSession& session);
    void BuildLayout(edit::EditSession& session);
    void BuildOcclusion(edit::EditSession& session);
    /// Transfer's plan, made again only when what it reads could have moved.
    const edit::UvTransferPlan& Plan(edit::EditSession& session);

    UiContext& ctx_;
    UvOverlay& overlay_;
    edit::UvTransferPlan plan_;
    u32 planGeneration_ = ~0u;
    u64 planSession_ = 0;
    u32 planFrom_ = ~0u;
    u32 planTo_ = ~0u;
    u32 planResolution_ = ~0u;
    std::string report_;
    i32 projectShape_ = 0;
    i32 projectAxis_ = 0;
    bool scrollEnd_ = false;
};

} // namespace whiteout::flakes
