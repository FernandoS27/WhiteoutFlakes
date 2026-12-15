// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "localization.h"

#include "catalog_rules.h"
#include "whiteout/flakes/util/path_utf8.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace whiteout::flakes::i18n {

namespace fs = std::filesystem;

namespace {

/// The shipped catalogs, in the order the Language menu lists them.
constexpr std::array<std::string_view, 11> kShipped = {"en", "es", "de",      "fr", "it", "pt-br",
                                                       "ru", "zh", "zh-hant", "ja", "ko"};

constexpr std::string_view kNameKey = "language.name";
constexpr std::string_view kBaseKey = "language.base";
constexpr std::string_view kDirectionKey = "language.direction";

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

/// @p map's values as tr() hands them out: escapes undone, and the modifiers
/// a mouse gesture reads named for the keyboard in front of the user: the
/// catalog's own Ctrl and Alt, or a Mac's Cmd and Option. Resolved here, once,
/// so no caller is ever handed a token.
template <typename Map>
void finish(Map& map) {
    for (auto& [key, value] : map)
        if (value.find('\\') != std::string::npos)
            value = unescape(value);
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

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open())
        return {};
    const std::streamoff size = in.tellg();
    if (size <= 0)
        return {};
    std::string bytes(static_cast<size_t>(size), '\0');
    in.seekg(0);
    in.read(bytes.data(), size);
    if (!in)
        return {};
    return bytes;
}

fs::path catalogPath(const std::string& dir, std::string_view code) {
    // UTF-8 converted explicitly, so a non-ASCII folder still resolves on Windows.
    return io::FsPathFromUtf8(dir) / (std::string(code) + ".ini");
}

/// The codes of the catalogs in @p dir, sorted: each `<code>.ini` whose code
/// is valid (D1). Any other file is not a catalog.
std::vector<std::string> catalogCodes(const std::string& dir) {
    std::vector<std::string> codes;
    if (dir.empty())
        return codes;
    std::error_code ec;
    fs::directory_iterator it(io::FsPathFromUtf8(dir), ec);
    for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        const std::string name = io::PathToUtf8(it->path().filename());
        if (name.size() > 4 && name.ends_with(".ini")) {
            const std::string_view code = std::string_view(name).substr(0, name.size() - 4);
            if (ValidCode(code))
                codes.emplace_back(code);
        }
    }
    std::sort(codes.begin(), codes.end());
    return codes;
}

/// The catalog's `language.name` as written, read only as far as its line,
/// which the shipped catalogs keep near the top. Empty when it has none.
std::string readName(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        std::string_view view = line;
        if (view.starts_with("\xEF\xBB\xBF"))
            view.remove_prefix(3);
        if (!view.empty() && view.back() == '\r')
            view.remove_suffix(1);
        if (const auto parsed = ParseLine(view); parsed && parsed->key == kNameKey)
            return std::string(parsed->value);
    }
    return {};
}

/// @p a against @p b, ASCII letters compared without their case: `ca` before
/// `Polski`. Other bytes in UTF-8 order, which is code point order.
int compareNames(std::string_view a, std::string_view b) {
    const auto fold = [](char c) {
        return static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    };
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (fold(a[i]) != fold(b[i]))
            return fold(a[i]) < fold(b[i]) ? -1 : 1;
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

/// A template's mark for a line still in English (translationTemplate).
constexpr std::string_view kUntranslatedMark = "# untranslated";

/// The keys of @p text whose line follows kUntranslatedMark, other comments
/// between: shown as written, but not counted as translated.
std::unordered_set<std::string_view> untranslatedKeys(std::string_view text) {
    std::unordered_set<std::string_view> keys;
    bool marked = false;
    while (!text.empty()) {
        const std::size_t eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line == kUntranslatedMark) {
            marked = true;
        } else if (const auto parsed = ParseLine(line)) {
            if (marked)
                keys.insert(parsed->key);
            marked = false;
        }
    }
    return keys;
}

