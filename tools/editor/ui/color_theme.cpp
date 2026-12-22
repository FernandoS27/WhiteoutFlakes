#include "ui/color_theme.h"

#include <cmath>
#include <iterator>

namespace whiteout::flakes::ui {

namespace {

constexpr Rgba Hex(u32 rgb) {
    return {static_cast<f32>((rgb >> 16) & 0xFFu) / 255.0f, static_cast<f32>((rgb >> 8) & 0xFFu) / 255.0f,
            static_cast<f32>(rgb & 0xFFu) / 255.0f, 1.0f};
}

struct Entry {
    const char* key;
    ThemeColors colors;
};

// In `ColorTheme`'s order. Each of the last three was picked under a
// simulation of its eye (Machado, Oliveira and Fernandes 2009) for the widest
// gap between its closest two colours, and then for a look of its own:
//
// - Daybreak. A protanope sees red dark, so the warm colour is an orange and
//   stops short of red; it parts from the yellow by being the darker of two
//   yellows, and from the blue by hue.
// - Ember. A deuteranope sees red at its full brightness, so the warm colour
//   can go on to a brick red, which that eye parts from a strong yellow by
//   being both darker and duller.
// - Coral. A tritanope keeps red against teal and loses blue against green and
//   yellow against pink, so the three are a crimson, a teal, and a shell pink
//   that is the crimson's hue a long way lighter.
//
// A selection and a hover are opposite hues in those three, an orange or a
// rose against a pale blue or aqua: the pair every one of those eyes keeps.
//
// The axes are the kinds' three colours but in Traditional, whose gizmo had a
// softer red, green and blue of its own. The handle in hand has to part from
// all three and from an idle handle's grey-white, which in the last three
// themes leaves a pink: the three colours already span what that eye tells
// apart, so it is the handle's weight that says it first.
//
// The nodes: Traditional's are the inks the viewer had. Aurora's rig is cool,
// a periwinkle bone beside a mauve helper and a sky attachment, under a rose
// selection. In the last three the states are the brightest things drawn and
// the kinds sit under them in brightness, a warm bone, a grey helper and a
// deeper blue or teal attachment, since both ends of the hue that eye keeps
// are the states'.
//
// The marks on icons: the key colours, moved only as far as each has to be to
// part from the ink beside it, from the other two and from the button, on a
// dark ground and on a pale one (ICON_ART_DIRECTION.md section 4). Daybreak,
// Ember and Coral turn brown on a pale ground, where a yellow cannot be seen.
constexpr Rgba kChrome = {0.0f, 0.0f, 0.0f, 0.0f};

constexpr Entry kThemes[] = {
    {"aurora",
     {Hex(0x5CC4FF), Hex(0x2DE0B0), Hex(0xBE8CFF), Hex(0xFF7AD1), Hex(0xB6FFE0),
      {Hex(0x5CC4FF), Hex(0x2DE0B0), Hex(0xBE8CFF)}, Hex(0xFFD65C), Hex(0x2DE0B0),
      {Hex(0xB2C4FF), Hex(0xAE96A2), Hex(0x3FBFEA), Hex(0xCCC8A0), Hex(0xE8BE5C), Hex(0xF09646), Hex(0xFF4830),
       Hex(0x9A7CF0), Hex(0xF0E25C), Hex(0x6ED478), Hex(0x6E8CE0), Hex(0xAABE6E), Hex(0xECA096), Hex(0x808AA8),
       Hex(0x606268), Hex(0xFF7AD1), Hex(0xB6FFE0), Hex(0xFFC2EA)},
      {Hex(0x2DE0B0), Hex(0x5CC4FF), Hex(0xBE8CFF)}, {Hex(0x31805D), Hex(0x0F799D), Hex(0x905EB1)},
      {&MarkColors::adjust, &MarkColors::add, &MarkColors::remove}}},
    {"traditional",
     {{0.90f, 0.25f, 0.22f, 1.0f},
      {0.30f, 0.80f, 0.30f, 1.0f},
      {0.30f, 0.50f, 0.95f, 1.0f},
      {1.0f, 0.55f, 0.1f, 1.0f},
      {1.0f, 0.85f, 0.35f, 1.0f},
      {Hex(0xE25C5C), Hex(0x70CC74), Hex(0x6896EC)}, Hex(0xFFD65C), kChrome,
      {Hex(0xCDCFD8), Hex(0x9E948A), Hex(0x5CD2E2), Hex(0xCCC8A0), Hex(0xE8BE5C), Hex(0xF09646), Hex(0xFF4830),
       Hex(0xBE82EB), Hex(0xF0E25C), Hex(0x6ED478), Hex(0x5AC8DC), Hex(0xD278BE), Hex(0xECA096), Hex(0x9698A2),
       Hex(0x606268), Hex(0xFF9628), Hex(0xFFF2AA), Hex(0xFFC260)},
      {Hex(0x4CCC4C), Hex(0x5F8EF3), Hex(0xF45248)}, {Hex(0x208523), Hex(0x4571D4), Hex(0xD4312C)},
      {&MarkColors::remove, &MarkColors::add, &MarkColors::adjust}}},
    {"daybreak",
     {Hex(0x74C0FF), Hex(0xD86C0A), Hex(0xFFFAB3), Hex(0xFFC02E), Hex(0x86D4FF),
      {Hex(0x74C0FF), Hex(0xD86C0A), Hex(0xFFFAB3)}, Hex(0xFF8A96), Hex(0x74C0FF),
      {Hex(0xBCB8AC), Hex(0x7C7E86), Hex(0x3F86E0), Hex(0xD6D0A0), Hex(0xA89650), Hex(0xD08A2C), Hex(0xA8601A),
       Hex(0x8E78D0), Hex(0xD8D27C), Hex(0x5C9AA0), Hex(0x6C8CB8), Hex(0x8A7A9C), Hex(0xC09C88), Hex(0x8C8A84),
       Hex(0x54565C), Hex(0xFFC02E), Hex(0x86D4FF), Hex(0xFFE39A)},
      {Hex(0xFFFAB3), Hex(0x74C0FF), Hex(0xDD7014)}, {Hex(0x707515), Hex(0x0177AA), Hex(0x8C2E00)},
      {&MarkColors::adjust, &MarkColors::remove, &MarkColors::add}}},
    {"ember",
     {Hex(0x6ECBFF), Hex(0xC4564A), Hex(0xFFEC3D), Hex(0xFF9A1F), Hex(0x8CCBFF),
      {Hex(0x6ECBFF), Hex(0xC4564A), Hex(0xFFEC3D)}, Hex(0xFFA5A5), Hex(0x6ECBFF),
      {Hex(0xBCB8AC), Hex(0x7C7E86), Hex(0x3F86E0), Hex(0xD6D0A0), Hex(0xB8A450), Hex(0xC4564A), Hex(0x8E3A30),
       Hex(0x8E78D0), Hex(0xE6DC5A), Hex(0x5C9AA0), Hex(0x6C8CB8), Hex(0x8A7A9C), Hex(0xC09C88), Hex(0x8C8A84),
       Hex(0x54565C), Hex(0xFF9A1F), Hex(0x8CCBFF), Hex(0xFFCF94)},
      {Hex(0xFFEC3D), Hex(0x6ECBFF), Hex(0xCF7474)}, {Hex(0x7B7106), Hex(0x237998), Hex(0xA1475F)},
      {&MarkColors::adjust, &MarkColors::remove, &MarkColors::add}}},
    {"coral",
     {Hex(0xCF2E4A), Hex(0x2BB8C2), Hex(0xFFE3D0), Hex(0xFF5C7A), Hex(0x7CF0E8),
      {Hex(0xCF2E4A), Hex(0x2BB8C2), Hex(0xFFE3D0)}, Hex(0xFF78E1), Hex(0x2BB8C2),
      {Hex(0xBEBCB6), Hex(0x7E7488), Hex(0x2E9AA6), Hex(0xD8D29C), Hex(0xB89078), Hex(0xB0483A), Hex(0xD8786A),
       Hex(0xA078B8), Hex(0xE6D2BE), Hex(0x3C7C74), Hex(0x6AA6B2), Hex(0x8C6A82), Hex(0xD49A92), Hex(0x8A8890),
       Hex(0x54565C), Hex(0xFF5C7A), Hex(0x7CF0E8), Hex(0xFFB0BE)},
      {Hex(0xDDB8A5), Hex(0x2BB8C2), Hex(0xF25451)}, {Hex(0x80602A), Hex(0x067E85), Hex(0xD32D4A)},
      {&MarkColors::remove, &MarkColors::adjust, &MarkColors::add}}},
};
static_assert(std::size(kThemes) == std::size(kColorThemes));

ColorTheme s_active = ColorTheme::Aurora;

} // namespace

const ThemeColors& ColorsOf(ColorTheme theme) {
    return kThemes[static_cast<usize>(theme)].colors;
}

ColorTheme ActiveColorTheme() {
    return s_active;
}

void SetColorTheme(ColorTheme theme) {
    s_active = theme;
}

const ThemeColors& Colors() {
    return ColorsOf(s_active);
}

bool ReadsDarkOn(const Rgba& ground) {
    const auto linear = [](f32 v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    const f32 l = 0.2126f * linear(ground.r) + 0.7152f * linear(ground.g) + 0.0722f * linear(ground.b);
    // WCAG's contrast ratio, black's against white's: (l + 0.05) / 0.05 and
    // 1.05 / (l + 0.05).
    return (l + 0.05f) * (l + 0.05f) > 1.05f * 0.05f;
}

const char* ColorThemeKey(ColorTheme theme) {
    return kThemes[static_cast<usize>(theme)].key;
}

std::optional<ColorTheme> ColorThemeFromKey(std::string_view key) {
    for (const ColorTheme theme : kColorThemes)
        if (key == ColorThemeKey(theme))
            return theme;
    return std::nullopt;
}

} // namespace whiteout::flakes::ui
