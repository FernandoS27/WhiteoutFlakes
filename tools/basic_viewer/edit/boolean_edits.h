#pragma once

// ============================================================================
// Mesh ▸ Boolean (EDIT_MODE_BOOLEAN_DESIGN.md §5): the open tool and its
// commits, device-free. The host (`ui/boolean_tool`) picks the operands, moves
// them and draws; this captures the meshes, works the result out (on any
// thread), shows it in the document and journals it as one step.
//
// The tool is a host gesture (`EditSession::HostGesture`): Settle applies it,
// Undo cancels it, and the document holds the preview while it is open.
// ============================================================================

#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/boolean.h>

#include <memory>
#include <optional>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

/// Where the operands' faces go (Q3): by the operand's material, or always one way.
enum class BooleanFaces : u8 {
    Auto, ///< An operand with no material of its own, or the target's, joins it.
    Join,
    Own,
};

/// What the tool was asked: the meshes, and the caddy's settings.
struct BooleanSetup {
    std::vector<u32> targets;
    std::vector<u32> operands;
    wem::geom::BooleanOp op = wem::geom::BooleanOp::Subtract;
    BooleanFaces faces = BooleanFaces::Auto;
    bool closeCut = true;
    bool keepOperands = false;
    /// The operands' move since the tool opened, in document space (row vectors).
    Matrix44f move = Matrix44f::identity();
    f32 creaseAngle = 1.047197551f;
};

/// Why the tool did not open or apply, beside the kernel's own refusals.
enum class BooleanBlock : u8 {
    None,
    NoTarget,  ///< Nothing selected to cut.
    NoOperand, ///< Nothing picked to cut with.
    Missing,   ///< A mesh the setup names is not in the model.
    Vertices,  ///< A result would pass a Warcraft III geoset's vertex limit.
};

/// The open tool. Shared between the host and the gesture's callbacks.
struct BooleanGesture {
    bool open = false;
    /// Every target and operand, ascending: its `before`, and its first edit's
    /// prepared copy (`MeshGeometryEdit::Change`). Its `after` is unused.
    std::vector<MeshGeometryEdit::Change> captured;
    /// Parallel: the mesh as prepared when the tool opened, the kernel's input.
    std::vector<std::shared_ptr<const wem::Mesh>> inputs;
    BooleanSetup setup;
    /// What the document shows: the last result written, or none yet.
    std::optional<wem::geom::BooleanResult> shown;
    /// The setup the shown result was worked out for.
    u32 shownSerial = 0;
    /// Moved by every change a new result is wanted for.
    u32 serial = 1;
    /// `Vertices`: the largest count a result would write.
    BooleanBlock block = BooleanBlock::None;
    u32 blockCount = 0;
};

/// A worker's copy of what to work out, so the document may change meanwhile.
struct BooleanJob {
    std::vector<std::shared_ptr<const wem::Mesh>> meshes;
    std::vector<u8> operand;
    wem::geom::BooleanOptions options;
    Matrix44f move = Matrix44f::identity();
    u32 serial = 0;
};

/// Q3's rule for @p setup in @p model: Join when every operand has no material
/// of its own or the first target's, else Own.
wem::geom::OperandFaces FacesFor(const wem::Model& model, const BooleanSetup& setup);

/// @p mesh with every position, normal and tangent carried by @p move.
wem::Mesh MovedMesh(const wem::Mesh& mesh, const Matrix44f& move);

/// Captures @p setup's meshes, each first edit's mesh prepared in place, and
/// opens @p gesture. Nothing is written to the document but the prepare.
BooleanBlock OpenBoolean(EditSession& session, BooleanSetup setup, BooleanGesture& gesture);

/// What a worker is handed for @p gesture as it stands.
BooleanJob JobOf(const EditSession& session, const BooleanGesture& gesture);

/// The kernel over @p job: any thread.
wem::geom::BooleanResult SolveBoolean(const BooleanJob& job);

/// @p result into the document as the preview: targets their result, operands
/// their walls, or nothing when they were used up, or themselves (moved) when
/// it was refused. The vertex limit is checked here.
void ShowBoolean(EditSession& session, BooleanGesture& gesture, wem::geom::BooleanResult result,
                 u32 serial);

/// The shown result journalled as one step: the targets' geometry, the
/// operands used up removed, kept ones where they were moved to. False when
/// there was nothing to apply.
bool ApplyBoolean(EditSession& session, BooleanGesture& gesture);

/// Every mesh put back as it was captured.
void CancelBoolean(EditSession& session, BooleanGesture& gesture);

/// Whether the shown result can be applied: a result, not refused, not blocked.
bool CanApply(const BooleanGesture& gesture);

/// The catalog key of the sentence for what stops @p gesture, or null.
const char* BooleanRefusalKey(const BooleanGesture& gesture);

/// The whole of it at once, for a command: open, solve, show, apply. The
/// result it applied, or the refusal (nothing written).
struct BooleanRun {
    BooleanBlock block = BooleanBlock::None;
    wem::geom::BooleanResult result;
    u32 blockCount = 0;
};
BooleanRun RunBoolean(EditSession& session, const BooleanSetup& setup);

} // namespace whiteout::flakes::edit
