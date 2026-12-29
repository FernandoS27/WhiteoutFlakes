#pragma once

// Shared ImGui style for the WhiteoutFlakes hosts (editor + Max plugin).
// Mirrors the "Dark Ruda" theme (Raikiri / ImThemes) used by WhiteoutTex so
// the three companion tools render with the same look.

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ImVec4;

namespace whiteout::flakes {

// The interface's grounds (Preferences > Themes in the viewer). Midnight is the
// "Dark Ruda" above, Carbon the same blues on black, and Light the same blues
// on a pale ground.
enum class InterfaceTheme : unsigned char { Midnight, Carbon, Light };
inline constexpr InterfaceTheme kInterfaceThemes[] = {InterfaceTheme::Midnight, InterfaceTheme::Carbon,
                                                      InterfaceTheme::Light};

// A theme as the settings file names it, and back. Midnight was `dark` while it
// was the only dark one, and that name still finds it; one no theme has is none.
const char* InterfaceThemeKey(InterfaceTheme theme);
std::optional<InterfaceTheme> InterfaceThemeFromKey(std::string_view key);

// Applies the theme to the current ImGui context: the sizes, and Midnight's
// colours. Call once after ImGui::CreateContext() and before
// NewFrame.
void ApplyImGuiTheme();

// The colours alone, so it can be called again at any time: the sizes are
// scaled once (ApplyImGuiDpiScale) and are not this function's to set.
void ApplyInterfaceTheme(InterfaceTheme theme);
// The one last applied: Midnight until another is.
InterfaceTheme ActiveInterfaceTheme();
// A theme's colour for a style slot (an ImGuiCol_), whether or not it is the
// one in use: what a picture of the theme is drawn with. Needs no context.
ImVec4 InterfaceColor(InterfaceTheme theme, int slot);

// The menu bar's background in the interface in use, as 8-bit RGB. The OS
// title bar is tinted to it so the window chrome runs into the menu strip.
std::array<unsigned char, 3> MenuBarBgRgb();

// What a host adds to the bundled fonts' fixed ranges.
struct FontExtras {
    // Folders (UTF-8) whose `*.ini` catalogs name the glyphs to bake: the
    // viewer's `lang/` and its packs folder. Han and Hangul are too many to bake
    // whole, so the atlas holds the ones a catalog uses.
    std::vector<std::string> catalogDirs;
    // Called last while the atlas is built, to merge sources of the host's own:
    // the viewer's shaped text (text_shaping.h). @p unitScale is the script
    // fonts' pixels per font unit per pixel of font size, as they are merged.
    std::function<void(float unitScale)> addSources;
};

// Rebuilds the font atlas at the host's monitor DPI scale and reapplies the
// scaled style sizes. `fontsDir` (UTF-8) is a directory holding the bundled
// fonts: Noto Sans SC and KR, then Source Sans 3 and the Noto script fonts
// (Armenian, Georgian, Thai, Devanagari, Arabic, Hebrew) over whole blocks.
// When they're present the atlas covers every UI language and the scripts a
// language pack can be written in; otherwise it falls back to the embedded
// Latin-only Roboto. The engine ImGui renderer bakes one static atlas, so
// every range is pre-baked here. Call once after ApplyImGuiTheme() —
// ScaleAllSizes is not idempotent.
//
// `rasterDensity` is framebuffer pixels per display unit, apart from `scale`:
// 2 on a Retina Mac, whose window is measured in points. Glyphs rasterise that
// much finer while their metrics stay those of `scale`.
void ApplyImGuiDpiScale(float scale, const std::string& fontsDir = "", const FontExtras& extras = {},
                        float rasterDensity = 1.0f);

// Bakes the fonts again as the last ApplyImGuiDpiScale did, at its scale,
// density and from its folders, so a catalog written since is baked too; the
// style is left as it is. Only between frames, when Dear ImGui leaves the atlas
// unlocked, and the host then packs what else it keeps in the atlas and uploads
// it anew.
void RebuildFontAtlas();

// The characters of @p utf8 the atlas left out that one of its fonts has:
// what RebuildFontAtlas would bake, once a catalog holding them is in a folder
// it reads. Sorted, each once. Reads the bake and never loads into it.
std::vector<unsigned> MissingGlyphs(std::string_view utf8);

// The characters of @p utf8 no font of the atlas has, which draw as '?' however
// it is baked: a script none of the bundled fonts covers. Control and format
// characters (joiners, direction marks) are left out, as they draw nothing.
// Sorted, each once.
std::vector<unsigned> UndrawableGlyphs(std::string_view utf8);

// The scale the last ApplyImGuiDpiScale applied, 1 before it has run. For the
// pixel constants a host keeps OUTSIDE ImGui's style — a gizmo's radius, a
// pick tolerance — which ScaleAllSizes never reaches: without it a 7 px pick
// radius on a 200 % panel is a 3.5 px one.
float ImGuiDpiScale();

} // namespace whiteout::flakes
