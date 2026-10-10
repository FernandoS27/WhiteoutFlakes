#include "ui/themes_window.h"

#include "app/platform_window.h"
#include "app/viewer_app.h"
#include "edit/node_shapes.h"
#include "imgui_gizmo.h"
#include "imgui_palette.h"
#include "imgui_theme.h"
#include "imgui_window_chrome.h"
#include "localization.h"
#include "renderer/render_service.h"
#include "settings_ini.h"
#include "ui/theme_ink.h"
#include "ui/ui_context.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace whiteout::flakes {

namespace {

const char* T(const char* key) {
    return i18n::tr(key);
}

struct Words {
    const char* name;
    const char* tip;
};
/// In `ui::ColorTheme`'s order.
constexpr Words kWords[] = {
    {"themes.aurora", "themes.aurora.tip"},     {"themes.traditional", "themes.traditional.tip"},
    {"themes.daybreak", "themes.daybreak.tip"}, {"themes.ember", "themes.ember.tip"},
    {"themes.coral", "themes.coral.tip"},
};

ImU32 Colour(const ui::Rgba& c, f32 alpha = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a * alpha));
}

/// @p a on its way to @p b, opaque: the hosts blend in linear light, where a
/// wash of a few percent comes out several times that.
ImU32 Mixed(ImU32 a, ImU32 b, f32 t) {
    const ImVec4 from = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 to = ImGui::ColorConvertU32ToFloat4(b);
    t = std::clamp(t, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
                                                 from.z + (to.z - from.z) * t, from.w + (to.w - from.w) * t));
}

/// The timeline's keys band in small: a lane for each kind, keys along it.
void DrawLanes(ImDrawList* dl, ImVec2 lo, ImVec2 hi, const ui::ThemeColors& colors, ImU32 well) {
    dl->AddRectFilled(lo, hi, well, 3.0f);
    const ui::Rgba* kinds[3] = {&colors.translation, &colors.rotation, &colors.scale};
    const f32 lane = std::floor((hi.y - lo.y - 8.0f) / 3.0f);
    const f32 key = std::max(3.0f, lane);
    for (i32 k = 0; k < 3; ++k) {
        const f32 top = lo.y + 3.0f + static_cast<f32>(k) * (lane + 1.0f);
        const ImU32 col = Colour(*kinds[k]);
        dl->AddRectFilled(ImVec2(lo.x + 3.0f, top), ImVec2(hi.x - 3.0f, top + lane), Mixed(well, col, 0.14f), 2.0f);
        // Each kind keyed at its own times, so the three rows do not line up
        // into a grid and read as one.
        for (f32 x = lo.x + 5.0f + static_cast<f32>(k) * 3.0f; x + key <= hi.x - 4.0f;
             x += key + 2.0f + static_cast<f32>((k + 1) % 3) * 2.0f)
            dl->AddRectFilled(ImVec2(x, top + 1.0f), ImVec2(x + key, top + lane - 1.0f), col, 1.5f);
    }
}

/// A patch of mesh, three quads by two, with one face selected and the one
/// beside it under the pointer.
void DrawPatch(ImDrawList* dl, ImVec2 lo, ImVec2 hi, const ui::ThemeColors& colors, ImU32 well) {
    dl->AddRectFilled(lo, hi, well, 3.0f);
    const f32 cell = std::floor(std::min((hi.x - lo.x - 8.0f) / 3.0f, (hi.y - lo.y - 8.0f) / 2.0f));
    const ImVec2 at(std::floor((lo.x + hi.x - cell * 3.0f) * 0.5f), std::floor((lo.y + hi.y - cell * 2.0f) * 0.5f));
    const auto corner = [&](i32 x, i32 y) { return ImVec2(at.x + cell * static_cast<f32>(x), at.y + cell * static_cast<f32>(y)); };
    const ImU32 wire = IM_COL32(200, 206, 216, 150);
    for (i32 x = 0; x <= 3; ++x)
        dl->AddLine(corner(x, 0), corner(x, 2), wire);
    for (i32 y = 0; y <= 2; ++y)
        dl->AddLine(corner(0, y), corner(3, y), wire);
    const auto face = [&](i32 x, i32 y, const ui::Rgba& c) {
        dl->AddRectFilled(corner(x, y), corner(x + 1, y + 1), Colour(c, 0.45f));
        dl->AddRect(corner(x, y), corner(x + 1, y + 1), Colour(c), 0.0f, 0, 1.5f);
    };
    face(2, 1, colors.hovered);
    face(1, 0, colors.selected);
}

