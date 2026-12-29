#include "ui/menu_bar.h"

#include "app/platform_window.h"
#include "app/storage_explorer_host.h"
#include "app/viewer_app.h"
#include "capture/export_window.h"
#include "documents/document.h"
#include "documents/document_manager.h"
#include "documents/playback_controller.h"
#include "edit/edit_document.h"
#include "edit/edit_session.h"
#include "edit/tvanim.h"
#include "export/model_export_service.h"
#include "imgui_palette.h"
#include "imgui_ribbon.h"
#include "localization.h"
#include "renderer/model/model_instance.h"
#include "renderer/render_service.h"
#include "ui/about_window.h"
#include "ui/export_dialogs.h"
#include "ui/help_guide.h"
#include "ui/hotkeys.h"
#include "ui/hotkeys_window.h"
#include "ui/interface_window.h"
#include "ui/language_packs.h"
#include "ui/mouse_window.h"
#include "ui/open_dialog.h"
#include "ui/services/animation_manager.h"
#include "ui/services/curve_editor.h"
#include "ui/settings_window.h"
#include "ui/text_layout.h"
#include "ui/themes_window.h"
#include "ui/ui_context.h"
#include "ui/update_window.h"
#include "ui/welcome_window.h"
#include "ui/whats_new_window.h"
#include "ui/workspaces/animations/tvanim_window.h"

#include <imgui.h>

#include <cstdio>

