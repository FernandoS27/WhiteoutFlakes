#pragma once

// ============================================================================
// Anim Layers' strip under the view (edit/anim_layers.h), up while that tool
// is: the StarCraft II Cutscene Editor's layer time line. On the left each
// row's name — the output, the main animation, and each layer with its switch
// — and on the right one bar a row (tools/common/imgui_clip_bars.h): dragged
// to move it, by an end to repeat or trim it, by an end with Shift to rescale
// it, by a top corner to blend it in or out, and right-clicked for Reverse,
// Mirror, Repeat and the rest. The output's bar sets how long the new
// animation is. The transport and the view's frame above them.
// ============================================================================

#include "edit/anim_layers.h"
#include "imgui_clip_bars.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

/// A layer's colour, the same in the strip, the panel's list and the weight
/// graph: by its place in the stack.
ImU32 LayerColour(usize index);

/// The menu of layer @p at's row, which the panel's list and the strip share,
/// on the last item. True when it changed the list: the rows after it are not
/// the ones that were counted.
bool LayerRowMenu(edit::AnimLayering& layering, i32& selected, usize at);

class LayerStrip {
public:
    explicit LayerStrip(UiContext& ctx);

    void Build();

    /// The transport, which the timeline's keys run while the tool is up.
    void GoToStart();
    void GoToEnd();
    void TogglePlay();
    void Step(i32 direction);

    /// Holds row @p row's menu open, for the shot harness.
    void OpenMenuForShot(i32 row) {
        shotMenu_ = row;
    }

private:
    void BuildControls(u32 length);
    void BuildNames(edit::EditSession& session, ImVec2 at, f32 width);
    void BuildBars(edit::EditSession& session, ImVec2 size);
    void BuildMenus(edit::EditSession& session);
    void Apply(edit::EditSession& session, const tools::ClipBarsResult& result);
    /// Row 1 is the main, and row `2 + i` layer i; the output's row 0 has none.
    edit::AnimLayer* RowLayer(i32 row);

    UiContext& ctx_;
    tools::ClipBarsState bars_;
    f32 rulerHeight_ = 0.0f;
    f32 rowHeight_ = 0.0f;
    ImVec2 popupPadding_{0.0f, 0.0f};
    // Made each frame for the bars, which only borrow them.
    std::vector<std::vector<ImVec2>> strength_;
    std::vector<std::string> labels_;
    /// A drag in flight: the bar and the output's length at its press.
    edit::LayerBar before_;
    u32 beforeLength_ = 0;
    /// The row the open menu acts on, and where an empty stretch was clicked.
    i32 menuRow_ = -1;
    f32 menuMs_ = 0.0f;
    i32 shotMenu_ = -1;
    ImVec2 shotMenuAt_{0.0f, 0.0f};
};

} // namespace whiteout::flakes
