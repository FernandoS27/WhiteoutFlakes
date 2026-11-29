#pragma once

// ============================================================================
// Physics ▸ Simulate's strip (EDIT_MODE_PHYSICS_BAKE_DESIGN.md §5): under the
// 3D view, from the rail to the right panel. A names column, lanes that draw
// each rig's drops, each body's state, the force fields and the clip's winds
// and blasts across the clip, and the controls row. It starts at 0: the
// preheat the bake runs before it is not a stretch of the clip. Its rows are
// picked as the view picks, one selection for both.
//
// The lanes are tools/common/imgui_clip_bars'. The playhead, the recording
// and the pose are `EditService`'s; this turns the pointer into seeks and
// picks.
// ============================================================================

#include "edit/anim_key_write.h"
#include "edit/physics_simulate.h"
#include "imgui_clip_bars.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}
struct UiContext;

class PhysicsTimeline {
public:
    explicit PhysicsTimeline(UiContext& ctx);

    /// Pinned under the 3D view while the active document is in Physics ▸
    /// Simulate, and nothing otherwise.
    void Build();

    // ---- The keys (§5.5), for ViewerUI::HandleShortcuts ----
    void TogglePlay();
    void GoToStart();
    void GoToEnd();
    /// One frame in a frame scale, else one snap step.
    void Step(i32 direction);
    /// `<` and `>`: the previous or next switch of the selected rows, or of
    /// every row with none selected.
    void SeekAdjacentSwitch(i32 direction);
    /// K (§5.3): the picked bodies and rigs switched at the playhead.
    void SwitchSelection();
    /// Delete in Simulate: the picked spans and world forces.
    void DeleteSelected();

    /// The `edit-physics-simulate-menu` shot: the first body's menu held open
    /// at the playhead.
    void OpenMenuForShot() {
        shotMenu_ = true;
    }
    /// The `edit-physics-simulate-chooser` shot: *Choose animations…* open on
    /// the first body's row, and what is picked with it.
    void OpenChooserForShot();

private:
    void BuildControls(edit::EditSession& session, f32 height);
    void BuildNames(edit::EditSession& session, ImVec2 at, f32 width, f32 height);
    void BuildLanes(edit::EditSession& session, ImVec2 size);
    /// What the pointer did to the lanes: picks, drags and the menu (§5.3).
    void HandleLanes(edit::EditSession& session, const tools::ClipBarsResult& result, u32 durationMs);
    void Click(edit::EditSession& session, i32 bar);
    void BeginDrag(edit::EditSession& session, i32 bar);
    void UpdateDrag(edit::EditSession& session, const tools::ClipBarsResult& result, u32 durationMs);
    void EndDrag(edit::EditSession& session, bool keep);
    void BuildMenu(edit::EditSession& session, u32 durationMs);
    void BuildMenuItems(edit::EditSession& session, u32 durationMs);
    /// What a row's menu acts on (§5.3): the row, or every picked row of its
    /// kind when it is picked. Bodies that cannot be keyed are left out.
    struct Targets {
        std::vector<edit::SwitchRow> rows;
        std::vector<u32> fields;
    };
    Targets TargetsOf(const edit::EditSession& session, const edit::SimulateRow& row) const;
    /// *Choose animations…* (§5.3): which of the model's animations the
    /// targets are on in, in a window of its own.
    void OpenChooser(const edit::EditSession& session, Targets targets);
    void BuildChooser(edit::EditSession& session);
    /// A pick made elsewhere -- the view, the list -- scrolls its row into
    /// sight, or its folded ragdoll's.
    void RevealPrimary(const edit::EditSession& session, i32 visible);
    /// The strip's top edge, which drags its height (§5.1).
    void BuildResize(edit::EditSession& session, ImVec2 at, f32 width);
    /// @ref switches_ as the document stands: sampled again after an edit.
    void Refresh(const edit::EditSession& session);
    /// Every switch's time in the clip, of the selected rows or all of them.
    std::vector<i32> SwitchTimes(const edit::EditSession& session);

    UiContext& ctx_;
    tools::ClipBarsState bars_;
    std::vector<edit::SimulateRow> rows_;
    /// The first row shown: the rows scroll under the names column's wheel.
    i32 firstRow_ = 0;
    f32 rulerHeight_ = 0.0f;
    f32 rowHeight_ = 0.0f;
    /// This frame's bars' labels and strength lines, which the bars point at.
    std::vector<std::string> labels_;
    std::vector<std::vector<ImVec2>> strength_;
    /// What each bar of this frame is: a switch span, a field span or a world
    /// force the pointer edits, or a default it only picks through.
    struct BarInfo {
        enum class What : u8 { Derived, Switch, Field, World } what = What::Derived;
        i32 row = -1;  ///< Into @ref rows_.
        u32 index = 0; ///< Into the row's keyed spans; a world force.
        u32 startMs = 0;
    };
    std::vector<BarInfo> info_;

    /// A drag of a span in flight: the press's capture, what it drags, and the
    /// spans of its row as they were.
    struct SpanDrag {
        bool active = false;
        edit::KeyDrag key;
        BarInfo info;
        edit::SwitchRow row;
        std::vector<edit::KeyedSpan> spans;
        std::vector<edit::FieldSpan> fields;
        u32 startMs = 0; ///< Where it starts now, which the selection follows.
    };
    SpanDrag drag_;

    /// The row menu: opened on a row, at a time, over a bar or none; and the
    /// row itself, found again after an undo renumbers the rows.
    i32 menuRow_ = -1;
    edit::SimulateRow menuFor_;
    u32 menuMs_ = 0;
    /// The shot's: held open every frame, where its row is.
    bool shotMenu_ = false;
    /// The primary pick the rows were last scrolled for.
    std::optional<edit::PhysicsPick> revealed_;

    /// The chooser's targets, and the clips ticked or cleared since it opened;
    /// the rest show as they play.
    struct Chooser {
        bool open = false;
        u64 session = 0;
        u32 numbering = 0;
        u32 clips = 0; ///< `ClipNumbering`: the ticks are clip indices.
        Targets targets;
        std::string name; ///< The one target's; empty for several.
        std::vector<std::pair<u32, bool>> ticked;
    };
    Chooser chooser_;
    ImVec2 lanesAt_{};
    /// The style's own padding and spacing, from before the strip packed them.
    ImVec2 popupPadding_{};
    ImVec2 popupSpacing_{};

    edit::ClipSwitches switches_;
    u64 switchesSession_ = 0;
    u32 switchesGeneration_ = ~0u;
    u32 switchesClip_ = ~0u;
    /// The view is framed once per clip, and per document.
    u32 fittedClip_ = ~0u;
    u64 fittedSession_ = 0;
    /// The top edge's drag: the rows it started with, and where.
    bool resizing_ = false;
    f32 resizeFromY_ = 0.0f;
    u32 resizeFromRows_ = 0;
};

} // namespace whiteout::flakes
