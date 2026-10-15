#include "edit/game_names.h"

#include <cctype>

namespace whiteout::flakes::edit {

namespace {

namespace sc2 {
#include "edit/names/sc2_names.inc"
}
namespace heroes {
#include "edit/names/heroes_names.inc"
}

constexpr const char* kHashFiles[] = {"attachmentnames", "eventnames", "animnames", "bonenames", "attachkeywords"};
static_assert(std::size(kHashFiles) == static_cast<usize>(GameNameList::Count));

template <class Game>
std::span<const char* const> ListOf(GameNameList list) {
    switch (list) {
    case GameNameList::Attachments:
        return Game::kAttachments;
    case GameNameList::Events:
        return Game::kEvents;
    case GameNameList::AnimTokens:
        return Game::kAnimTokens;
    case GameNameList::Bones:
        return Game::kBones;
    case GameNameList::Keywords:
        return Game::kKeywords;
    case GameNameList::Count:
        break;
    }
    return {};
}

struct Sc2 {
    static constexpr auto& kAttachments = sc2::kAttachments;
    static constexpr auto& kEvents = sc2::kEvents;
    static constexpr auto& kAnimTokens = sc2::kAnimTokens;
    static constexpr auto& kBones = sc2::kBones;
    static constexpr auto& kKeywords = sc2::kKeywords;
};
struct Heroes {
    static constexpr auto& kAttachments = heroes::kAttachments;
    static constexpr auto& kEvents = heroes::kEvents;
    static constexpr auto& kAnimTokens = heroes::kAnimTokens;
    static constexpr auto& kBones = heroes::kBones;
    static constexpr auto& kKeywords = heroes::kKeywords;
};

} // namespace

std::span<const char* const> GameNames(wem::ProfileId profile, GameNameList list) {
    if (profile == wem::ProfileId::Sc2)
        return ListOf<Sc2>(list);
    if (profile == wem::ProfileId::Heroes)
        return ListOf<Heroes>(list);
    return {};
}

u32 GameNamesBuild(wem::ProfileId profile) {
    return profile == wem::ProfileId::Sc2 ? sc2::kBuild : profile == wem::ProfileId::Heroes ? heroes::kBuild : 0;
}

const char* GameNamesHash(wem::ProfileId profile, GameNameList list) {
    const usize at = static_cast<usize>(list);
    if (at >= std::size(kHashFiles))
        return "";
    if (profile == wem::ProfileId::Sc2)
        return sc2::kHashes[at];
    if (profile == wem::ProfileId::Heroes)
        return heroes::kHashes[at];
    return "";
}

std::string GameNamesHashPath(wem::ProfileId profile, GameNameList list) {
    const usize at = static_cast<usize>(list);
    if (at >= std::size(kHashFiles) || !wem::IsStarCraft(profile))
        return {};
    const std::string base = profile == wem::ProfileId::Heroes ? "mods/core.stormmod/base.stormdata"
                                                               : "mods/core.sc2mod/base.sc2data";
    return base + "/gamedata/hashes/" + kHashFiles[at] + ".hash";
}

std::string ParseGameHash(std::string_view text) {
    constexpr std::string_view kOpen = "<SHA512>";
    const usize from = text.find(kOpen);
    if (from == std::string_view::npos)
        return {};
    std::string out;
    for (usize i = from + kOpen.size(); i < text.size() && std::isxdigit(static_cast<unsigned char>(text[i])); ++i)
        out += static_cast<char>(std::toupper(static_cast<unsigned char>(text[i])));
    return out;
}

} // namespace whiteout::flakes::edit
