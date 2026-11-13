#pragma once

#include "edit/normal_edits.h"

#include <string>

namespace whiteout::flakes::edit::commands {

/// What a Normals command said, in English whatever the user's language: the
/// catalog's sentence with its numbers in.
std::string NormalsText(const NormalsSaid& said);

} // namespace whiteout::flakes::edit::commands
