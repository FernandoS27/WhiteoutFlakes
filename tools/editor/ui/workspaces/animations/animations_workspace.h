#pragma once

// The Animations workspace to the shell (EDIT_MODE_ANIMATIONS_DESIGN.md): its
// panel and the timeline under the view, Auto Animate Camera, the TVAnim
// Editor, and its keys, with the gizmo's and the view's it shares with Nodes.

#include "ui/workspaces/animations/animation_panel.h"
#include "ui/workspaces/animations/animation_timeline.h"
#include "ui/workspaces/animations/auto_camera.h"
#include "ui/workspaces/animations/tvanim_window.h"
#include "ui/workspaces/workspace_ui.h"

namespace whiteout::flakes {

class AnimationManager;
class CreateKeyDialog;
class CurveEditor;
class ExportWindow;
class KeyProperties;
class NodeListWindow;
class NodeOverlay;
class NodeWheel;
namespace shots {
struct AnimationsShots;
}

class AnimationsWorkspace final : public WorkspaceUi {
public:
    /// Its panel, timeline and TVAnim Editor work with the animation manager,
    /// Key Properties and the Curve Editor; its keys frame the node overlay's
    /// selection and open Select from List; its scenarios open Copy Key and the
    /// node wheel (services all). Auto Camera stands down while the Export
    /// window (the shell's) plays. The node wheel's Set Key is the timeline's,
    /// which the wheel is handed here.
    AnimationsWorkspace(UiContext& ctx, const ExportWindow& exportWindow, AnimationManager& animationManager,
                        KeyProperties& keyProperties, CurveEditor& curveEditor, NodeOverlay& nodeOverlay,
                        NodeListWindow& nodeList, CreateKeyDialog& createKey, NodeWheel& nodeWheel);

    /// What the mouse steers in place of the document's camera: Auto Animate
    /// Camera's stand-in for the model camera, or null. The shell asks it by
    /// this type until W2e.
    renderer::Camera* SteeredCamera() {
        return camera_.Steered();
    }

    bool Keys(const ShortcutFrame& keys) override;
    bool OwnsFrameAll() const override;
    bool SelectionBounds(ui::WorldBox& box) override;
    /// Nodes' Selection group without Delete, and Transform (services). Its
    /// Animation group is the shell's Tools' pair (ui/ribbon.cpp).
    void Ribbon(UiFrame& frame) override;
    /// The panel, then the timeline.
    void Panels(UiFrame& frame) override;
    /// Auto Animate Camera.
    void SteerCamera(UiFrame& frame) override;
    /// The TVAnim Editor.
    void Windows(UiFrame& frame) override;
    /// The TVAnim Editor's end of frame.
    bool RenderOffscreen(f32 dt) override;
    /// The picked sequences while the animation manager has the keyboard, else
    /// the selected keys.
    bool Delete(edit::EditSession& session) override;

private:
    /// Its shot scenarios (harness/shots/shots_animations.cpp).
    friend struct shots::AnimationsShots;

    /// The animation manager's Select All, while it has the keyboard.
    bool ManagerKeys(const ShortcutFrame& keys);
    /// The timeline's (EDIT_MODE_ANIMATIONS_DESIGN.md §2.4).
    void TimelineKeys(const ShortcutFrame& keys);

    UiContext& ctx_;
    AnimationManager& animationManager_;
    KeyProperties& keyProperties_;
    CurveEditor& curveEditor_;
    NodeOverlay& nodeOverlay_;
    NodeListWindow& nodeList_;
    CreateKeyDialog& createKey_;
    NodeWheel& nodeWheel_;
    AnimationPanel panel_;
    AnimationTimeline timeline_;
    AutoCamera camera_;
    TvAnimWindow tvAnim_;
};

} // namespace whiteout::flakes
