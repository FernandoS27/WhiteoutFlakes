#include "io/smart/smart_diablo.h"

#include "io/name_filter.h" // LowerAscii

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace whiteout::flakes::io {

namespace {

bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && CompareNames(s.substr(0, prefix.size()), prefix) == 0;
}

/// The top folders, in their order.
constexpr std::array kTops = {
    SmartWord::Classes, SmartWord::Monsters, SmartWord::Characters,       SmartWord::Mounts,    SmartWord::Items,
    SmartWord::Objects, SmartWord::Scenery,  SmartWord::SkillsAndEffects, SmartWord::Particles, SmartWord::Unplaced,
};

} // namespace

std::string_view FileStem(std::string_view name) {
    return name.substr(0, name.rfind('.'));
}

std::string LowerText(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(LowerAscii(c));
    return out;
}

SmartWord ObjectFolderWord(bool diablo4, i32 kind) {
    switch (kind) {
    case 11: // Shrine; Town Portal
        return diablo4 ? SmartWord::Shrines : SmartWord::Portals;
    case 24: // Hidden Cache: the altars of Lilith
        return diablo4 ? SmartWord::Shrines : SmartWord::OtherObjects;
    case 60: // Destroy Self When Near: mines and bear traps; urns and webs
        return diablo4 ? SmartWord::Traps : SmartWord::Breakables;
    case 85: // Return Town Portal
        return diablo4 ? SmartWord::Portals : SmartWord::OtherObjects;
    case 86: // Graveyard
        return diablo4 ? SmartWord::Headstones : SmartWord::OtherObjects;
    case 0:  // Door
    case 56: // Breakable Door
    case 59: // Gate
    case 87: // Boss Door
        return SmartWord::Doors;
    case 1:   // Chest
    case 19:  // Event Reward Chest
    case 88:  // PVP Chest
    case 105: // Quest Chest
    case 106: // Unique Operator Chest
        return SmartWord::Chests;
    case 23: // Breakable Chest: barrels and urns
    case 91: // Breakable Container Arrangement
        return SmartWord::Containers;
    case 48: // Destroyable Object
    case 63: // Reforming Destroyable
    case 92: // Destroyable Arrangement
        return SmartWord::Breakables;
    case 57:  // Switch
    case 58:  // Pressure Plate
    case 78:  // LootRun Switch
    case 80:  // MultiClick
    case 81:  // Weekly Challenge Switch
    case 100: // Quest Switch
        return SmartWord::Switches;
    case 2:   // Portal
    case 12:  // HearthPortal
    case 33:  // Page Of Fate Portal
    case 47:  // Secret Portal
    case 62:  // Act Transition Object
    case 66:  // Boss Portal
    case 69:  // Return Point Portal
    case 70:  // Dungeon Portal
    case 75:  // Return Portal
    case 108: // Party Member Portal
    case 112: // Event Select Portal
        return SmartWord::Portals;
    case 9:  // HealingWell
    case 10: // PowerUp
    case 79: // PoolOfReflection
        return SmartWord::Shrines;
    case 8:  // Sign
    case 65: // Lore Chest
    case 71: // Identify All: the book of Cain
    case 98: // Sign
        return SmartWord::Signs;
    case 18: // Headstone
        return SmartWord::Headstones;
    case 25: // Shared Stash
        return SmartWord::Stash;
    case 4: // Waypoint
        return SmartWord::Waypoints;
    case 94: // Carryable
    case 95: // Carryable Receptacle
        return SmartWord::Carried;
    case 107: // Chair
        return SmartWord::Seats;
    default:
        return SmartWord::OtherObjects;
    }
}

bool IsHiddenName(std::string_view name) {
    if (StartsWith(name, "_encrypted_") || StartsWith(name, "do_not_use") || StartsWith(name, "zztest") || StartsWith(name, "axe bad data"))
        return true;
    static constexpr std::array<std::string_view, 7> kFirst = {"test",        "blockout",  "gizmoblockout", "debug",
                                                               "placeholder", "prototype", "dnu"};
    const std::string_view first = name.substr(0, name.find_first_of("_ -"));
    return std::any_of(kFirst.begin(), kFirst.end(), [&](std::string_view w) { return CompareNames(first, w) == 0; });
}

bool IsMarkerModel(std::string_view name) {
    return name.empty() || StartsWith(name, "mrhardpoint") || StartsWith(name, "hardpoint_") ||
           StartsWith(name, "symbol_") || StartsWith(name, "start_location") || StartsWith(name, "axe bad data");
}

DiabloView::DiabloView(const StorageList& list, const SmartWords& words, bool diablo4)
    : list_(list), out_(list, words), diablo4_(diablo4) {}

u32 DiabloView::Top(SmartWord word) {
    const auto at = std::find(kTops.begin(), kTops.end(), word);
    return out_.Folder(0, word, at == kTops.end() ? SmartViewBuilder::kByName : static_cast<u32>(at - kTops.begin()));
}

u32 DiabloView::Placeholders() {
    const u32 folder = out_.Folder(0, SmartWord::Placeholders, SmartViewBuilder::kLast + 1);
    out_.Mark(folder, StorageFolder::kPlaceholders);
    return folder;
}

u32 DiabloView::ItemFolder(std::string_view type, usize count) {
    constexpr usize kFew = 8;
    // `X2_EA_Key` is a type without a name.
    if (count < kFew || type.empty() || type.find('_') != std::string_view::npos)
        return In(SmartWord::Items, SmartWord::OtherItems, SmartViewBuilder::kLast);
    return In(SmartWord::Items, type);
}

