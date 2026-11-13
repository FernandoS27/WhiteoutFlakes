#pragma once

// ============================================================================
// The Nodes and Mesh workspaces' transform bar, under the view where the
// Animations timeline sits: X, Y and Z typed in for the ribbon's transform
// tool, 3ds Max's Transform Type-In.
//
// World (document) space. Nodes shows the selection's position or rotation,
// averaged over several, and a typed value moves each root by the difference.
// Mesh shows the selection's centroid under Move; a vertex has no rotation or
// scale of its own, so Rotate and Scale are offsets about the centroid that
// read 0 and 100 again once applied. After them, Mesh's pose: Rest, or an
// animation at a time the meshes are edited in (edit/mesh_pose.h).
// ============================================================================

#include "whiteout/flakes/types.h"

namespace whiteout::flakes {

struct UiContext;
class ElementOverlay;

namespace edit {
class EditSession;
}

class TransformBar {
public:
    TransformBar(UiContext& ctx, ElementOverlay& elements) : ctx_(ctx), elements_(elements) {}

    void Build();

private:
    /// The selection's values for the active tool, into @p out; false when
    /// there is nothing to transform, with @p why a catalog key when there is
    /// a reason worth a tooltip, and @p note one said beside the tip when a
    /// turn means something for the file.
    bool ReadNodes(const edit::EditSession& session, f32 out[3], const char** why, const char** note) const;
    bool ReadMesh(const edit::EditSession& session, f32 out[3]) const;
    /// Mesh's pose, after the fields: Rest or an animation, and its time
    /// (mesh_pose.h).
    void BuildPose(edit::EditSession& session);
    /// @p axis typed from @p from to @p to.
    void WriteNodes(edit::EditSession& session, u32 axis, f32 from, f32 to);
    void WriteMesh(const edit::EditSession& session, u32 axis, f32 from, f32 to);

    UiContext& ctx_;
    ElementOverlay& elements_;
    /// What the fields hold: the selection's values, refreshed every frame no
    /// field has the keyboard, so a half-typed value is not overwritten.
    f32 shown_[3] = {0.0f, 0.0f, 0.0f};
    bool typing_ = false;
};

} // namespace whiteout::flakes
