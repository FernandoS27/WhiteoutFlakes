#pragma once

// ============================================================================
// Live symmetry (EDIT_MODE_SYMMETRY_DESIGN.md §5): a mesh kept mirrored, or
// alike all round a line, while it is edited, as 3ds Max's Symmetry over an
// Editable Poly keeps it.
//
// The document always holds the whole mesh, the source's elements first and
// each copy's after them. A tool runs on the source's selection and its copies
// alike, so the preview is of both halves; and each geometry entry is made
// symmetric from the source as it is committed (`KeepSymmetric`), so the halves
// never part, whatever a tool did.
//
// The session's rows say which meshes have it on. Each mesh's own record,
// `Mesh::symmetry`, follows them, and is what a `.wem` saves and opens with.
// ============================================================================

#include "edit/element_selection.h"
#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/model.h>

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// Per mesh, in `EditSession::State`: its setting, and its layout as last read
/// from the document. The journal's entries set it, and nothing else does.
struct LiveSymmetry {
    struct Row {
        std::shared_ptr<const SymmetrySetting> setting;
        wem::geom::SymmetryLayout layout; ///< Empty when the mesh is not laid out by it.
        u32 readAt = ~0u;                 ///< The mesh's topology counter it was read at.
        /// The form where the mesh stands now, as a layout last read it.
        std::optional<wem::geom::SymmetryForm> form;
    };
    std::vector<Row> meshes;
    /// An edit left a mesh the mode could not keep, and turned it off: said
    /// once by the host, which clears it.
    bool lost = false;
};

/// @p mesh's setting; null with the mode off.
std::shared_ptr<const SymmetrySetting> SymmetryOf(EditSession& session, u32 mesh);
/// Whether any mesh has it on.
bool AnySymmetry(EditSession& session);
/// Its form as it stands now: another workspace may have moved the whole mesh.
/// Null with the mode off.
const wem::geom::SymmetryForm* SymmetryFormOf(EditSession& session, u32 mesh);
/// The setting that mirrors in one plane: @p axis's through the origin, or the
/// one at @p origin facing @p normal, with the source on its near side or, not
/// @p fromPositive, its far one.
SymmetrySetting SymmetryAbout(u32 axis, bool fromPositive, const Vector3f& origin = {}, const Vector3f& normal = {});
/// Whether two settings make the same mesh of one.
bool SameSymmetry(const SymmetrySetting& a, const SymmetrySetting& b);
/// Where @p mesh's copies lie in the document. Null with the mode off, and while
/// a tool's plan has the mesh out of the layout.
const wem::geom::SymmetryLayout* SymmetryLayoutOf(EditSession& session, u32 mesh);
/// The same, read off @p document: @p mesh as a tool has just written it back.
std::optional<wem::geom::SymmetryLayout> SymmetryIn(EditSession& session, u32 mesh, const wem::Mesh& document);

/// Each plane's bone map, for `geom::PlanSymmetrize`, Skin's own, so the two
/// agree on what mirrors what; none when the skin stays.
std::vector<std::vector<u32>> BoneMirrorsOf(const wem::Model& model, const SymmetrySetting& setting);

/// Whether an element of @p set has a point on a seam of @p layout.
bool MeetsSeam(const wem::Mesh& mesh, const wem::geom::SymmetryLayout& layout, const wem::geom::ElementSet& set);
/// @p plan's motions on the copies of @p document, which is @p mesh, turned to
/// mirror the source's. Nothing with the mode off.
void MirrorPlan(EditSession& session, u32 mesh, const wem::Mesh& document, wem::geom::ModelPlan& plan);
/// The faces of @p view, which is @p mesh, that are copies: by the layout, or,
/// while a tool's plan has the mesh out of it, by the side they are on. Empty
/// with the mode off.
std::vector<u8> CopyFaces(EditSession& session, u32 mesh, const wem::Mesh& view);
/// @p selection without the copies' elements, by @p layout.
void KeepSource(ElementSelection& selection, const wem::Mesh& mesh, const wem::geom::SymmetryLayout& layout);

/// @p made, a finished edit of @p mesh, made symmetric from its source, as the
/// commit will make it: by @p form, or by the one it has when null. False with
/// the mode off, and when nothing is on the source's side: @p made is then as it
/// was.
bool Resymmetrize(EditSession& session, u32 mesh, wem::Mesh& made, const wem::geom::SymmetryForm* form = nullptr);

/// Every mesh @p edit changed that has the mode on made symmetric again from
/// its source, in the document and in the entry, with the entry's selection
/// kept to the source. The form goes with a move of the whole mesh. The entry
/// turns the mode off for a mesh that was no longer in the layout it began
/// from, and for one left with nothing on the source's side. The session calls
/// it on every geometry entry it commits. True when it changed a mesh.
bool KeepSymmetric(EditSession& session, MeshGeometryEdit& edit);
/// The settings @p edit turned on, off or moved, stepped @p forward.
void FollowSymmetry(EditSession& session, const MeshGeometryEdit& edit, bool forward);

/// The mode turned on for each mesh the document says has it, as a session
/// opens on it. Off, and the record dropped, for one whose copies are not where
/// that has them: another program edited it.
void OpenSymmetry(EditSession& session);
/// Each mesh's record made its row's, and none where the mode is off: a step
/// puts back a mesh as it was held, and adds copies of others, whose records
/// are of another time or mesh. The meshes whose record changed.
std::vector<u32> RecordSymmetry(EditSession& session);

} // namespace whiteout::flakes::edit
