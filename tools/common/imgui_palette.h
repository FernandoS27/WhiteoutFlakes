#pragma once

// What a widget that draws itself takes from the interface in use (imgui_theme.h)
// where the style has no slot for it: the well a view's marks lie in, a groove,
// and an ink picked for the dark interface as the light one needs it.
//
// All of it is read off the live style, so a host that never leaves Midnight
// draws what it always drew, and none of it needs a source file. "The dark
// interface" below is either of the two, Midnight or Carbon.

#include <imgui.h>

#include <cmath>

namespace whiteout::flakes::ui {

/// How bright a colour is, 0-1, as contrast is measured (WCAG's relative
/// luminance). The alpha is not read.
inline float Luminance(const ImVec4& c) {
    const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * linear(c.x) + 0.7152f * linear(c.y) + 0.0722f * linear(c.z);
}

/// How far two colours of those luminances stand apart, 1-21.
inline float Contrast(float a, float b) {
    return a > b ? (a + 0.05f) / (b + 0.05f) : (b + 0.05f) / (a + 0.05f);
}

/// Whether the interface in use is the light one: its window ground is nearer
/// white than black.
inline bool LightInterface() {
    return Luminance(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg)) > 0.18f;
}

/// @p ink, picked to be read on a dark ground, darkened until it stands
/// @p contrast off a ground of luminance @p ground. The hue and how vivid it
/// is are kept: it is the same light, less of it.
inline ImVec4 InkOnGround(const ImVec4& ink, float ground, float contrast = 4.5f) {
    const float most = (ground + 0.05f) / contrast - 0.05f;
    const float has = Luminance(ink);
    if (has <= most || has <= 0.0f)
        return ink;
    const float k = most / has;
    const auto scaled = [k](float v) {
        const float linear = (v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f)) * k;
        return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    };
    return ImVec4(scaled(ink.x), scaled(ink.y), scaled(ink.z), ink.w);
}

/// An ink picked to be read on the dark interface (a warning's amber, an
/// error's red, a note's green), as the interface in use needs it: itself
/// under the dark one, and darkened to stand off the pale ground under the
/// light one.
inline ImVec4 ChromeInk(const ImVec4& ink) {
    return LightInterface() ? InkOnGround(ink, Luminance(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg))) : ink;
}
inline ImU32 ChromeInk(ImU32 ink) {
    return LightInterface() ? ImGui::ColorConvertFloat4ToU32(ChromeInk(ImGui::ColorConvertU32ToFloat4(ink))) : ink;
}

/// @p a on its way to @p b, opaque where both are: a ground is mixed rather
/// than washed, because the hosts blend in linear light, where a few percent
/// of white over a dark ground comes out several times that.
inline ImU32 Toward(ImU32 a, ImU32 b, float t) {
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 to = ImGui::ColorConvertU32ToFloat4(b);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return ImGui::ColorConvertFloat4ToU32(ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                                                 from.z + (to.z - from.z) * t, from.w + (to.w - from.w) * t));
}

// ---- A list's picked rows ---------------------------------------------------

/// The ground of a row the user picked. The style's own selected-row grey is a
/// shade off the list behind it, which does for one choice in a drop-down and
/// not for a dozen picks to count: this is the accent the hover wears, thinned.
inline ImVec4 PickedRowColor() {
    ImVec4 ground = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
    ground.w = LightInterface() ? 0.8f : 0.36f;
    return ground;
}

/// The ink of a row's quieter words. The style's does not stand off a picked
/// row's ground, so there it goes most of the way to the text's.
inline ImVec4 RowQuietInk(bool picked) {
    const ImVec4 quiet = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    if (!picked)
        return quiet;
    const ImVec4 text = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const auto toward = [](float a, float b) { return a + (b - a) * 0.75f; };
    return ImVec4(toward(quiet.x, text.x), toward(quiet.y, text.y), toward(quiet.z, text.z), 1.0f);
}

// ---- A view's grounds -------------------------------------------------------
// Where a view draws in a colour theme's colours (the timeline's keys, a curve,
// a strip of bars), its ground is dark under either interface: those colours
// are picked to be read on dark, as they are over a model. Under the light
// interface each ground below is Midnight's own, to the byte, so a theme reads
// the same under both (tests/interface_theme_test.cpp).

/// A well: the ground a view's marks lie in.
inline ImU32 WellColor() {
    return LightInterface() ? IM_COL32(17, 24, 27, 255)
                            : Toward(ImGui::GetColorU32(ImGuiCol_WindowBg), IM_COL32_BLACK, 0.38f);
}
/// Text and rules on a well, and the quiet of the two: the interface's own
/// inks under the dark one.
inline ImU32 WellInk() {
    return LightInterface() ? IM_COL32(242, 244, 249, 255) : ImGui::GetColorU32(ImGuiCol_Text);
}
inline ImU32 WellInkQuiet() {
    return LightInterface() ? IM_COL32(148, 166, 179, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
}

/// The ground of a canvas a view plots on (a curve graph), and the plate of a
/// label over one or over a well: a field's ground and a title's under the
/// dark interface.
inline ImU32 CanvasColor() {
    return LightInterface() ? IM_COL32(51, 63, 73, 255) : ImGui::GetColorU32(ImGuiCol_FrameBg);
}
inline ImU32 WellPlate() {
    return LightInterface() ? IM_COL32(20, 25, 30, 255) : ImGui::GetColorU32(ImGuiCol_TitleBgActive);
}

/// The ground of a strip of bars and every other row of it: the window's own
/// and a breath of a field's under the dark interface.
inline ImU32 StripColor() {
    return LightInterface() ? IM_COL32(28, 38, 43, 255) : ImGui::GetColorU32(ImGuiCol_WindowBg);
}
inline ImU32 StripRowColor() {
    return LightInterface() ? IM_COL32(51, 63, 73, 89) : ImGui::GetColorU32(ImGuiCol_FrameBg, 0.35f);
}

// ---- The interface's own -----------------------------------------------------

/// The dark of the two inks a letter on a colour takes, whichever reads on it
/// (`WellInk` is the pale one): the interface's ground, deepened, under the
/// dark interface, and its text under the light one.
inline ImU32 DarkInk() {
    return LightInterface() ? ImGui::GetColorU32(ImGuiCol_Text)
                            : Toward(ImGui::GetColorU32(ImGuiCol_WindowBg), IM_COL32_BLACK, 0.35f);
}

/// The accent as an ink on the interface's own ground, for a glyph that is lit
/// or says it writes: ice under the dark interface, @p ice of the way from the
/// hover's blue to white, and the accent itself under the light one, where a
/// paler blue would fade into the ground.
inline ImU32 AccentInk(float ice) {
    return LightInterface() ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
                            : Toward(ImGui::GetColorU32(ImGuiCol_ButtonHovered), IM_COL32_WHITE, ice);
}

/// A groove sunk into the interface's own ground @p ground: a shade under it,
/// and a lighter shade under a pale ground, which shows one sooner.
inline ImU32 Sunk(ImU32 ground) {
    return Toward(ground, IM_COL32_BLACK, LightInterface() ? 0.13f : 0.38f);
}

} // namespace whiteout::flakes::ui
