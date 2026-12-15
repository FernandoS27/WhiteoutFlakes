// ============================================================================
// The Localizer (tools/editor/localization.h): which catalogs it finds, how a
// language pack is layered over them, which of a pack's values it drops
// (LANGUAGE_PACKS_DESIGN.md D1-D7), the template a translation starts from
// (§5), and the language a first launch opens in (WELCOME_WIZARD_DESIGN.md
// §4.1).
// ============================================================================

#include "catalog_rules.h"
#include "localization.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <utility>
#include <vector>

#ifndef WDX_LANG_DIR
#error "WDX_LANG_DIR must name resources/lang"
#endif
#ifndef WDX_TEST_LANG_DIR
#error "WDX_TEST_LANG_DIR must name tests/data/lang"
#endif

using namespace whiteout::flakes::i18n;
namespace fs = std::filesystem;

namespace {

std::vector<LanguageEntry> Installed(std::initializer_list<const char*> codes) {
    std::vector<LanguageEntry> out;
    for (const char* code : codes)
        out.push_back(LanguageEntry{.code = code, .name = code, .shipped = true});
    return out;
}

const std::vector<LanguageEntry> kShipped =
    Installed({"en", "es", "de", "fr", "it", "pt-br", "ru", "zh", "zh-hant", "ja", "ko"});

std::string Locale(std::string_view locale, std::string_view fallback = "en") {
    return languageFromLocale(locale, kShipped, fallback);
}

void Write(const fs::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

/// A shipped folder and a packs folder under the temp directory, removed after.
/// Each its own: ctest runs the cases side by side, a process each.
struct Folders {
    fs::path root = fs::temp_directory_path() / ("wdx_localization_test_" + std::to_string(std::random_device{}()));
    fs::path shipped = root / "lang";
    fs::path packs = root / "languages";

    Folders() {
        fs::remove_all(root);
        fs::create_directories(shipped);
        fs::create_directories(packs);
        Write(shipped / "en.ini", "# English\n"
                                  "language.name=English\n"
                                  "app.cancel=Cancel\n"
                                  "app.close=Close\n"
                                  "count=%d files in %s\n"
                                  "count.of=%d of %s\n"
                                  "plain=Plain\n"
                                  "button=Open##open\n"
                                  "hint={mod.cmd}+click adds\n"
                                  "only.es=Only Spanish has this\n"
                                  "lines=One\\nTwo\n");
        Write(shipped / "de.ini", "language.name=Deutsch\n"
                                  "app.cancel=Abbrechen\n"
                                  "app.close=Schließen\n"
                                  "count=%d Dateien in %s\n");
        Write(shipped / "es.ini", "language.name=Español\n"
                                  "app.cancel=Cancelar\n"
                                  "app.close=Cerrar\n"
                                  "only.es=Solo el español\n");
    }
    ~Folders() {
        Localizer::instance().setShaping({});
        Localizer::instance().load({});
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void Load(std::string_view code = "en") const {
        Localizer::instance().load(shipped.string(), packs.string(), code);
    }
};

const LanguageEntry* Find(std::string_view code) {
    for (const LanguageEntry& e : languages())
        if (e.code == code)
            return &e;
    return nullptr;
}

std::vector<std::string> Codes() {
    std::vector<std::string> out;
    for (const LanguageEntry& e : languages())
        out.push_back(e.code);
    return out;
}

} // namespace

TEST_CASE("A system locale reads in its own catalog, or the fallback", "[i18n]") {
    CHECK(Locale("en-US") == "en");
    CHECK(Locale("de-DE") == "de");
    CHECK(Locale("de_AT.UTF-8") == "de");
    CHECK(Locale("fr_CA.utf8@euro") == "fr");
    CHECK(Locale("es-419") == "es");
    CHECK(Locale("it") == "it");
    CHECK(Locale("ru-RU") == "ru");
    CHECK(Locale("ja-JP") == "ja");
    CHECK(Locale("ko_KR.UTF-8") == "ko");
    // Every Portuguese is Brazil's: the one catalog there is.
    CHECK(Locale("pt-BR") == "pt-br");
    CHECK(Locale("pt_PT") == "pt-br");
    CHECK(Locale("PT") == "pt-br");
}

TEST_CASE("Chinese is Traditional by its script, then by its region", "[i18n]") {
    CHECK(Locale("zh-CN") == "zh");
    CHECK(Locale("zh_SG") == "zh");
    CHECK(Locale("zh") == "zh");
    CHECK(Locale("zh-Hans") == "zh");
    CHECK(Locale("zh-TW") == "zh-hant");
    CHECK(Locale("zh_HK.UTF-8") == "zh-hant");
    CHECK(Locale("zh-MO") == "zh-hant");
    CHECK(Locale("zh-Hant") == "zh-hant");
    CHECK(Locale("zh-Hant-US") == "zh-hant");
    CHECK(Locale("zh-Hans-HK") == "zh");
}

TEST_CASE("A locale with no catalog is the fallback", "[i18n]") {
    CHECK(Locale("") == "en");
    CHECK(Locale("C") == "en");
    CHECK(Locale("POSIX") == "en");
    CHECK(Locale("nl-NL") == "en");
    CHECK(Locale("nl-NL", "de") == "de");
    // A code is a whole language, not the start of one.
    CHECK(Locale("esx", "ko") == "ko");
    CHECK(Locale("eu-ES", "ko") == "ko");
}

TEST_CASE("An installed pack is matched by its whole tag, then by its language", "[i18n]") {
    std::vector<LanguageEntry> installed = kShipped;
    for (const LanguageEntry& pack : Installed({"pt-pt", "hi", "sr-latn"}))
        installed.push_back(pack);
    // Portugal's own pack wins over the rule that sends Portuguese to Brazil.
    CHECK(languageFromLocale("pt_PT.UTF-8", installed) == "pt-pt");
    CHECK(languageFromLocale("pt-BR", installed) == "pt-br");
    CHECK(languageFromLocale("pt-AO", installed) == "pt-br");
    CHECK(languageFromLocale("hi-IN", installed) == "hi");
    CHECK(languageFromLocale("sr-Latn-RS", installed) == "sr-latn");
    CHECK(languageFromLocale("sr-Cyrl-RS", installed) == "en");
    // A plain `pt` pack is any Portuguese's but Brazil's.
    installed.push_back(LanguageEntry{"pt", "pt"});
    CHECK(languageFromLocale("pt-AO", installed) == "pt");
    CHECK(languageFromLocale("pt-BR", installed) == "pt-br");
}

TEST_CASE("A catalog's name is a language code", "[i18n]") {
    for (const char* good : {"pl", "uk", "fil", "pt-br", "zh-hant", "sr-latn-rs", "es-419"})
        CHECK(ValidCode(good));
    for (const char* bad : {"", "x", "English", "engl", "de_DE", "DE", "pt-BR", "pt-", "-pt", "pt-b", "pt-abcdefghi",
                            "de.ini", "de ", "../de"})
        CHECK_FALSE(ValidCode(bad));
}

TEST_CASE("The shipped catalogs are found in their order, each by its own name", "[i18n]") {
    Localizer::instance().load(WDX_LANG_DIR);
    const std::vector<std::string> codes = Codes();
    CHECK(codes == std::vector<std::string>{"en", "es", "de", "fr", "it", "pt-br", "ru", "zh", "zh-hant", "ja", "ko"});
    REQUIRE(Find("zh-hant"));
    CHECK(Find("zh-hant")->name == "繁體中文");
    CHECK(Find("pt-br")->name == "Português (Brasil)");
    for (const LanguageEntry& e : languages()) {
        INFO(e.code);
        CHECK(e.shipped);
        CHECK_FALSE(e.pack);
        CHECK(e.name != e.code);
    }
    CHECK(Localizer::instance().current() == "en");
    Localizer::instance().load({});
}

TEST_CASE("Packs are found by file name, after the shipped languages, by their own name", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "uk.ini", "language.name=Українська\napp.cancel=Скасувати\n");
    Write(folders.packs / "pl.ini", "language.name=Polski\napp.cancel=Anuluj\n");
    Write(folders.packs / "ca.ini", "app.cancel=Cancel·la\n");
    // None of these is a catalog's name (D1). (`PL.ini` is not either, but on
    // Windows it is the same file as `pl.ini`.)
    for (const char* name : {"English.ini", "de_DE.ini", "x.ini", "pl.ini.bak", "notes.txt"})
        Write(folders.packs / name, "language.name=Nope\napp.cancel=Nope\n");
    folders.Load();
    // Shipped in their fixed order; then the packs, Catalan under its code
    // since it names itself nothing ("ca" < "Polski" < "Українська").
    CHECK(Codes() == std::vector<std::string>{"en", "es", "de", "ca", "pl", "uk"});
    REQUIRE(Find("pl"));
    CHECK(Find("pl")->name == "Polski");
    CHECK(Find("pl")->pack);
    CHECK_FALSE(Find("pl")->shipped);
    CHECK(Find("ca")->name == "ca");
    CHECK(Find("es")->name == "Español");
}

TEST_CASE("A pack over a shipped language: its keys win, the rest are the shipped catalog's", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "de.ini", "app.cancel=Abbruch\n");
    folders.Load("de");
    CHECK(Localizer::instance().current() == "de");
    REQUIRE(Find("de"));
    CHECK(Find("de")->shipped);
    CHECK(Find("de")->pack);
    // It keeps the shipped catalog's name, and its place in the menu.
    CHECK(Find("de")->name == "Deutsch");
    CHECK(Codes() == std::vector<std::string>{"en", "es", "de"});
    CHECK(std::string(tr("app.cancel")) == "Abbruch");
    CHECK(std::string(tr("app.close")) == "Schließen");
    CHECK(std::string(tr("plain")) == "Plain");
    // Complete: what the pack and the shipped catalog translate between them
    // (name, cancel, close, count) of English's ten keys.
    CHECK(Find("de")->complete == 0.4f);
}