std::size_t shippedRank(std::string_view code) {
    return static_cast<std::size_t>(std::find(kShipped.begin(), kShipped.end(), code) - kShipped.begin());
}

/// @p arg written with @p spec, a conversion of a value ("%5.2f", "%zu"), its
/// length modifier made to fit the argument's kind.
void appendArgument(std::string& out, std::string_view spec, const FormatArg& arg) {
    const char kind = spec.back();
    std::string head(spec.substr(0, spec.size() - 1));
    while (!head.empty() && std::string_view("hlLzjt").find(head.back()) != std::string_view::npos)
        head.pop_back();
    if (head.find('*') != std::string::npos) {
        assert(!"i18n::Format: a '*' width takes an argument of its own");
        out += spec;
        return;
    }
    using Kind = FormatArg::Kind;
    const auto asSigned = [&arg]() -> long long {
        assert(arg.kind != Kind::String && "i18n::Format: a string for a number");
        return arg.kind == Kind::Signed     ? arg.i
               : arg.kind == Kind::Unsigned ? static_cast<long long>(arg.u)
               : arg.kind == Kind::Double   ? static_cast<long long>(arg.d)
                                            : 0;
    };
    const auto asUnsigned = [&arg]() -> unsigned long long {
        assert(arg.kind != Kind::String && "i18n::Format: a string for a number");
        return arg.kind == Kind::Unsigned ? arg.u
               : arg.kind == Kind::Signed ? static_cast<unsigned long long>(arg.i)
               : arg.kind == Kind::Double ? static_cast<unsigned long long>(arg.d)
                                          : 0;
    };
    const auto asDouble = [&arg]() -> double {
        assert(arg.kind != Kind::String && "i18n::Format: a string for a number");
        return arg.kind == Kind::Double     ? arg.d
               : arg.kind == Kind::Signed   ? static_cast<double>(arg.i)
               : arg.kind == Kind::Unsigned ? static_cast<double>(arg.u)
                                            : 0.0;
    };
    // snprintf twice when the first buffer is short: a long file name, say.
    const auto print = [&out](const std::string& format, auto value) {
        char buffer[256];
        const int n = std::snprintf(buffer, sizeof buffer, format.c_str(), value);
        if (n < 0)
            return;
        if (static_cast<std::size_t>(n) < sizeof buffer) {
            out.append(buffer, static_cast<std::size_t>(n));
            return;
        }
        const std::size_t at = out.size();
        out.resize(at + static_cast<std::size_t>(n) + 1);
        std::snprintf(out.data() + at, static_cast<std::size_t>(n) + 1, format.c_str(), value);
        out.resize(at + static_cast<std::size_t>(n));
    };
    switch (kind) {
    case 'd':
    case 'i':
        print(head + "ll" + kind, asSigned());
        return;
    case 'u':
    case 'o':
    case 'x':
    case 'X':
        print(head + "ll" + kind, asUnsigned());
        return;
    case 'c':
        print(head + kind, static_cast<int>(asSigned()));
        return;
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
    case 'a':
    case 'A':
        print(head + kind, asDouble());
        return;
    case 's':
        assert(arg.kind == Kind::String && "i18n::Format: a number for a string");
        print(head + kind, arg.kind == Kind::String && arg.s ? arg.s : "?");
        return;
    default:
        assert(!"i18n::Format: a conversion it does not take");
        out += spec;
        return;
    }
}

