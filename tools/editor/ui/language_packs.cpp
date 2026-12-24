#include "ui/language_packs.h"

#include "catalog_rules.h"
#include "imgui_theme.h"
#include "localization.h"
#include "platform/platform_paths.h"
#include "settings_ini.h"
#include "ui/hotkeys.h"
#include "ui/text_layout.h"
#include "ui/ui_context.h"
#include "ui/ui_metrics.h"
#include "ui/widgets.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <imgui.h>
#include <nfd.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

namespace whiteout::flakes {

namespace fs = std::filesystem;

namespace {

fs::path s_shotFile;

/// The file a dialog of these commands answers: the harness's, else the user's.
fs::path PickFile(bool save, const char* defaultName) {
    if (!s_shotFile.empty())
        return std::exchange(s_shotFile, {});
    const std::string name = i18n::Unshape(i18n::tr("menu.language.filter"));
    const nfdu8filteritem_t filter[] = {{name.c_str(), "ini"}};
    NFD::UniquePathU8 picked;
    const nfdresult_t result =
        save ? NFD::SaveDialog(picked, filter, 1, nullptr, defaultName) : NFD::OpenDialog(picked, filter, 1);
    return result == NFD_OKAY ? io::FsPathFromUtf8(picked.get()) : fs::path{};
}

const i18n::LanguageEntry* Entry(std::string_view code) {
    for (const i18n::LanguageEntry& e : i18n::languages())
        if (e.code == code)
            return &e;
    return nullptr;
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

void SetLanguagePackFileForShot(fs::path file) {
    s_shotFile = std::move(file);
}

void LanguagePacks::Install() {
    if (const fs::path file = PickFile(false, nullptr); !file.empty())
        Offer(file);
}

void LanguagePacks::Offer(const fs::path& file) {
    // The code is the file's name (D1), in lower case as discovery reads it.
    std::string name = io::PathToUtf8(file.filename());
    std::string code = name;
    std::transform(code.begin(), code.end(), code.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    if (code.size() <= 4 || !code.ends_with(".ini") || !i18n::ValidCode(code.substr(0, code.size() - 4))) {
        Fail("menu.language.install.bad_name", std::move(name));
        return;
    }
    code.resize(code.size() - 4);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        Fail("menu.language.install.unreadable", std::move(name));
        return;
    }
    file_ = file;
    code_ = std::move(code);
    const fs::path target = LanguagesDir() / (code_ + ".ini");
    std::error_code same;
    // A pack picked from the folder itself is installed already: no question.
    if (fs::exists(target, ec) && !(fs::equivalent(file_, target, same) && !same)) {
        const i18n::LanguageEntry* installed = Entry(code_);
        arg_ = installed ? installed->shown : code_;
        prompt_ = Prompt::Replace;
        raise_ = true;
        return;
    }
    Copy();
}

void LanguagePacks::Copy() {
    const fs::path dir = LanguagesDir();
    const fs::path target = dir / (code_ + ".ini");
    std::error_code same;
    const bool inPlace = fs::equivalent(file_, target, same) && !same;
    std::error_code ec;
    fs::create_directories(dir, ec);
    ec.clear();
    if (!inPlace)
        fs::copy_file(file_, target, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        Fail("menu.language.install.failed", io::PathToUtf8(dir));
        return;
    }
    // The window bakes the fonts again before the next frame if the pack
    // uses letters they left out (PlatformWindow::KeepFontsCurrent).
    i18n::Localizer& localizer = i18n::Localizer::instance();
    localizer.rescan();
    localizer.setLanguage(code_);
    ctx_.MarkSettingsDirty();

    const i18n::LanguageEntry* entry = Entry(code_);
    arg_ = entry ? entry->shown : code_;
    percent_ = entry ? entry->percent() : 0;
    dropped_ = entry ? entry->dropped : 0u;
    // What it would show that no font has, whether the rules keep it or not.
    const std::string text = ReadAll(target);
    std::string values;
    for (const i18n::CatalogLine& line : i18n::ParseCatalog(text))
        values.append(line.value).push_back('\n');
    undrawable_ = UndrawableGlyphs(values);
    prompt_ = Prompt::Report;
    raise_ = true;
}

void LanguagePacks::Fail(const char* key, std::string arg) {
    errorKey_ = key;
    arg_ = std::move(arg);
    prompt_ = Prompt::Error;
    raise_ = true;
}

void LanguagePacks::SaveTemplate() {
    i18n::Localizer& localizer = i18n::Localizer::instance();
    // A pack's own name, so an update after a release saves over it.
    const i18n::LanguageEntry* entry = Entry(localizer.current());
    const std::string name = entry && entry->pack ? entry->code + ".ini" : std::string();
    const fs::path file = PickFile(true, name.empty() ? nullptr : name.c_str());
    if (file.empty())
        return;
    const std::string text = localizer.translationTemplate();
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out)
        Fail("menu.language.template.failed", io::PathToUtf8(file));
}

void LanguagePacks::OpenFolder() {
    const fs::path dir = LanguagesDir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    // Revealing a file opens the folder it is in; the folder alone opens its
    // parent. The active pack's file, else any.
    fs::path shown = dir;
    const i18n::LanguageEntry* entry = Entry(i18n::Localizer::instance().current());
    if (entry && entry->pack) {
        shown = dir / (entry->code + ".ini");
    } else {
        for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator{}; it.increment(ec))
            if (it->is_regular_file(ec)) {
                shown = it->path();
                break;
            }
    }
    platform::RevealInFileBrowser(shown);
}

void LanguagePacks::Reload() {
    i18n::Localizer::instance().rescan();
}

void LanguagePacks::Build() {
    constexpr const char* kId = "###language_pack";
    if (raise_) {
        ImGui::OpenPopup(kId);
        raise_ = false;
    }
    if (!ui::BeginModal(i18n::tr("menu.language.install.title"), kId))
        return;
    const f32 wrap = ImGui::GetFontSize() * 32.0f;
    char line[1024];
    const auto say = [&line, wrap](const char* key, auto... args) {
        std::snprintf(line, sizeof(line), i18n::tr(key), args...);
        ui::WrappedText(line, wrap);
    };
    bool replace = false;
    bool close = hotkeys::Pressed(hotkeys::Hotkey::Cancel);
    if (prompt_ == Prompt::Replace) {
        say("menu.language.install.replace", arg_.c_str());
        ImGui::Separator();
        const char* label = i18n::tr("menu.language.install.replace_button");
        const f32 pad = ImGui::GetStyle().FramePadding.x * 2.0f;
        replace = ImGui::Button(label, ImVec2(std::max(f32{ui::kDialogButtonWidth}, ImGui::CalcTextSize(label).x + pad), 0));
        ImGui::SameLine();
        close |= ImGui::Button(i18n::tr("app.cancel"), ImVec2(ui::kDialogCancelWidth, 0.0f));
    } else {
        if (prompt_ == Prompt::Error) {
            say(errorKey_, arg_.c_str());
        } else {
            say("menu.language.install.done", arg_.c_str());
            if (percent_ < 100)
                say("menu.language.install.complete", percent_);
            if (dropped_ > 0)
                say("menu.language.install.dropped", dropped_);
            if (!undrawable_.empty()) {
                // As code points: the letters themselves would draw as '?'.
                std::string codes;
                for (std::size_t i = 0; i < undrawable_.size() && i < 24; ++i) {
                    char code[16];
                    std::snprintf(code, sizeof(code), "%sU+%04X", i ? " " : "", undrawable_[i]);
                    codes += code;
                }
                if (undrawable_.size() > 24)
                    codes += " \xE2\x80\xA6";
                say("menu.language.install.undrawable", codes.c_str());
            }
        }
        ImGui::Separator();
        close |= ImGui::Button(i18n::tr("app.close"), ImVec2(ui::kDialogButtonWidth, 0.0f));
    }
    if (replace || close) {
        ImGui::CloseCurrentPopup();
        if (!replace)
            prompt_ = Prompt::None;
    }
    ImGui::EndPopup();
    // Outside the popup: the copy may raise the report, which reopens it.
    if (replace)
        Copy();
}

} // namespace whiteout::flakes
