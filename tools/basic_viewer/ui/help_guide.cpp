#include "ui/help_guide.h"

#include "documents/document.h"
#include "localization.h"
#include "platform/platform_paths.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <iostream>
#include <string>
#include <system_error>

namespace whiteout::flakes {

namespace fs = std::filesystem;

fs::path GuidePage(const DocumentState& state) {
    std::error_code ec;
    const fs::path guide = AssetDir() / "guide";
    // A language the guide is not written in yet reads the English.
    fs::path pages = guide / i18n::languageCode(i18n::Localizer::instance().current());
    if (!fs::is_directory(pages, ec))
        pages = guide / "en";
    // A workspace's chapter is named by its key (`guide/guide.json`). Preview
    // mode, and a workspace whose chapter is not written yet, get the first page.
    if (state.mode == ViewerMode::Edit) {
        const fs::path chapter = pages / (std::string(WorkspaceKey(state.workspace)) + ".html");
        if (fs::is_regular_file(chapter, ec))
            return chapter;
    }
    const fs::path first = pages / "index.html";
    return fs::is_regular_file(first, ec) ? first : fs::path{};
}

bool OpenGuide(const DocumentState& state, bool launch) {
    const fs::path page = GuidePage(state);
    if (page.empty())
        return false;
    // Said in the log, for when no browser answers.
    std::cerr << "[viewer] Guide: " << io::PathToUtf8(page) << "\n";
    if (launch)
        platform::OpenInBrowser(page);
    return true;
}

} // namespace whiteout::flakes
