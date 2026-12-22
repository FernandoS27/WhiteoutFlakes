#include "icon_paint.h"

#include "imgui_palette.h"

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::ui {

namespace {

constexpr usize kRoles = static_cast<usize>(IconRole::Count);

// Aurora's, as ui/color_theme.cpp has them: a host with no themes of its own
// (the Max plugin) wears these.
constexpr ImU32 kAdd = IM_COL32(0x2D, 0xE0, 0xB0, 255);
constexpr ImU32 kAdjust = IM_COL32(0x5C, 0xC4, 0xFF, 255);
constexpr ImU32 kRemove = IM_COL32(0xBE, 0x8C, 0xFF, 255);
constexpr ImU32 kAddPale = IM_COL32(0x31, 0x80, 0x5D, 255);
constexpr ImU32 kAdjustPale = IM_COL32(0x0F, 0x79, 0x9D, 255);
constexpr ImU32 kRemovePale = IM_COL32(0x90, 0x5E, 0xB1, 255);

IconMarks s_marks = {{0, kAdd, kAdjust, kRemove, kAdjust, kAdd, kRemove},
                     {0, kAddPale, kAdjustPale, kRemovePale, kAdjustPale, kAddPale, kRemovePale}};
bool s_coloured = true;

/// @p col at the alpha of @p ink, which carries a button's fade.
ImU32 AsStrongAs(ImU32 col, ImU32 ink) {
    return (col & ~IM_COL32_A_MASK) | (ink & IM_COL32_A_MASK);
}

bool Pale(ImU32 ground) {
    return Luminance(ImGui::ColorConvertU32ToFloat4(ground)) > 0.18f;
}

/// The even size nearest @p pixels at 100 %, where a button is 21 pixels high.
f32 Even(f32 pixels) {
    return std::max(8.0f, 2.0f * std::floor(ImGui::GetFrameHeight() * pixels / 42.0f + 0.5f));
}

} // namespace

void SetIconMarks(const IconMarks& marks) {
    s_marks = marks;
}

void SetColouredIcons(bool on) {
    s_coloured = on;
}

bool ColouredIcons() {
    return s_coloured;
}

IconPaint::IconPaint(ImU32 ink) : IconPaint(InkOn(ImGui::GetColorU32(ImGuiCol_WindowBg), ink)) {}

IconPaint IconPaint::InkOn(ImU32 ground, ImU32 ink) {
    IconPaint paint;
    paint.ink = ink;
    // Solid, not see-through: crossing lines must not darken where they meet.
    // A pale ground takes a little more ink to look half way.
    paint.quiet = AsStrongAs(
        Toward(ground | IM_COL32_A_MASK, ink | IM_COL32_A_MASK, Pale(ground) ? 0.55f : 0.5f), ink);
    std::fill(std::begin(paint.mark), std::end(paint.mark), ink);
    return paint;
}

IconPaint IconPaint::On(ImU32 ground, ImU32 ink) {
    IconPaint paint = InkOn(ground, ink);
    if (!s_coloured)
        return paint;
    const ImU32* marks = Pale(ground) ? s_marks.light : s_marks.dark;
    for (usize r = 1; r < kRoles; ++r)
        paint.mark[r] = AsStrongAs(marks[r], ink);
    return paint;
}

IconPaint IconPaint::Between(const IconPaint& a, const IconPaint& b, f32 t) {
    IconPaint paint;
    paint.ink = Toward(a.ink, b.ink, t);
    paint.quiet = Toward(a.quiet, b.quiet, t);
    for (usize r = 0; r < kRoles; ++r)
        paint.mark[r] = Toward(a.mark[r], b.mark[r], t);
    return paint;
}

IconPaint IconPaint::Faded(f32 alpha) const {
    const auto fade = [alpha](ImU32 col) {
        const f32 a = static_cast<f32>(col >> IM_COL32_A_SHIFT) * std::clamp(alpha, 0.0f, 1.0f);
        return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a + 0.5f) << IM_COL32_A_SHIFT);
    };
    IconPaint paint;
    paint.ink = fade(ink);
    paint.quiet = fade(quiet);
    for (usize r = 0; r < kRoles; ++r)
        paint.mark[r] = fade(mark[r]);
    return paint;
}

f32 IconSmall() {
    return Even(16.0f);
}

f32 IconLarge() {
    return Even(24.0f);
}

} // namespace whiteout::flakes::ui
