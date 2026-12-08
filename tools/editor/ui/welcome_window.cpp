#include "ui/welcome_window.h"

#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "color_pack.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/model_formats.h"
#include "imgui_ribbon.h"
#include "io/file_content_provider.h"
#include "localization.h"
#include "platform/app_update.h"
#include "platform/platform_paths.h"
#include "renderer/render_service.h"
#include "session/game_profiles.h"
#include "session/storage_session.h"
#include "settings_ini.h"
#include "ui/form_kit.h"
#include "ui/help_guide.h"
#include "ui/hotkeys.h"
#include "ui/open_dialog.h"
#include "ui/settings_window.h"
#include "ui/theme_cards.h"
#include "ui/themes_window.h"
#include "ui/ui_context.h"
#include "ui/update_window.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <utility>
#include <vector>

namespace whiteout::flakes {

namespace {

using form_kit::Id;
using form_kit::T;

/// The popup's id: its title changes language on the first page.
constexpr const char* kPopup = "###welcome";

struct PageWords {
    const char* name; ///< The rail's and the page's heading.
    const char* shot; ///< Its `--ui-shot-panel welcome-<shot>`.
};
/// In `Page`'s order. Four headings are the windows' and menus' own names.
constexpr PageWords kPages[] = {
    {"menu.language", "language"}, {"welcome.look", "look"},
    {"mouse.title", "mouse"},      {"menu.help.guide", "guide"},
    {"settings.general.updates", "updates"}, {"welcome.start", "start"},
};

/// The background swatches (§4.2): the renderer's own slate, a neutral
/// charcoal, black, a mid grey, and a pale slate to go with the Light
/// interface, on which the grid's grey reads as dark lines.
constexpr std::array<tools::Rgb8, 5> kBackgrounds = {
    {{53, 58, 69}, {38, 38, 40}, {0, 0, 0}, {96, 96, 96}, {196, 201, 210}}};

std::string Fill(std::string text, std::string_view token, std::string_view value) {
    for (usize at = text.find(token); at != std::string::npos; at = text.find(token, at + value.size()))
        text.replace(at, token.size(), value);
    return text;
}

/// A menu item's name as a sentence names it: without its trailing dots.
std::string MenuName(const char* key) {
    std::string name = T(key);
    for (const std::string_view dots : {std::string_view("..."), std::string_view("\xE2\x80\xA6")})
        if (name.size() >= dots.size() && std::string_view(name).ends_with(dots))
            name.erase(name.size() - dots.size());
    return name;
}

std::string MouseMenu(const char* key) {
    return Fill(Fill(T(key), "{preferences}", MenuName("menu.preferences")), "{mouse}",
                MenuName("menu.preferences.mouse"));
}

void Paragraph(const std::string& text) {
    ImGui::TextWrapped("%s", text.c_str());
}

void Quiet(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

ImU32 Style(ImGuiCol slot) {
    return ImGui::GetColorU32(slot);
}

/// A mouse in outline, @p h tall about @p centre: the main button filled with
/// the accent, the other outlined, the wheel between them.
void DrawMouse(ImDrawList* dl, ImVec2 centre, f32 h, bool mainLeft) {
    const f32 w = std::floor(h * 0.62f);
    const ImVec2 lo(std::floor(centre.x - w * 0.5f), std::floor(centre.y - h * 0.5f));
    const ImVec2 hi(lo.x + w, lo.y + h);
    const f32 mid = lo.x + std::floor(w * 0.5f);
    const f32 split = lo.y + std::floor(h * 0.42f);
    const f32 round = w * 0.45f;
    const ImU32 ink = Style(ImGuiCol_Text);
    dl->AddRectFilled(lo, hi, Style(ImGuiCol_FrameBg), round);
    if (mainLeft)
        dl->AddRectFilled(lo, ImVec2(mid, split), Style(ImGuiCol_ButtonActive), round, ImDrawFlags_RoundCornersTopLeft);
    else
        dl->AddRectFilled(ImVec2(mid, lo.y), ImVec2(hi.x, split), Style(ImGuiCol_ButtonActive), round,
                          ImDrawFlags_RoundCornersTopRight);
    dl->AddRect(lo, hi, ink, round, 0, 1.5f);
    dl->AddLine(ImVec2(lo.x, split), ImVec2(hi.x, split), ink, 1.5f);
    dl->AddLine(ImVec2(mid, lo.y), ImVec2(mid, split), ink, 1.5f);
    const f32 wheel = std::max(3.0f, std::floor(w * 0.14f));
    const ImVec2 wheelLo(mid - wheel * 0.5f, lo.y + std::floor(h * 0.10f));
    const ImVec2 wheelHi(mid + wheel * 0.5f, lo.y + std::floor(h * 0.30f));
    dl->AddRectFilled(wheelLo, wheelHi, Style(ImGuiCol_TextDisabled), wheel * 0.5f);
    dl->AddRect(wheelLo, wheelHi, ink, wheel * 0.5f, 0, 1.0f);
}

/// Two lines of a button's functions beside the mouse, against the edge at
/// @p x: to its left when @p leftOf, so the words end at it.
void DrawButtonWords(ImDrawList* dl, f32 x, f32 y, f32 room, bool leftOf, const char* first, const char* second) {
    const f32 line = ImGui::GetTextLineHeightWithSpacing();
    for (const char* text : {first, second}) {
        const f32 wide = std::min(ImGui::CalcTextSize(text).x, room);
        dl->AddText(nullptr, 0.0f, ImVec2(leftOf ? x - wide : x, y), Style(ImGuiCol_Text), text, nullptr, room);
        y += line;
    }
}

} // namespace

void WelcomeWindow::Open(bool launch) {
    wanted_ = true;
    launch_ = launch_ || launch;
    page_ = Page::Language;
    turned_ = true;
    hand_ = mouse::ActiveHand();
    hadCustom_ = hand_ == mouse::Hand::Custom;
    wantLanguage_ = -1;
    then_ = Then::Nothing;
    const UpdateSettings updates = LoadUpdateSettings();
    check_ = updates.checkAtStartup;
    nightly_ = updates.nightly;

    // The games the Storage Explorer has something of: those found on this
    // computer, and those whose folder the settings name.
    games_.clear();
    const io::FileContentProvider& provider = ctx_.app.Session().Provider();
    for (const GameProfile& game : kGameProfiles) {
        if (LoadIoPathOverrides(game.product).installPath.empty() && provider.GamePath(game.product).empty())
            continue;
        if (!games_.empty())
            games_ += ", ";
        games_ += game.displayName;
    }
    // What this build opens and File ▸ Open offers, as MDX rather than .mdx:
    // a line wraps after a dot, which would leave one at a line's end.
    formats_.clear();
    std::vector<std::string_view> seen;
    for (const ModelFormat& format : ModelFormats()) {
        if (!format.compiled || !format.offered ||
            std::find(seen.begin(), seen.end(), format.extension) != seen.end())
            continue;
        seen.push_back(format.extension);
        if (!formats_.empty())
            formats_ += ", ";
        for (const char c : format.extension)
            if (c != '.')
                formats_ += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
}

bool WelcomeWindow::OpenForShot(std::string_view page) {
    for (usize i = 0; i < static_cast<usize>(Page::Count); ++i) {
        if (page != kPages[i].shot)
            continue;
        Open();
        shot_ = true;
        page_ = static_cast<Page>(i);
        return true;
    }
    return false;
}

void WelcomeWindow::Shutdown() {
    // The window went with the viewer: closed, but no check is begun now.
    launch_ = false;
    if (wanted_ && !shot_)
        Finish(Then::Nothing);
}

void WelcomeWindow::Finish(Then then) {
    wanted_ = false;
    then_ = then;
    if (shot_)
        return;
    if (hand_ != mouse::ActiveHand()) {
        mouse::SetHand(hand_);
        mouse::Save(SettingsIniPath());
    }
    SaveWelcomed();
    // The language as it stands, the system's included, is the user's now.
    ctx_.MarkSettingsDirty();
    if (std::exchange(launch_, false) && check_)
        update::Updater::Instance().CheckAfterWelcome(nightly_);
}

void WelcomeWindow::Build() {
    if (wantLanguage_ >= 0) {
        i18n::Localizer::instance().setLanguage(static_cast<i18n::Language>(wantLanguage_));
        ctx_.MarkSettingsDirty();
        wantLanguage_ = -1;
    }
    if (!wanted_)
        return;
    if (!ImGui::IsPopupOpen(kPopup)) {
        // Another modal took the screen (a load's progress, a question): the
        // wizard comes back, on the same page, once it is answered.
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            return;
        ImGui::OpenPopup(kPopup);
    }

    // One size for every page, so Back and Next never move under the pointer;
    // inside a smaller window the page scrolls and the footer stays.
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const f32 font = ImGui::GetFontSize();
    const ImVec2 size(std::floor(std::min(font * 54.0f, view->WorkSize.x - font * 2.0f)),
                      std::floor(std::min(font * 42.0f, view->WorkSize.y - font * 2.0f)));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(view->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    // No dim: the Look page is judged against the program as it will look.
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    const std::string title = std::string(T("welcome.title")) + kPopup;
    bool visible = true;
    const bool up = ImGui::BeginPopupModal(title.c_str(), &visible,
                                           ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                               ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                               ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    if (!up) {
        // Its cross is Skip.
        if (!visible)
            Finish(Then::Nothing);
        return;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 footer = ImGui::GetFrameHeight() + style.ItemSpacing.y * 2.0f + style.SeparatorSize;
    const f32 body = std::max(ImGui::GetContentRegionAvail().y - footer, ImGui::GetFrameHeight());
    BuildRail(body);
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    if (turned_) {
        ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
        turned_ = false;
    }
    if (ImGui::BeginChild("##page", ImVec2(0.0f, body))) {
        // Room for a scrollbar whether one shows or not, so a card's width
        // does not hang on the page's length.
        BuildPage(std::floor(ImGui::GetContentRegionAvail().x - style.ScrollbarSize));
    }
    ImGui::EndChild();
    ImGui::Separator();
    BuildFooter();

    // The keys, while no popup of a page's own (a colour picker) is over it.
    if (wanted_ && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive()) {
        if (hotkeys::Pressed(hotkeys::Hotkey::Cancel)) {
            Finish(Then::Nothing);
        } else if (hotkeys::Pressed(hotkeys::Hotkey::Apply) && !ImGui::IsAnyItemFocused()) {
            // Enter on a focused card is that card's; otherwise it is Next.
            if (page_ == Page::Start)
                Finish(Then::Nothing);
            else {
                page_ = static_cast<Page>(static_cast<u8>(page_) + 1);
                turned_ = true;
            }
        }
    }
    if (!wanted_)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();

    // What a Start card asked for, once the wizard is gone.
    switch (std::exchange(then_, Then::Nothing)) {
    case Then::Storage:
        ctx_.app.Explorer().SetOpen(true);
        break;
    case Then::Settings:
        settings_.Open();
        break;
    case Then::OpenModel:
        openDialog_.PickAndOpen();
        break;
    case Then::Nothing:
        break;
    }
}

void WelcomeWindow::BuildRail(f32 height) {
    const ImGuiStyle& style = ImGui::GetStyle();
    f32 wide = ImGui::GetFontSize() * 8.0f;
    for (const PageWords& page : kPages)
        wide = std::max(wide, ImGui::CalcTextSize(T(page.name)).x + style.FramePadding.x * 4.0f);
    if (ImGui::BeginChild("##rail", ImVec2(std::floor(wide), height))) {
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
        // No page waits on another: any of them, in any order.
        for (usize i = 0; i < static_cast<usize>(Page::Count); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool current = static_cast<usize>(page_) == i;
            if (ImGui::Selectable(T(kPages[i].name), current, 0, ImVec2(0.0f, ImGui::GetFrameHeight())) &&
                !current) {
                page_ = static_cast<Page>(i);
                turned_ = true;
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    // A rule between the rail and the page.
    const ImVec2 lo = ImGui::GetItemRectMin();
    const ImVec2 hi = ImGui::GetItemRectMax();
    const f32 x = hi.x + style.ItemSpacing.x;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), Style(ImGuiCol_Separator));
}

void WelcomeWindow::BuildPage(f32 width) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(T(kPages[static_cast<usize>(page_)].name));
    ImGui::Spacing();
    switch (page_) {
    case Page::Language:
        BuildLanguage(width);
        break;
    case Page::Look:
        BuildLook(width);
        break;
    case Page::Mouse:
        BuildMouse(width);
        break;
    case Page::Guide:
        BuildGuide(width);
        break;
    case Page::Updates:
        BuildUpdates(width);
        break;
    case Page::Start:
        BuildStart(width);
        break;
    case Page::Count:
        break;
    }
    ImGui::PopTextWrapPos();
}

void WelcomeWindow::BuildFooter() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool first = page_ == Page::Language;
    const bool last = page_ == Page::Start;
    const f32 pad = style.FramePadding.x * 2.0f;
    const auto buttonWidth = [pad](const char* text) {
        return std::max(ui::kDialogCancelWidth, ImGui::CalcTextSize(text).x + pad);
    };
    const f32 lineEnd = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    // Skip leaves everything as it stands; the last page has Finish instead.
    if (!last) {
        if (ImGui::Button(Id("welcome.skip").c_str()))
            Finish(Then::Nothing);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextUnformatted(
                Fill(Fill(T("welcome.skip.tip"), "{help}", MenuName("menu.help")), "{welcome}",
                     MenuName("menu.help.welcome"))
                    .c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
    }
    const std::string step = Fill(Fill(T("welcome.step"), "{step}", std::to_string(static_cast<i32>(page_) + 1)),
                                  "{count}", std::to_string(static_cast<i32>(Page::Count)));
    const char* back = T("welcome.back");
    const char* next = T(last ? "welcome.finish" : "welcome.next");
    const f32 backW = buttonWidth(back);
    const f32 nextW = buttonWidth(next);
    const f32 right = ImGui::CalcTextSize(step.c_str()).x + backW + nextW + style.ItemSpacing.x * 3.0f;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), lineEnd - right));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", step.c_str());
    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
    ImGui::BeginDisabled(first);
    if (ImGui::Button(Id("welcome.back").c_str(), ImVec2(backW, 0.0f))) {
        page_ = static_cast<Page>(static_cast<u8>(page_) - 1);
        turned_ = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button((std::string(next) + "###welcome.next").c_str(), ImVec2(nextW, 0.0f))) {
        if (last) {
            Finish(Then::Nothing);
        } else {
            page_ = static_cast<Page>(static_cast<u8>(page_) + 1);
            turned_ = true;
        }
    }
}

void WelcomeWindow::BuildLanguage(f32 width) {
    Paragraph(Fill(T("welcome.language.lead"), "{language}", MenuName("menu.language")));
    ImGui::Spacing();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x * 2.0f;
    constexpr i32 kColumns = 3;
    const f32 column = std::floor((width - style.ItemSpacing.x * (kColumns - 1)) / kColumns);
    const i18n::Language current =
        wantLanguage_ >= 0 ? static_cast<i18n::Language>(wantLanguage_) : i18n::Localizer::instance().current();
    i32 n = 0;
    // Each language in its own name and script, as the Language menu has them.
    for (const i18n::LanguageEntry& entry : i18n::languages()) {
        if (n++ % kColumns != 0)
            ImGui::SameLine();
        const bool active = entry.lang == current;
        if (ImGui::InvisibleButton(entry.code, ImVec2(column, line + pad * 2.0f)) && !active)
            wantLanguage_ = static_cast<i32>(entry.lang);
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::DrawCardPlate(dl, lo, hi, active, ImGui::IsItemHovered(), pad, line);
        dl->AddText(ImVec2(lo.x + pad * 2.0f + line, lo.y + pad), Style(ImGuiCol_Text), entry.endonym);
    }
}

void WelcomeWindow::BuildLook(f32 width) {
    Paragraph(T("welcome.look.lead"));
    // The Themes window's own cards, which pick as that window does.
    themes_.BuildCards(width);

    ImGui::SeparatorText(T("settings.general.background"));
    renderer::RenderSettings& render = ctx_.app.Service().Settings();
    tools::Rgb8 colour = tools::UnpackBgr(render.BackgroundColorRaw());
    const auto wear = [&](const tools::Rgb8& c) {
        render.SetBackgroundColor(c.r, c.g, c.b);
        ctx_.MarkSettingsDirty();
    };
    const f32 swatch = ImGui::GetFrameHeight() * 1.6f;
    const ImU32 accent = Style(ImGuiCol_ButtonActive);
    for (usize i = 0; i < kBackgrounds.size(); ++i) {
        const tools::Rgb8& c = kBackgrounds[i];
        const bool active = c.r == colour.r && c.g == colour.g && c.b == colour.b;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::InvisibleButton("##background", ImVec2(swatch, swatch)) && !active)
            wear(c);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const f32 round = ImGui::GetStyle().FrameRounding;
        // The ring is the one in use; the pointer only tints the edge.
        dl->AddRectFilled(ImVec2(lo.x + 3.0f, lo.y + 3.0f), ImVec2(hi.x - 3.0f, hi.y - 3.0f), IM_COL32(c.r, c.g, c.b, 255),
                          round);
        dl->AddRect(ImVec2(lo.x + 3.0f, lo.y + 3.0f), ImVec2(hi.x - 3.0f, hi.y - 3.0f),
                    Style(hovered ? ImGuiCol_Text : ImGuiCol_Border), round);
        if (active)
            dl->AddRect(lo, hi, accent, round + 2.0f, 0, 2.0f);
        ImGui::SameLine();
    }
    // A colour of the user's own: Settings' editor, its swatch on the button.
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (swatch - ImGui::GetFrameHeight()) * 0.5f);
    if (ui::ColorEditRgb8(Id("welcome.look.custom").c_str(), colour, ImGuiColorEditFlags_NoInputs))
        wear(colour);
}

void WelcomeWindow::BuildMouse(f32 width) {
    Paragraph(T("welcome.mouse.lead"));
    ImGui::Spacing();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x * 2.0f;
    const f32 half = std::floor((width - style.ItemSpacing.x) * 0.5f);
    const f32 picture = line * 6.0f;
    const f32 height = line * 2.0f + picture + line * 1.5f + pad * 3.0f;
    for (const mouse::Hand hand : {mouse::Hand::Right, mouse::Hand::Left}) {
        const bool right = hand == mouse::Hand::Right;
        if (!right)
            ImGui::SameLine();
        const bool active = hand_ == hand;
        if (ImGui::InvisibleButton(right ? "##hand.right" : "##hand.left", ImVec2(half, height)) && !active)
            hand_ = hand;
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::DrawCardPlate(dl, lo, hi, active, ImGui::IsItemHovered(), pad, line);
        dl->AddText(ImVec2(lo.x + pad * 2.0f + line, lo.y + pad), Style(ImGuiCol_Text),
                    T(right ? "mouse.right" : "mouse.left"));
        // The main button under the index finger: the left for a right hand.
        const ImVec2 centre(std::floor((lo.x + hi.x) * 0.5f), lo.y + pad + line * 2.0f + picture * 0.5f);
        DrawMouse(dl, centre, picture, right);
        const f32 gap = line * 0.8f;
        const f32 side = picture * 0.31f + gap;
        const f32 room = std::max(line, half * 0.5f - side - pad);
        const f32 top = centre.y - picture * 0.5f + line * 0.3f;
        // The main button's words on its side of the mouse, the other's on theirs.
        DrawButtonWords(dl, centre.x - side, top, room, true, T(right ? "mouse.panels.click" : "mouse.panels.menu"),
                        T(right ? "mouse.view.select" : "mouse.view.orbit"));
        DrawButtonWords(dl, centre.x + side, top, room, false, T(right ? "mouse.panels.menu" : "mouse.panels.click"),
                        T(right ? "mouse.view.orbit" : "mouse.view.select"));
        const std::string wheel =
            Fill(Fill(T("welcome.mouse.wheel"), "{zoom}", T("mouse.zoom")), "{pan}", T("mouse.view.pan"));
        const f32 wheelW = std::min(ImGui::CalcTextSize(wheel.c_str()).x, half - pad * 2.0f);
        dl->AddText(nullptr, 0.0f, ImVec2(std::floor(centre.x - wheelW * 0.5f), hi.y - pad - line * 1.2f),
                    Style(ImGuiCol_TextDisabled), wheel.c_str(), nullptr, half - pad * 2.0f);
    }
    // A setup of the user's own is kept until a hand is clicked.
    if (hadCustom_) {
        const bool active = hand_ == mouse::Hand::Custom;
        const std::string text = MouseMenu("welcome.mouse.custom");
        const f32 textW = width - pad * 3.0f - line;
        const f32 tall = ImGui::CalcTextSize(text.c_str(), nullptr, false, textW).y + pad * 2.0f;
        if (ImGui::InvisibleButton("##hand.custom", ImVec2(width, tall)) && !active)
            hand_ = mouse::Hand::Custom;
        const ImVec2 lo = ImGui::GetItemRectMin();
        const ImVec2 hi = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui::DrawCardPlate(dl, lo, hi, active, ImGui::IsItemHovered(), pad, line);
        dl->AddText(nullptr, 0.0f, ImVec2(lo.x + pad * 2.0f + line, lo.y + pad), Style(ImGuiCol_Text), text.c_str(),
                    nullptr, textW);
    }
    ImGui::Spacing();
    if (hand_ != mouse::ActiveHand())
        Paragraph(T("welcome.mouse.pending"));
    // Where the system trades the buttons already, Left hand would trade them back.
    if (platform::SystemSwapsMouseButtons()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::CautionInk());
        ImGui::TextWrapped("%s", T("welcome.mouse.swapped"));
        ImGui::PopStyleColor();
    } else {
        Quiet(T("welcome.mouse.system"));
    }
    Quiet(MouseMenu("welcome.mouse.later"));
}