u32 DiabloView::FolderOf(const Actor& actor) {
    switch (actor.type) {
    case ActorType::Monster:
        return In(SmartWord::Monsters, SmartWord::OtherMonsters, SmartViewBuilder::kLast);
    case ActorType::Critter:
        return In(SmartWord::Monsters, SmartWord::Animals);
    case ActorType::Gizmo: {
        const SmartWord word = ObjectFolderWord(diablo4_, actor.object);
        return In(SmartWord::Objects, word,
                  word == SmartWord::OtherObjects ? SmartViewBuilder::kLast : SmartViewBuilder::kByName);
    }
    case ActorType::ClientEffect:
        return In(SmartWord::SkillsAndEffects, SmartWord::Effects);
    case ActorType::Projectile:
        return In(SmartWord::SkillsAndEffects, SmartWord::Projectiles);
    case ActorType::ServerProp:
        return In(SmartWord::Scenery, SmartWord::Props);
    case ActorType::Environment:
        return In(SmartWord::Scenery, SmartWord::Environment);
    case ActorType::Foliage:
        return In(SmartWord::Scenery, SmartWord::Plants);
    case ActorType::Player:
        return Top(SmartWord::Classes);
    case ActorType::Item:
        return In(SmartWord::Items, SmartWord::OtherItems, SmartViewBuilder::kLast);
    case ActorType::Mount:
        return Top(SmartWord::Mounts);
    case ActorType::AxeSymbol:
    case ActorType::MinimapSecret:
        return Placeholders();
    default:
        return Top(SmartWord::Other);
    }
}

void DiabloView::Add(const Actor& actor, u32 folder) {
    Entry entry;
    entry.file = actor.file;
    entry.name = actor.name;
    if (!actor.region.empty()) {
        if (entry.name.empty())
            entry.name = FileStem(list_.Name(actor.file));
        entry.name += " (" + std::string(actor.region) + ")";
    }
    const bool marker = IsMarkerModel(actor.model);
    // An effect, a missile or an item shows something of its own all the same.
    const bool shows = actor.type == ActorType::ClientEffect || actor.type == ActorType::Projectile ||
                       actor.type == ActorType::Item || actor.type == ActorType::Invalid;
    const bool hidden = (marker && !shows) || IsHiddenName(list_.Name(actor.file));
    if (!marker) {
        const auto [it, fresh] = modelAt_.try_emplace(LowerText(actor.model), static_cast<u32>(models_.size()));
        if (fresh)
            models_.emplace_back(actor.model);
        entry.model = it->second;
    }
    entry.folder = hidden ? Placeholders() : folder;
    entries_.push_back(std::move(entry));
}

void DiabloView::AddFile(u32 file, u32 folder, std::string_view region) {
    if (IsHiddenName(list_.Name(file)))
        folder = Placeholders();
    if (region.empty())
        out_.Put(out_.RowNamed(folder, list_.Name(file)), file);
    else
        out_.Put(out_.RowNamed(folder, list_.Name(file)), file,
                 std::string(FileStem(list_.Name(file))) + " (" + std::string(region) + ")");
}

bool DiabloView::Draws(std::string_view model) const {
    return modelAt_.contains(LowerText(model));
}

void DiabloView::AddCopy(u32 file, std::string_view model, std::string_view region) {
    if (const auto it = modelAt_.find(LowerText(model)); it != modelAt_.end())
        copies_[it->second].push_back({file, std::string(model) + " (" + std::string(region) + ")"});
}

// The name most of them have, or else the model's own, and first the file that is
// called so: it is what the row opens.
void DiabloView::WriteRow(const Entry* first, const Entry* last) {
    const auto copies = copies_.find(first->model);
    const bool copied = first->model != 0 && copies != copies_.end();
    if (last - first == 1 && !copied) {
        out_.Add(first->folder, first->file, first->name);
        return;
    }
    std::unordered_map<std::string_view, u32> counts;
    for (const Entry* e = first; e != last; ++e)
        ++counts[e->name];
    const Entry* lead = first;
    u32 most = 0;
    for (const Entry* e = first; e != last; ++e)
        if (const u32 count = counts[e->name]; !e->name.empty() && count > most) {
            most = count;
            lead = e;
        }
    const bool one = last - first == 1;
    const u32 row = out_.Row(first->folder, most == 0 && !one ? std::string_view(models_[first->model]) : lead->name);
    out_.Put(row, lead->file, lead->name);
    // An item's looks are often several items' with one name.
    std::set<std::pair<u32, std::string_view>> put{{lead->file, lead->name}};
    for (const Entry* e = first; e != last; ++e)
        if (put.emplace(e->file, e->name).second)
            out_.Put(row, e->file, e->name);
    if (copied)
        for (const Copy& copy : copies->second)
            out_.Put(row, copy.file, copy.title);
}

StorageViewPtr DiabloView::Finish() {
    std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
        return a.folder != b.folder ? a.folder < b.folder : a.model < b.model;
    });
    for (usize i = 0; i < entries_.size();) {
        usize end = i + 1;
        while (entries_[i].model != 0 && end < entries_.size() && entries_[end].folder == entries_[i].folder &&
               entries_[end].model == entries_[i].model)
            ++end;
        WriteRow(entries_.data() + i, entries_.data() + end);
        i = end;
    }
    return out_.Finish(/*lift=*/false);
}

} // namespace whiteout::flakes::io
