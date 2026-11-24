#pragma once

// ============================================================================
// The option strings of StarCraft II's `Evt_Fade` and `Evt_Light`, as the
// game's handlers read them (sc2.i64 4.8: 0x1005494D0, 0x1007F6280): words
// split on spaces, a run of them one gap. The viewer plays them and the
// editor's forms write them, so both read one grammar.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>

namespace whiteout::flakes::io {

/// `Evt_Fade`'s option: `IN <ms> [curve]`, or `OUT <ms> [AARRGGBB] [curve]`. A
/// first word other than IN is OUT, an empty option a cut to black, and the
/// curve is LIN where none is named.
struct Sc2Fade {
    bool in = false;
    u32 ms = 0;
    u32 argb = 0xFF000000u;
    u8 curve = 0; ///< An index of `kSc2FadeCurves`.
};
inline constexpr const char* kSc2FadeCurves[] = {"LIN", "EXP", "SIN", "SQRT"};
Sc2Fade ParseSc2Fade(std::string_view option);
/// As the shipped files spell one: `OUT 0 FF000000`; LIN is left unsaid.
std::string FormatSc2Fade(const Sc2Fade& fade);

/// `Evt_Light`'s: the light's id, then how many milliseconds the scene takes
/// to blend to it.
struct Sc2LightPick {
    std::string id;
    u32 blendMs = 0;
};
Sc2LightPick ParseSc2Light(std::string_view option);
std::string FormatSc2Light(const Sc2LightPick& light);

} // namespace whiteout::flakes::io
