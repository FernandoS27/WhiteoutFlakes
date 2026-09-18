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
// Two lists rather than a flag per line, because they are two draws: one bound
// to the depth-tested line PSO, one to the marker PSO that ignores depth. A
// host refills the overlay every frame and clears it when it stops drawing —
// the renderer never clears it, so a host that skips a frame keeps its picture
// rather than flickering.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <vector>

namespace whiteout::flakes::renderer {

/// Layout-compatible with `LineVertex`, which is what the line PSO's input
/// layout declares. Its own type so this header stays free of render_service.h.
struct OverlayVertex {
    Vector3f position;
    Vector4f color;
};

class SceneOverlay {
public:
    void Clear() {
        occluded_.clear();
        always_.clear();
    }
    bool Empty() const {
        return occluded_.empty() && always_.empty();
    }

    /// @p occludable false puts the line over the scene whatever is in front of
    /// it — the x-ray half, for a rig that lives inside the mesh it drives.
    void AddLine(const Vector3f& a, const Vector3f& b, const Vector4f& color,
                 bool occludable = true) {
        std::vector<OverlayVertex>& out = occludable ? occluded_ : always_;
        out.push_back({a, color});
        out.push_back({b, color});
    }

    const std::vector<OverlayVertex>& Occluded() const {
        return occluded_;
    }
    const std::vector<OverlayVertex>& Always() const {
        return always_;
    }

private:
    std::vector<OverlayVertex> occluded_;
    std::vector<OverlayVertex> always_;
};

} // namespace whiteout::flakes::renderer
