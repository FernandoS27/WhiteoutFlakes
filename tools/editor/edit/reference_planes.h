#pragma once

// ============================================================================
// Reference planes: a picture laid behind the model on one of the view cube's
// six sides, a region of it measured to a size in model units, to model over
// a concept sheet's front, side and top views. Several planes may name one
// file, each its own region of it.
//
// The setup is the document's (`wem::ReferenceSetup`), saved in its `.wem` and
// written to no game's file. Before that it was the viewer's, one list for every
// tab under `[ReferencePlanes]` of the settings file: that section is read still,
// for a model that states no planes of its own, and never written again.
// Drawn wherever the workspace offers the Show row (`ViewRow::References`).
// Device-free, so the window, the viewport and a test place a plane alike.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/reference_planes.h>

#include <vector>

namespace whiteout::flakes::ini {
struct IniMap; // ini_file.h
}

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

using wem::ReferenceAnchor;
using wem::ReferenceDraw;
using wem::ReferenceObject;
using wem::ReferencePlane;
using wem::ReferenceSetup;
/// As the view cube names it: the camera the cube's face puts up looks straight
/// at the plane.
using wem::ReferenceView;

/// A view's catalog key.
const char* ReferenceViewKey(ReferenceView view);

/// A plane as the window adds one for @p view: its spot under the model's
/// feet, or under its centre seen from above or below. Its picture is named from
/// the `.wem`'s folder.
ReferencePlane DefaultPlane(ReferenceView view);

/// A view's axes in the renderer's space: what is right and up on screen
/// while the view cube's camera looks at it, and back toward that camera.
struct ReferenceBasis {
    Vector3f right;
    Vector3f up;
    Vector3f back;
};
ReferenceBasis BasisOf(ReferenceView view);

/// The region in the picture's pixels, kept inside it; the whole picture
/// while the plane names none.
struct ReferenceRegion {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
};
ReferenceRegion RegionOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight);
/// The region's width over its height as it is seen, after the turns.
f32 SeenAspect(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight);
/// A new width or height; with `keepAspect`, the other follows @p aspect.
void SetWidth(ReferencePlane& plane, f32 width, f32 aspect);
void SetHeight(ReferencePlane& plane, f32 height, f32 aspect);
/// The fraction of the region, from its left and its bottom, @p anchor is.
Vector2f AnchorPoint(ReferenceAnchor anchor);

/// Where a plane lies: its corners counter-clockwise from the bottom-left
/// as its view sees it, the picture's UV at each, and the grid's cells.
struct ReferenceQuad {
    Vector3f corners[4];
    Vector2f uv[4];
    Vector2f grid[4];
    /// Toward the eye that sees it.
    Vector3f normal;
};
ReferenceQuad QuadOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight);
/// Whether an eye sees @p quad's picture side: one at @p eye, or, for an
/// orthographic view, one looking along @p forward. Seen from behind, a plane
/// is not drawn, so it never hides the model from the far side.
bool FacesEye(const ReferenceQuad& quad, const Vector3f& eye, const Vector3f& forward, bool orthographic);

/// The document axis (0 X, 1 Y, 2 Z) a direction in the renderer's space runs
/// along, and whether it runs toward the axis's negative end.
struct DocumentAxis {
    u8 index = 0;
    bool negative = false;
};
DocumentAxis DocumentAxisOf(const Vector3f& direction);

/// The object box in the picture's pixels, kept inside it; none (size 0)
/// while the plane names none.
ReferenceRegion BoxOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight);
/// With `fitBox` and a box, the plane's width, height and offsets set so its
/// box covers @p object's size as its view sees it: stretched to it, since
/// the views must agree where the drawing does not quite. Its anchor,
/// distance, turns and mirror stay.
void FitToObject(ReferencePlane& plane, const ReferenceObject& object, i32 imageWidth, i32 imageHeight);
/// With `proportional`, the two sizes but `keep` worked out from the shapes
/// of the boxes of the planes sized by them, one view to the next; a size no
/// box ties to a known one stays.
void ProportionObject(ReferenceObject& object, const std::vector<ReferencePlane>& planes);
/// Turns on `fitBox` for @p plane, one of @p planes, its box the region where
/// it has none. A size of the object no other plane sized by its box sees is
/// taken from where the plane stands now, so it does not jump; one they see
/// stays, so the plane comes to match them.
void StartFitting(ReferencePlane& plane, ReferenceObject& object, const std::vector<ReferencePlane>& planes,
                  i32 imageWidth, i32 imageHeight);

/// Where the model's origin falls on the picture, in its pixels, and the way
/// the view's right and up run there (unit steps along a row or a column).
struct ReferencePictureAxes {
    Vector2f origin;
    Vector2f right;
    Vector2f up;
};
ReferencePictureAxes PictureAxesOf(const ReferencePlane& plane, i32 imageWidth, i32 imageHeight);

/// The planes the settings file still holds, stated where it has any.
ReferenceSetup LoadOldReferencePlanes(const ini::IniMap& file);
/// Marks that section as no longer the place, for whoever reads the file, and
/// takes out one that holds no planes; true when it changed @p file. Planes
/// stay until the user takes them out.
bool DeprecateOldReferencePlanes(ini::IniMap& file);

} // namespace whiteout::flakes::edit