TEST_CASE("language.base fills a pack's gaps before English, one level deep", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "ca.ini", "language.name=Català\nlanguage.base=es\napp.cancel=Cancel·la\n");
    Write(folders.packs / "oc.ini", "language.name=Occitan\nlanguage.base=ca\nplain=Simple\n");
    Write(folders.packs / "br.ini", "language.name=Brezhoneg\nlanguage.base=xx\n");
    folders.Load("ca");
    CHECK(Find("ca")->base == "es");
    CHECK(std::string(tr("app.cancel")) == "Cancel·la");
    CHECK(std::string(tr("app.close")) == "Cerrar");
    CHECK(std::string(tr("only.es")) == "Solo el español");
    CHECK(std::string(tr("plain")) == "Plain");
    // The base counts for nothing in how complete the pack is.
    CHECK(Find("ca")->complete == 0.2f);

    // Occitan over Catalan reads Catalan's values, but not Spanish's: a base's
    // own base is not followed.
    Localizer::instance().setLanguage("oc");
    CHECK(std::string(tr("plain")) == "Simple");
    CHECK(std::string(tr("app.cancel")) == "Cancel·la");
    CHECK(std::string(tr("app.close")) == "Close");
    CHECK(std::string(tr("only.es")) == "Only Spanish has this");
    // A base that is not installed is none.
    CHECK(Find("br")->base.empty());
}