/// The gizmo in small: three axes out of the centre handle, which is in hand.
void DrawTripod(ImDrawList* dl, ImVec2 lo, ImVec2 hi, const ui::ThemeColors& colors, ImU32 well) {
    dl->AddRectFilled(lo, hi, well, 3.0f);
    const f32 w = hi.x - lo.x;
    const f32 h = hi.y - lo.y;
    const ImVec2 origin(lo.x + w * 0.36f, hi.y - h * 0.30f);
    const ImVec2 tips[3] = {ImVec2(origin.x + w * 0.46f, origin.y + h * 0.14f),
                            ImVec2(origin.x + w * 0.34f, origin.y - h * 0.34f),
                            ImVec2(origin.x, origin.y - h * 0.52f)};
    for (i32 a = 0; a < 3; ++a) {
        const ImU32 col = ui::Ink(colors.axis[a]);
        const ImVec2 d(tips[a].x - origin.x, tips[a].y - origin.y);
        const f32 length = std::sqrt(d.x * d.x + d.y * d.y);
        const ImVec2 along(d.x / length, d.y / length);
        const ImVec2 side(-along.y, along.x);
        constexpr f32 kHead = 4.5f;
        dl->AddLine(origin, tips[a], col, 1.8f);
        dl->AddTriangleFilled(ImVec2(tips[a].x + along.x * kHead, tips[a].y + along.y * kHead),
                              ImVec2(tips[a].x + side.x * kHead * 0.5f, tips[a].y + side.y * kHead * 0.5f),
                              ImVec2(tips[a].x - side.x * kHead * 0.5f, tips[a].y - side.y * kHead * 0.5f), col);
    }
    dl->AddCircleFilled(origin, 4.0f, ui::Ink(colors.active), 16);
}

/// A rig in small: two bones in a chain, the second selected, an attachment at
/// its end and a helper beside the first.
void DrawRig(ImDrawList* dl, ImVec2 lo, ImVec2 hi, const ui::ThemeColors& colors, ImU32 well) {
    dl->AddRectFilled(lo, hi, well, 3.0f);
    const f32 w = hi.x - lo.x;
    const f32 h = hi.y - lo.y;
    const auto at = [&](f32 x, f32 y) { return ImVec2(lo.x + w * x, lo.y + h * y); };
    const auto bone = [&](ImVec2 from, ImVec2 to, const ui::Rgba& c, f32 weight) {
        const ImVec2 d(to.x - from.x, to.y - from.y);
        const ImVec2 side(-d.y * 0.16f, d.x * 0.16f);
        const ImVec2 waist(from.x + d.x * 0.22f, from.y + d.y * 0.22f);
        const ImVec2 quad[4] = {from, ImVec2(waist.x + side.x, waist.y + side.y), to,
                                ImVec2(waist.x - side.x, waist.y - side.y)};
        dl->AddPolyline(quad, 4, ui::Ink(c), ImDrawFlags_Closed, weight);
    };
    const ImVec2 root = at(0.16f, 0.80f);
    const ImVec2 joint = at(0.46f, 0.42f);
    const ImVec2 tip = at(0.84f, 0.24f);
    bone(root, joint, colors.nodes.bone, 1.0f);
    bone(joint, tip, colors.nodes.selected, 2.0f);
    const f32 box = std::floor(h * 0.09f);
    const ImVec2 helper = at(0.70f, 0.74f);
    dl->AddRect(ImVec2(helper.x - box, helper.y - box), ImVec2(helper.x + box, helper.y + box),
                ui::Ink(colors.nodes.helper));
    dl->AddLine(joint, helper, ui::Ink(colors.nodes.link));
    dl->AddTriangle(ImVec2(tip.x, tip.y - box * 1.4f), ImVec2(tip.x + box * 1.4f, tip.y + box),
                    ImVec2(tip.x - box * 1.4f, tip.y + box), ui::Ink(colors.nodes.attachment));
}

