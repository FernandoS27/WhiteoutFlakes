#pragma once

// ============================================================================
// The view's navigation beyond the mouse's: Frame All and Reset View, what an
// orbit turns about, its mark while it turns, and the strip of buttons under
// the view cube in the edit workspaces (Preview keeps a clear view).
// ============================================================================

#include "app/orbit_camera_input.h"
#include "whiteout/flakes/types.h"

#include <optional>

namespace whiteout::flakes::renderer {
class Camera;
}

namespace whiteout::flakes {

class EffectStage;
class WorkspaceUi;
struct UiContext;

class ViewNavigation {
public:
    explicit ViewNavigation(UiContext& ctx);
    ~ViewNavigation();
    ViewNavigation(const ViewNavigation&) = delete;
    ViewNavigation& operator=(const ViewNavigation&) = delete;

    /// Frame All (Shift+Z): the whole model from where the view looks, or the
    /// Effects stage's effect.
    void FrameAll(EffectStage& stage);
    /// Reset View, and the cube's Home: the same from the angle a model opens
    /// at.
    void ResetView(EffectStage& stage);
    /// What an orbit turns about, asked as one starts: the selection's middle
    /// in an edit workspace (Orbit Around Selection, @p shown's
    /// SelectionBounds), else the model's.
    std::optional<OrbitPivot> Pivot(WorkspaceUi& shown);

    /// The strip's Frame Selection, pressed last frame: raised as Frame's key
    /// before this frame's keys are read, so it does what Z does wherever it
    /// is pressed.
    bool TakeFrameRequest();

    /// After the cube: the strip, under it when @p underCube, and the orbit's
    /// pivot marked in @p viewed, the camera on screen.
    void Build(bool underCube, EffectStage& stage, const renderer::Camera& viewed);

private:
    /// A square of the strip at the cursor, in the plate's colours: @p on
    /// holds the accent. True when clicked.
    bool Square(const char* id, i32 icon, bool on, bool enabled);
    /// A square that drives the view while it is held: the mouse's @p handle.
    void DragSquare(const char* id, i32 icon, OrbitCameraInput::Handle handle, const char* tip);
    void DrawPivot(const renderer::Camera& viewed);

    UiContext& ctx_;
    bool frameRequested_ = false;
};

} // namespace whiteout::flakes