TEST_CASE("A pack's value that breaks a rule is dropped, and English shows", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "pl.ini", "language.name=Polski\n"
                                    "app.cancel=Anuluj\n"
                                    "count=%n plików w %s\n"     // writes through a pointer
                                    "count.of=%s z %d\n"         // swapped: reads the string as an int
                                    "plain=Zwykły %s\n"          // reads past the arguments
                                    "button=Otwórz##otworz\n"    // another widget
                                    "hint=Ctrl+klik dodaje\n"    // Ctrl on a Mac
                                    "app.close=Zamknij \xFF\n"   // not UTF-8
                                    "lines=Jeden\\nDwa\n"
                                    "not.a.key=Ignored\n");
    folders.Load("pl");
    REQUIRE(Find("pl"));
    CHECK(Find("pl")->dropped == 6);
    CHECK(std::string(tr("app.cancel")) == "Anuluj");
    CHECK(std::string(tr("count")) == "%d files in %s");
    CHECK(std::string(tr("count.of")) == "%d of %s");
    CHECK(std::string(tr("plain")) == "Plain");
    CHECK(std::string(tr("button")) == "Open##open");
    CHECK(std::string(tr("app.close")) == "Close");
    CHECK(std::string(tr("lines")) == "Jeden\nDwa");
    // A key English does not have is no translation, and no drop either.
    CHECK(std::string(tr("not.a.key")) == "not.a.key");
    // Name, cancel and lines of English's ten keys.
    CHECK(Find("pl")->complete == 0.3f);

    CHECK(Validate("%d files in %s", "%n plików w %s") == Drop::Conversions);
    CHECK(Validate("%d of %s", "%s z %d") == Drop::Conversions);
    CHECK(Validate("Plain", "Zwykły %s") == Drop::Conversions);
    CHECK(Validate("Open##open", "Otwórz##otworz") == Drop::ImGuiId);
    CHECK(Validate("Open", "Otwórz##x") == Drop::ImGuiId);
    CHECK(Validate("{mod.cmd}+click adds", "Ctrl+klik dodaje") == Drop::ModifierToken);
    CHECK(Validate("Ctrl+click adds", "{mod.cmd}+klik dodaje") == Drop::ModifierToken);
    CHECK(Validate("{mod.cmd}+click adds", "{mod.ctl}+klik {mod.cmd}") == Drop::ModifierToken);
    CHECK(Validate("Close", "Zamknij \xFF") == Drop::Utf8);
    CHECK(Validate("%d files in %s", "%d plików w %s") == Drop::None);
    CHECK(Validate("100%% done", "100%% gotowe") == Drop::None);
    CHECK(Validate("{mod.cmd}+click adds", "{mod.cmd}+klik dodaje") == Drop::None);
}

