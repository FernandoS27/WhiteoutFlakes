#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/types.h"
#include "whiteout/flakes/util/replaceable_paths.h"
#include "wc3/replaceable_resolver.h"

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_set>

namespace whiteout::flakes::io {

namespace {

std::atomic<u8> g_currentTileset{static_cast<u8>(Tileset::LordaeronSummer)};

// The binding hands out a C string, so each answer is kept.
const char* Interned(const std::string& text) {
    static std::mutex mu;
    static std::unordered_set<std::string> kept;
    std::lock_guard lk(mu);
    return kept.insert(text).first->c_str();
}

} // namespace

const char* TilesetName(Tileset ts) {
    switch (ts) {
    case Tileset::LordaeronSummer:
        return "Lordaeron Summer";
    case Tileset::Ashenvale:
        return "Ashenvale";
    case Tileset::Barrens:
        return "Barrens";
    case Tileset::Northrend:
        return "Northrend";
    case Tileset::Felwood:
        return "Felwood";
    case Tileset::Dungeon:
        return "Dungeon";
    case Tileset::Cityscape:
        return "Cityscape";
    case Tileset::LordaeronFall:
        return "Lordaeron Fall";
    case Tileset::LordaeronWinter:
        return "Lordaeron Winter";
    case Tileset::Outland:
        return "Outland";
    case Tileset::SunkenRuins:
        return "Sunken Ruins";
    case Tileset::IcecrownGlacier:
        return "Icecrown Glacier";
    case Tileset::DalaranRuins:
        return "Dalaran Ruins";
    case Tileset::BlackCitadel:
        return "Black Citadel";
    case Tileset::Underground:
        return "Underground";
    case Tileset::Village:
        return "Village";
    case Tileset::Dalaran:
        return "Dalaran";
    case Tileset::VillageFall:
        return "Village Fall";
    case Tileset::CityscapeRuins:
        return "Cityscape Ruins";
    case Tileset::LordaeronCapital:
        return "Lordaeron Capital";
    case Tileset::LordaeronCapitalRuins:
        return "Lordaeron Capital Ruins";
    case Tileset::Undercity:
        return "Undercity";
    default:
        return "Unknown";
    }
}

void SetCurrentTileset(Tileset ts) {
    if (static_cast<u8>(ts) >= static_cast<u8>(Tileset::Count))
        return;
    g_currentTileset.store(static_cast<u8>(ts));
}

Tileset GetCurrentTileset() {
    return static_cast<Tileset>(g_currentTileset.load());
}

void LoadGameDataFiles(IContentProvider* cp, bool force) {
    if (!cp || (!force && !CurrentReplaceableTables()->Empty()))
        return;
    SetReplaceableTables(ReplaceableTables::Load([cp](const std::string& path) { return cp->ReadFile(path); }));
}

const char* ReplaceableCanonicalPath(i32 replaceableId, Tileset ts) {
    const ReplaceableAnswer answer = ResolveReplaceable({.replaceableId = replaceableId, .tileset = ts});
    return answer.files.empty() ? nullptr : Interned(answer.files.front());
}

const char* ReplaceableCanonicalPath(i32 replaceableId) {
    return ReplaceableCanonicalPath(replaceableId, GetCurrentTileset());
}

} // namespace whiteout::flakes::io
