#pragma once

// ============================================================================
// The Merge Options window (EDIT_MODE_SCENE_MERGER_DESIGN.md §3, §9): what a
// donor brings into the model and how, before the merge. Opened by a model
// picked in the Scene Merger, it edits `WorkshopState::mergeOptions`' plan in
// four tabs — Objects, Animations, Visibility and Summary — beside a preview
// of the row selected, and Merge runs the plan as one undo step.
//
// A floating window, not a modal: the viewport stays usable, so the model's
// own animations can be scrubbed while their donors are chosen. Our nodes and
// clips are named in the plan and found again every frame.
// ============================================================================

#include "edit/list_picks.h"
#include "edit/merge_plan.h"
#include "edit/node_filter.h"
#include "imgui_clip_bars.h"
#include "ui/workspaces/workshop/scene_merge/merge_preview.h"
#include "whiteout/flakes/types.h"

#include <set>
#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;
struct WorkshopState;

namespace edit {
class EditSession;
}

class SceneMergeWindow {
public:
    enum class Tab : u8 { Objects, Animations, Visibility, Summary };

    explicit SceneMergeWindow(UiContext& ctx);

    void Build();
    /// The preview pane's cell, after `ImGui::Render()`; true when it changed
    /// the active scene.
    bool RenderOffscreen(f32 dt);
    void Shutdown();

    /// A shot's tab, and the row its preview shows; with @p mesh, the row is
    /// the donor's mesh of that index.
    void ShowForShot(Tab tab, i32 row, bool mesh = false);

    /// A row of the Objects tab: a donor node, or a donor mesh under the node
    /// it rides.
    struct ObjectRow {
        bool mesh = false;
        u32 index = 0;
        bool operator==(const ObjectRow&) const = default;
        auto operator<=>(const ObjectRow&) const = default;
    };

private:
    struct Picks {
        std::set<ObjectRow> rows;
        ObjectRow primary;
        void Set(const ObjectRow& row);
        void Toggle(const ObjectRow& row);
        void Add(const ObjectRow& row);
        void AddAll(const std::vector<ObjectRow>& run);
        void SetAll(const std::vector<ObjectRow>& run);
    };

    void BuildHeader(edit::EditSession& session, WorkshopState& ws);
    void BuildFooter(edit::EditSession& session, WorkshopState& ws);
    void BuildSummary(edit::EditSession& session, WorkshopState& ws);
    // merge_objects_tab.cpp
    void BuildObjects(edit::EditSession& session, WorkshopState& ws);
    void BuildObjectRow(edit::EditSession& session, WorkshopState& ws, const ObjectRow& row, u32 depth);
    void BuildObjectBulk(edit::EditSession& session, WorkshopState& ws);
    /// @p apply on @p row, or on every row picked with it that the list shows.
    template <class Apply>
    void ChangeRows(WorkshopState& ws, const ObjectRow& row, Apply&& apply);
    /// @p row added, brought into ours, or left; false where it cannot be.
    bool SetAction(const edit::EditSession& session, WorkshopState& ws, const ObjectRow& row,
                   ::whiteout::models::wem::MergeNodeAction action, bool asHelper);
    bool OurNodeCombo(const char* id, const edit::EditSession& session, std::string& name, bool rigged,
                      const char* none);
    // merge_animations_tab.cpp
    void BuildAnimations(edit::EditSession& session, WorkshopState& ws);
    /// The presets over the rows, *All new* and *Clear*.
    void BuildClipPresets(const ::whiteout::models::wem::Document& ours, u32 model, WorkshopState& ws);
    /// The donor's global loops under the rows: brought as loops of ours, or left.
    void BuildLoopRows(WorkshopState& ws);
    /// The rows picked, each again beside itself; and each away, but a donor
    /// animation's last.
    void DuplicateUses(const ::whiteout::models::wem::Document& ours, u32 model, WorkshopState& ws);
    void RemoveUses(WorkshopState& ws);
    /// Whether the filter over the rows lets @p name through.
    bool Listed(std::string_view name) const;
    void BuildClipStrip(edit::EditSession& session, WorkshopState& ws);
    // merge_visibility_tab.cpp
    void BuildVisibility(edit::EditSession& session, WorkshopState& ws);
    void BuildCellMenu(edit::EditSession& session, WorkshopState& ws);
    void BuildCellButtons(WorkshopState& ws);
    /// The objects a cell can follow, a menu row each.
    void BuildFollowRows(WorkshopState& ws);
    /// Every picked cell set to @p state; Policy takes a cell's setting back.
    void SetCells(WorkshopState& ws, edit::VisState state, edit::VisKey follow);
    /// Another donor picked while this one's options were changed: which stays?
    void BuildNextDonor(WorkshopState& ws);
    /// The row @p warning is about, on its tab: picked, listed and scrolled to.
    void GoTo(const edit::MergeWarning& warning);
    // The pane.
    void BuildPreview(edit::EditSession& session, WorkshopState& ws, ImVec2 size);

