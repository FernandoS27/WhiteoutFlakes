#pragma once

// ============================================================================
// Show ▸ References ▸ Set Up: the reference planes (edit/reference_planes.h).
// The list with a small view of the shown planes round the model, and the
// selected plane's picture, zoomed and panned, with its measured region and
// its object box drawn on it, the model's axes where they fall, its size in
// model units or the object's, where it stands, how it is drawn and its
// grid. Every field is a number as well as a drag.
// ============================================================================

#include "ui/uv_canvas.h"
#include "whiteout/flakes/types.h"

#include <string>

namespace whiteout::models::wem {
struct ReferencePlane; // reference_planes.h
}

namespace whiteout::flakes {

struct UiContext;

class ReferencePlanesWindow {
public:
    explicit ReferencePlanesWindow(UiContext& ctx) : ctx_(ctx) {}

    void Open() {
        open_ = true;
    }
    /// Opens on `UiContext::referencesRequested`, which the view's bar raises.
    void Build();

private:
    using ReferencePlane = ::whiteout::models::wem::ReferencePlane;

    /// Each returns whether it changed the plane.
    bool BuildList();
    void BuildPreview(f32 side);
    bool BuildPicture(ReferencePlane& plane);
    bool BuildRegion(ReferencePlane& plane, i32 width, i32 height, u64 texture);
    bool BuildPlace(ReferencePlane& plane);
    bool BuildLook(ReferencePlane& plane);
    /// A plane added for @p view, on the selected plane's picture.
    void Add(u8 view);
    /// How far behind the origin a plane must stand, seen from @p view, to
    /// be behind the model on screen; 0 with none.
    f32 BehindModel(u8 view) const;

    UiContext& ctx_;
    bool open_ = false;
    i32 selected_ = 0;
    /// What a drag on the picture draws: the region, or the object box.
    bool editBox_ = false;
    /// What the press on the picture took hold of: the mark's edges (bits),
    /// the whole of it, or a new one drawn from where it started.
    u8 grip_ = 0;
    f32 gripRegion_[4] = {};
    f32 gripAtX_ = 0.0f;
    f32 gripAtY_ = 0.0f;
    /// The picture's view, a picture pixel a unit; the plane and picture it
    /// shows, and whether it is still the whole picture, which a resize keeps.
    ui::UvCanvas picture_;
    std::string pictureFor_;
    bool pictureWhole_ = true;
    /// The preview's camera: turned round the up axis and over it, in
    /// radians, and how near.
    f32 previewYaw_ = 0.6f;
    f32 previewPitch_ = 0.45f;
    f32 previewZoom_ = 1.0f;
};

} // namespace whiteout::flakes
