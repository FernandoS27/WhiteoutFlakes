#pragma once

// ============================================================================
// `--ui-shot <out.png> [--ui-shot-panel <name>]` — the viewer's UI rendered to
// a PNG with no visible window, the basic viewer's twin of ModelExplorer's
// `--panel-shot`. The only check that can see a UI refactor: the draw-trace
// gates never build an ImGui frame.
//
// Panels: main, menu-file, edit-menu-file (the same, in Edit Mode, where Save
// As writes the buffer), menu-tools, menu-language, viewport-menu,
// settings-general, settings-{wc3,sc2,wow,d3}[-io], animation, export,
// d3-equip, wow-customize, dialog-mdx, dialog-m3, dialog-gltf, dialog-saveas,
// dialog-saveas-mdl, dialog-m3save, dialog-wem, edit-view, edit-view-camera,
// edit-view-nodes, edit-view-anim, edit-view-geosets (geoset 0 hidden),
// edit-view-weights (the Skin workspace's Weights submenu),
// edit-extents (after Recompute Extents), edit-nodes,
// edit-nodes-selected, edit-nodes-xray, edit-nodes-inspect, edit-nodes-emitter,
// edit-nodes-collision, edit-nodes-camera, edit-nodes-list, edit-nodes-create,
// edit-nodes-wheel (the node wheel over a selection), edit-nodes-wheel-empty
// (its empty ring), edit-nodes-wheel-copy (the Copy submenu over its dimmed
// parent ring), edit-nodes-wheel-show (the Show submenu, three of its eight
// filters off, so both states of the check pip are in one picture),
// edit-nodes-wheel-onnode (nothing selected and --ui-shot-pointer over a node:
// the ring the HOVER earns, EDIT_MODE_WHEEL_PLAN.md §11.5),
// edit-nodes-frozen (a rig with some nodes hidden and some
// frozen grey, both marked in Select from List),
// edit-materials,
// edit-materials-hd, edit-materials-textures, edit-materials-delete,
// edit-materials-library, edit-materials-options, edit-materials-layer,
// edit-materials-layer-crystal, edit-materials-layer-sd-on-hd, edit-anim (with
// the Rotate gizmo), edit-anim-start, edit-anim-keys (columns selected, the
// context menu open), edit-anim-keyprops (Key Properties on a TCB key),
// edit-anim-dialog, edit-anim-empty (a model with no animations), edit-anim-panel
// (the right panel on the first light, or on the busiest bone of a model with
// none), edit-curves-track (a track window on a rotation, beside Key
// Properties on the same key), edit-curves-rest (a rest line, and a global
// loop's note), edit-curves (the tool window, keys selected with their
// handles), edit-curves-normalized (a light's intensity and colour, Normalize
// on), edit-mesh (one mesh selected, the next hovered), edit-mesh-hd (the same
// on a Reforged model: marks through the tonemap, other LODs' rows dimmed),
// edit-mesh-wire (the same in Wireframe), edit-mesh-multi (three selected),
// edit-mesh-hidden (ghosts), edit-mesh-merge (the merge's popup), edit-skin
// (the Bone view, a bone's heaviest points selected), edit-skin-influences,
// edit-skin-problems, edit-skin-sd-group (the Count view on a classic file),
// edit-skin-mech (the Influences view over a building's rigid islands)
// (the Skin workspace: its four ribbon groups, the panel and the pose strip).
//
// The `edit-*` panels ENTER Edit Mode, so they also exercise §1.1's gate:
// a model the predicate refuses reports "not available" rather than capturing
// an empty workspace (EDIT_MODE_DESIGN.md §15, G5).
//
// The capture is deterministic only once assets and background tasks have
// settled, so the harness pauses the scene and pumps until both are quiet.
//
// `--ui-shot-pointer <x> <y>` puts a pointer in the picture. A capture has no
// mouse of its own — the window is never focused, so the backend posts no
// position — which is why a hover was never shootable; this posts one.
//
// Left out, the harness posts the pointer OFF the world instead of posting
// nothing. Where the operator's hand left the real mouse is not an input to a
// capture, and `ImGui::IsMousePosValid()` is what the viewer's hover paths
// test, so a shot has to state the absence rather than assume it.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <filesystem>
#include <optional>
#include <string>

namespace whiteout::flakes {

class ViewerApp;

/// Fixed so a capture does not depend on the display it was taken on.
inline constexpr i32 kUiShotWidth = 1280;
inline constexpr i32 kUiShotHeight = 800;

/// Where the pointer stands for the shot, in ImGui screen pixels — the top
/// left of the 1280x800 capture is the origin. Its own type rather than an
/// `ImVec2`, so this header stays clear of ImGui and so does the CLI's.
struct UiShotPointer {
    f32 x = 0.0f;
    f32 y = 0.0f;
};

struct UiShotOptions {
    std::filesystem::path out;
    std::string panel = "main";
    std::optional<UiShotPointer> pointer;
};

/// Opens the panel, settles, captures one frame and writes it. Returns 0 on
/// success, 2 for an unusable panel, 3 when the capture or the write fails.
i32 RunUiShot(ViewerApp& app, const UiShotOptions& options);

} // namespace whiteout::flakes
