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
/// The status line of a profile entered.
std::string EnteredLine(::whiteout::models::wem::ProfileId profile);
/// The Workshop's Soft Body is the tool up; it rests the model on no clip; and when it
/// poses the model.
bool SoftToolUp(const DocumentState& state);
bool SoftToolRests(const DocumentState& state);
edit::PoseTime SoftToolTime(const DocumentState& state);
/// The Physics workspace (and two Workshop tools) on an `.m3` actor: its rigid stage waits.
bool HoldsNativeBodies(const DocumentState& state);
bool NativeBodiesHeld(const renderer::model::Actor& actor);
/// The Mesh workspace is up with an animation's pose chosen.
bool MeshPosed(DocumentState& state);

} // namespace whiteout::flakes
