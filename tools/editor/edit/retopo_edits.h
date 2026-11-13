#pragma once

// ============================================================================
// Retopologize (EDIT_MODE_RETOPOLOGY_DESIGN.md §3): the Mesh level's meshes
// copied for a solve off the UI thread, and the one geometry entry that
// replaces them. The solve never touches the document; the finish writes it
// on the UI thread, after the caller has checked the session did not move.
// ============================================================================

#include "edit/geometry_edits.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/geometry/retopo/retopology.h>

#include <vector>

namespace whiteout::flakes::edit {

class EditSession;
struct ElementTools;

namespace retopo = ::whiteout::models::wem::geom::retopo;

struct RetopoJob {
    std::vector<u32> meshes;  ///< The model's mesh indices, ascending.
    std::vector<wem::Mesh> sources;  ///< Copies, as the document had them.
    std::vector<retopo::RetopoOptions> options; ///< Per mesh: its share of the target.
    retopo::QuantizeSolver solver; ///< Empty: the library's own.
    std::vector<retopo::RetopoResult> results;
    bool cancelled = false;
    f64 seconds = 0.0;

    bool empty() const {
        return meshes.empty();
    }
};

/// What a run did, for the panel's result line.
struct RetopoSummary {
    u32 meshes = 0;     ///< Meshes that came out.
    u32 failed = 0;     ///< Meshes left as they were.
    u32 quads = 0;
    u32 otherFaces = 0;
    u32 irregular = 0;
    u32 piecesKept = 0; ///< Kept as they were: too small, or no try held their shape.
    u32 piecesBroken = 0; ///< Of those, the ones no try held: each folded, tore or lost part of the piece.
    u32 fellBack = 0;     ///< Pieces the patch layout made where the even grid could not.
    u32 floor = 0;      ///< The fewest quads the layouts allowed.
    /// The first failed mesh's reason, `RetopoReport::Failure`.
    retopo::RetopoReport::Failure failure = retopo::RetopoReport::Failure::None;
};

/// The triangles @p meshes draw: what the target is read against.
u32 RetopoTriangles(const wem::Model& model, const std::vector<u32>& meshes);

/// The quads asked for: the tools' target, or half the triangles when it is
/// zero (the size a hand-made retopology of a game model usually lands at).
u32 RetopoTarget(const ElementTools& tools, u32 triangles);

/// The job for @p meshes, the target shared among them by their triangles.
RetopoJob PrepareRetopo(const wem::Model& model, const std::vector<u32>& meshes, const ElementTools& tools,
                        retopo::QuantizeSolver solver);

/// Retopologizes every mesh of @p job; any thread.
void SolveRetopo(RetopoJob& job, const retopo::RetopoControl& control);

/// Writes every mesh that came out into the session's model and returns the
/// entry for them, their selections cleared (their elements are new); empty
/// when none came out. The caller commits it.
MeshGeometryEdit FinishRetopo(EditSession& session, const RetopoJob& job);

RetopoSummary SummarizeRetopo(const RetopoJob& job);

} // namespace whiteout::flakes::edit