void WelcomeWindow::BuildGuide(f32 width) {
    Paragraph(T("welcome.guide.lead"));
    ImGui::Spacing();

    // The menu strip and Help's list as they are, in the catalog's words: the
    // strip's names with Help lit, the Guide row lit under it.
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x;
    const char* strip[] = {T("menu.tools"), T("menu.preferences"), T("menu.language"), T("menu.help")};
    const std::string key = hotkeys::Label(hotkeys::Hotkey::Guide);
    const char* rows[] = {T("menu.help.guide"), T("menu.help.discord"), T("menu.help.updates"),
                          T("menu.help.welcome"), T("menu.help.about")};
    f32 listW = 0.0f;
    for (const char* row : rows)
        listW = std::max(listW, ImGui::CalcTextSize(row).x);
    listW += ImGui::CalcTextSize(key.c_str()).x + line * 2.0f + pad * 4.0f;
    const f32 stripH = line + pad * 2.0f;
    const f32 rowH = line + style.ItemSpacing.y;
    const f32 listH = rowH * static_cast<f32>(std::size(rows)) + pad * 2.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, stripH + listH + line));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 round = style.FrameRounding;
    dl->AddRectFilled(at, ImVec2(at.x + width, at.y + stripH), Style(ImGuiCol_MenuBarBg), round);
    f32 x = at.x + pad * 2.0f;
    f32 helpX = x;
    for (usize i = 0; i < std::size(strip); ++i) {
        const f32 wide = ImGui::CalcTextSize(strip[i]).x;
        const bool help = i + 1 == std::size(strip);
        if (help) {
            helpX = x - pad;
            dl->AddRectFilled(ImVec2(x - pad, at.y), ImVec2(x + wide + pad, at.y + stripH), Style(ImGuiCol_Header),
                              round);
        }
        dl->AddText(ImVec2(x, at.y + pad), Style(ImGuiCol_Text), strip[i]);
        x += wide + style.ItemSpacing.x * 2.0f + pad * 2.0f;
    }
    const ImVec2 listLo(std::min(helpX, at.x + width - listW), at.y + stripH);
    const ImVec2 listHi(listLo.x + listW, listLo.y + listH);
    dl->AddRectFilled(listLo, listHi, Style(ImGuiCol_PopupBg), round);
    dl->AddRect(listLo, listHi, Style(ImGuiCol_Border), round);
    f32 y = listLo.y + pad;
    for (usize i = 0; i < std::size(rows); ++i) {
        if (i == 0) {
            dl->AddRectFilled(ImVec2(listLo.x + pad, y), ImVec2(listHi.x - pad, y + rowH), Style(ImGuiCol_Header),
                              round);
            const f32 keyW = ImGui::CalcTextSize(key.c_str()).x;
            dl->AddText(ImVec2(listHi.x - pad * 3.0f - keyW, y + style.ItemSpacing.y * 0.5f),
                        Style(ImGuiCol_TextDisabled), key.c_str());
        }
        dl->AddText(ImVec2(listLo.x + pad * 3.0f, y + style.ItemSpacing.y * 0.5f), Style(ImGuiCol_Text), rows[i]);
        y += rowH;
    }

    Paragraph(Fill(Fill(T("welcome.guide.where"), "{help}", MenuName("menu.help")), "{guide}",
                   MenuName("menu.help.guide")));
    // The Guide command's key as it is bound now; none, no sentence.
    if (!key.empty())
        Paragraph(Fill(T("welcome.guide.key"), "{key}", key));
    Paragraph(T("welcome.guide.chapter"));
    ImGui::Spacing();
    const DocumentState& shown = ctx_.app.Documents().ActiveState();
    const bool staged = !GuidePage(shown).empty();
    ImGui::BeginDisabled(!staged);
    if (ImGui::Button(Id("welcome.guide.open").c_str()))
        OpenGuide(shown, ctx_.app.Window().Visible());
    ImGui::EndDisabled();
    if (!staged)
        Quiet(T("welcome.guide.missing"));
}

