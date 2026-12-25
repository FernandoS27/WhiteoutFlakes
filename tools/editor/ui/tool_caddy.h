#pragma once

// ============================================================================
// The caddy (EDIT_MODE_MODELLING_UX_DESIGN.md §3): a tool's own controls, at
// the tool, so a tool started from the wheel or a key never sends a hand to the
// panel for the thing it is holding.
//
// It is NOT a dialog. It takes no focus, dims nothing, and the viewport keeps
// answering the mouse under it: the gesture's own drag and the camera both work
// while it is up. Apply, Apply-and-repeat and Cancel are §5.2's Enter,
// Ctrl+Enter and Esc, which are bound already; the buttons are the same three
// so they can be found without knowing that.
//
// `BuildToolFields` is the rows themselves, and the caddy is not its only
// caller: the Mesh panel's Tool section draws the same list through the same
// call, so a field cannot appear in one and not the other (§2's rule 5).
// ============================================================================

#include "edit/tool_fields.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace whiteout::flakes {

/// What one frame of the rows changed.
struct ToolFieldEdit {
    edit::ToolParam param = edit::ToolParam::None;
    /// The widget was let go this frame. A re-planning field re-plans on the
    /// release, never per pixel: To Quads' rule (§5.4), and the reason a slider
    /// does not rebuild a mesh sixty times a second.
    bool released = false;
    /// The new amount, when @ref param is `Amount`.
    f32 amount = 0.0f;
    /// The field that changed re-plans the gesture rather than only moving it,
    /// so the host runs the tool again once @ref released (§5.4 step 3).
    bool replans = false;
    /// The pointer is on one of the rows, or holding one. What To Quads' and To
    /// Polygons' edge preview watches (UX §7.5): reaching for the angle is what
    /// asks "which edges?", and lighting them whenever the section happens to be
    /// open would light them all day.
    bool hovered = false;

    bool Changed() const {
        return param != edit::ToolParam::None;
    }
};

/// The amount's range, as the plans allow it (§5.4).
struct AmountRange {
    f32 value = 0.0f;
    f32 low = 0.0f;
    f32 high = 0.0f;
    /// An unbounded amount's drag, a pixel's worth; 0 takes the field's own.
    f32 speed = 0.0f;
};

/// Draw @p fields into the current window, reading and writing @p tools.
/// Returns what changed; the caller decides what a change re-plans, because
/// only the caller can run a tool.
ToolFieldEdit BuildToolFields(std::span<const edit::ToolField> fields, edit::ElementTools& tools,
                              const AmountRange& amount);

/// Where a box of @p size stands beside @p at, @p gap off it: to the right while
/// @p at is left of the middle, the other side where it does not fit there, and
/// always whole within @p viewMin..@p viewMax while they have the room.
ImVec2 PlaceBeside(ImVec2 at, f32 gap, ImVec2 size, ImVec2 viewMin, ImVec2 viewMax);

class ToolCaddy {
public:
    /// The 3D view the box opens over: not the ribbon, nor a panel beside it.
    void Within(ImVec2 viewMin, ImVec2 viewMax) {
        viewMin_ = viewMin;
        viewMax_ = viewMax;
    }
    /// Show @p tool's controls beside @p at (screen pixels), standing @p clear
    /// pixels off it so the box does not cover the handle it is the numbers
    /// for. Opening the tool that is already open leaves it where the user put
    /// it; a different tool is a different thing being held, so it comes back.
    void Open(edit::ToolId tool, ImVec2 at, f32 clear = 0.0f);
    /// The same box for a command that has parameters and no `ToolId`: the UV
    /// workspace's Relax, Pack and From shape (EDIT_MODE_UV_DESIGN.md §10.4).
    /// @p fields is copied, so the caller may build it on its stack; @p titleKey
    /// names the box, as a tool's own name does. Opening it again with the same
    /// key leaves the box where the user put it, which is the `ToolId` rule.
    void Open(std::span<const edit::ToolField> fields, const char* titleKey, ImVec2 at,
              f32 clear = 0.0f);
    void Close() {
        tool_ = edit::ToolId::None;
        fields_.clear();
        titleKey_ = nullptr;
    }
    bool IsOpen() const {
        return tool_ != edit::ToolId::None || !fields_.empty();
    }
    edit::ToolId Tool() const {
        return tool_;
    }

    struct Outcome {
        ToolFieldEdit edit;
        bool apply = false;
        bool repeat = false; ///< Apply, then start the same tool on what it made.
        bool cancel = false;
        /// The pointer is over the box, so it is not over the view: the overlay
        /// takes the mouse for the frame rather than letting a field's drag
        /// also start a marquee behind it.
        bool hovered = false;
    };

    /// One frame. @p refusal is §5.6's sentence, or empty; @p note is the
    /// counts line ("812 of 1204 triangles join"), or null. Nothing is drawn
    /// while it is closed, and nothing returned.
    ///
    /// @p rows, when given, draws the caller's own rows after the fields: Boolean's
    /// mesh lists, which are the gesture's and not a setting. @p noteLate dims a
    /// note whose numbers are outdated (ui/shown.h).
    Outcome Build(edit::MeshLevel level, edit::ElementTools& tools, const AmountRange& amount,
                  const std::string& refusal, const char* note, const std::function<void()>& rows = {},
                  bool noteLate = false);

private:
    edit::ToolId tool_ = edit::ToolId::None;
    /// The rows when the caller named them; empty when @ref tool_ names them
    /// and `FieldsOf` answers per frame.
    std::vector<edit::ToolField> fields_;
    /// The title when the caller named it; null when the tool names itself.
    const char* titleKey_ = nullptr;
    ImVec2 at_{0.0f, 0.0f};
    f32 clear_ = 0.0f;
    ImVec2 viewMin_{0.0f, 0.0f};
    ImVec2 viewMax_{0.0f, 0.0f};
    /// Frames still to place it in: one hidden, which measures its rows, and
    /// one at that size. After that the user's own drag owns it.
    i32 place_ = 0;
};

} // namespace whiteout::flakes