namespace whiteout::flakes {

namespace {

// Help's invitation to the Whiteout Discord server.
constexpr const char* kDiscordInvite = "https://discord.gg/4cvEDPMGn3";

} // namespace

MenuBar::MenuBar(UiContext& ctx, OpenDialog& openDialog, ExportDialogs& exportDialogs, ExportWindow& exportWindow,
                 SettingsWindow& settings, AnimationManager& animationManager, CurveEditor& curveEditor,
                 HotkeysWindow& hotkeys, MouseWindow& mouse, InterfaceWindow& interfaceWindow, ThemesWindow& themes,
                 AboutWindow& about, UpdateWindow& update, WelcomeWindow& welcome, WhatsNewWindow& whatsNew,
                 LanguagePacks& languagePacks)
    : ctx_(ctx), openDialog_(openDialog), exportDialogs_(exportDialogs), exportWindow_(exportWindow),
      settings_(settings), animationManager_(animationManager), curveEditor_(curveEditor), hotkeys_(hotkeys),
      mouse_(mouse), interfaceWindow_(interfaceWindow), themes_(themes), about_(about), update_(update),
      welcome_(welcome), whatsNew_(whatsNew), languagePacks_(languagePacks) {}

void MenuBar::BuildStrip() {
    // Every frame: a window appearing takes focus and closes popups.
    if (shotMenuKey_)
        ImGui::OpenPopup(i18n::tr(shotMenuKey_), ImGuiPopupFlags_NoReopen);

    // What the view shows is the viewport's own menu (ui/viewport_menu.h).
    // Settings rides with the Storage Explorer rather than sitting on the strip
    // by itself: the ribbon's Tools group is where both are one click away. The
    // log is a tool too, now that there is no Debug menu to hold it.
    if (ImGui::BeginMenu(i18n::tr("menu.tools"))) {
        bool explorerOpen = ctx_.app.Explorer().IsOpen();
        if (ImGui::MenuItem(i18n::tr("menu.tools.storage_explorer"), nullptr, &explorerOpen))
            ctx_.app.Explorer().SetOpen(explorerOpen);
        if (ImGui::MenuItem(i18n::tr("menu.settings")))
            settings_.Open();
        // Sequences and the Curve Editor, whose windows live in Animations
        // (EDIT_MODE_ANIMATIONS_DESIGN.md §7.1, EDIT_MODE_CURVE_EDITOR_DESIGN.md
        // §3.1).
        if (ctx_.app.Documents().ActiveState().mode == ViewerMode::Edit) {
            const bool animations = ctx_.app.Documents().ActiveState().workspace == Workspace::Animations;
            bool open = animationManager_.IsOpen();
            if (ImGui::MenuItem(i18n::tr("menu.tools.sequences"), nullptr, &open, animations)) {
                if (open)
                    animationManager_.Open();
                else
                    animationManager_.Close();
            }
            // In Effects, rooted at the effect: the selection it follows.
            const bool effects = ctx_.app.Documents().ActiveState().workspace == Workspace::Effects;
            if (ImGui::MenuItem(i18n::tr("menu.tools.curve_editor"), nullptr, false, animations || effects))
                curveEditor_.OpenTool({}, effects);
            // The TVAnim Editor, where the session's game has its part written.
            const edit::EditSession* session = ctx_.app.Edit().Session();
            if (ImGui::MenuItem(i18n::tr("menu.tools.tvanim"), nullptr, TvAnimWindowUp(ctx_.app),
                                animations && session && edit::TvGameOf(session->Profile())))
                ctx_.ToggleTvAnim();
        }
        ImGui::Separator();
        ImGui::MenuItem(i18n::tr("menu.debug.log_console"), nullptr, &showLogConsole_);
#if WDX_HAVE_MCP
        ImGui::MenuItem(i18n::tr("menu.tools.mcp_log"), nullptr, &showMcpLog_);
#endif
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu(i18n::tr("menu.preferences"))) {
        if (ImGui::MenuItem(i18n::tr("menu.preferences.hotkeys")))
            hotkeys_.Open();
        if (ImGui::MenuItem(i18n::tr("menu.preferences.mouse")))
            mouse_.Open();
        if (ImGui::MenuItem(i18n::tr("menu.preferences.interface")))
            interfaceWindow_.Open();
        if (ImGui::MenuItem(i18n::tr("menu.preferences.themes")))
            themes_.Open();
        ImGui::EndMenu();
    }

    // Each language by its own `language.name`, in its own script, not
    // translated: the atlas bakes every catalog's glyphs. Switching swaps the
    // in-memory catalog, so the whole UI re-localises next frame.
    if (ImGui::BeginMenu(i18n::tr("menu.language"))) {
        const std::string current = i18n::Localizer::instance().current();
        for (const i18n::LanguageEntry& e : i18n::languages()) {
            // By code: two packs may give themselves one name.
            ImGui::PushID(e.code.c_str());
            // A pack's row says how much of it is translated (D10).
            char complete[32] = "";
            if (e.pack)
                std::snprintf(complete, sizeof(complete), i18n::tr("menu.language.complete"), e.percent());
            if (ImGui::MenuItem(e.shown.c_str(), e.pack ? complete : nullptr, e.code == current)) {
                i18n::Localizer::instance().setLanguage(e.code);
                ctx_.MarkSettingsDirty();
            }
            if (e.dropped > 0 && ImGui::IsItemHovered()) {
                char dropped[256];
                std::snprintf(dropped, sizeof(dropped), i18n::tr("menu.language.dropped"), e.dropped);
                ui::Tooltip(dropped);
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        using hotkeys::Hotkey;
        const auto command = [](const char* key, const char* tip, Hotkey hotkey) {
            const bool chosen = ImGui::MenuItem(i18n::tr(key), hotkeys::Label(hotkey).c_str());
            if (ImGui::IsItemHovered())
                ui::Tooltip(i18n::tr(tip));
            return chosen;
        };
        if (command("menu.language.install", "menu.language.install.tip", Hotkey::LanguageInstall))
            languagePacks_.Install();
        if (command("menu.language.template", "menu.language.template.tip", Hotkey::LanguageTemplate))
            languagePacks_.SaveTemplate();
        if (command("menu.language.folder", "menu.language.folder.tip", Hotkey::LanguageFolder))
            languagePacks_.OpenFolder();
        if (command("menu.language.reload", "menu.language.reload.tip", Hotkey::LanguageReload))
            languagePacks_.Reload();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu(i18n::tr("menu.help"))) {
        // Greyed where no guide is staged beside the exe.
        const DocumentState& shown = ctx_.app.Documents().ActiveState();
        if (ImGui::MenuItem(i18n::tr("menu.help.guide"), hotkeys::Label(hotkeys::Hotkey::Guide).c_str(), false,
                            !GuidePage(shown).empty()))
            OpenGuide(shown, ctx_.app.Window().Visible());
        // In the browser, by the platform's shell, as the About window's links.
        if (ImGui::MenuItem(i18n::tr("menu.help.discord"))) {
            const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
            if (platform.Platform_OpenInShellFn)
                platform.Platform_OpenInShellFn(ImGui::GetCurrentContext(), kDiscordInvite);
        }
        // The releases page, where the platform does not install updates.
        if (ImGui::MenuItem(i18n::tr("menu.help.updates")))
            update_.CheckFromHelp();
        // The release notes, greyed where they are not staged beside the exe.
        if (ImGui::MenuItem(i18n::tr("menu.help.whats_new"), nullptr, false, WhatsNewWindow::Available()))
            whatsNew_.Open();
        // The first launch's wizard again, on its first page.
        if (ImGui::MenuItem(i18n::tr("menu.help.welcome")))
            welcome_.Open();
        if (ImGui::MenuItem(i18n::tr("menu.help.about")))
            about_.Open();
        ImGui::EndMenu();
    }
    update_.BuildIndicator();
    BuildSoftwareSign();
}

// The notice at launch shows once (ui/backend_notice.h) and is soon forgotten;
// this stays for as long as the processor draws. A click opens the backend's
// setting.
void MenuBar::BuildSoftwareSign() {
    if (!ctx_.app.Window().Backend().software)
        return;
    ImGui::SameLine();
    // A dot and a word, as the update's sign has them.
    const char* label = i18n::tr("backend.software");
    const f32 line = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size(line + ImGui::CalcTextSize(label).x, ImGui::GetFrameHeight());
    if (ImGui::InvisibleButton("##backend.software", size))
        settings_.OpenGeneral();
    if (ImGui::BeginItemTooltip()) {
        ui::WrappedText(i18n::tr("backend.notice.software"), ImGui::GetFontSize() * 26.0f);
        ImGui::EndTooltip();
    }
    at.y += ImGui::GetStyle().FramePadding.y; // the menus' own line
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(ImVec2(at.x + line * 0.4f, at.y + line * 0.5f), line * 0.26f,
                          ui::ChromeInk(IM_COL32(242, 191, 64, 255)));
    draw->AddText(ImVec2(at.x + line, at.y), ImGui::GetColorU32(ImGuiCol_Text), label);
}

void MenuBar::BuildFileItems() {
    ViewerApp& app = ctx_.app;
    // New asks which profile the model is authored in and opens it straight
    // into Edit Mode (EDIT_MODE_DESIGN.md §1.3). Raised rather than opened
    // from here: the prompt makes a tab, and a menu cannot do that from inside
    // itself.
    // The keys as the registry has them now (ui/hotkeys.h), not as they shipped.
    if (ImGui::MenuItem(i18n::tr("menu.file.new"), hotkeys::Label(hotkeys::Hotkey::New).c_str()))
        ctx_.newModelRequested = true;
    if (ImGui::MenuItem(i18n::tr("menu.file.open"), hotkeys::Label(hotkeys::Hotkey::Open).c_str()))
        openDialog_.PickAndOpen();
    // Save is Edit Mode's: the buffer to the `.wem` it came from or last went
    // to, asking where the first time (ExportDialogs::Save).
    if (app.Edit().Session() && ImGui::MenuItem(i18n::tr("menu.file.save"), hotkeys::Label(hotkeys::Hotkey::Save).c_str()))
        exportDialogs_.Save();
    // Save As writes a model back in its own format: MDX/MDL, a `.m3` through
    // the M3 writer, an effect copied verbatim, and a WEM model — the edit
    // buffer, a `.wem` tab — as `.wem`. A `.m2` has no writer, so the item
    // greys out rather than opening a dialog that can only fail at the end.
    const ModelCapabilities caps = app.Exports().Capabilities();
    if (ImGui::MenuItem(i18n::tr("menu.file.save_as"), hotkeys::Label(hotkeys::Hotkey::SaveAs).c_str(), false,
                        caps.saveAs()))
        exportDialogs_.SaveAs();
    // Separate from Save As: everything in here CONVERTS. Every model this build
    // draws can be written to WEM, which is why the submenu is gated on the
    // model's source; the game targets keep their own gates inside.
    if (ImGui::BeginMenu(i18n::tr("menu.file.export"), caps.exportWem)) {
        if (ImGui::MenuItem(i18n::tr("menu.file.export_wem"), nullptr, false, caps.exportWem))
            exportDialogs_.ExportWem();
        // A parsed Warcraft III model uses Save As, which does not have to derive
        // a material set it already carries; a WEM model is written as either
        // generation here. The M3 row is the same one game over.
        if (ImGui::MenuItem(i18n::tr("menu.file.export_mdx"), nullptr, false, caps.exportMdx))
            exportDialogs_.ExportMdx();
        if (ImGui::MenuItem(i18n::tr("menu.file.export_m3"), nullptr, false, caps.exportM3))
            exportDialogs_.ExportM3();
        // The clips alone, for an `.m3` that exists.
        if (ImGui::MenuItem(i18n::tr("menu.file.export_m3a"), nullptr, false, caps.exportM3a))
            exportDialogs_.ExportM3a();
        // And out of the family altogether, for Blender and everything else.
        if (ImGui::MenuItem(i18n::tr("menu.file.export_gltf"), nullptr, false, caps.exportGltf))
            exportDialogs_.ExportGltf();
        if (ImGui::MenuItem(i18n::tr("menu.file.export_obj"), nullptr, false, caps.exportObj))
            exportDialogs_.ExportObj();
        if (ImGui::MenuItem(i18n::tr("menu.file.export_fbx"), nullptr, false, caps.exportFbx))
            exportDialogs_.ExportFbx();
        // The pose on screen as one closed solid, for a 3D printer.
        if (ImGui::MenuItem(i18n::tr("menu.file.export_print"), nullptr, false, caps.exportPrint))
            exportDialogs_.ExportPrint();
        ImGui::EndMenu();
    }
    // An export aimed at a map, a mod or an MPQ the user already has: the
    // model and every file it names go inside it (archive_commit.h).
    if (ImGui::BeginMenu(i18n::tr("menu.file.commit"), caps.commitMdx || caps.commitM3)) {
        if (ImGui::MenuItem(i18n::tr("menu.file.commit_mdx"), nullptr, false, caps.commitMdx))
            exportDialogs_.CommitMdx();
        // A map saved as a folder has no file for that dialog to pick.
        if (ImGui::MenuItem(i18n::tr("menu.file.commit_mdx_folder"), nullptr, false, caps.commitMdx))
            exportDialogs_.CommitMdxFolder();
        // Heroes has no map or mod to commit to (EDIT_MODE_SC2_PROFILE_PLAN.md
        // Q12): the row says where its model goes instead.
        const bool heroes =
            app.Documents().ActiveState().ShownProfile() == ::whiteout::models::wem::ProfileId::Heroes;
        if (ImGui::MenuItem(i18n::tr("menu.file.commit_m3"), nullptr, false, caps.commitM3 && !heroes))
            exportDialogs_.CommitM3();
        if (heroes && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", i18n::tr("menu.file.commit_m3.heroes"));
        ImGui::EndMenu();
    }
    const bool hasModel = !app.Documents().ActiveState().modelPath.empty();
    const bool hasAnims = hasModel && !app.Playback().SequenceNames().empty();
    if (ImGui::MenuItem(i18n::tr("menu.file.export_frames"), nullptr, exportWindow_.IsOpen(), hasAnims)) {
        if (exportWindow_.IsOpen())
            exportWindow_.Close();
        else
            exportWindow_.Open(app.Playback().ActiveSequence());
    }
    // The only way out of Edit Mode: it discards the buffer and reloads the file
    // from disk, so it asks first when there are unsaved edits. There is
    // deliberately no automatic "back to Preview" — a mode that silently throws
    // away edits is a bug report (EDIT_MODE_DESIGN.md §2.1).
    if (app.Documents().ActiveState().mode == ViewerMode::Edit) {
        ImGui::Separator();
        if (ImGui::MenuItem(i18n::tr("menu.file.close_editor")))
            ctx_.closeEditorRequested = true;
    }
    // A Mac quits from its application menu, through that prompt too.
#if !defined(__APPLE__)
    ImGui::Separator();
    // Through the same prompt as the window's close button (ViewerUI).
    if (ImGui::MenuItem(i18n::tr("menu.file.exit")))
        ctx_.quitRequested = true;
#endif
}

} // namespace whiteout::flakes