TEST_CASE("A language whose pack is gone is English", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "pl.ini", "language.name=Polski\napp.cancel=Anuluj\n");
    folders.Load("pl");
    CHECK(Localizer::instance().current() == "pl");
    const auto before = Localizer::instance().generation();
    fs::remove(folders.packs / "pl.ini");
    Localizer::instance().rescan();
    CHECK(Localizer::instance().current() == "en");
    CHECK(std::string(tr("app.cancel")) == "Cancel");
    CHECK(Find("pl") == nullptr);
    CHECK(Localizer::instance().generation() != before);

    // And a saved code with no catalog at all.
    folders.Load("tlh");
    CHECK(Localizer::instance().current() == "en");
}

TEST_CASE("An English pack rewords English, and the fallback stays the shipped text", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "en.ini", "app.cancel=Never mind\n");
    folders.Load("en");
    CHECK(std::string(tr("app.cancel")) == "Never mind");
    CHECK(std::string(English("app.cancel")) == "Cancel");
    CHECK(std::string(tr("app.close")) == "Close");
}

namespace {

/// @p text with each of @p swaps' first text replaced by its second, once.
std::string Filled(std::string text, std::initializer_list<std::pair<std::string_view, std::string_view>> swaps) {
    for (const auto& [from, to] : swaps) {
        const auto at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
    }
    return text;
}

} // namespace

TEST_CASE("A template is English line for line, and filled in it is a pack", "[i18n]") {
    const Folders folders;
    folders.Load("en");
    const std::string blank = Localizer::instance().translationTemplate();
    // The title (this en.ini names no product) and the comments kept.
    CHECK(blank.starts_with("# UI translation: <your language>\n#\n"));
    CHECK(blank.find("\r") == std::string::npos);
    CHECK(blank.find("\nlanguage.name=\n# language.base=\n") != std::string::npos);
    // Every value as written, escapes kept, each marked.
    CHECK(blank.find("\n# untranslated\napp.cancel=Cancel\n") != std::string::npos);
    CHECK(blank.find("\n# untranslated\nlines=One\\nTwo\n") != std::string::npos);
    CHECK(blank.find("\n# untranslated\ncount=%d files in %s\n") != std::string::npos);

    // Two values translated and their marks deleted, as the header says.
    const std::string filled = Filled(blank, {{"language.name=\n", "language.name=Polski\n"},
                                              {"# untranslated\napp.cancel=Cancel\n", "app.cancel=Anuluj\n"},
                                              {"# untranslated\nplain=Plain\n", "plain=Zwykły\n"}});
    Write(folders.packs / "pl.ini", filled);
    folders.Load("pl");
    REQUIRE(Find("pl"));
    CHECK(Find("pl")->name == "Polski");
    CHECK(Find("pl")->dropped == 0);
    CHECK(std::string(tr("app.cancel")) == "Anuluj");
    CHECK(std::string(tr("plain")) == "Zwykły");
    CHECK(std::string(tr("app.close")) == "Close");
    CHECK(std::string(tr("lines")) == "One\nTwo");
    // Name, cancel and plain of English's ten keys: the marked rest is English.
    CHECK(Find("pl")->complete == 0.3f);
    CHECK(Find("pl")->percent() == 30);

    // The menu's figure: one key short is never 100, one key in never 0.
    LanguageEntry e;
    const std::pair<float, int> figures[] = {{0.0f, 0}, {0.004f, 1}, {0.999f, 99}, {1.0f, 100}};
    for (const auto& [complete, percent] : figures) {
        e.complete = complete;
        CHECK(e.percent() == percent);
    }
}

