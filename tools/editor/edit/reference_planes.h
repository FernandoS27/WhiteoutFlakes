#pragma once

// ============================================================================
// Reference planes: a picture laid behind the model on one of the view cube's
// six sides, a region of it measured to a size in model units, to model over
// a concept sheet's front, side and top views. Several planes may name one
// file, each its own region of it.
//
// The setup is the viewer's, not a document's: one list for every tab, saved
// in the settings file under `[ReferencePlanes]`, and drawn wherever the
// workspace offers the Show row (`ViewRow::References`). Device-free, so the
// window, the viewport and a test place a plane alike.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <vector>

namespace whiteout::flakes::ini {
struct IniMap; // ini_file.h
}

namespace whiteout::flakes::edit {

/// The side of the model a plane is seen from, as the view cube names it:
/// the camera the cube's face puts up looks straight at the plane.
enum class ReferenceView : u8 { Front, Back, Left, Right, Top, Bottom, Count };
/// Its catalog key.
const char* ReferenceViewKey(ReferenceView view);

/// The point of the measured region that lands on the plane's spot: its
/// corners, the middles of its edges and its centre, top row first.
enum class ReferenceAnchor : u8 {
    TopLeft,
    Top,
    TopRight,
    Left,
    Centre,
    Right,
    BottomLeft,
    Bottom,
    BottomRight,
    Count
};

/// How a plane meets the model: under it wherever it stands, as a surface
/// that hides what is behind it, or over it to trace through.
enum class ReferenceDraw : u8 { Behind, Scene, Over, Count };

struct ReferencePlane {
    /// A picture on disk, UTF-8.
    std::string image;
    ReferenceView view = ReferenceView::Front;
    bool shown = true;
    /// The region measured and shown, in the picture's pixels from its
    /// top-left: the whole picture while its size is 0.
    f32 cropX = 0.0f;
    f32 cropY = 0.0f;
    f32 cropW = 0.0f;
    f32 cropH = 0.0f;
    /// The region's size in model units, as it is seen: after the turns.
    f32 width = 100.0f;
    f32 height = 100.0f;
    /// Width and height held to the region's shape.
    bool keepAspect = true;
    /// Quarter turns clockwise, then mirrored left to right.
    u8 turns = 0;
    bool mirror = false;
    ReferenceAnchor anchor = ReferenceAnchor::Bottom;
    /// Where the anchor lands: this far along the view's right and up from
    /// the origin...
    f32 right = 0.0f;
    f32 up = 0.0f;
    /// ...and this far behind it, seen from the view.
    f32 distance = 0.0f;
    f32 opacity = 0.8f;
    ReferenceDraw draw = ReferenceDraw::Behind;
    bool grid = false;
    /// A line every `gridStep` units, on the origin's lines; a stronger one
    /// every `gridMajor` of them (0: none).
    f32 gridStep = 10.0f;
    u32 gridMajor = 5;
    f32 gridColor[4] = {0.15f, 0.45f, 0.95f, 0.7f};
    /// The object's own extent in the picture, in its pixels (none while its
    /// size is 0): with `fitBox`, it lands on the object's size, and the
    /// plane's size and spot follow (`FitToObject`).
    f32 boxX = 0.0f;
    f32 boxY = 0.0f;
    f32 boxW = 0.0f;
    f32 boxH = 0.0f;
    bool fitBox = false;
};

/// The object the sheet draws, as every plane sized by its box takes it: its
/// length, width and height along the document's X, Y and Z, centred over the
/// origin and standing on the ground. Shared, so the views match.
struct ReferenceObject {
    f32 size[3] = {100.0f, 100.0f, 100.0f};
    /// The two sizes not typed last follow the boxes' shapes.
    bool proportional = true;
    /// The one typed last: 0 X, 1 Y, 2 Z.
    u8 keep = 0;
};

/// A plane as the window adds one for @p view: its spot under the model's
/// feet, or under its centre seen from above or below.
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

void LoadReferencePlanes(const ini::IniMap& file, std::vector<ReferencePlane>& planes, ReferenceObject& object);
void SaveReferencePlanes(ini::IniMap& file, const std::vector<ReferencePlane>& planes, const ReferenceObject& object);

} // namespace whiteout::flakes::edit
