#pragma once

// Shared ImGui style for the WhiteoutFlakes hosts (editor + Max plugin).
// Mirrors the "Dark Ruda" theme (Raikiri / ImThemes) used by WhiteoutTex so
// the three companion tools render with the same look.

#include <array>
#include <string>

struct ImVec4;

namespace whiteout::flakes {

// The interface's two grounds (Preferences > Themes in the viewer). Dark is the
// "Dark Ruda" above; Light is the same blues on a pale ground.
enum class InterfaceTheme : unsigned char { Dark, Light };

// Applies the theme to the current ImGui context: the sizes, and the dark
// interface's colours. Call once after ImGui::CreateContext() and before
// NewFrame.
void ApplyImGuiTheme();

// The colours alone, so it can be called again at any time: the sizes are
// scaled once (ApplyImGuiDpiScale) and are not this function's to set.
void ApplyInterfaceTheme(InterfaceTheme theme);
// The one last applied: Dark until another is.
InterfaceTheme ActiveInterfaceTheme();
// A theme's colour for a style slot (an ImGuiCol_), whether or not it is the
// one in use: what a picture of the theme is drawn with. Needs no context.
ImVec4 InterfaceColor(InterfaceTheme theme, int slot);

// The menu bar's background in the interface in use, as 8-bit RGB. The OS
// title bar is tinted to it so the window chrome runs into the menu strip.
std::array<unsigned char, 3> MenuBarBgRgb();

// Rebuilds the font atlas at the host's monitor DPI scale and reapplies the
// scaled style sizes. `fontsDir` (UTF-8) is a directory holding the bundled
// Noto Sans fonts (NotoSansSC-Medium.ttf + NotoSansKR-Medium.ttf); when they're
// present the atlas covers every UI language (Latin+accents, Cyrillic, CJK,
// kana, Hangul), otherwise it falls back to the embedded Latin-only Roboto.
// The engine ImGui renderer bakes one static atlas, so the CJK ranges are
// pre-baked here. Call once after ApplyImGuiTheme() — ScaleAllSizes is not
// idempotent.
//
// The atlas bakes exactly the glyphs used by the shipped `lang/*.ini` catalogs
// (found next to `fontsDir`). `extraGlyphText` (UTF-8) bakes glyphs from text
// that lives outside the catalogs — e.g. the language-picker endonyms, which
// are hardcoded and can use characters (like 體 in 繁體中文) no translation does.
//
// `rasterDensity` is framebuffer pixels per display unit, apart from `scale`:
// 2 on a Retina Mac, whose window is measured in points. Glyphs rasterise that
// much finer while their metrics stay those of `scale`.
void ApplyImGuiDpiScale(float scale, const std::string& fontsDir = "",
                        const std::string& extraGlyphText = "", float rasterDensity = 1.0f);

// The scale the last ApplyImGuiDpiScale applied, 1 before it has run. For the
// pixel constants a host keeps OUTSIDE ImGui's style — a gizmo's radius, a
// pick tolerance — which ScaleAllSizes never reaches: without it a 7 px pick
// radius on a 200 % panel is a 3.5 px one.
float ImGuiDpiScale();

} // namespace whiteout::flakes
