#pragma once

// ============================================================================
// The Workshop's Scene Merger (edit/scene_edits.h), drawn in the Workshop
// panel: another model of any format picked, the Merge Options window
// (ui/workspaces/workshop/scene_merge/scene_merge_window.h) opened on it — or with Shift merged at once on its
// defaults — under a group of its own; the groups merged, and the selected
// one's place, typed or reached by the viewport's gizmo (`SceneMergeOverlay`).
// Each merge and each placement is one undo step.
// ============================================================================

#include "edit/list_picks.h"
#include "edit/scene_edits.h"
#include "ui/row_names.h"
#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct ToolFoot;
struct UiContext;
class ViewerApp;

namespace edit {
class EditSession;
}

class SceneMergeEditor {
public:
    explicit SceneMergeEditor(UiContext& ctx);

    void Build(edit::EditSession& session, ToolFoot& foot);

    /// Delete, while the list of groups was the last thing clicked: the picked
    /// ones forgotten, their nodes and meshes kept. False when it is not the
    /// list's.
    bool Erase();
    void BeginRename(edit::EditSession& session);

    /// The file dialog, then the merge: the panel's button and the ribbon's.
    static void PickModel(ViewerApp& app, bool quick = false);
    /// The Storage Explorer, armed so the next model double-clicked in it is
    /// merged rather than opened.
    static void PickModelFromStorage(ViewerApp& app, bool quick = false);

private:
    void BuildModel(edit::EditSession& session);
    void BuildGroups(edit::EditSession& session);
    void BuildPlace(edit::EditSession& session, const edit::SceneGroup& group);

    UiContext& ctx_;
    edit::SceneGroupCache groups_;
    /// The groups picked beside the one being placed, by their place in the
    /// Workshop's list.
    edit::ListPicks picks_;
    ui::RowNames names_;
    /// The typed turn, in degrees, and the typed scale, kept between presses.
    f32 turn_[3] = {0.0f, 0.0f, 90.0f};
    f32 scaleBy_ = 2.0f;
    /// The position field's value while it is being typed in; the group's
    /// pivot otherwise.
    f32 position_[3] = {0.0f, 0.0f, 0.0f};
    bool positionActive_ = false;
};

} // namespace whiteout::flakes
