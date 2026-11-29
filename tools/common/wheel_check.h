#pragma once

// A wheel item's toggle state, apart from the wheel that draws it (imgui_wheel.h),
// so a ring's rows can be built in edit/ without Dear ImGui.

#include "whiteout/flakes/types.h"

namespace whiteout::flakes::tools {

/// Whether an item is a toggle, and if so which way it is thrown. `None` draws
/// nothing at all, so a ring of plain commands is untouched by this existing.
enum class WheelCheck : u8 { None, Off, On };

} // namespace whiteout::flakes::tools