/// @p value with @p args in its conversions: the one @p order names at each
/// conversion from the left, else the next.
std::string formatValue(std::string_view value, std::span<const u8> order, std::span<const FormatArg> args) {
    // Where each conversion that takes an argument stands, from the left.
    struct Conversion {
        std::size_t at;
        std::size_t length;
    };
    std::vector<Conversion> conversions;
    for (std::size_t at = value.find('%'); at != std::string_view::npos; at = value.find('%', at + 1)) {
        const std::size_t n = ConversionLength(value, at);
        if (n > 0 && value[at + n - 1] != '%')
            conversions.push_back({at, n});
        if (n > 0)
            at += n - 1;
    }
    // More arguments than conversions are left over, as printf leaves them.
    assert(conversions.size() <= args.size() && "i18n::Format: fewer arguments than the value takes");
    assert((order.empty() || order.size() == conversions.size()) && "i18n::Format: an order of another value");
    std::string out;
    out.reserve(value.size() + 16 * args.size());
    std::size_t from = 0;
    std::size_t slot = 0;
    for (std::size_t at = value.find('%'); at != std::string_view::npos; at = value.find('%', at + 1)) {
        const std::size_t n = ConversionLength(value, at);
        out.append(value.substr(from, at - from));
        from = at + std::max<std::size_t>(n, 1);
        if (n == 0 || value[at + n - 1] == '%') {
            out += '%'; // "%%", or a '%' that starts none
            at = from - 1;
            continue;
        }
        // The slot's argument, written with that argument's own conversion:
        // a reordered value holds English's conversions in order (tr()).
        const std::size_t arg = slot < order.size() ? order[slot] : slot;
        if (arg < args.size() && arg < conversions.size())
            appendArgument(out, value.substr(conversions[arg].at, conversions[arg].length), args[arg]);
        ++slot;
        at = from - 1;
    }
    out.append(value.substr(from));
    return out;
}

} // namespace

