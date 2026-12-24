#pragma once

// What EditService's files under edit/host/ share: the helpers more than one of
// them calls. Each is defined beside the code it serves.

#include "documents/document.h"
#include "edit/anim_sample.h"
#include "whiteout/flakes/types.h"

#include <whiteout/models/wem/profile.h>

#include <filesystem>
#include <string>

namespace whiteout::flakes::renderer::model {
struct Actor;
} // namespace whiteout::flakes::renderer::model

namespace whiteout::flakes {

/// The file the session writes beside, or empty.
std::filesystem::path BesideFile(const edit::EditSession& session, const DocumentState& state);
/// The drawn map's node half for the actor already up, which the pose feed
/// names renderer nodes through: entering a workspace does not always rebuild.
void StampNodeMap(DocumentState& state);
/// The status line of a profile entered.
std::string EnteredLine(::whiteout::models::wem::ProfileId profile);
/// The Workshop's Soft Body is the tool up; it rests the model on no clip; and when it
/// poses the model.
bool SoftToolUp(const DocumentState& state);
bool SoftToolRests(const DocumentState& state);
edit::PoseTime SoftToolTime(const DocumentState& state);
/// Whether the actor plays the pose stages baked into its tracks, and whether
/// the model has one to play.
bool BakesStages(const DocumentState& state);
bool PlaysStages(const DocumentState& state);
/// Whether @p actor's own rigid stage waits for the editor's bodies.
bool NativeBodiesHeld(const renderer::model::Actor& actor);

} // namespace whiteout::flakes
