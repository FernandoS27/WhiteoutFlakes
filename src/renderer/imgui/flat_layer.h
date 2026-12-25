#pragma once

// Triangles, lines and dots in a plane that stay on the card and are drawn at
// their place in an ImGui draw list: a UV layout, say. ImGui is told what it
// draws again every frame; this is told once, and after that only what changed
// goes to the card: the points when they move, an element's mark when its state
// does. Moving and zooming the view are constants.
//
// The host owns the arrays and says when each is written (between the frame's
// start and `ImGui::Render`); ImGuiRenderer draws them as a draw callback. An
// array an asked-for draw reads lives until that frame is drawn.

#include "gfx/gfx.h"
#include "whiteout/flakes/types.h"

#include <span>

struct ImDrawList;

namespace whiteout::flakes::renderer::dear_imgui {

/// What a layer's elements are: three points, two, or one.
enum class FlatKind : u32 { Triangles, Lines, Dots };

/// How an element is drawn: a colour as ImGui packs it, and in ImGui's pixels
/// a line's width or a dot's radius, a line's dash (0 for none) and a dot's
/// ring (0 fills it).
struct FlatInk {
    u32 color = 0;
    f32 size = 1.0f;
    f32 dash = 0.0f;
    f32 ring = 0.0f;
    /// The colour, but its alpha, is each element's own (`FlatOwnColour`).
    bool ownColor = false;
};

/// The inks of one draw, by number from 1; an element in ink 0 is not drawn.
inline constexpr u32 kFlatInks = 16;

inline constexpr u32 kFlatHatched = 0x80;
/// @p ink's mark in @p color, which ImGui packs.
constexpr u32 FlatOwnColour(u32 ink, u32 color) {
    return ink | (color << 8);
}

/// One array on the card.
class FlatArray {
public:
    /// Written once and read from then on: one copy.
    template <class T> void Set(gfx::IGFXDevice& device, std::span<const T> data) {
        Write(device, data.data(), static_cast<u32>(data.size()), sizeof(T), /*again=*/false);
    }
    /// Written again and again, at most once a frame: a copy per frame in flight.
    template <class T> void Rewrite(gfx::IGFXDevice& device, std::span<const T> data) {
        Write(device, data.data(), static_cast<u32>(data.size()), sizeof(T), /*again=*/true);
    }
    void Release(gfx::IGFXDevice& device);

    u32 Count() const {
        return count_;
    }
    gfx::BufferHandle Handle() const {
        return buffer_;
    }

private:
    void Write(gfx::IGFXDevice& device, const void* data, u32 count, u32 stride, bool again);

    gfx::BufferHandle buffer_ = gfx::BufferHandle::Invalid;
    u32 count_ = 0;
    u32 capacity_ = 0;
    bool again_ = false;
};

/// Where the plane is on screen: its origin, and pixels per unit each way.
struct FlatView {
    f32 originX = 0.0f;
    f32 originY = 0.0f;
    f32 scaleX = 1.0f;
    f32 scaleY = 1.0f;
};

/// The geometry of a draw: `elements` holds the numbers of each one's points,
/// and is null for dots, which are the points themselves.
struct FlatShape {
    const FlatArray* points = nullptr;
    const FlatArray* elements = nullptr;
    FlatKind kind = FlatKind::Triangles;
};

/// Draws @p shape, each element in the ink its mark in @p marks names;
/// @p inks[0] is ink 1. @p hatch is the colour of a hatched triangle's lines.
void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatArray& marks,
              std::span<const FlatInk> inks, u32 hatch = 0);
/// Draws the elements numbered in @p which, from @p first on, all in @p ink.
void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatArray& which, u32 first,
              u32 count, const FlatInk& ink);
/// Draws every element in @p ink.
void DrawFlat(ImDrawList* list, const FlatShape& shape, const FlatView& view, const FlatInk& ink);

} // namespace whiteout::flakes::renderer::dear_imgui
