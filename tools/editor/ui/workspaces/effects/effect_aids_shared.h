#pragma once

// What effect_aids.cpp and effect_aids_sc2.cpp share.

#include "gfx/gfx.h"

#include <imgui.h>

#include <cstdint>

namespace whiteout::flakes::effect_ui {

inline const ImVec4 kWarn(0.95f, 0.65f, 0.35f, 1.0f);

inline ImTextureID Id(gfx::TextureHandle texture) {
    return static_cast<ImTextureID>(static_cast<std::uint64_t>(texture));
}

} // namespace whiteout::flakes::effect_ui
