#pragma once

// ============================================================================
// The Normals workspace's commands (EDIT_MODE_NORMALS_DESIGN.md §7-§10): what
// its buttons, keys, wheel sectors and gizmos call, over the element levels'
// prepared views and the Mesh levels' own selection.
//
// Every one runs through one path: the offered meshes are captured and each is
// written on its first edit, the surface they make is adopted (§5.7), the
// command runs on it, and the result is one journal entry. A command that
// finds nothing to change puts every mesh back as it was, so it journals
// nothing and adopts nothing.
//
// Device-free.
// ============================================================================

#include "edit/derived_value.h"
#include "edit/element_edits.h"

#include <whiteout/models/wem/geometry/shading.h>

#include <vector>

namespace whiteout::flakes::edit {

/// What a command says: a catalog sentence and the numbers its placeholders
/// take, in order. `refused` when it changed nothing.
struct NormalsSaid {
    const char* key = nullptr;
    u32 numbers[3] = {0, 0, 0};
    bool refused = false;

    bool Refused() const {
        return refused;
    }
};

/// The offered meshes with a prepared view: what every command works on.
std::vector<u32> NormalsMeshes(const ElementScope& scope);

// ---- Smoothing (§7) ---------------------------------------------------------

/// Hard or Soft on the selection at @p level, partners with their twins. This
/// is `mesh_hard` and `mesh_soft` at every level.
/// @p mirrors: the Mesh workspace's, which Live Symmetry mirrors.
NormalsSaid RunHardSoft(const ElementScope& scope, MeshLevel level, bool hard, bool mirrors = false);
/// One smooth group of the selected polygons, or of the selected meshes.
NormalsSaid RunGroup(const ElementScope& scope, MeshLevel level);

struct AutoSmoothParams {
    f32 angleDeg = 60.0f;
    bool keepHard = false;
    bool hardAtUvSeams = false;
};
/// Every edge the selection names, or every edge when it names none: hard
/// where its faces meet at more than the angle, soft elsewhere.
NormalsSaid RunAutoSmooth(const ElementScope& scope, MeshLevel level, const AutoSmoothParams& params);
/// What @ref RunAutoSmooth would leave hard, per offered mesh, without writing
/// it: what the view draws while the angle is dragged. False, with @p hard as
/// it was, where the meshes are too many faces to work out again every degree.
bool PreviewAutoSmooth(const ElementScope& scope, MeshLevel level, const AutoSmoothParams& params,
                       std::vector<std::vector<u32>>& hard);
/// Auto smooth over everything at @p angleDeg, every normal back to automatic
/// and every tangent rebuilt: one entry.
NormalsSaid RunReshadeAll(const ElementScope& scope, f32 angleDeg);
/// The selected meshes' weighting (every offered one's with none selected),
/// and their automatic normals recomputed by it.
NormalsSaid RunWeighting(const ElementScope& scope, wem::geom::shading::Weighting weighting);

// ---- Editing normals (§8) ---------------------------------------------------

/// Aim: the corners the selection names point away from @p point, or toward
/// it; with `parallel` they all take the one direction from @p point to the
/// selection's centre. `blend` mixes with what was there.
struct AimParams {
    Vector3f point{0.0f, 0.0f, 0.0f};
    bool toward = false;
    bool parallel = false;
    f32 blend = 1.0f;
};
NormalsSaid RunAim(const ElementScope& scope, MeshLevel level, const AimParams& params);
/// The selection's normals turned by @p turn (document space).
NormalsSaid RunRotate(const ElementScope& scope, MeshLevel level, const Quaternion& turn);
/// The selected polygons shade flat and the ones round them bend to meet.
NormalsSaid RunFavor(const ElementScope& scope, MeshLevel level);
/// The selection's normals marked custom as they stand.
NormalsSaid RunKeep(const ElementScope& scope, MeshLevel level);
/// Back to automatic: the fans the selection touches recomputed.
NormalsSaid RunReset(const ElementScope& scope, MeshLevel level);
/// @p normal written to the selection's corners.
NormalsSaid RunPaste(const ElementScope& scope, MeshLevel level, const Vector3f& normal);

/// Where Aim's handle starts and Rotate's gizmo stands, and how big the
/// selection is: the centre of the corners it names.
struct NormalsFrame {
    bool any = false;
    Vector3f centre{0.0f, 0.0f, 0.0f};
    Vector3f mean{0.0f, 0.0f, 1.0f}; ///< The mean of their normals.
    f32 radius = 0.0f;
};
NormalsFrame FrameOfNormals(const ElementScope& scope, MeshLevel level);

/// What Aim and Rotate would write, without writing it: one line per corner
/// the selection names, for the gesture's preview. Document space.
struct NormalLine {
    Vector3f at;
    Vector3f normal;
    bool custom = false;
    bool selected = false;
};
std::vector<NormalLine> PreviewAim(const ElementScope& scope, MeshLevel level, const AimParams& params);
std::vector<NormalLine> PreviewRotate(const ElementScope& scope, MeshLevel level, const Quaternion& turn);

// ---- Tangents (§9) ----------------------------------------------------------

/// The Tangents button: built for every offered mesh that has UVs and none,
/// and where none is without, the selection's rebuilt (every mesh's with none).
NormalsSaid RunTangents(const ElementScope& scope, MeshLevel level);
/// Its two halves, which Check's rows fix with. The selection's tangents
/// rebuilt, or every offered mesh's with none.
NormalsSaid RunRebuildTangents(const ElementScope& scope, MeshLevel level);
/// Tangents for every offered mesh that has UVs and none.
NormalsSaid RunBuildTangents(const ElementScope& scope);

// ---- What the view and the panel read ----------------------------------------

/// Per offered mesh (document index), the edges of its view that are hard.
std::vector<std::vector<u32>> HardEdges(const ElementScope& scope);

enum class TangentState : u8 { UpToDate, Missing, NoUvs, Classic };

/// The numbers the panel's cards show, over the views as they stand.
struct NormalsStatus {
    u32 meshes = 0;
    u32 adopted = 0;
    u32 groups = 0;
    u32 hardEdges = 0;
    u32 custom = 0;
    u32 weightings[wem::geom::shading::kWeightingCount] = {0, 0, 0, 0};
    u32 tangentsUnbuilt = 0; ///< Meshes with UVs and no tangents: what @ref RunTangents builds.
    bool normalMaps = false; ///< A material of the model samples a normal map.
    TangentState tangents = TangentState::UpToDate;
    /// Per offered mesh, per face of its view: its smooth group, 0 for a
    /// polygon alone. Empty for a mesh with no view.
    std::vector<std::vector<u32>> groupOf;
    /// Per offered mesh, per face: 1 where its tangents' `w` is negative.
    std::vector<std::vector<u32>> mirrored;
};
/// What they are of.
struct NormalsStatusKey {
    u32 generation = 0;
    std::vector<u32> meshes; ///< `NormalsMeshes`: a large mesh's view joins some frames later.
    bool operator==(const NormalsStatusKey&) const = default;
};
/// Of the document as it stands: a command's.
const NormalsStatus& StatusOf(const ElementScope& scope);
/// For what is drawn every frame: the last ones, while the next are worked out
/// beside the frame.
Shown<NormalsStatusKey, NormalsStatus> LatestStatus(const ElementScope& scope);

/// What anything read through the views is good for: the session's generation
/// and which meshes have a view. The views are built over several frames, a
/// large mesh's last, so the generation alone leaves a first reading stale.
u32 ViewsStamp(const ElementScope& scope);

/// One line per fan of the selection (of everything with none selected), up
/// to @p most; `tangents` draws the tangent instead. Document space.
std::vector<NormalLine> NormalLines(const ElementScope& scope, MeshLevel level, bool tangents, u32 most,
                                    bool& capped);

/// The normal of the first corner @p element of @p mesh names at @p level.
bool NormalOf(const ElementScope& scope, MeshLevel level, u32 mesh, u32 element, Vector3f& out);

// ---- Selection ----------------------------------------------------------------

/// Every hard edge selected, at the Edge level. Returns how many.
u32 SelectHardEdges(const ElementScope& scope);
/// The smooth groups of the selected polygons selected whole. Returns how many
/// polygons that is.
u32 SelectGroups(const ElementScope& scope);
/// The faces of the smooth group polygon @p face of @p mesh is in, per mesh:
/// what a double-click on it takes.
std::vector<std::vector<u32>> GroupOfFace(const ElementScope& scope, u32 mesh, u32 face);

// ---- Check (§10) ----------------------------------------------------------------

enum class NormalsRow : u8 {
    Broken,
    Seams,
    InsideOut,
    TangentsMissing,
    TangentsBroken,
    TangentsMirrored,
    FaintHard,
    Backwards,
    Custom,
    Count,
};

struct NormalsProblem {
    NormalsRow row = NormalsRow::Broken;
    u32 count = 0;
    bool note = false; ///< A row shipped models show too: grey, and not a problem.
    /// What Select takes, per offered mesh, at `level`.
    MeshLevel level = MeshLevel::Polygon;
    std::vector<std::vector<u32>> found;
};

/// What the rows are of.
struct NormalsProblemsKey {
    u32 generation = 0;
    std::vector<u32> meshes; ///< `NormalsMeshes`: a large mesh's view joins some frames later.
    f32 faintAngle = 0.0f;
    bool operator==(const NormalsProblemsKey&) const = default;
};
/// Every row, in the panel's order, of the document as it stands: a command's.
const std::vector<NormalsProblem>& NormalsProblems(const ElementScope& scope);
/// The same result for what is drawn every frame: the last one, while the next
/// is worked out beside the frame.
Shown<NormalsProblemsKey, std::vector<NormalsProblem>> LatestNormalsProblems(const ElementScope& scope);
/// A row's elements selected at its level. Returns how many.
u32 SelectProblem(const ElementScope& scope, const NormalsProblem& problem);
/// A row's fix, run on its own elements: Reset, Flip, Build, Rebuild or Soften.
NormalsSaid FixProblem(const ElementScope& scope, NormalsRow row);
/// `edit.normals.check.<row>`.
const char* NormalsRowKey(NormalsRow row);

} // namespace whiteout::flakes::edit