std::string languageFromLocale(std::string_view locale, std::span<const LanguageEntry> installed,
                               std::string_view fallback) {
    // Lower case, `_` read as `-`, the encoding and modifier dropped.
    std::string tag;
    for (const char c : locale) {
        if (c == '.' || c == '@')
            break;
        tag += c == '_' ? '-' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const auto has = [installed](std::string_view code) {
        return std::any_of(installed.begin(), installed.end(),
                           [code](const LanguageEntry& e) { return e.code == code; });
    };
    if (tag.empty())
        return std::string(fallback);
    // A catalog for the whole tag first: a `pt-pt` pack wins over Brazil's.
    if (has(tag))
        return tag;
    const std::string_view language = std::string_view(tag).substr(0, tag.find('-'));
    if (language == "zh") {
        const auto part = [&tag](std::string_view p) { return tag.find(p) != std::string::npos; };
        // The script first: Hong Kong's Simplified is Simplified.
        const char* chinese = part("-hant")   ? "zh-hant"
                              : part("-hans") ? "zh"
                              : part("-tw") || part("-hk") || part("-mo") ? "zh-hant"
                                                                          : "zh";
        if (has(chinese))
            return chinese;
    }
    // Then shorter, a part at a time: `hi-in` finds `hi`, `sr-latn-rs` finds
    // `sr-latn`. A code is a whole part: `esx` is not `es`.
    for (auto cut = tag.rfind('-'); cut != std::string::npos && cut > 0; cut = tag.rfind('-', cut - 1))
        if (has(std::string_view(tag).substr(0, cut)))
            return tag.substr(0, cut);
    // Every other Portuguese is Brazil's, the one shipped.
    if (language == "pt" && has("pt-br"))
        return "pt-br";
    return std::string(fallback);
}

Localizer& Localizer::instance() {
    static Localizer inst;
    return inst;
}

void Localizer::readEnglish() {
    englishRaw_.clear();
    if (!shippedDir_.empty()) {
        const std::string text = readFile(catalogPath(shippedDir_, "en"));
        for (const CatalogLine& line : ParseCatalog(text))
            englishRaw_.insert_or_assign(std::string(line.key), std::string(line.value));
    }
    english_ = englishRaw_;
    finish(english_);
    multi_.clear();
    for (const auto& [key, value] : englishRaw_)
        if (value.find('%') != std::string::npos && ArgumentCount(value) >= 2)
            multi_.insert(key);
}

void Localizer::discover() {
    languages_.clear();
    std::vector<std::string> shipped = catalogCodes(shippedDir_);
    // The fixed order first, then any other bundled catalog by its code.
    std::stable_sort(shipped.begin(), shipped.end(),
                     [](const std::string& a, const std::string& b) { return shippedRank(a) < shippedRank(b); });
    const auto englishName = englishRaw_.find(kNameKey);
    const std::string_view nameRule = englishName != englishRaw_.end() ? englishName->second : std::string_view{};
    for (std::string& code : shipped) {
        LanguageEntry& e = languages_.emplace_back();
        e.name = readName(catalogPath(shippedDir_, code));
        if (Validate(nameRule, e.name) != Drop::None)
            e.name.clear();
        e.code = std::move(code);
        e.shipped = true;
    }

    const std::size_t firstPack = languages_.size();
    for (std::string& code : catalogCodes(packDir_)) {
        auto it = std::find_if(languages_.begin(), languages_.end(),
                               [&code](const LanguageEntry& e) { return e.code == code; });
        LanguageEntry& e = it != languages_.end() ? *it : languages_.emplace_back();
        e.code = std::move(code);
        e.pack = true;
        // English's keys this language has a good value for: the pack's, and
        // its bundled catalog's when it has one. A base does not count.
        std::unordered_set<std::string_view> translated;
        const auto count = [&](const std::string& text, bool pack) {
            const std::unordered_set<std::string_view> marked = untranslatedKeys(text);
            for (const CatalogLine& line : ParseCatalog(text)) {
                if (pack && line.key == kBaseKey) {
                    e.base = line.value;
                    continue;
                }
                if (pack && line.key == kDirectionKey) {
                    e.direction = line.value;
                    continue;
                }
                const auto english = englishRaw_.find(line.key);
                if (english == englishRaw_.end())
                    continue;
                if (Validate(english->second, line.value) != Drop::None) {
                    e.dropped += pack ? 1u : 0u;
                    continue;
                }
                if (marked.contains(line.key))
                    continue;
                translated.insert(english->first);
                if (pack && line.key == kNameKey)
                    e.name = line.value;
            }
        };
        count(readFile(catalogPath(packDir_, e.code)), true);
        if (e.shipped)
            count(readFile(catalogPath(shippedDir_, e.code)), false);
        e.complete = englishRaw_.empty() ? 1.0f
                                         : static_cast<f32>(translated.size()) / static_cast<f32>(englishRaw_.size());
    }
    for (LanguageEntry& e : languages_)
        if (e.name.empty())
            e.name = e.code;
    std::sort(languages_.begin() + static_cast<std::ptrdiff_t>(firstPack), languages_.end(),
              [](const LanguageEntry& a, const LanguageEntry& b) {
                  const int order = compareNames(a.name, b.name);
                  return order != 0 ? order < 0 : a.code < b.code;
              });
    // A base is another installed language, one level deep. Not English, which
    // every language falls back on already.
    for (LanguageEntry& e : languages_) {
        if (!e.base.empty() && (e.base == e.code || e.base == "en" || !find(e.base)))
            e.base.clear();
        place(e);
    }
}

void Localizer::place(LanguageEntry& e) const {
    // The pack's word, else the name's first strong letter. The shipped
    // catalogs are all left to right.
    e.rtl = e.direction == "rtl" || (e.direction != "ltr" && shaping_.rtl && shaping_.rtl(e.name));
    // Drawn in its own direction, whatever the active language is (D17).
    e.shown = shaping_.shape ? shaping_.shape(e.name, e.rtl).text : e.name;
}

const LanguageEntry* Localizer::find(std::string_view code) const {
    for (const LanguageEntry& e : languages_)
        if (e.code == code)
            return &e;
    return nullptr;
}

void Localizer::layer(StrMap& map, const LanguageEntry& entry) const {
    const auto read = [&](const fs::path& path) {
        const std::string text = readFile(path);
        for (const CatalogLine& line : ParseCatalog(text)) {
            const auto english = englishRaw_.find(line.key);
            if (english != englishRaw_.end() && Validate(english->second, line.value) == Drop::None)
                map.insert_or_assign(std::string(line.key), std::string(line.value));
        }
    };
    // English's own bundled catalog is the fallback already.
    if (entry.shipped && entry.code != "en")
        read(catalogPath(shippedDir_, entry.code));
    if (entry.pack)
        read(catalogPath(packDir_, entry.code));
}

void Localizer::load(std::string shippedDir, std::string packDir, std::string_view code) {
    shippedDir_ = std::move(shippedDir);
    packDir_ = std::move(packDir);
    const std::string wanted(code);
    readEnglish();
    discover();
    setLanguage(wanted);
}

void Localizer::rescan() {
    const std::string wanted = current_;
    readEnglish();
    discover();
    setLanguage(wanted);
}

void Localizer::setLanguage(std::string_view code) {
    const LanguageEntry* entry = find(code);
    current_ = entry ? entry->code : "en";
    rtl_ = entry && entry->rtl;
    active_.clear();
    written_.clear();
    order_.clear();
    // The base's values, then the bundled catalog's, then the pack's: each
    // layer's keys win over the one before.
    if (entry && (entry->code != "en" || entry->pack)) {
        if (const LanguageEntry* base = entry->base.empty() ? nullptr : find(entry->base))
            layer(active_, *base);
        layer(active_, *entry);
        finish(active_);
        if (shaping_.shape)
            for (auto& [key, value] : active_) {
                ShapedValue shaped = shaping_.shape(value, rtl_);
                if (!shaped.order.empty())
                    order_.emplace(key, std::move(shaped.order));
                if (shaped.text != value) {
                    written_.emplace(key, std::move(value));
                    value = std::move(shaped.text);
                }
            }
    }
    ++generation_;
}

void Localizer::setShaping(Shaping shaping) {
    shaping_ = shaping;
    for (LanguageEntry& e : languages_)
        place(e);
    const std::string wanted = current_;
    setLanguage(wanted);
}

std::string Localizer::unshape(std::string_view text) const {
    return shaping_.unshape ? shaping_.unshape(text, rtl_) : std::string(text);
}

std::string Localizer::shownText() const {
    std::string text;
    for (const LanguageEntry& entry : languages_)
        text.append(entry.shown).push_back('\n');
    for (const auto& [key, value] : active_)
        text.append(value).push_back('\n');
    return text;
}

std::string Localizer::translationTemplate() const {
    const LanguageEntry* entry = find(current_);
    if (entry && !entry->pack)
        entry = nullptr;
    // The language's own catalogs as written, and what the pack still marks.
    std::unordered_map<std::string, std::string> pack;
    std::unordered_map<std::string, std::string> bundled;
    const std::string packText = entry ? readFile(catalogPath(packDir_, entry->code)) : std::string();
    const std::unordered_set<std::string_view> marked = untranslatedKeys(packText);
    for (const CatalogLine& line : ParseCatalog(packText))
        pack.insert_or_assign(std::string(line.key), std::string(line.value));
    // Named: ParseCatalog's lines view the text, which a temporary in the
    // range-for would free before the loop reads them.
    const std::string bundledText = entry && entry->shipped ? readFile(catalogPath(shippedDir_, entry->code)) : std::string();
    for (const CatalogLine& line : ParseCatalog(bundledText))
        bundled.insert_or_assign(std::string(line.key), std::string(line.value));
    const auto value = [](const auto& map, std::string_view key) -> const std::string* {
        const auto it = map.find(std::string(key));
        return it != map.end() ? &it->second : nullptr;
    };
    const auto why = [](Drop drop) {
        switch (drop) {
        case Drop::Utf8:
            return "not UTF-8";
        case Drop::Conversions:
            return "its % conversions are not English's, in English's order";
        case Drop::ImGuiId:
            return "its ##id is not English's";
        case Drop::ModifierToken:
            return "a {mod.*} token is not English's";
        case Drop::None:
            break;
        }
        return "";
    };

    const std::string english = readFile(catalogPath(shippedDir_, "en"));
    std::string_view rest = english;
    if (rest.starts_with("\xEF\xBB\xBF"))
        rest.remove_prefix(3);
    std::string out;
    out.reserve(english.size() * 2);
    for (bool first = true; !rest.empty(); first = false) {
        const std::size_t eol = rest.find('\n');
        std::string_view line = rest.substr(0, eol);
        rest.remove_prefix(eol == std::string_view::npos ? rest.size() : eol + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (first) {
            // en.ini's title, made this file's; the product's name kept as en.ini spells it.
            const std::size_t title = line.find("UI translation");
            out.append(title != std::string_view::npos ? line.substr(0, title + 14) : "# UI translation");
            out.append(": ").append(entry ? entry->name : "<your language>").append("\n#\n");
            out.append("# Save it as the language's code and .ini, UTF-8 without a BOM: pl.ini,\n"
                       "# pt-pt.ini. Install it with Language > Install Language Pack..., or put\n"
                       "# it in the Languages folder and choose Language > Reload Languages.\n"
                       "# A line under \"# untranslated\" still holds English's text: translate\n"
                       "# it, then delete the mark, which keeps it out of the pack's percentage.\n"
                       "# \"language.base\" names a language to fill the gaps before English.\n"
                       "# \"language.direction\" is rtl or ltr; left out, the name's first letter\n"
                       "# decides.\n");
            continue;
        }
        const auto parsed = ParseLine(line);
        if (!parsed) {
            out.append(line).push_back('\n');
            continue;
        }
        const std::string_view key = parsed->key;
        if (key == kNameKey) {
            const std::string* name = value(pack, kNameKey);
            if (!name)
                name = value(bundled, kNameKey);
            const std::string* base = value(pack, kBaseKey);
            const std::string* direction = value(pack, kDirectionKey);
            out.append(kNameKey).append("=").append(name ? *name : "").push_back('\n');
            out.append(base ? "" : "# ").append(kBaseKey).append("=").append(base ? *base : "").push_back('\n');
            out.append(direction ? "" : "# ")
                .append(kDirectionKey)
                .append("=")
                .append(direction ? *direction : "rtl")
                .push_back('\n');
            continue;
        }
        // The pack's value as written, a broken one too, so it can be mended;
        // else the bundled catalog's; else English's, marked.
        const std::string* written = value(pack, key);
        bool missing = !written || marked.contains(key);
        if (written) {
            if (const Drop drop = Validate(parsed->value, *written); drop != Drop::None)
                out.append("# dropped: ").append(why(drop)).push_back('\n');
        } else if (const std::string* own = value(bundled, key); own && Validate(parsed->value, *own) == Drop::None) {
            written = own;
            missing = false;
        }
        if (missing)
            out.append(kUntranslatedMark).push_back('\n');
        out.append(key).append("=").append(written ? std::string_view(*written) : parsed->value).push_back('\n');
    }
    return out;
}

const char* Localizer::tr(const char* key) const {
    const std::string_view k{key};
    if (!active_.empty())
        if (auto it = active_.find(k); it != active_.end()) {
            // Its arguments may be drawn in other places than snprintf fills.
            assert(!(rtl_ && multi_.contains(k)) && "a value with two or more conversions goes through i18n::Format");
            return it->second.c_str();
        }
    if (auto it = english_.find(k); it != english_.end())
        return it->second.c_str();
    return key; // Fallback: show the key itself (keys are string literals).
}

std::string Localizer::format(const char* key, std::span<const FormatArg> args, bool logical) const {
    const std::string_view k{key};
    std::string_view value = k;
    std::span<const u8> order;
    if (const auto it = active_.find(k); it != active_.end()) {
        value = it->second;
        if (logical) {
            if (const auto as = written_.find(k); as != written_.end())
                value = as->second;
        } else if (const auto in = order_.find(k); in != order_.end()) {
            order = in->second;
        }
    } else if (const auto en = english_.find(k); en != english_.end()) {
        value = en->second;
    } else {
        return std::string(k); // as tr() gives a key no catalog holds
    }
    return formatValue(value, order, args);
}

const char* Localizer::english(const char* key) const {
    if (auto it = english_.find(std::string_view{key}); it != english_.end())
        return it->second.c_str();
    return key;
}

} // namespace whiteout::flakes::i18n
