// ============================================================================
// The interface's themes (tools/common/imgui_theme.h) and what a widget that
// draws itself takes from the one in use (imgui_palette.h).
//
// Midnight is the viewer as it was, held to its numbers, and Carbon is black
// with no hue to it. Light is held to what makes it usable: its text reads on
// every ground a widget fills, and its accent both carries that text and stands
// off the window. And a colour theme goes with any, because a view's grounds
// are dark under all three.
//
// A context with no window, no backend and no GPU: the palette reads the
// style, which only a context has.
// ============================================================================

#include "imgui_palette.h"
#include "imgui_theme.h"
#include "ui/color_theme.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>

using namespace whiteout::flakes;

namespace {

/// @p c laid over @p under as the hosts blend, in linear light.
ImVec4 Over(const ImVec4& c, const ImVec4& under) {
    const auto mixed = [&c](float over, float below) {
        const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
        const float v = linear(below) + (linear(over) - linear(below)) * c.w;
        return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    };
    return ImVec4(mixed(c.x, under.x), mixed(c.y, under.y), mixed(c.z, under.z), 1.0f);
}

/// @p slot of @p theme as it lands on its window: a slot with alpha is laid
/// over the window's ground first.
ImVec4 Laid(InterfaceTheme theme, ImGuiCol slot) {
    return Over(InterfaceColor(theme, slot), InterfaceColor(theme, ImGuiCol_WindowBg));
}

float ContrastOf(InterfaceTheme theme, ImGuiCol ink, ImGuiCol ground) {
    return ui::Contrast(ui::Luminance(Laid(theme, ink)), ui::Luminance(Laid(theme, ground)));
}

/// One ImGui context, wearing Midnight as a host starts in.
struct Context {
    Context() {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr; // Nothing written beside the test.
        ApplyImGuiTheme();
    }
    ~Context() {
        ImGui::DestroyContext();
    }
};

/// What a view draws on and in, in the interface in use.
struct ViewGrounds {
    ImU32 well, ink, quiet, canvas, plate, strip, row;
    bool operator==(const ViewGrounds&) const = default;
};
ViewGrounds Grounds() {
    return {ui::WellColor(),  ui::WellInk(),   ui::WellInkQuiet(),  ui::CanvasColor(),
            ui::WellPlate(), ui::StripColor(), ui::StripRowColor()};
}

} // namespace

TEST_CASE("Midnight is the colours the viewer had", "[interface]") {
    const auto bytes = [](ImGuiCol slot) {
        return ImGui::ColorConvertFloat4ToU32(InterfaceColor(InterfaceTheme::Midnight, slot));
    };
    CHECK(bytes(ImGuiCol_Text) == IM_COL32(242, 244, 249, 255));
    CHECK(bytes(ImGuiCol_TextDisabled) == IM_COL32(148, 166, 179, 255));
    CHECK(bytes(ImGuiCol_WindowBg) == IM_COL32(28, 38, 43, 255));
    CHECK(bytes(ImGuiCol_FrameBg) == IM_COL32(51, 63, 73, 255));
    CHECK(bytes(ImGuiCol_MenuBarBg) == IM_COL32(38, 45, 56, 255));
    CHECK(bytes(ImGuiCol_ButtonHovered) == IM_COL32(71, 142, 255, 255));
    CHECK(bytes(ImGuiCol_ButtonActive) == IM_COL32(15, 135, 249, 255));
}

TEST_CASE("the light interface's text reads on every ground a widget fills", "[interface]") {
    constexpr InterfaceTheme light = InterfaceTheme::Light;
    for (const ImGuiCol ground :
         {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_MenuBarBg, ImGuiCol_TitleBg,
          ImGuiCol_TitleBgActive, ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Button,
          ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive, ImGuiCol_Header, ImGuiCol_HeaderHovered,
          ImGuiCol_HeaderActive, ImGuiCol_Tab, ImGuiCol_TabHovered, ImGuiCol_TabSelected, ImGuiCol_TableHeaderBg}) {
        CAPTURE(ImGui::GetStyleColorName(ground));
        CHECK(ContrastOf(light, ImGuiCol_Text, ground) >= 4.5f);
    }
    // What marks a field: seen, not read.
    CHECK(ContrastOf(light, ImGuiCol_CheckMark, ImGuiCol_FrameBg) >= 3.0f);
    CHECK(ContrastOf(light, ImGuiCol_SliderGrab, ImGuiCol_FrameBg) >= 3.0f);
    CHECK(ContrastOf(light, ImGuiCol_InputTextCursor, ImGuiCol_FrameBg) >= 4.5f);
    // The accent is drawn as a line and a ring on the window too.
    CHECK(ContrastOf(light, ImGuiCol_ButtonActive, ImGuiCol_WindowBg) >= 3.0f);
}

TEST_CASE("an interface is named by its key and an unknown key is none", "[interface]") {
    for (const InterfaceTheme theme : kInterfaceThemes)
        CHECK(InterfaceThemeFromKey(InterfaceThemeKey(theme)) == theme);
    // What a settings file up to 4.0.0 says for Midnight.
    CHECK(InterfaceThemeFromKey("dark") == InterfaceTheme::Midnight);
    CHECK_FALSE(InterfaceThemeFromKey("").has_value());
    CHECK_FALSE(InterfaceThemeFromKey("Carbon").has_value());
}

