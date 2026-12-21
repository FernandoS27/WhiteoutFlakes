#pragma once

// The canvas a UV layout is drawn on (EDIT_MODE_UV_DESIGN.md §10.1), for the
// UV window and the TVAnim Editor: the view from UV to the screen with its pan
// and zoom, the backdrop texture tiled where it wraps, and the tile's frame.

#include <whiteout/vector_types.h>

#include <imgui.h>

#include <memory>
#include <string>

namespace whiteout::flakes {

struct UiContext;

namespace tools {
class TextureThumbnailCache;
}

} // namespace whiteout::flakes

namespace whiteout::flakes::ui {

/// Where UV lands on screen: the canvas's corner and size, the UV at that
/// corner, and pixels per UV unit.
struct UvCanvas {
    ImVec2 origin{0, 0};
    ImVec2 size{0, 0};
    Vector2f pan{-0.1f, -0.1f};
    f32 zoom = 0.0f;

    ImVec2 ToScreen(const Vector2f& uv) const {
        return ImVec2(origin.x + (uv.x - pan.x) * zoom, origin.y + (uv.y - pan.y) * zoom);
    }
    Vector2f ToUv(ImVec2 screen) const {
        const f32 z = zoom > 0.0f ? zoom : 1.0f;
        return Vector2f{pan.x + (screen.x - origin.x) / z, pan.y + (screen.y - origin.y) / z};
    }
    ImVec2 Max() const {
        return ImVec2(origin.x + size.x, origin.y + size.y);
    }
    /// The view that shows @p low to @p high with a margin round them.
    void Fit(const Vector2f& low, const Vector2f& high);
    /// The wheel zooms about the pointer, between @p least and @p most pixels
    /// a unit, and a middle drag pans. @p hovered and @p active are the
    /// canvas item's.
    void Navigate(bool hovered, bool active, f32 least = 8.0f, f32 most = 200000.0f);
    /// Clips to the canvas and fills it; `End` lifts the clip.
    void Begin(ImDrawList* dl) const;
    void End(ImDrawList* dl) const;
    /// The unit tile's frame.
    void DrawTile(ImDrawList* dl) const;
};

void DashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 colour, f32 thickness = 1.5f, f32 dash = 6.0f);

/// The image a canvas lies over.
struct UvBackdropImage {
    std::string path;
    bool wrapU = false;
    bool wrapV = false;
    /// A replaceable texture (team colour) has no image of its own.
    bool replaceable = false;
};

/// The backdrop and the decodes behind it.
class UvImageBackdrop {
public:
    UvImageBackdrop();
    ~UvImageBackdrop();

    /// @p image over the unit tile, repeated where it wraps across what the
    /// canvas shows and dimmed outside the tile; the checker for @p checker, a
    /// replaceable texture, or an image that cannot be had. Returns the
    /// image's longer side in texels, or 0 when the checker was drawn.
    u32 Draw(ImDrawList* dl, const UvCanvas& canvas, UiContext& ctx, const UvBackdropImage& image, bool checker);
    /// The decodes, after the frame asked for them.
    void EndFrame();

private:
    std::unique_ptr<tools::TextureThumbnailCache> cache_;
    const void* cacheProvider_ = nullptr;
};

} // namespace whiteout::flakes::ui