TEST_CASE("A template made from a pack marks exactly what it lacks", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "pl.ini", "language.name=Polski\n"
                                    "language.base=es\n"
                                    "app.cancel=Anuluj\n"
                                    "count=%n plików w %s\n"
                                    "# untranslated\n"
                                    "plain=Zwykły\n");
    folders.Load("pl");
    CHECK(Find("pl")->dropped == 1);
    const std::string from = Localizer::instance().translationTemplate();
    CHECK(from.starts_with("# UI translation: Polski\n"));
    CHECK(from.find("\nlanguage.name=Polski\nlanguage.base=es\n") != std::string::npos);
    CHECK(from.find("\napp.cancel=Anuluj\n") != std::string::npos);
    // A broken value kept for mending, under why it is dropped.
    CHECK(from.find("\n# dropped: its % conversions are not English's, in English's order\n"
                    "count=%n plików w %s\n") != std::string::npos);
    // The pack's own mark stays until the translator deletes it.
    CHECK(from.find("\n# untranslated\nplain=Zwykły\n") != std::string::npos);
    CHECK(from.find("\n# untranslated\napp.close=Close\n") != std::string::npos);
    // Marked: English's ten keys but name, cancel and count. Plain through the
    // pack's mark, and the six the pack lacks (only.es too, which only the
    // base has).
    std::size_t marks = 0;
    for (auto at = from.find("# untranslated\n"); at != std::string::npos; at = from.find("# untranslated\n", at + 1))
        ++marks;
    CHECK(marks == 7);

    // A pack over a shipped language takes the bundled values it lacks, unmarked.
    Write(folders.packs / "de.ini", "app.cancel=Abbruch\n");
    folders.Load("de");
    const std::string de = Localizer::instance().translationTemplate();
    CHECK(de.find("\nlanguage.name=Deutsch\n# language.base=\n") != std::string::npos);
    CHECK(de.find("\napp.cancel=Abbruch\n") != std::string::npos);
    CHECK(de.find("\napp.close=Schließen\n") != std::string::npos);
    CHECK(de.find("\n# untranslated\nplain=Plain\n") != std::string::npos);

    // A shipped language with no pack gets the blank template.
    Localizer::instance().setLanguage("es");
    CHECK(Localizer::instance().translationTemplate().starts_with("# UI translation: <your language>\n"));
}

// The samples the shots are taken in (`--languages-dir tests/data/lang`).
TEST_CASE("The sample packs keep every rule", "[i18n]") {
    Localizer::instance().load(WDX_LANG_DIR, WDX_TEST_LANG_DIR, "pl");
    const std::vector<std::string> codes = Codes();
    REQUIRE(codes.size() == 17);
    CHECK(codes[11] == "pl");
    CHECK(codes[12] == "uk");
    CHECK(codes[13] == "he");
    CHECK(codes[14] == "ar");
    CHECK(codes[15] == "hi");
    CHECK(codes[16] == "th");
    for (const char* code : {"pl", "uk", "hi", "th", "ar", "he"}) {
        INFO(code);
        REQUIRE(Find(code));
        CHECK(Find(code)->dropped == 0);
        CHECK(Find(code)->complete > 0.0f);
    }
    CHECK(Find("uk")->name == "Українська");
    CHECK(std::string(tr("menu.file")) == "Plik");
    CHECK(std::string(tr("menu.view.grid")) == "Grid");
    Localizer::instance().load({});
}

namespace {

// Stand-ins for text_shaping's hooks: a 'u' is drawn as a '#'. A
// right-to-left value has its words read from the right, and then holds
// English's conversions in order from the left, as text_shaping writes it.
std::string Swap(std::string_view text, char from, char to) {
    std::string out(text);
    for (char& c : out)
        if (c == from)
            c = to;
    return out;
}
ShapedValue FakeShape(std::string_view value, bool rtl) {
    ShapedValue out{Swap(value, 'u', '#'), {}};
    if (!rtl)
        return out;
    std::vector<std::string> words;
    for (std::size_t at = 0; at <= out.text.size();) {
        const std::size_t space = std::min(out.text.find(' ', at), out.text.size());
        words.emplace_back(out.text.substr(at, space - at));
        at = space + 1;
    }
    std::vector<std::string> conversions;
    for (const std::string& word : words)
        if (word.starts_with('%'))
            conversions.push_back(word);
    out.text.clear();
    std::size_t slot = 0;
    for (auto w = words.rbegin(); w != words.rend(); ++w) {
        out.text += out.text.empty() ? "" : " ";
        if (w->starts_with('%')) {
            out.text += conversions[slot++];
            out.order.push_back(static_cast<whiteout::flakes::u8>(conversions.size() - slot));
        } else {
            out.text += *w;
        }
    }
    if (out.order.size() < 2)
        out.order.clear();
    return out;
}
std::string FakeUnshape(std::string_view text, bool) {
    return Swap(text, '#', 'u');
}
/// Hebrew's letters, U+05D0 to U+05EA, are led by 0xD7 in UTF-8.
bool FakeRtl(std::string_view name) {
    return name.starts_with('\xD7');
}

} // namespace

