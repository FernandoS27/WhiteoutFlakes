#pragma once

// What more than one workspace's shot scenarios use (harness/shots/).

#include "ui/viewport_menu.h"
#include "whiteout/flakes/types.h"

#include <string_view>

namespace whiteout::flakes {

namespace edit {
class EditSession;
}

namespace shots {

bool AddSiblingProfileForShot(edit::EditSession& session);
bool ConstrainForShot(edit::EditSession& session);
ViewportMenu::Plate ShotPlate(std::string_view panel);
void ShotShape(edit::EditSession& session, u32 node, std::string_view rest, f32 k);

} // namespace shots

} // namespace whiteout::flakes
