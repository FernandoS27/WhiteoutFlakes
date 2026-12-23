#pragma once

// The kinds of object a handle names (handle_table.h), apart from the table so
// that a header holding a kind does not take the table with it.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::edit {

enum class HandleKind : u8 { Node, Mesh, Material, Texture, Clip, Count };

} // namespace whiteout::flakes::edit
