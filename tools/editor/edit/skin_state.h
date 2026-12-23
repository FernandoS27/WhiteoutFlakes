#pragma once

// ============================================================================
// The Skin workspace's per-document state (EDIT_MODE_SKIN_DESIGN.md §3, §4): its
// selection, what it shows, and which tool the left button is.
//
// The session holds one of each (`EditSession::SkinPicks`, `SkinView`,
// `SkinTools`); a file includes this to read or set them.
// ============================================================================

#include "edit/index_selection.h"
#include "edit/skin_brush.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>
#include <vector>

namespace whiteout::flakes::edit {

/// The Skin workspace's selection (EDIT_MODE_SKIN_DESIGN.md §3.1): per mesh,
/// the WEM VERTICES of every selected point, plus a primary point.
///
/// It is held in vertices rather than point ids so that it survives a rebuild
/// of the point table, and every command writes the same influences to every
/// member of a point (§3.2). Journalled as the node selection is.
struct SkinSelection {
    /// Per mesh, the selected vertices of that mesh. A mesh with none has an
    /// empty entry, so the vector is as long as the model's mesh list.
    std::vector<IndexSelection> meshes;
    /// The mesh the primary point is in, and the point itself — a point id of
    /// the table that was current when it was set, re-read through the vertex
    /// below whenever the table is rebuilt.
    u32 primaryMesh = ::whiteout::models::wem::kInvalidIndex;
    /// One vertex OF the primary point: what the point is recovered from, since
    /// a vertex is stable and a point id is not.
    u32 primaryVertex = ::whiteout::models::wem::kInvalidIndex;

    bool Empty() const;
    /// How many vertices are selected, over every mesh.
    usize VertexCount() const;
    /// How many meshes have anything selected.
    u32 MeshCount() const;
    void Clear();
    /// Make room for @p meshes meshes, keeping what is there.
    void Resize(u32 meshes);
    const IndexSelection& Of(u32 mesh) const;
    IndexSelection& Of(u32 mesh);
    bool Contains(u32 mesh, u32 vertex) const;
    /// Renumber through a merge's mesh remap (old -> new, `kInvalidIndex` for
    /// one absorbed). A merge appends the absorbed mesh's vertices to the
    /// survivor's, so the vertices themselves move; the selection of a mesh
    /// that went away is dropped rather than guessed at.
    void RemapMeshes(const std::vector<u32>& remap, u32 count);
};

/// What the Skin workspace shows, per document (EDIT_MODE_SKIN_DESIGN.md §2.5,
/// §3.3, §4). Host view state, kept here as the other workspaces' is.
struct SkinViewOptions {
    /// Which weight picture the overlay draws (§4.2). The renderer's own enum,
    /// named here rather than included: the session is device-free.
    u32 view = 1; ///< `core::WeightViewMode::Bone`.
    bool contours = false;
    f32 opacity = 0.8f;
    /// Which points get a dot (§2.5, §4.3): 0 Selected, 1 All, 2 None. The
    /// renderer's `core::WeightPoints`, named here rather than included: the
    /// session is device-free. Selected by default, because on a dense mesh a
    /// dot per vertex covers the very surface the heat is drawn on.
    u8 points = 0;
    /// What a click and a marquee select (§3.3).
    u8 mode = 0; ///< `SkinPickMode::Point`.
    /// Skip a point the surface hides (§3.3). Off by default, as the element
    /// levels' Select Through is on: a drag from the side takes both legs.
    bool visibleOnly = false;
    /// Show ▸ Hidden Meshes, as the Mesh workspace has it (§3.5).
    bool hiddenMeshes = true;
    /// The rig as this workspace draws it (VIEWPORT_MENU_REDESIGN.md §8.7): its
    /// bones, and always over the mesh, because the bone under the surface is
    /// what a weight is aimed at. Skin's own, so Nodes and Animations keep theirs.
    /// The depth is an `edit::SkeletonDepth`, named here rather than included.
    bool bones = true;
    u8 depth = 2; ///< `SkeletonDepth::Always`.
    /// By Bone's threshold: a point counts when the primary bone's weight is
    /// above it (§3.3).
    f32 byBoneThreshold = 0.0f;
    /// Weights ▸ Written as ▸ Classic (§12.6): the viewport, the weight views,
    /// the table's arrow and the live skin all show the CLASSIC file, while
    /// everything else stays the session's profile. Offered in a Reforged
    /// session only — a Classic session already shows it.
    ///
    /// Switching it is one rebuild and is not journalled: it changes which file
    /// is being looked at, not what the model is.
    bool writtenAsClassic = false;
};

/// Which tool the Skin workspace's left button is (§2.3, §2.6). Select is where
/// the workspace opens.
enum class SkinTool : u8 { Select = 0, Paint, Envelopes, Pose };

/// What the Select tool's left drag draws (EDIT_MODE_SKIN_UX_DESIGN.md §5.2): a
/// rectangle, a free loop, or the brush ring painting the selection. L held at
/// the press still makes that one drag a lasso, whatever this says.
enum class SkinRegion : u8 { Box = 0, Lasso, Brush };

/// What the weight commands are given: the ribbon, the keys, the wheel and the
/// panel's rows, where they are set, all run on these. Kept between sessions.
struct SkinAmounts {
    f32 smooth = 0.5f;     ///< How far each pass moves a point toward its neighbours.
    u32 smoothPasses = 1;
    f32 soften = 1.0f;     ///< How much of the band blends: 0 is a hard edge in its middle.
    f32 prune = 0.01f;     ///< Weights under it go.
    u32 limit = 4;         ///< Bones a point keeps, `skinning::kToolInfluenceLimit` at most.
    f32 scale = 0.9f;      ///< What the primary bone's weights are multiplied by.
};
inline constexpr u32 kMaxSmoothPasses = 20;

/// The tool, and the one thing the Pose tool has to remember (§11.2). Session
/// state, per document, and not a view option: it decides what a DRAG does,
/// not what is drawn.
struct SkinToolState {
    SkinTool tool = SkinTool::Select;
    /// The Pose gizmo: Rotate by default, Move on W, as in Nodes. There is no
    /// Scale, because a hand pose that scales a bone is not a pose the game can
    /// play back through a joint (§9.3).
    bool move = false;
    /// The brush (§7.1). Session state rather than document: it is how the user
    /// is working, not what the model is.
    BrushState brush;
    /// Mirror's arguments (§7.5). They are not saved on anything -- only a bone
    /// OVERRIDE is document -- but they are remembered for the session, so the
    /// button does the same thing twice running.
    u8 mirrorAxis = 1; ///< `skinning::MirrorAxis::Y`, the Warcraft III mirror.
    /// Write the negative side from the positive one, or the reverse.
    bool mirrorPositive = true;
    /// Walk the welded ring for the points the position map missed (§7.5).
    bool mirrorTopology = true;
    /// Which preset the Envelopes section applies (`skinning::EnvelopePreset`).
    u8 envelopePreset = 1; ///< Organic.
    /// Transfer's reach, in the model's units; 0 is no limit (§7.6).
    f32 transferDistance = 0.0f;
    /// The Select tool's drag shape (EDIT_MODE_SKIN_UX_DESIGN.md §5.2).
    SkinRegion region = SkinRegion::Box;
    SkinAmounts amounts;
};

} // namespace whiteout::flakes::edit
