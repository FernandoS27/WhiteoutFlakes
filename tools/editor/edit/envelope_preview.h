#pragma once

// ============================================================================
// The Envelopes tool's preview (EDIT_MODE_SKIN_DESIGN.md §8.2): the weights the
// envelopes give, in the document with no entry yet.
//
// It is a host gesture (`EditSession::HostGesture`), so a saved file is what
// the screen shows: Save, a command or leaving the workspace journals it, Undo
// puts the weights back, and the document counts as unsaved while it is open.
//
// And what typing into the tool's fields makes of an envelope.
// ============================================================================

#include "edit/skin_edits.h"
#include "whiteout/flakes/types.h"

#include <memory>
#include <vector>

namespace whiteout::flakes::edit {

class EditSession;

struct EnvelopePreview {
    /// Every weight as it was before the first write.
    SkinCapture before;
    /// The document it is in, by its session's serial.
    u64 session = 0;
    /// The bone it is of: another primary bone drops it.
    u32 bone = wem::kInvalidNode;
    /// Until it is applied or cancelled, by its owner or by the session.
    bool open = false;
    wem::skinning::SkinResult result;
    /// The meshes it writes, for whoever draws them.
    std::vector<u32> meshes;
};

/// Writes the weights the envelopes give now. Opens @p preview where it is not
/// open; an open one is written over its own weights, so a cancel still
/// reaches what the document held before the first.
void WriteEnvelopePreview(EditSession& session, std::shared_ptr<EnvelopePreview>& preview);

/// One entry for the previewed weights. Nothing where it is not open.
void ApplyEnvelopePreview(EditSession& session, EnvelopePreview& preview);

/// The weights as they were, and no entry.
void CancelEnvelopePreview(EditSession& session, EnvelopePreview& preview);

/// Journals a change of an envelope itself. A commit settles what is open,
/// which would journal the previewed weights as well: an open @p preview is
/// put back before it and written again after.
void CommitEnvelope(EditSession& session, std::shared_ptr<EnvelopePreview>& preview, SkinSetupEdit setup);

/// @p shown with the radii typed over it in @p next, no radius below 0 and no
/// inner one past its outer: the one typed wins and its pair moves with it,
/// from where it stood in @p base when the typing began, so a digit on the way
/// to a number leaves nothing behind.
wem::Envelope TypedEnvelope(const wem::Envelope& base, const wem::Envelope& shown,
                            const wem::Envelope& next);

} // namespace whiteout::flakes::edit