TEST_CASE("Shaping draws the active values and the names, and Unshape gives them back", "[i18n]") {
    const Folders folders;
    Write(folders.packs / "pl.ini", "language.name=Polskiu\napp.cancel=Anuluj\n");
    folders.Load("pl");
    CHECK(std::string(tr("app.cancel")) == "Anuluj");
    CHECK(Unshape(tr("app.cancel")) == "Anuluj");
    // The language loaded before the hooks is shaped as they are set.
    Localizer::instance().setShaping({&FakeShape, &FakeUnshape, &FakeRtl});
    CHECK(std::string(tr("app.cancel")) == "An#l#j");
    CHECK(Find("pl")->name == "Polskiu");
    CHECK(Find("pl")->shown == "Polski#");
    CHECK(Unshape(tr("app.cancel")) == "Anuluj");
    // English's fallback is drawn as written.
    CHECK(std::string(tr("plain")) == "Plain");
    Localizer::instance().setLanguage("de");
    CHECK(Find("de")->shown == "De#tsch");
    CHECK(std::string(tr("app.close")) == "Schließen");
    Localizer::instance().setShaping({});
    CHECK(Find("pl")->shown == "Polskiu");
}

TEST_CASE("A right-to-left pack is drawn reordered, and Format puts each argument in its slot", "[i18n]") {
    const Folders folders;
    // Right to left by its word, by its name's first letter, and not by its word.
    Write(folders.packs / "xx.ini", "language.name=Fake Pack\nlanguage.direction=rtl\n"
                                    "count=%d files in %s\ncount.of=%d of %s\n");
    Write(folders.packs / "he.ini", "language.name=\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA\n");
    Write(folders.packs / "yi.ini", "language.name=\xD7\x99\xD7\x99\xD7\x93\xD7\x99\xD7\xA9\nlanguage.direction=ltr\n");
    folders.Load("en");
    Localizer::instance().setShaping({&FakeShape, &FakeUnshape, &FakeRtl});
    CHECK(Find("xx")->direction == "rtl");
    CHECK(Find("xx")->rtl);
    CHECK(Find("he")->rtl);
    CHECK_FALSE(Find("yi")->rtl);
    CHECK_FALSE(Find("en")->rtl);
    // A name is drawn in its own direction, whatever the active language.
    CHECK(Find("xx")->shown == "Pack Fake");
    CHECK_FALSE(Localizer::instance().rtl());

    // Left to right: Format is snprintf, each argument its own kind.
    char line[64];
    CHECK(Format(line, sizeof line, "count", 3, "x") == 12);
    CHECK(std::string(line) == "3 files in x");
    CHECK(Formatted("count.of", std::size_t{7}, std::string("all")) == "7 of all");
    CHECK(Formatted("count.of", -2, "all") == "-2 of all");
    // Cut as snprintf cuts, with the whole length returned.
    char small[6];
    CHECK(Format(small, sizeof small, "count", 3, "x") == 12);
    CHECK(std::string(small) == "3 fil");

    Localizer::instance().setLanguage("xx");
    CHECK(Localizer::instance().rtl());
    // The arguments in the slots they are drawn in; as written for the OS.
    CHECK(Formatted("count", 3, "x") == "x in files 3");
    CHECK(Formatted("count.of", 3, "all") == "all of 3");
    CHECK(FormattedLogical("count", 3, "x") == "3 files in x");
#ifdef NDEBUG
    // snprintf over tr() reads the right types, if not into the right places.
    CHECK(std::string(tr("count")) == "%d in files %s");
#endif
    // English's value is drawn as written, in order.
    CHECK(Formatted("app.cancel") == "Cancel");

    // The template keeps a pack's direction, and offers it to a new one.
    CHECK(Localizer::instance().translationTemplate().find("\nlanguage.direction=rtl\n") != std::string::npos);
    Localizer::instance().setLanguage("en");
    CHECK(Localizer::instance().translationTemplate().find("\n# language.direction=rtl\n") != std::string::npos);
}