TEST_CASE("Carbon is black, with no hue in a ground and a line round every window", "[interface]") {
    constexpr InterfaceTheme carbon = InterfaceTheme::Carbon;
    for (const ImGuiCol slot : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_MenuBarBg,
                                ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_TitleBgActive, ImGuiCol_Tab,
                                ImGuiCol_TableHeaderBg, ImGuiCol_Border, ImGuiCol_Separator}) {
        CAPTURE(ImGui::GetStyleColorName(slot));
        const ImVec4 c = InterfaceColor(carbon, slot);
        CHECK(std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) <= 0.02f);
    }
    CHECK(ui::Luminance(InterfaceColor(carbon, ImGuiCol_WindowBg)) < 0.004f);
    // Black hides a darker line, so the edges are lighter than what they edge.
    for (const ImGuiCol ground : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_MenuBarBg}) {
        CAPTURE(ImGui::GetStyleColorName(ground));
        CHECK(ContrastOf(carbon, ImGuiCol_Border, ground) >= 1.2f);
    }
    // The accents are Midnight's.
    CHECK(ui::Luminance(InterfaceColor(carbon, ImGuiCol_ButtonActive)) ==
          ui::Luminance(InterfaceColor(InterfaceTheme::Midnight, ImGuiCol_ButtonActive)));
}

TEST_CASE("a dark interface's text reads on its grounds as well", "[interface]") {
    for (const InterfaceTheme dark : {InterfaceTheme::Midnight, InterfaceTheme::Carbon}) {
        for (const ImGuiCol ground : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_MenuBarBg,
                                      ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_TitleBgActive}) {
            CAPTURE(InterfaceThemeKey(dark), ImGui::GetStyleColorName(ground));
            CHECK(ContrastOf(dark, ImGuiCol_Text, ground) >= 7.0f);
        }
    }
}

TEST_CASE("a dialog dims the window behind it and never lights it up", "[interface]") {
    for (const InterfaceTheme theme : kInterfaceThemes) {
        for (const ImGuiCol dim : {ImGuiCol_ModalWindowDimBg, ImGuiCol_NavWindowingDimBg}) {
            CAPTURE(ImGui::GetStyleColorName(dim));
            for (const ImGuiCol ground : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_MenuBarBg, ImGuiCol_FrameBg}) {
                const ImVec4 under = Over(InterfaceColor(theme, ground), InterfaceColor(theme, ImGuiCol_WindowBg));
                CHECK(ui::Luminance(Over(InterfaceColor(theme, dim), under)) < ui::Luminance(under));
            }
        }
    }
}

TEST_CASE("quiet text reads on a window, a panel and a striped row, and on a picked row", "[interface]") {
    const Context context;
    for (const InterfaceTheme theme : kInterfaceThemes) {
        ApplyInterfaceTheme(theme);
        const float quiet = ui::Luminance(InterfaceColor(theme, ImGuiCol_TextDisabled));
        const float text = ui::Luminance(InterfaceColor(theme, ImGuiCol_Text));
        for (const ImGuiCol slot : {ImGuiCol_WindowBg, ImGuiCol_ChildBg}) {
            CAPTURE(InterfaceThemeKey(theme), ImGui::GetStyleColorName(slot));
            const ImVec4 ground = InterfaceColor(theme, slot);
            const ImVec4 stripe = Over(InterfaceColor(theme, ImGuiCol_TableRowBgAlt), ground);
            CHECK(ui::Contrast(quiet, ui::Luminance(ground)) >= 4.5f);
            CHECK(ui::Contrast(quiet, ui::Luminance(stripe)) >= 4.5f);
            // The row is told from the list, and its words from the row.
            const float picked = ui::Luminance(Over(ui::PickedRowColor(), ground));
            CHECK(ui::Contrast(picked, ui::Luminance(ground)) >= 1.7f);
            CHECK(ui::Contrast(text, picked) >= 4.5f);
            CHECK(ui::Contrast(ui::Luminance(ui::RowQuietInk(true)), picked) >= 4.5f);
        }
        CHECK(ui::Luminance(ui::RowQuietInk(false)) == quiet);
    }
}