/// An interface in small: a window in its colours, with its menu strip, two
/// lines of text, a field and a button lit.
void DrawInterface(ImDrawList* dl, ImVec2 lo, ImVec2 hi, InterfaceTheme theme) {
    const auto colour = [theme](ImGuiCol slot) {
        return ImGui::ColorConvertFloat4ToU32(InterfaceColor(theme, slot)) | IM_COL32_A_MASK;
    };
    const f32 w = hi.x - lo.x;
    const f32 h = hi.y - lo.y;
    const f32 pad = std::floor(h * 0.12f);
    const f32 strip = std::floor(h * 0.22f);
    dl->AddRectFilled(lo, hi, colour(ImGuiCol_WindowBg), 3.0f);
    dl->AddRectFilled(lo, ImVec2(hi.x, lo.y + strip), colour(ImGuiCol_MenuBarBg), 3.0f, ImDrawFlags_RoundCornersTop);
    const f32 stroke = std::max(2.0f, std::floor(h * 0.07f));
    f32 y = lo.y + strip + pad;
    dl->AddRectFilled(ImVec2(lo.x + pad, y), ImVec2(lo.x + w * 0.66f, y + stroke), colour(ImGuiCol_Text),
                      stroke * 0.5f);
    y += stroke * 2.2f;
    dl->AddRectFilled(ImVec2(lo.x + pad, y), ImVec2(lo.x + w * 0.46f, y + stroke), colour(ImGuiCol_TextDisabled),
                      stroke * 0.5f);
    const f32 row = std::floor(h * 0.20f);
    const ImVec2 field(lo.x + pad, hi.y - pad - row);
    dl->AddRectFilled(field, ImVec2(lo.x + w * 0.54f, field.y + row), colour(ImGuiCol_FrameBg), 2.0f);
    dl->AddRectFilled(ImVec2(lo.x + w * 0.60f, field.y), ImVec2(hi.x - pad, field.y + row),
                      colour(ImGuiCol_ButtonActive), 2.0f);
    dl->AddRect(lo, hi, colour(ImGuiCol_Border), 3.0f);
}

/// A card's plate and the mark that says whether it is the one worn: a ring,
/// filled for the one that is.
void DrawPlate(ImDrawList* dl, ImVec2 lo, ImVec2 hi, bool active, bool hovered, f32 pad, f32 mark) {
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    const f32 round = ImGui::GetStyle().FrameRounding * 1.5f;
    dl->AddRectFilled(lo, hi, Mixed(ground, ink, hovered ? 0.09f : 0.05f), round);
    dl->AddRect(lo, hi, active ? accent : Mixed(ground, ink, hovered ? 0.30f : 0.12f), round, 0, active ? 2.0f : 1.0f);
    const ImVec2 centre(lo.x + pad + mark * 0.5f, lo.y + pad + ImGui::GetTextLineHeight() * 0.5f);
    dl->AddCircle(centre, mark * 0.42f, active ? accent : Mixed(ground, ink, 0.45f), 20, 1.5f);
    if (active)
        dl->AddCircleFilled(centre, mark * 0.22f, accent, 16);
}

/// A node ink as the edit layer takes one, at @p alpha of 255: a kind's own
/// is 235, as it always was.
u32 NodeInk(const ui::Rgba& c, i32 alpha = 235) {
    return ui::Ink(c, alpha);
}

} // namespace

