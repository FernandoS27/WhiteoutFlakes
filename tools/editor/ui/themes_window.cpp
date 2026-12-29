#include "ui/text_layout.h"
#include "ui/themes_window.h"

#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "edit/node_shapes.h"
#include "icon_paint.h"
#include "imgui_gizmo.h"
#include "imgui_theme.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/theme_cards.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <cmath>
#include <string>

namespace whiteout::flakes {

namespace {

using form_kit::T;

/// A node ink as the edit layer takes one, at @p alpha of 255: a kind's own
/// is 235, as it always was.
u32 NodeInk(const ui::Rgba& c, i32 alpha = 235) {
    return ui::Ink(c, alpha);
}

} // namespace

ThemesWindow::ThemesWindow(UiContext& ctx) : ctx_(ctx) {
    if (const std::optional<ui::ColorTheme> saved = ui::ColorThemeFromKey(LoadColorThemeKey()))
        ui::SetColorTheme(*saved);
    ui::SetColouredIcons(LoadColouredIcons());
}

void ThemesWindow::Wear(ui::ColorTheme theme) {
    const ui::ThemeColors& colors = ui::ColorsOf(theme);
    renderer::RenderSettings& settings = ctx_.app.Service().Settings();
    settings.SetMeshMarkColors(ui::PackRgb(colors.selected), ui::PackRgb(colors.hovered));
    // Traditional is the viewer as it was, and the ground's two lines had a
    // red and a green of their own (as the view cube has its six).
    const bool own = theme == ui::ColorTheme::Traditional;
    settings.SetGridAxisColors(own ? renderer::RenderSettings::kOverlayColorUnset : ui::PackRgb(colors.axis[0]),
                               own ? renderer::RenderSettings::kOverlayColorUnset : ui::PackRgb(colors.axis[1]));

    tools::GizmoColors gizmo;
    for (i32 a = 0; a < 3; ++a)
        gizmo.axis[a] = ui::Ink(colors.axis[a]);
    gizmo.hot = ui::Ink(colors.active);
    tools::SetGizmoColors(gizmo);

    ui::IconMarks marks{};
    const auto mark = [&marks, &colors](ui::IconRole role, ui::Rgba ui::MarkColors::*colour) {
        marks.dark[static_cast<usize>(role)] = ui::Ink(colors.marksOnDark.*colour);
        marks.light[static_cast<usize>(role)] = ui::Ink(colors.marksOnPale.*colour);
    };
    mark(ui::IconRole::Add, &ui::MarkColors::add);
    mark(ui::IconRole::Adjust, &ui::MarkColors::adjust);
    mark(ui::IconRole::Remove, &ui::MarkColors::remove);
    mark(ui::IconRole::Move, colors.transformMark[0]);
    mark(ui::IconRole::Rotate, colors.transformMark[1]);
    mark(ui::IconRole::Scale, colors.transformMark[2]);
    ui::SetIconMarks(marks);

    const ui::NodeColors& n = colors.nodes;
    edit::NodeInks inks;
    inks.bone = NodeInk(n.bone);
    // A helper and a link stand a little back from the rest, as they always did.
    inks.helper = NodeInk(n.helper, 205);
    inks.attachment = NodeInk(n.attachment);
    inks.light = NodeInk(n.light);
    inks.camera = NodeInk(n.camera);
    inks.emitter = NodeInk(n.emitter);
    inks.corn = NodeInk(n.corn);
    inks.ribbon = NodeInk(n.ribbon);
    inks.event = NodeInk(n.event);
    inks.collision = NodeInk(n.collision);
    inks.forceField = NodeInk(n.forceField);
    inks.vertexWarp = NodeInk(n.vertexWarp);
    inks.faceFx = NodeInk(n.faceFx);
    inks.link = NodeInk(n.link, 210);
    inks.frozen = NodeInk(n.frozen);
    inks.selected = NodeInk(n.selected, 255);
    inks.hovered = NodeInk(n.hovered, 255);
    inks.selectedHovered = NodeInk(n.selectedHovered, 255);
    edit::SetNodeInks(inks);
}

void ThemesWindow::Build() {
    if (wantInterface_) {
        ctx_.app.Window().SetInterfaceTheme(*wantInterface_);
        SaveInterfaceThemeKey(InterfaceThemeKey(*wantInterface_));
        wantInterface_.reset();
    }
    const ui::ColorTheme active = ui::ActiveColorTheme();
    if (applied_ != active) {
        Wear(active);
        applied_ = active;
    }
    if (!open_)
        return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    const std::string title = std::string(T("themes.title")) + "###themes";
    if (!ui::BeginToolWindow(title.c_str(), &open_, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    // A fixed width: the window sizes itself to its cards.
    const f32 width = ImGui::GetFontSize() * 42.0f;
    ui::WrappedText(T("themes.intro"), ImGui::GetCursorPosX() + width);
    BuildCards(width);
    ImGui::Spacing();
    bool coloured = ui::ColouredIcons();
    if (ImGui::Checkbox(T("themes.icons"), &coloured)) {
        ui::SetColouredIcons(coloured);
        SaveColouredIcons(coloured);
    }
    ui::WrappedTextDisabled(T("themes.icons.tip"), ImGui::GetCursorPosX() + width);
    ImGui::End();
}

void ThemesWindow::BuildCards(f32 width) {
    ImGui::SeparatorText(T("themes.interface"));
    const f32 gap = ImGui::GetStyle().ItemSpacing.x;
    const f32 third = std::floor((width - gap * 2.0f) / 3.0f);
    for (const InterfaceTheme theme : kInterfaceThemes) {
        if (theme != kInterfaceThemes[0])
            ImGui::SameLine();
        if (ui::InterfaceThemeCard(theme, third))
            Pick(theme);
    }
    ImGui::SeparatorText(T("themes.colours"));
    const f32 half = std::floor((width - gap) * 0.5f);
    i32 n = 0;
    for (const ui::ColorTheme theme : {ui::ColorTheme::Aurora, ui::ColorTheme::Traditional, ui::ColorTheme::Columbine,
                                       ui::ColorTheme::Blossom, ui::ColorTheme::Lotus, ui::ColorTheme::Ember}) {
        if (n++ % 2 != 0)
            ImGui::SameLine();
        if (ui::ColorThemeTile(theme, half))
            Pick(theme);
    }
    // These say which eye each is for, so their words are not left to a tip.
    ImGui::SeparatorText(T("themes.vision"));
    for (const ui::ColorTheme theme : {ui::ColorTheme::Daybreak, ui::ColorTheme::Canyon, ui::ColorTheme::Coral})
        if (ui::ColorThemeCard(theme, width))
            Pick(theme);
}

void ThemesWindow::Pick(ui::ColorTheme theme) {
    ui::SetColorTheme(theme);
    SaveColorThemeKey(ui::ColorThemeKey(theme));
}

} // namespace whiteout::flakes
