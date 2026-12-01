#pragma once

// What more than one workspace's shot scenarios use (harness/shots/).

#include "ui/viewport_menu.h"
#include "whiteout/flakes/types.h"

#include <string_view>
#include <vector>

namespace whiteout::flakes {

class ViewerApp;
namespace edit {
class EditSession;
}

namespace shots {

bool AddSiblingProfileForShot(edit::EditSession& session);
bool ConstrainForShot(edit::EditSession& session);
/// @p meshes selected, the first the primary, as the Mesh panel's list leaves a
/// click: the harness has no pointer.
void SelectMeshesForShot(ViewerApp& app, const std::vector<u32>& meshes);
ViewportMenu::Plate ShotPlate(std::string_view panel);
void ShotShape(edit::EditSession& session, u32 node, std::string_view rest, f32 k);

} // namespace shots

} // namespace whiteout::flakes
