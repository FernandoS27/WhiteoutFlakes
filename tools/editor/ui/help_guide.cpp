#include "ui/help_guide.h"

#include "documents/document.h"
#include "imgui_theme.h"
#include "localization.h"
#include "platform/platform_paths.h"
#include "settings_ini.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>

namespace whiteout::flakes {

namespace fs = std::filesystem;

namespace {

// @p page as a `file:` address, every byte outside the unreserved set escaped.
std::string FileAddress(const fs::path& page) {
    std::string path = io::PathToUtf8(page);
    for (char& c : path)
        if (c == '\\')
            c = '/';
    // C:/x is file:///C:/x, /x is file:///x, and a share, //host/x, is file://host/x.
    std::string out = path.rfind("//", 0) == 0 ? "file:" : path.rfind("/", 0) == 0 ? "file://" : "file:///";
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (const char raw : path) {
        const auto c = static_cast<unsigned char>(raw);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                           c == ':' || c == '-' || c == '.' || c == '_' || c == '~';
        if (plain) {
            out += raw;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

// A page of our own that sends the browser on to @p page with the interface's
// theme in its address, where the guide's pages read it (scripts/guide.py). The
// system starts a browser on a file's path and nothing after it, so the theme
// cannot ride on the guide's own page. Empty when it cannot be written.
fs::path WriteGuideDoor(const fs::path& folder, const fs::path& page, bool light) {
    const fs::path door = folder / "WhiteoutFlakesGuide.html";
    const std::string address = FileAddress(page) + (light ? "?theme=light" : "?theme=dark");
    std::ofstream out(door, std::ios::binary | std::ios::trunc);
    // On the guide's own ground (guide.css), so the moment before it moves on
    // is not a white flash. The link is for a browser that runs no script.
    out << "<!doctype html>\n<meta charset=\"utf-8\">\n<title>WhiteoutFlakes+</title>\n"
        << "<style>html { background: " << (light ? "#eceef1" : "#1c262b") << "; } a { color: "
        << (light ? "#1557c0" : "#9cc4ff") << "; font: 16px sans-serif; }</style>\n"
        << "<script>location.replace(\"" << address << "\");</script>\n"
        << "<a href=\"" << address << "\">WhiteoutFlakes+ Guide</a>\n";
    out.flush();
    return out ? door : fs::path{};
}

#if defined(__APPLE__)
// Safari reads a local page's files only from under the folder of the file it
// was asked to open: a door in the temp folder is refused the guide, and a
// chapter opened by itself is refused `../guide.css`. So the door stands at the
// root of a copy of @p guide in the user's cache, the bundle being read-only.
// Empty when the copy cannot be made.
fs::path GuideCopyForBrowser(const fs::path& guide) {
    const char* home = std::getenv("HOME");
    if (!home || !*home)
        return {};
    const fs::path copy = fs::path(home) / "Library" / "Caches" / "WhiteoutFlakes" / "guide";
    std::error_code ec;
    fs::create_directories(copy, ec);
    if (ec)
        return {};
    fs::copy(guide, copy, fs::copy_options::recursive | fs::copy_options::update_existing, ec);
    return ec ? fs::path{} : copy;
}
#endif

} // namespace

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
    // The guide wears the interface's theme, dark or light.
    const bool light = ActiveInterfaceTheme() == InterfaceTheme::Light;
    // Said in the log, for when no browser answers.
    std::cerr << "[viewer] Guide: " << io::PathToUtf8(page) << " (" << (light ? "light" : "dark") << ")\n";
    if (!launch)
        return true;
    std::error_code ec;
    fs::path shown = page;
    fs::path folder = fs::temp_directory_path(ec);
#if defined(__APPLE__)
    const fs::path guide = AssetDir() / "guide";
    if (const fs::path copy = GuideCopyForBrowser(guide); !copy.empty()) {
        shown = copy / page.lexically_relative(guide);
        folder = copy;
        ec.clear();
    }
#endif
    const fs::path door = ec ? fs::path{} : WriteGuideDoor(folder, shown, light);
    platform::OpenInBrowser(door.empty() ? shown : door);
    return true;
}

} // namespace whiteout::flakes
