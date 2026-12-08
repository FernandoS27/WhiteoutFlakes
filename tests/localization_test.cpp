// ============================================================================
// The language a first launch opens in (WELCOME_WIZARD_DESIGN.md §4.1): a
// system locale onto the eleven catalogs (tools/editor/localization.h).
// ============================================================================

#include "localization.h"

#include <catch2/catch_test_macros.hpp>

using namespace whiteout::flakes::i18n;

TEST_CASE("A system locale reads in its own catalog, or the fallback", "[i18n]") {
    CHECK(languageFromLocale("en-US") == Language::English);
    CHECK(languageFromLocale("de-DE") == Language::German);
    CHECK(languageFromLocale("de_AT.UTF-8") == Language::German);
    CHECK(languageFromLocale("fr_CA.utf8@euro") == Language::French);
    CHECK(languageFromLocale("es-419") == Language::Spanish);
    CHECK(languageFromLocale("it") == Language::Italian);
    CHECK(languageFromLocale("ru-RU") == Language::Russian);
    CHECK(languageFromLocale("ja-JP") == Language::Japanese);
    CHECK(languageFromLocale("ko_KR.UTF-8") == Language::Korean);
    // Every Portuguese is Brazil's: the one catalog there is.
    CHECK(languageFromLocale("pt-BR") == Language::PortugueseBrazilian);
    CHECK(languageFromLocale("pt_PT") == Language::PortugueseBrazilian);
    CHECK(languageFromLocale("PT") == Language::PortugueseBrazilian);
}

TEST_CASE("Chinese is Traditional by its script, then by its region", "[i18n]") {
    CHECK(languageFromLocale("zh-CN") == Language::ChineseSimplified);
    CHECK(languageFromLocale("zh_SG") == Language::ChineseSimplified);
    CHECK(languageFromLocale("zh") == Language::ChineseSimplified);
    CHECK(languageFromLocale("zh-Hans") == Language::ChineseSimplified);
    CHECK(languageFromLocale("zh-TW") == Language::ChineseTraditional);
    CHECK(languageFromLocale("zh_HK.UTF-8") == Language::ChineseTraditional);
    CHECK(languageFromLocale("zh-MO") == Language::ChineseTraditional);
    CHECK(languageFromLocale("zh-Hant") == Language::ChineseTraditional);
    CHECK(languageFromLocale("zh-Hant-US") == Language::ChineseTraditional);
    CHECK(languageFromLocale("zh-Hans-HK") == Language::ChineseSimplified);
}

TEST_CASE("A locale with no catalog is the fallback", "[i18n]") {
    CHECK(languageFromLocale("") == Language::English);
    CHECK(languageFromLocale("C") == Language::English);
    CHECK(languageFromLocale("POSIX") == Language::English);
    CHECK(languageFromLocale("nl-NL") == Language::English);
    CHECK(languageFromLocale("nl-NL", Language::German) == Language::German);
    // A code is a whole language, not the start of one.
    CHECK(languageFromLocale("esx", Language::Korean) == Language::Korean);
    CHECK(languageFromLocale("eu-ES", Language::Korean) == Language::Korean);
}
