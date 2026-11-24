#include "io/sc2/sc2_event_options.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <iterator>
#include <optional>
#include <vector>

namespace whiteout::flakes::io {

namespace {

/// @p option's words, as the game's handlers split it: on spaces, a run of
/// them one gap (`CutsceneTerran18  0` ships).
std::vector<std::string_view> Words(std::string_view option) {
    std::vector<std::string_view> words;
    for (usize at = 0; at < option.size();) {
        const usize end = std::min(option.find(' ', at), option.size());
        if (end > at)
            words.push_back(option.substr(at, end - at));
        at = end + 1;
    }
    return words;
}

bool SameWord(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

std::optional<u32> Number(std::string_view word, int base = 10) {
    u32 value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value, base);
    if (error != std::errc{} || end != word.data() + word.size())
        return std::nullopt;
    return value;
}

std::string Spelled(const char* format, auto... values) {
    char text[160];
    std::snprintf(text, sizeof(text), format, values...);
    return text;
}

} // namespace

Sc2Fade ParseSc2Fade(std::string_view option) {
    const std::vector<std::string_view> words = Words(option);
    Sc2Fade fade;
    fade.in = !words.empty() && SameWord(words[0], "IN");
    if (words.size() > 1)
        fade.ms = Number(words[1]).value_or(0);
    usize curve = 2;
    if (!fade.in && words.size() > 2) {
        fade.argb = Number(words[2], 16).value_or(fade.argb);
        curve = 3;
    }
    if (words.size() > curve)
        for (u8 c = 0; c < std::size(kSc2FadeCurves); ++c)
            if (SameWord(words[curve], kSc2FadeCurves[c]))
                fade.curve = c;
    return fade;
}

std::string FormatSc2Fade(const Sc2Fade& fade) {
    std::string out = fade.in ? Spelled("IN %u", fade.ms) : Spelled("OUT %u %08X", fade.ms, fade.argb);
    if (fade.curve != 0 && fade.curve < std::size(kSc2FadeCurves))
        out += std::string(" ") + kSc2FadeCurves[fade.curve];
    return out;
}

Sc2LightPick ParseSc2Light(std::string_view option) {
    const std::vector<std::string_view> words = Words(option);
    Sc2LightPick light;
    if (!words.empty())
        light.id = std::string(words[0]);
    if (words.size() > 1)
        light.blendMs = Number(words[1]).value_or(0);
    return light;
}

std::string FormatSc2Light(const Sc2LightPick& light) {
    return light.id.empty() ? std::string() : light.id + Spelled(" %u", light.blendMs);
}

} // namespace whiteout::flakes::io