void WelcomeWindow::BuildUpdates(f32 width) {
    (void)width;
    // The box's words are the platform's: on Windows the check downloads and
    // installs, elsewhere it only says that a release is out.
    Paragraph(T(update::kInstalls ? "welcome.updates.lead" : "welcome.updates.lead.notify"));
    ImGui::Spacing();
    if (ImGui::Checkbox(T(ui::UpdateCheckKey()), &check_)) {
        UpdateSettings settings;
        settings.checkAtStartup = check_;
        settings.nightly = nightly_;
        SaveUpdateSettings(settings);
    }
    ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
    Quiet(T(ui::UpdateCheckTipKey()));
    ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::Spacing();
    if (update::kInstalls)
        Paragraph(Fill(Fill(T("welcome.updates.strip"), "{help}", MenuName("menu.help")), "{updates}",
                       MenuName("menu.help.updates")));
    Quiet(T("welcome.updates.source"));
}

void WelcomeWindow::BuildStart(f32 width) {
    const bool modelOpen = ctx_.app.Documents().Count() > 0;
    Paragraph(T(modelOpen ? "welcome.start.lead.open" : "welcome.start.lead"));
    ImGui::Spacing();
    const ImGuiStyle& style = ImGui::GetStyle();
    const f32 line = ImGui::GetTextLineHeight();
    const f32 pad = style.FramePadding.x * 2.0f;
    const f32 half = std::floor((width - style.ItemSpacing.x) * 0.5f);
    const f32 textW = half - pad * 2.0f;

    const bool found = !games_.empty();
    const std::string storageText = T("welcome.start.storage.text");
    const std::string storageFound =
        found ? Fill(T("welcome.start.storage.found"), "{games}", games_)
              : Fill(T("welcome.start.storage.none"), "{settings}", MenuName("menu.settings"));
    const std::string fileText = Fill(T("welcome.start.file.text"), "{formats}", formats_);
    // Both as tall as the taller, so the two buttons stand level.
    const auto tall = [textW](const std::string& text) {
        return ImGui::CalcTextSize(text.c_str(), nullptr, false, textW).y;
    };
    const f32 words = std::max(tall(storageText) + style.ItemSpacing.y + tall(storageFound), tall(fileText));
    const f32 icon = line * 1.6f;
    const f32 height = pad * 2.0f + icon + style.ItemSpacing.y * 3.0f + words + ImGui::GetFrameHeight();

    struct Card {
        const char* id;
        ui::Icon icon;
        const char* title;
        const std::string* text;
        const std::string* more;
        const char* button;
        Then then;
    };
    const Card cards[] = {
        {"##start.storage", ui::Icon::Storage, "welcome.start.storage", &storageText, &storageFound,
         found ? "menu.tools.storage_explorer" : "menu.settings", found ? Then::Storage : Then::Settings},
        {"##start.file", ui::Icon::Open, "welcome.start.file", &fileText, nullptr, "menu.file.open", Then::OpenModel},
    };
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::Toward(Style(ImGuiCol_WindowBg), Style(ImGuiCol_Text), 0.05f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.FrameRounding * 1.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    for (const Card& card : cards) {
        if (&card != cards)
            ImGui::SameLine();
        if (ImGui::BeginChild(card.id, ImVec2(half, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoScrollbar)) {
            // The ribbon's own glyph for it, which the user meets there next.
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ui::DrawIcon(ImGui::GetWindowDrawList(), card.icon, ImVec2(at.x + icon * 0.5f, at.y + icon * 0.5f), icon,
                         Style(ImGuiCol_Text));
            ImGui::SetCursorScreenPos(ImVec2(at.x + icon + style.ItemSpacing.x, at.y + (icon - line) * 0.5f));
            ImGui::TextUnformatted(T(card.title));
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + icon + style.ItemSpacing.y));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
            ImGui::TextUnformatted(card.text->c_str());
            if (card.more)
                Quiet(*card.more);
            ImGui::PopTextWrapPos();
            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(),
                                          ImGui::GetWindowHeight() - pad - ImGui::GetFrameHeight()));
            if (ImGui::Button(Id(card.button).c_str()))
                Finish(card.then);
        }
        ImGui::EndChild();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    Quiet(T("welcome.start.drop"));
}

} // namespace whiteout::flakes