ThemesWindow::ThemesWindow(UiContext& ctx) : ctx_(ctx) {
    if (const std::optional<ui::ColorTheme> saved = ui::ColorThemeFromKey(LoadColorThemeKey()))
        ui::SetColorTheme(*saved);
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
        SaveLightInterface(*wantInterface_ == InterfaceTheme::Light);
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
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(T("themes.intro"));
    ImGui::PopTextWrapPos();
    ImGui::SeparatorText(T("themes.interface"));
    const f32 half = std::floor((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    InterfaceCard(InterfaceTheme::Dark, half);
    ImGui::SameLine();
    InterfaceCard(InterfaceTheme::Light, half);
    ImGui::SeparatorText(T("themes.colours"));
    Card(ui::ColorTheme::Aurora, width);
    Card(ui::ColorTheme::Traditional, width);
    ImGui::SeparatorText(T("themes.vision"));
    Card(ui::ColorTheme::Daybreak, width);
    Card(ui::ColorTheme::Ember, width);
    Card(ui::ColorTheme::Coral, width);
    ImGui::End();
}

void ThemesWindow::Card(ui::ColorTheme theme, f32 width) {
    const Words& words = kWords[static_cast<usize>(theme)];
    const ui::ThemeColors& colors = ui::ColorsOf(theme);
    const bool active = theme == ui::ActiveColorTheme();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x * 2.0f;
    // The mark, the words, and the four pictures at the right.
    const f32 mark = line;
    const f32 lanesW = line * 6.0f;
    const f32 patchW = line * 4.0f;
    const f32 tripodW = line * 3.6f;
    const f32 rigW = line * 4.4f;
    const f32 textW = width - mark - lanesW - patchW - tripodW - rigW - pad * 7.0f;
    const ImVec2 tipSize = ImGui::CalcTextSize(T(words.tip), nullptr, false, textW);
    const f32 height = std::max(line + tipSize.y + style.ItemInnerSpacing.y, line * 2.6f) + pad * 2.0f;

    if (ImGui::InvisibleButton(ui::ColorThemeKey(theme), ImVec2(width, height)) && !active) {
        ui::SetColorTheme(theme);
        SaveColorThemeKey(ui::ColorThemeKey(theme));
    }
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawPlate(dl, lo, hi, active, ImGui::IsItemHovered(), pad, mark);

    const f32 textX = lo.x + pad * 2.0f + mark;
    dl->AddText(ImVec2(textX, lo.y + pad), ImGui::GetColorU32(ImGuiCol_Text), T(words.name));
    dl->AddText(nullptr, 0.0f, ImVec2(textX, lo.y + pad + line + style.ItemInnerSpacing.y),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), T(words.tip), nullptr, textW);

    const ImU32 well = ui::WellColor();
    const f32 top = lo.y + pad;
    const f32 bottom = hi.y - pad;
    f32 right = hi.x - pad;
    const auto slot = [&](f32 wide) {
        const ImVec2 at(right - wide, top);
        right -= wide + pad;
        return at;
    };
    const ImVec2 rig = slot(rigW);
    DrawRig(dl, rig, ImVec2(rig.x + rigW, bottom), colors, well);
    const ImVec2 tripod = slot(tripodW);
    DrawTripod(dl, tripod, ImVec2(tripod.x + tripodW, bottom), colors, well);
    const ImVec2 patch = slot(patchW);
    DrawPatch(dl, patch, ImVec2(patch.x + patchW, bottom), colors, well);
    const ImVec2 lanes = slot(lanesW);
    DrawLanes(dl, lanes, ImVec2(lanes.x + lanesW, bottom), colors, well);
}

void ThemesWindow::InterfaceCard(InterfaceTheme theme, f32 width) {
    const bool light = theme == InterfaceTheme::Light;
    const char* name = T(light ? "themes.interface.light" : "themes.interface.dark");
    const char* tip = T(light ? "themes.interface.light.tip" : "themes.interface.dark.tip");
    const bool active = theme == ActiveInterfaceTheme();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x * 2.0f;
    const f32 mark = line;
    const f32 pictureW = line * 5.2f;
    const f32 textW = width - mark - pictureW - pad * 4.0f;
    // As tall as the longer of the two tips, so the pair stands level.
    const f32 tipH = std::max(ImGui::CalcTextSize(T("themes.interface.dark.tip"), nullptr, false, textW).y,
                              ImGui::CalcTextSize(T("themes.interface.light.tip"), nullptr, false, textW).y);
    const f32 height = std::max(line + tipH + style.ItemInnerSpacing.y, line * 3.2f) + pad * 2.0f;

    // Worn at the top of the next frame, not under this window.
    if (ImGui::InvisibleButton(light ? "interface.light" : "interface.dark", ImVec2(width, height)) && !active)
        wantInterface_ = theme;
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawPlate(dl, lo, hi, active, ImGui::IsItemHovered(), pad, mark);

    const f32 textX = lo.x + pad * 2.0f + mark;
    dl->AddText(ImVec2(textX, lo.y + pad), ImGui::GetColorU32(ImGuiCol_Text), name);
    dl->AddText(nullptr, 0.0f, ImVec2(textX, lo.y + pad + line + style.ItemInnerSpacing.y),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), tip, nullptr, textW);
    DrawInterface(dl, ImVec2(hi.x - pad - pictureW, lo.y + pad), ImVec2(hi.x - pad, hi.y - pad), theme);
}

} // namespace whiteout::flakes
