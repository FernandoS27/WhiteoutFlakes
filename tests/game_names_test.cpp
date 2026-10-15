// The names StarCraft II and Heroes of the Storm compile into their
// executables (EDIT_MODE_SC2_PROFILE_PLAN.md S6.0, Q10): attachment points,
// events, animation-name tokens, bone names and attachment keywords. Each is a
// run of `{u64 value; const char* name; u64 length}` that starts at
// `{-1, "Unknown"}` and counts up from 0.
//
// Hidden: it reads the installed games. With WDX_GAME_NAMES_WRITE=1 it writes
// `edit/names/sc2_names.inc` and `heroes_names.inc`; without it, it compares
// them with what it reads and fails when they are stale.

#include "edit/game_names.h"
#include "io/file_content_provider.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
namespace wem = ::whiteout::models::wem;

namespace {

struct Section {
    u64 va = 0;
    u64 offset = 0;
    u64 size = 0;
};

struct Image {
    std::vector<u8> bytes;
    std::vector<Section> sections;
    u64 lo = ~0ull;
    u64 hi = 0;
};

template <class T>
T Read(const std::vector<u8>& bytes, usize at) {
    T value{};
    if (at + sizeof(T) <= bytes.size())
        std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

/// A PE64's sections, as virtual addresses (the image base included) over file offsets.
std::optional<Image> LoadPe(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    Image image;
    image.bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (image.bytes.size() < 0x40 || image.bytes[0] != 'M' || image.bytes[1] != 'Z')
        return std::nullopt;
    const u32 pe = Read<u32>(image.bytes, 0x3C);
    const u16 count = Read<u16>(image.bytes, pe + 6);
    const u16 optional = Read<u16>(image.bytes, pe + 20);
    const u64 base = Read<u64>(image.bytes, pe + 24 + 24);
    usize at = pe + 24 + optional;
    for (u16 s = 0; s < count; ++s, at += 40) {
        Section section;
        section.va = base + Read<u32>(image.bytes, at + 12);
        section.size = Read<u32>(image.bytes, at + 16);
        section.offset = Read<u32>(image.bytes, at + 20);
        image.lo = std::min(image.lo, section.va);
        image.hi = std::max(image.hi, section.va + section.size);
        image.sections.push_back(section);
    }
    return image;
}

/// The string at @p va when it is exactly @p length bytes long.
std::optional<std::string> StringAt(const Image& image, u64 va, u64 length) {
    if (va < image.lo || va >= image.hi || length == 0 || length >= 256)
        return std::nullopt;
    for (const Section& s : image.sections)
        if (va >= s.va && va < s.va + s.size) {
            const u64 at = s.offset + (va - s.va);
            if (at + length >= image.bytes.size() || image.bytes[at + length] != 0)
                return std::nullopt;
            std::string out(reinterpret_cast<const char*>(image.bytes.data() + at), length);
            if (out.find('\0') != std::string::npos)
                return std::nullopt;
            return out;
        }
    return std::nullopt;
}

/// Every table that opens with `{-1, "Unknown"}`, without that entry.
std::vector<std::vector<std::string>> Tables(const Image& image) {
    std::vector<std::vector<std::string>> out;
    const std::vector<u8>& bytes = image.bytes;
    const auto entry = [&](usize at, u64& value) -> std::optional<std::string> {
        if (at + 24 > bytes.size())
            return std::nullopt;
        value = Read<u64>(bytes, at);
        return StringAt(image, Read<u64>(bytes, at + 8), Read<u64>(bytes, at + 16));
    };
    for (usize at = 0; at + 24 <= bytes.size(); at += 8) {
        const u64 head = Read<u64>(bytes, at);
        if (head != 0xFFFFFFFFull && head != ~0ull)
            continue;
        u64 value = 0;
        const std::optional<std::string> first = entry(at, value);
        if (!first || *first != "Unknown")
            continue;
        std::vector<std::string> names;
        usize next = at + 24;
        for (u64 expected = 0;; ++expected, next += 24) {
            const std::optional<std::string> name = entry(next, value);
            if (!name || value != expected)
                break;
            names.push_back(*name);
        }
        if (!names.empty())
            out.push_back(std::move(names));
        at = next - 8;
    }
    return out;
}

/// The five lists, picked by how each starts.
std::array<std::vector<std::string>, 5> Pick(const std::vector<std::vector<std::string>>& tables) {
    std::array<std::vector<std::string>, 5> out;
    const auto take = [&](usize slot, auto&& matches) {
        for (const std::vector<std::string>& t : tables)
            if (out[slot].empty() && matches(t))
                out[slot] = t;
    };
    take(0, [](const auto& t) { return t[0] == "Pos_SetLocation"; });
    take(1, [](const auto& t) { return t[0] == "Evt_Fade"; });
    take(2, [](const auto& t) { return t.size() > 1 && t[0] == "IGNORE" && t[1] == "Default"; });
    take(3, [](const auto& t) { return t[0] == "Bone_Chest"; });
    take(4, [](const auto& t) { return t.size() > 1 && t[0] == "IGNORE" && t[1] == "Attacher"; });
    return out;
}

/// The newest `Versions/Base<n>/<exe>` under @p root, and its n.
std::optional<std::pair<std::filesystem::path, u32>> NewestExe(const std::string& root, const char* exe) {
    std::optional<std::pair<std::filesystem::path, u32>> best;
    std::error_code error;
    for (const auto& dir : std::filesystem::directory_iterator(std::filesystem::path(root) / "Versions", error)) {
        const std::string name = dir.path().filename().string();
        if (name.rfind("Base", 0) != 0 || !std::filesystem::exists(dir.path() / exe))
            continue;
        const u32 build = static_cast<u32>(std::strtoul(name.c_str() + 4, nullptr, 10));
        if (!best || build > best->second)
            best = std::pair{dir.path() / exe, build};
    }
    return best;
}

std::string Quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string Generate(const char* game, const char* exe, u32 build, const std::array<std::string, 5>& hashes,
                     const std::array<std::vector<std::string>, 5>& lists) {
    std::ostringstream out;
    out << "// " << game << "'s name tables, read out of Versions/Base" << build << "/" << exe << " by\n"
        << "// tests/game_names_test.cpp [.game-names] (EDIT_MODE_SC2_PROFILE_PLAN.md S6.0). Generated:\n"
        << "// WDX_GAME_NAMES_WRITE=1 writes it again. Each list is the engine's own, in its\n"
        << "// order, without its leading \"Unknown\".\n\n"
        << "constexpr u32 kBuild = " << build << ";\n\n"
        << "// The game's gamedata/hashes files when they were read: attachmentnames,\n"
        << "// eventnames, animnames, bonenames, attachkeywords.\n"
        << "constexpr const char* kHashes[] = {\n";
    for (const std::string& hash : hashes)
        out << "    " << Quoted(hash) << ",\n";
    out << "};\n";
    static constexpr const char* kNames[] = {"kAttachments", "kEvents", "kAnimTokens", "kBones", "kKeywords"};
    for (usize l = 0; l < lists.size(); ++l) {
        out << "\nconstexpr const char* " << kNames[l] << "[] = {\n";
        for (const std::string& name : lists[l])
            out << "    " << Quoted(name) << ",\n";
        out << "};\n";
    }
    return out.str();
}

std::string TextOf(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

struct Game {
    const char* label;
    const char* exe;
    const char* inc;
    wem::ProfileId profile;
    std::array<usize, 5> counts;
};

} // namespace

TEST_CASE("the games' compiled name tables are the ones the editor serves", "[.game-names]") {
    const bool write = std::getenv("WDX_GAME_NAMES_WRITE") && std::string(std::getenv("WDX_GAME_NAMES_WRITE")) == "1";
    const Game games[] = {
        {"StarCraft II", "SC2_x64.exe", "sc2_names.inc", wem::ProfileId::Sc2, {336, 19, 326, 26, 88}},
        {"Heroes of the Storm", "HeroesOfTheStorm_x64.exe", "heroes_names.inc", wem::ProfileId::Heroes,
         {314, 19, 321, 26, 87}},
    };
    const std::filesystem::path names = std::filesystem::path(WDX_SOURCE_DIR) / "tools/basic_viewer/edit/names";
    for (const Game& game : games) {
        INFO(game.label);
        io::FileContentProvider provider;
        provider.SetGame(ProductId::Sc2);
        const bool heroes = game.profile == wem::ProfileId::Heroes;
        const std::string root = heroes ? provider.HotsPath() : provider.GamePath(ProductId::Sc2);
        if (root.empty()) {
            WARN(std::string(game.label) + " is not installed");
            continue;
        }
        provider.SetInstallPath(root);
        provider.SetHotsInstallPath(root);
        const auto exe = NewestExe(root, game.exe);
        REQUIRE(exe);
        const std::optional<Image> image = LoadPe(exe->first);
        REQUIRE(image);
        const std::array<std::vector<std::string>, 5> lists = Pick(Tables(*image));
        std::array<std::string, 5> hashes;
        for (usize l = 0; l < lists.size(); ++l) {
            CAPTURE(l);
            CHECK(lists[l].size() == game.counts[l]);
            const std::string path = edit::GameNamesHashPath(game.profile, static_cast<edit::GameNameList>(l));
            const std::optional<std::vector<u8>> text = provider.ReadFile(path);
            REQUIRE(text);
            hashes[l] = edit::ParseGameHash(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
            CHECK(hashes[l].size() == 128u);
        }
        std::printf("[names] %s Base%u: %zu attachments, %zu events, %zu animation tokens, %zu bones, %zu keywords\n",
                    game.label, exe->second, lists[0].size(), lists[1].size(), lists[2].size(), lists[3].size(),
                    lists[4].size());
        const std::string generated = Generate(game.label, game.exe, exe->second, hashes, lists);
        const std::filesystem::path inc = names / game.inc;
        if (write) {
            std::ofstream(inc, std::ios::binary) << generated;
            std::printf("[names] wrote %s\n", inc.string().c_str());
            continue;
        }
        // Stale when the game moved on: WDX_GAME_NAMES_WRITE=1 writes it again.
        CHECK(TextOf(inc) == generated);
        for (usize l = 0; l < lists.size(); ++l) {
            const auto served = edit::GameNames(game.profile, static_cast<edit::GameNameList>(l));
            CHECK(std::vector<std::string>(served.begin(), served.end()) == lists[l]);
            CHECK(std::string(edit::GameNamesHash(game.profile, static_cast<edit::GameNameList>(l))) == hashes[l]);
        }
        CHECK(edit::GameNamesBuild(game.profile) == exe->second);
    }
}
