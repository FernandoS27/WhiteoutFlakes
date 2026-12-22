#pragma once

// The soft selection's controls that stand in two places: the panel's section
// (`MeshPanel::BuildSoftSection`) and the ribbon toggle's menu
// (EDIT_MODE_MODELLING_DESIGN.md §5.8).

#include "edit/soft_selection.h"

namespace whiteout::flakes::mesh_soft {

/// Every falloff in a combo or a popup, its curve drawn before its name and
/// what it is for in its tooltip. True when one was picked.
bool FalloffRows(edit::SoftFalloff& falloff);

} // namespace whiteout::flakes::mesh_soft
