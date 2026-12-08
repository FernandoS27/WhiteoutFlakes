// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "localization.h"

#include "whiteout/flakes/util/path_utf8.h"

#include <array>
#include <filesystem>
#include <fstream>

namespace whiteout::flakes::i18n {

namespace {

constexpr std::array<LanguageEntry, 11> kLanguages = {{
    {Language::English, "en", "English"},
    {Language::Spanish, "es", "Español"},
    {Language::German, "de", "Deutsch"},
    {Language::French, "fr", "Français"},
    {Language::Italian, "it", "Italiano"},
    {Language::PortugueseBrazilian, "pt-br", "Português (Brasil)"},
    {Language::Russian, "ru", "Русский"},
    {Language::ChineseSimplified, "zh", "简体中文"},
    {Language::ChineseTraditional, "zh-hant", "繁體中文"},
    {Language::Japanese, "ja", "日本語"},
    {Language::Korean, "ko", "한국어"},
}};

/// Convert backslash escape sequences in catalog values to real characters, so
/// multi-line strings can live on a single INI line: `\n` -> newline,
/// `\t` -> tab, `\\` -> backslash.
std::string unescape(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            switch (in[i + 1]) {
            case 'n':
                out += '\n';
                ++i;
                continue;
            case 't':
                out += '\t';
                ++i;
                continue;
            case '\\':
                out += '\\';
                ++i;
                continue;
            default:
                break;
            }
        }
        out += in[i];
    }
    return out;
}

void replaceAll(std::string& text, std::string_view from, std::string_view to) {
    for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
}

} // namespace

std::span<const LanguageEntry> languages() {
    return kLanguages;
}

const char* languageCode(Language lang) {
    for (const auto& e : kLanguages)
        if (e.lang == lang)
            return e.code;
    return "en";
}

Language languageFromCode(std::string_view code, Language fallback) {
    for (const auto& e : kLanguages)
        if (code == e.code)
            return e.lang;
    return fallback;
}

Language languageFromLocale(std::string_view locale, Language fallback) {
    // Lower case, `_` read as `-`, the encoding and modifier dropped.
    std::string tag;
    for (const char c : locale) {
        if (c == '.' || c == '@')
            break;
        tag += c == '_' ? '-' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const std::string_view language = std::string_view(tag).substr(0, tag.find('-'));
    if (language == "zh") {
        const auto has = [&tag](std::string_view part) { return tag.find(part) != std::string::npos; };
        // The script first: Hong Kong's Simplified is Simplified.
        if (has("-hant"))
            return Language::ChineseTraditional;
        if (has("-hans"))
            return Language::ChineseSimplified;
        return has("-tw") || has("-hk") || has("-mo") ? Language::ChineseTraditional : Language::ChineseSimplified;
    }
    if (language == "pt")
        return Language::PortugueseBrazilian;
    for (const auto& e : kLanguages)
        if (language == e.code)
            return e.lang;
    return fallback;
}

Localizer& Localizer::instance() {
    static Localizer inst;
    return inst;
}

void Localizer::loadInto(StrMap& map, Language lang) const {
    map.clear();
    if (dir_.empty())
        return;

    // dir_ is UTF-8; convert explicitly so a non-ASCII install directory still
    // resolves on Windows.
    const auto path =
        io::FsPathFromUtf8(dir_) / (std::string(languageCode(lang)) + ".ini");
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
        return;

    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        // Strip a UTF-8 BOM if some editor added one to the first line.
        if (first) {
            first = false;
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
        }
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        map.insert_or_assign(line.substr(0, eq), unescape(line.substr(eq + 1)));
    }

    // The modifiers a mouse gesture reads, named for the keyboard in front of
    // the user: the catalog's own Ctrl and Alt, or a Mac's Cmd and Option.
    // Resolved here, once, so no caller is ever handed a token.
#if defined(__APPLE__)
    const std::string cmd = "Cmd";
    const std::string alt = "Option";
#else
    const auto ctrl = map.find(std::string_view{"hotkey.mod.ctrl"});
    const std::string cmd = ctrl != map.end() ? ctrl->second : "Ctrl";
    const std::string alt = "Alt";
#endif
    for (auto& [key, value] : map) {
        if (value.find("{mod.") == std::string::npos)
            continue;
        replaceAll(value, "{mod.cmd}", cmd);
        replaceAll(value, "{mod.alt}", alt);
    }
}

void Localizer::load(const std::string& langDir, Language lang) {
    dir_ = langDir;
    loadInto(english_, Language::English);
    setLanguage(lang);
}

void Localizer::setLanguage(Language lang) {
    current_ = lang;
    if (lang == Language::English)
        active_ = english_;
    else
        loadInto(active_, lang);
}

const char* Localizer::tr(const char* key) const {
    const std::string_view k{key};
    if (auto it = active_.find(k); it != active_.end())
        return it->second.c_str();
    if (auto it = english_.find(k); it != english_.end())
        return it->second.c_str();
    return key; // Fallback: show the key itself (keys are string literals).
}

const char* Localizer::english(const char* key) const {
    if (auto it = english_.find(std::string_view{key}); it != english_.end())
        return it->second.c_str();
    return key;
}

} // namespace whiteout::flakes::i18n