TEST_CASE("an icon's mark stands off every button it is on", "[interface]") {
    const Context context;
    for (const InterfaceTheme theme : kInterfaceThemes) {
        ApplyInterfaceTheme(theme);
        const ImU32 bar = ImGui::GetColorU32(ImGuiCol_MenuBarBg);
        const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonHovered);
        // A panel's button, the ribbon, a group's card on it and the window.
        const ImU32 grounds[] = {ImGui::GetColorU32(ImGuiCol_Button), bar,
                                 ui::Toward(bar, ImGui::GetColorU32(ImGuiCol_Text), 0.035f),
                                 ImGui::GetColorU32(ImGuiCol_WindowBg)};
        for (const ui::ColorTheme colours : ui::kColorThemes) {
            CAPTURE(InterfaceThemeKey(theme), ui::ColorThemeKey(colours));
            const ui::ThemeColors& c = ui::ColorsOf(colours);
            const ui::MarkColors& marks = theme == InterfaceTheme::Light ? c.marksOnPale : c.marksOnDark;
            for (const ui::Rgba* mark : {&marks.add, &marks.adjust, &marks.remove}) {
                const float has = ui::Luminance(ImVec4(mark->r, mark->g, mark->b, 1.0f));
                const auto off = [has](ImU32 ground) {
                    return ui::Contrast(has, ui::Luminance(ImGui::ColorConvertU32ToFloat4(ground)));
                };
                for (const ImU32 ground : grounds) {
                    CAPTURE(ground);
                    CHECK(off(ground) >= 2.95f);
                    // As the pointer lights it (imgui_ribbon.h's ButtonFace).
                    CHECK(off(ui::Toward(ground, accent, 0.22f)) >= 2.35f);
                }
            }
        }
    }
}

TEST_CASE("an ink picked for the dark interface is darkened for a pale ground and keeps its hue", "[interface]") {
    const float ground = ui::Luminance(InterfaceColor(InterfaceTheme::Light, ImGuiCol_WindowBg));
    // A warning's amber, an error's red, a note's green, a tooltip's keys.
    for (const ImVec4& ink : {ImVec4(1.0f, 0.75f, 0.35f, 1.0f), ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                              ImVec4(0.55f, 0.85f, 0.6f, 1.0f), ImVec4(0.49f, 0.765f, 1.0f, 0.8f)}) {
        const ImVec4 on = ui::InkOnGround(ink, ground);
        CHECK(ui::Contrast(ui::Luminance(on), ground) == Catch::Approx(4.5f).margin(0.05f));
        CHECK(on.w == ink.w);
        // The same light, less of it: the channels keep their order, and the
        // strongest stays the strongest.
        CHECK((ink.x >= ink.y) == (on.x >= on.y));
        CHECK((ink.y >= ink.z) == (on.y >= on.z));
        CHECK((ink.x >= ink.z) == (on.x >= on.z));
    }
    // One that already reads is left alone.
    const ImVec4 deep(0.1f, 0.2f, 0.4f, 1.0f);
    const ImVec4 same = ui::InkOnGround(deep, ground);
    CHECK(same.x == deep.x);
    CHECK(same.y == deep.y);
    CHECK(same.z == deep.z);
}

TEST_CASE("under Midnight the palette is what the widgets drew", "[interface]") {
    const Context context;
    CHECK(ActiveInterfaceTheme() == InterfaceTheme::Midnight);
    CHECK_FALSE(ui::LightInterface());
    CHECK(MenuBarBgRgb() == std::array<unsigned char, 3>{38, 45, 56});
    // The timeline's well, a field's canvas and the window's strip.
    CHECK(ui::WellColor() == IM_COL32(17, 24, 27, 255));
    CHECK(ui::WellInk() == ImGui::GetColorU32(ImGuiCol_Text));
    CHECK(ui::CanvasColor() == ImGui::GetColorU32(ImGuiCol_FrameBg));
    CHECK(ui::StripColor() == ImGui::GetColorU32(ImGuiCol_WindowBg));
    // An ink is itself.
    constexpr ImU32 amber = IM_COL32(230, 170, 60, 255);
    CHECK(ui::ChromeInk(amber) == amber);
}

TEST_CASE("a view's grounds and inks are the same under Midnight and Light", "[interface]") {
    const Context context;
    const ViewGrounds dark = Grounds();
    // Carbon is dark, so a view lies on grounds of its own there.
    ApplyInterfaceTheme(InterfaceTheme::Carbon);
    CHECK_FALSE(ui::LightInterface());
    CHECK(ui::StripColor() == ImGui::GetColorU32(ImGuiCol_WindowBg));
    ApplyInterfaceTheme(InterfaceTheme::Light);
    CHECK(ActiveInterfaceTheme() == InterfaceTheme::Light);
    CHECK(ui::LightInterface());
    CHECK(Grounds() == dark);
    // What stands on the interface's own ground does change: an ink is
    // darkened to read there, and the title bar is tinted to a pale strip.
    constexpr ImU32 amber = IM_COL32(230, 170, 60, 255);
    const float ground = ui::Luminance(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    CHECK(ui::Contrast(ui::Luminance(ImGui::ColorConvertU32ToFloat4(ui::ChromeInk(amber))), ground) >= 4.3f);
    CHECK(MenuBarBgRgb() == std::array<unsigned char, 3>{222, 225, 231});
    // And back, with nothing of the light one left behind.
    ApplyInterfaceTheme(InterfaceTheme::Midnight);
    CHECK(Grounds() == dark);
    for (int slot = 0; slot < ImGuiCol_COUNT; ++slot) {
        const ImVec4 worn = ImGui::GetStyle().Colors[slot];
        const ImVec4 meant = InterfaceColor(InterfaceTheme::Midnight, slot);
        CAPTURE(ImGui::GetStyleColorName(slot));
        CHECK((worn.x == meant.x && worn.y == meant.y && worn.z == meant.z && worn.w == meant.w));
    }
}
