#pragma once

// The editor's one left-drag select: a press that becomes a marquee, or a
// lasso, past `kMarqueeThreshold`, drawn in one colour pair, and read back on
// the release as a polygon (EDIT_MODE_MODELLING_DESIGN.md §4.4). The element
// levels and the UV workspace's two views all drag through it, so the gesture
// and its look are one thing.

#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <span>
#include <vector>

namespace whiteout::flakes::ui {

inline constexpr ImU32 kMarqueeLine = IM_COL32(255, 160, 40, 230);
inline constexpr ImU32 kMarqueeFill = IM_COL32(255, 160, 40, 36);

class DragSelect {
public:
    enum class Step : u8 {
        Idle, ///< No press in flight.
        Held, ///< The button is down.
        Click, ///< Let go under the threshold.
        Drag, ///< Let go past it: `Polygon()` is the shape.
    };

    void Press(ImVec2 at);
    /// One frame of the press: the shape drawn into @p dl once it is a drag,
    /// and on the release which of the two it was. @p lasso picks the shape.
    Step Track(ImVec2 mouse, bool down, bool lasso, ImDrawList* dl);
    void Cancel();

    bool Pressing() const {
        return pressing_;
    }
    bool Dragging() const {
        return dragging_;
    }
    ImVec2 PressAt() const {
        return pressAt_;
    }
    /// The released shape, in pixels.
    std::span<const ImVec2> Polygon() const {
        return polygon_;
    }

private:
    bool pressing_ = false;
    bool dragging_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    std::vector<ImVec2> lasso_;
    std::vector<ImVec2> polygon_;
};

/// @p pixels in NDC, y up, over the viewport at @p origin of @p size.
std::vector<Vector2f> PixelsToNdc(std::span<const ImVec2> pixels, ImVec2 origin, ImVec2 size);

} // namespace whiteout::flakes::ui
