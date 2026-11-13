#pragma once

// ============================================================================
// The Scene Merger's viewport (edit/scene_edits.h): a merged group is picked by
// clicking any of its meshes, drawn marked, and moved, turned and scaled
// whole by the gizmo on its helper. A drag is previewed on the actor through
// the pose feed (`EditService::FeedSceneDrag`) and committed at the release as
// one entry; nothing in the document moves until then.
// ============================================================================

#include "camera_project.h"
#include "edit/scene_edits.h"
#include "whiteout/flakes/types.h"

#include <imgui.h>

#include <vector>

namespace whiteout::flakes {

struct UiContext;
class ViewerApp;

class SceneMergeOverlay {
public:
    explicit SceneMergeOverlay(UiContext& ctx);

    void Build();

    /// The left button is the tool's while the pointer is over the view and
    /// not taken by a panel or Alt, as in the Mesh workspace.
    bool WantsMouse() const {
        return wantsMouse_;
    }

    /// Z, and the panel's Frame: the camera to the selected group's rest bounds.
    static void FrameGroup(ViewerApp& app);

private:
    /// The marks on the actor: the selected group's meshes, and the hovered one's.
    void Publish(bool shown);

    UiContext& ctx_;
    tools::CameraProjection camera_;
    edit::SceneGroupCache groups_;
    /// The group under the pointer, an index into the state's `groups`.
    u32 hovered_ = ~0u;
    bool pressing_ = false;
    bool wantsMouse_ = false;
    ImVec2 pressAt_{0.0f, 0.0f};
    /// The actor last given marks, cleared there once the tool is left.
    u32 markedActor_ = 0;
};

} // namespace whiteout::flakes