    /// The review and the grid for the plan as it stands, made again when it,
    /// the donor or the model moved.
    void Refresh(const edit::EditSession& session, const WorkshopState& ws);
    /// The plan changed: the review, the grid and the preview follow.
    void Touched(WorkshopState& ws);

    UiContext& ctx_;
    Tab tab_ = Tab::Objects;
    bool forceTab_ = false;
    bool wasOpen_ = false;

    // The cache Refresh keeps.
    u64 cachedSession_ = 0;
    u32 cachedGeneration_ = ~0u;
    u32 cachedRevision_ = 0;
    edit::MergeReview review_;
    edit::VisibilityGrid grid_;

    // Objects.
    edit::NodeFilter filter_;
    bool showMeshes_ = true;
    bool changedOnly_ = false;
    std::vector<edit::FilterRow> filtered_;
    std::vector<std::vector<u32>> meshesOf_; ///< Per donor node, the meshes riding it.
    std::vector<u32> looseMeshes_;           ///< Meshes riding no node.
    std::vector<ObjectRow> shownRows_;       ///< This frame's, top to bottom.
    std::vector<ObjectRow> runRows_;         ///< Last frame's, all of them: what a Shift run or a group edit takes.
    Picks picks_;
    ObjectRow anchor_;

    // Animations: the row the strip is about, and the rows picked with it.
    i32 use_ = -1;
    edit::ListPicks usePicks_;
    char useFind_[64] = {};
    tools::ClipBarsState strip_;

    // Visibility.
    struct Cell {
        u32 row = 0;
        u32 column = 0;
        auto operator<=>(const Cell&) const = default;
    };
    std::set<Cell> cells_;
    Cell cellAnchor_;
    i32 visRow_ = -1; ///< The object a warning led to, whose cells take no setting.
    char visFind_[64] = {};
    /// Ours are not added: the policy holds them unless asked.
    bool showOurs_ = false;
    bool showDonor_ = true;
    bool overridesOnly_ = false;

    /// A warning led to a row its tab has still to scroll to.
    bool reveal_ = false;

    // The preview pane: what it shows, and the cell that draws it.
    MergePreview preview_;
    bool previewResult_ = false;
    Tab lastPreviewTab_ = Tab::Summary;
    /// The donor with one emitter left, for its row.
    std::shared_ptr<const ::whiteout::models::wem::Document> solo_;
    u64 soloKey_ = 0;
    /// The merge on a copy, for the Result view: the plan and use it was made
    /// for, and the one wanted, made once that has stood still a moment.
    std::shared_ptr<const ::whiteout::models::wem::Document> result_;
    edit::MergeOutcome resultOutcome_;
    u64 resultKey_ = 0;
    u64 resultWanted_ = 0;
    f64 resultSince_ = 0.0;
};

} // namespace whiteout::flakes
