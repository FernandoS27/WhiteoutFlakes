// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow

#include "catalog_rules.h"

namespace whiteout::flakes::i18n {

std::optional<CatalogLine> ParseLine(std::string_view line) {
    if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
        return std::nullopt;
    const auto eq = line.find('=');
    if (eq == std::string_view::npos)
        return std::nullopt;
    return CatalogLine{line.substr(0, eq), line.substr(eq + 1)};
}

std::vector<CatalogLine> ParseCatalog(std::string_view text) {
    // A BOM some editor added: lang_parity_test refuses one in a shipped catalog.
    if (text.substr(0, 3) == "\xEF\xBB\xBF")
        text.remove_prefix(3);
    std::vector<CatalogLine> out;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (const auto parsed = ParseLine(line))
            out.push_back(*parsed);
    }
    return out;
}

bool ValidCode(std::string_view code) {
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::size_t at = 0;
    while (at < code.size() && lower(code[at]))
        ++at;
    if (at < 2 || at > 3)
        return false;
    while (at < code.size()) {
        if (code[at++] != '-')
            return false;
        const std::size_t start = at;
        while (at < code.size() && (lower(code[at]) || digit(code[at])))
            ++at;
        if (at - start < 2 || at - start > 8)
            return false;
    }
    return true;
}

bool ValidUtf8(std::string_view bytes) {
    std::size_t i = 0;
    while (i < bytes.size()) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        std::size_t length = 0;
        unsigned int code = 0;
        if (lead < 0x80) {
            ++i;
            continue;
        } else if ((lead & 0xE0) == 0xC0) {
            length = 2;
            code = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            code = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            code = lead & 0x07;
        } else {
            return false;
        }
        if (i + length > bytes.size())
            return false;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(bytes[i + k]);
            if ((next & 0xC0) != 0x80)
                return false;
            code = (code << 6) | (next & 0x3F);
        }
        constexpr unsigned int kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
        if (code < kMinimum[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += length;
    }
    return true;
}

std::size_t ConversionLength(std::string_view value, std::size_t i) {
    constexpr std::string_view kFlags = "-+ #0";
    constexpr std::string_view kLengths = "hlLzjt";
    constexpr std::string_view kKinds = "diouxXeEfFgGaAcspn%";
    std::size_t at = i + 1;
    while (at < value.size() && kFlags.find(value[at]) != std::string_view::npos)
        ++at;
    while (at < value.size() && (value[at] == '*' || (value[at] >= '0' && value[at] <= '9')))
        ++at;
    if (at < value.size() && value[at] == '.') {
        ++at;
        while (at < value.size() && (value[at] == '*' || (value[at] >= '0' && value[at] <= '9')))
            ++at;
    }
    while (at < value.size() && kLengths.find(value[at]) != std::string_view::npos)
        ++at;
    return at < value.size() && kKinds.find(value[at]) != std::string_view::npos ? at - i + 1 : 0;
}

std::vector<std::string> Conversions(std::string_view value) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%')
            continue;
        if (const std::size_t n = ConversionLength(value, i)) {
            out.emplace_back(value.substr(i, n));
            i += n - 1;
        } else {
            out.emplace_back("%?");
        }
    }
    return out;
}

std::size_t ArgumentCount(std::string_view value) {
    std::size_t count = 0;
    for (std::size_t i = value.find('%'); i != std::string_view::npos; i = value.find('%', i + 1)) {
        const std::size_t n = ConversionLength(value, i);
        if (n > 0 && value[i + n - 1] != '%')
            ++count;
        if (n > 0)
            i += n - 1;
    }
    return count;
}

std::string_view ImGuiId(std::string_view value) {
    const auto at = value.find("##");
    return at == std::string_view::npos ? std::string_view{} : value.substr(at);
}

bool ModifierTokensMatch(std::string_view english, std::string_view value) {
    for (auto at = value.find("{mod."); at != std::string_view::npos; at = value.find("{mod.", at + 1)) {
        const std::string_view token = value.substr(at, 9);
        if (token != "{mod.cmd}" && token != "{mod.alt}")
            return false;
    }
    for (const std::string_view token : {"{mod.cmd}", "{mod.alt}"})
        if ((value.find(token) != std::string_view::npos) != (english.find(token) != std::string_view::npos))
            return false;
    return true;
}

Drop Validate(std::string_view english, std::string_view value) {
    if (!ValidUtf8(value))
        return Drop::Utf8;
    // Most values have no '%': skip the two scans.
    if ((value.find('%') != std::string_view::npos || english.find('%') != std::string_view::npos) &&
        Conversions(value) != Conversions(english))
        return Drop::Conversions;
    if (ImGuiId(value) != ImGuiId(english))
        return Drop::ImGuiId;
    if ((value.find("{mod.") != std::string_view::npos || english.find("{mod.") != std::string_view::npos) &&
        !ModifierTokensMatch(english, value))
        return Drop::ModifierToken;
    return Drop::None;
}

} // namespace whiteout::flakes::i18n
