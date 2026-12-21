#pragma once

// ============================================================================
// World-space lines a host puts IN the scene for one frame: the node editor's
// bone, helper and collider shapes, and anything else that has to be occluded
// by the model rather than drawn over it.
//
// State, not policy (AGENTS.md): the scene holds line vertices and the frame
// draws them. What a line MEANS — a bone, a dummy's box, a collision capsule —
// is the host's business, which is why nothing here knows a node kind, a
// selection or a colour vocabulary.
//
// THREE lists rather than a flag per line, because they are three draws, each
// bound to its own PSO: depth-tested, depth-tested INVERTED, and depth off. A
// host refills the overlay every frame and clears it when it stops drawing —
// the renderer never clears it, so a host that skips a frame keeps its picture
// rather than flickering.
//
// The middle list is what lets a host draw the half of a line set that is
// hidden by the scene, faintly, instead of not at all. It exists here and not
// as a host trick because the line PSO does not blend — `IndependentBlendEnable`
// is off on D3D11/D3D12 and a blend on slot 0 would blend the G-buffer extras
// the scene pass masks — so "faint" has to be a second DRAW at a dimmer colour,
// and a second draw needs a second pipeline. Still state and not policy: the
// renderer is never told that one of these lines is a bone.
//
// A colour is a DISPLAY colour: what the line is to look like. Where the scene
// is an HDR one the tonemap follows, the frame draws the value that comes out
// of the curve as it (core/tonemap_math.h), so a host picks one colour for
// every kind of scene.
//
// Beside each line list is a TRIANGLE list, for a line that needs a width: a
// hardware line is one pixel and no pipeline field changes that. Same vertex,
// same shaders, the same three depth tests — `AddStroke` just hands over two
// triangles where `AddLine` hands over two points.
//
// And a list of IMAGES: a picture on a quad, which the host made the texture
// of and keeps alive. Drawn in display colour like the lines, right after the
// ground grid under `Behind` (no depth written, so the model lies over it
// wherever it stands) and `Front` (depth tested and written, as a surface),
// or under `Always` over everything.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::gfx {
enum class TextureHandle : u64;
}

namespace whiteout::flakes::renderer {

/// Layout-compatible with `LineVertex`, which is what the line PSO's input
/// layout declares. Its own type so this header stays free of render_service.h.
struct OverlayVertex {
    Vector3f position;
    Vector4f color;
};

/// Which depth test a line is drawn under.
///
/// `Front` is the ordinary one: the scene hides what is behind it. `Behind` is
/// its complement — drawn only where the scene IS in front — so a host can say
/// the same line twice, solid in front and faint through the model. `Always`
/// ignores depth entirely.
///
/// Front and Behind do not overlap and do not double-draw: `Behind` compares
/// `Greater`, which is false at the very pixels `Front` passed, and false again
/// against a cleared far plane where nothing stands in front at all.
enum class OverlayDepth : u8 { Front, Behind, Always };

/// A picture on a quad: corners 0-1-2-3 around it, each with the texture's
/// UV there, so a host turns or mirrors it by the order it hands them in.
/// `grid` is each corner's place in grid cells: a line is drawn where a
/// coordinate is whole, a stronger one every `gridMajor`; no grid while
/// `gridColor.w` is 0. An image's `Behind` is its own: under the model,
/// rather than a line's ghost through it.
struct OverlayImage {
    gfx::TextureHandle texture{};
    Vector3f corners[4];
    Vector2f uv[4];
    Vector2f grid[4];
    f32 opacity = 1.0f;
    OverlayDepth depth = OverlayDepth::Front;
    Vector4f gridColor{0.0f, 0.0f, 0.0f, 0.0f};
    u32 gridMajor = 0;
};

class SceneOverlay {
public:
    void Clear() {
        occluded_.clear();
        behind_.clear();
        always_.clear();
        for (std::vector<OverlayVertex>& list : strokes_)
            list.clear();
        images_.clear();
    }
    bool Empty() const {
        return occluded_.empty() && behind_.empty() && always_.empty() && strokes_[0].empty() &&
               strokes_[1].empty() && strokes_[2].empty() && images_.empty();
    }
    /// The images alone, for a host that keeps them apart from its lines.
    void ClearImages() {
        images_.clear();
    }
    void AddImage(const OverlayImage& image) {
        images_.push_back(image);
    }
    const std::vector<OverlayImage>& Images() const {
        return images_;
    }

    void AddLine(const Vector3f& a, const Vector3f& b, const Vector4f& color,
                 OverlayDepth depth = OverlayDepth::Front) {
        std::vector<OverlayVertex>& out = depth == OverlayDepth::Front  ? occluded_
                                          : depth == OverlayDepth::Behind ? behind_
                                                                          : always_;
        out.push_back({a, color});
        out.push_back({b, color});
    }

    /// A line @p halfWidth wide in WORLD units, as two triangles turned to
    /// face along @p toEye. The host derives the width from its own camera, as
    /// it derives a marker's size, so the stroke holds its width on screen
    /// whatever the zoom. Nothing for a segment seen end-on.
    void AddStroke(const Vector3f& a, const Vector3f& b, f32 halfWidth, const Vector3f& toEye,
                   const Vector4f& color, OverlayDepth depth = OverlayDepth::Front) {
        Vector3f side = ::whiteout::cross(b - a, toEye);
        const f32 length = side.length();
        if (length < 1e-12f || halfWidth <= 0.0f)
            return;
        side = side * (halfWidth / length);
        std::vector<OverlayVertex>& out = strokes_[static_cast<usize>(depth)];
        out.push_back({a - side, color});
        out.push_back({a + side, color});
        out.push_back({b + side, color});
        out.push_back({a - side, color});
        out.push_back({b + side, color});
        out.push_back({b - side, color});
    }

    /// One filled triangle in the strokes' list: a face of a solid body, which
    /// the host shades itself (the line pipeline does not light). The front
    /// list writes depth, so a body's faces hide one another there; under the
    /// other two the host lays them far to near.
    void AddTriangle(const Vector3f& a, const Vector3f& b, const Vector3f& c, const Vector4f& color,
                     OverlayDepth depth = OverlayDepth::Front) {
        std::vector<OverlayVertex>& out = strokes_[static_cast<usize>(depth)];
        out.push_back({a, color});
        out.push_back({b, color});
        out.push_back({c, color});
    }

    const std::vector<OverlayVertex>& Occluded() const {
        return occluded_;
    }
    /// The triangles `AddStroke` and `AddTriangle` made under @p depth, three
    /// vertices each.
    const std::vector<OverlayVertex>& Strokes(OverlayDepth depth) const {
        return strokes_[static_cast<usize>(depth)];
    }
    const std::vector<OverlayVertex>& Behind() const {
        return behind_;
    }
    const std::vector<OverlayVertex>& Always() const {
        return always_;
    }

private:
    std::vector<OverlayVertex> occluded_;
    std::vector<OverlayVertex> behind_;
    std::vector<OverlayVertex> always_;
    /// Indexed by `OverlayDepth`.
    std::vector<OverlayVertex> strokes_[3];
    std::vector<OverlayImage> images_;
};

} // namespace whiteout::flakes::renderer
