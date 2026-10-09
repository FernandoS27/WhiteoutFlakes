#pragma once

// ============================================================================
// Recompute Extents: every bound the model states, measured again from the
// buffer (EDIT_MODE_ANIMATIONS_DESIGN.md §12 left it as the follow-up).
//
// Three kinds of bound, and only one is hard:
//
// - the rest pose's, for each mesh and section: the union of its vertex
//   positions (`Mesh::recomputeBounds`, WEM's own definition);
// - each animation's (`Clip::bounds`, MDX's sequence extent): the union of the
//   posed mesh across the whole animation, geosets the animation hides left
//   out. WEM cannot derive it because it has no evaluator; the host sampler is
//   one, held to the renderer (A1), so the vertices are skinned here with its
//   matrices;
// - the model's: every animation's together.
//
// Held to the Reforged footman's shipped extents: every geoset agrees to the
// hundredth, as the model does on four of its six sides, and most of its 27
// animations agree to a few hundredths. Where one differs ours is the wider —
// Attack 2 by the whole of a sword swing the shipped box stops short of — and
// no shipped box reaches past ours by more than 0.05, so a bound here errs
// wide if anything, never narrow.
//
// Every export of the buffer runs it first (edit_document.h), so a file never
// carries a box from before the edits it holds.
//
// Device-free.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/document.h>

#include <vector>

namespace whiteout::flakes::edit {

namespace wem = ::whiteout::models::wem;

/// Every bound Recompute Extents writes, where the document keeps it.
struct ModelExtents {
    wem::Extent document;
    wem::Extent model;
    std::vector<wem::Extent> meshes;
    std::vector<std::vector<wem::Extent>> sections; ///< Per mesh.
    /// One per `Document::clips` entry. Only the model's animations are
    /// measured; a global loop has no extent in MDX, and keeps what it had.
    std::vector<wem::Extent> clips;
};

/// What @p document states for @p model now.
ModelExtents ReadExtents(const wem::Document& document, u32 model);

/// Whether @p extent says anything: all zeros is what "no bound" is stored as.
bool HasVolume(const wem::Extent& extent);

/// The step: every bound before and after. Whole sets rather than the ones
/// that moved, because the set is a few hundred bytes.
struct ExtentEdit {
    ModelExtents before;
    ModelExtents after;
    /// Bit for bit: a recompute of extents that are already current changes
    /// nothing, and is never journalled.
    bool empty() const;
};
void Undo(wem::Document& document, const ExtentEdit& edit, u32 model);
void Redo(wem::Document& document, const ExtentEdit& edit, u32 model);

/// The union of @p model's posed mesh across @p clip: sampled at every key
/// inside the animation and at least once per 30 fps frame, each vertex skinned
/// by the host sampler's matrices. A section counts at the samples where the
/// renderer draws it (`SectionDrawn`), as Blizzard's own extents count it. A
/// global loop is read at the same time as the animation, from 0, which is
/// where a fresh play starts it. An empty extent when nothing is drawn.
wem::Extent PosedExtent(const wem::Document& document, u32 model, u32 clip);

/// Recompute @p model's extents in @p document and return the step, for
/// `EditSession::Commit`. The model's bound is the union of its animations',
/// or its rest pose's when it has none; the document's, the union of its
/// models'.
ExtentEdit RecomputeExtents(wem::Document& document, u32 model);

} // namespace whiteout::flakes::edit
