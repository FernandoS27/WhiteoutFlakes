#pragma once

// ============================================================================
// The Soft Body tool's strip under the view (EDIT_MODE_SOFTBODY_DESIGN.md
// §4.4), up while the panel is on a body: which animation the view shows (or
// the model at rest), the transport, and a row an effect with a bar for each
// of its spans in that animation (tools/common/imgui_clip_bars.h). A bar is
// dragged to move it, by an end to resize it, by a top corner to set its ease;
// a right click places the effect for the whole clip or in every animation, or
// clears it. Each of those is one undo step.
// ============================================================================

#include "imgui_clip_bars.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/physics/soft_step.h>

#include <imgui.h>

#include <string>
#include <vector>

namespace whiteout::flakes {

struct UiContext;

namespace edit {
class EditSession;
}

class SoftStrip {
public:
    explicit SoftStrip(UiContext& ctx);

    void Build();

    /// The transport, which the timeline's keys run while the tool is up.
    void GoToStart();
    void GoToEnd();
    void TogglePlay();
    void Step(i32 direction);

private:
    void BuildControls(edit::EditSession& session);
    void BuildNames(edit::EditSession& session, ImVec2 at, f32 width);
    void BuildBars(edit::EditSession& session, ImVec2 size);
    /// The right-click menu. True when it committed: the document moved.
    bool BuildMenu(edit::EditSession& session);
    /// A mark for kick @p kick at the playhead, one undo step.
    void KickHere(edit::EditSession& session, u32 kick);
    /// One effect's spans in the strip's clip written, one undo step.
    void Write(edit::EditSession& session, u32 effect, const std::vector<::whiteout::models::wem::SoftSpan>& spans);

    UiContext& ctx_;
    tools::ClipBarsState bars_;
    f32 rulerHeight_ = 0.0f;
    f32 rowHeight_ = 0.0f;
    ImVec2 popupPadding_{0.0f, 0.0f};
    /// The bars drawn this frame: each one's effect and which of its spans.
    struct Drawn {
        u32 effect = 0;
        u32 span = 0;
        bool derived = false;
    };
    std::vector<Drawn> drawn_;
    std::vector<std::string> labels_;
    /// A drag in flight: the effect's spans as they will be written at its end.
    u32 dragEffect_ = 0;
    std::vector<::whiteout::models::wem::SoftSpan> dragSpans_;
    /// The effect the open menu acts on.
    u32 menuEffect_ = 0;
};

} // namespace whiteout::flakes
