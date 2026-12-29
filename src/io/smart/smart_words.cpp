#include "io/smart/smart_words.h"

#include "io/smart/d2r/d2r_name_rows.h"
#include "io/smart/d4/d4_name_rows.h"
#include "io/smart/ow/ow_name_rows.h"
#include "io/smart/wow/wow_names.h"
#include "io/storage_list.h" // HashBytes

#include <vector>

namespace whiteout::flakes::io {

namespace {

constexpr SmartWordRow kRows[] = {
    {SmartWord::Other, "storage.smart.other", "Other"},
    {SmartWord::Textures, "storage.smart.textures", "Textures"},
    {SmartWord::Placeholders, "storage.smart.placeholders", "Placeholders"},
    {SmartWord::Classic, "storage.smart.classic", "Classic"},
    {SmartWord::Reforged, "storage.smart.reforged", "Reforged"},
    {SmartWord::Definitive, "storage.smart.definitive", "Definitive"},
    {SmartWord::Deprecated, "storage.smart.deprecated", "Deprecated"},
    {SmartWord::Classes, "storage.smart.classes", "Classes"},
    {SmartWord::Summons, "storage.smart.summons", "Summons"},
    {SmartWord::RevivedMonsters, "storage.smart.revived_monsters", "Revived monsters"},
    {SmartWord::Monsters, "storage.smart.monsters", "Monsters"},
    {SmartWord::Bosses, "storage.smart.bosses", "Bosses"},
    {SmartWord::OtherMonsters, "storage.smart.other_monsters", "Other monsters"},
    {SmartWord::Characters, "storage.smart.characters", "Characters"},
    {SmartWord::Guards, "storage.smart.guards", "Guards and soldiers"},
    {SmartWord::Townspeople, "storage.smart.townspeople", "Townspeople"},
    {SmartWord::Items, "storage.smart.items", "Items"},
    {SmartWord::OtherItems, "storage.smart.other_items", "Other items"},
    {SmartWord::Cosmetics, "storage.smart.cosmetics", "Cosmetics"},
    {SmartWord::Objects, "storage.smart.objects", "Objects"},
    {SmartWord::Breakables, "storage.smart.breakables", "Breakables"},
    {SmartWord::Signs, "storage.smart.signs", "Signs and books"},
    {SmartWord::Chests, "storage.smart.chests", "Chests"},
    {SmartWord::Switches, "storage.smart.switches", "Switches"},
    {SmartWord::Containers, "storage.smart.containers", "Containers"},
    {SmartWord::Doors, "storage.smart.doors", "Doors"},
    {SmartWord::Shrines, "storage.smart.shrines", "Shrines"},
    {SmartWord::Portals, "storage.smart.portals", "Portals"},
    {SmartWord::Traps, "storage.smart.traps", "Traps"},
    {SmartWord::Corpses, "storage.smart.corpses", "Corpses and remains"},
    {SmartWord::Spawners, "storage.smart.spawners", "Spawners"},
    {SmartWord::Workshops, "storage.smart.workshops", "Workshops"},
    {SmartWord::OtherObjects, "storage.smart.other_objects", "Other objects"},
    {SmartWord::Scenery, "storage.smart.scenery", "Scenery"},
    {SmartWord::Props, "storage.smart.props", "Props"},
    {SmartWord::MapPieces, "storage.smart.map_pieces", "Map pieces"},
    {SmartWord::SkillsAndEffects, "storage.smart.skills_effects", "Skills and effects"},
    {SmartWord::Interface, "storage.smart.interface", "Interface"},
    {SmartWord::Unplaced, "storage.smart.unplaced", "Models nothing places"},
    {SmartWord::Fallen, "storage.smart.fallen", "Fallen"},
    {SmartWord::Goatmen, "storage.smart.goatmen", "Goatmen"},
    {SmartWord::Skeletons, "storage.smart.skeletons", "Skeletons"},
    {SmartWord::Zombies, "storage.smart.zombies", "Zombies"},
    {SmartWord::Ghosts, "storage.smart.ghosts", "Ghosts"},
    {SmartWord::Reapers, "storage.smart.reapers", "Reapers"},
    {SmartWord::Spiders, "storage.smart.spiders", "Spiders"},
    {SmartWord::Cultists, "storage.smart.cultists", "Cultists"},
    {SmartWord::WoodWraiths, "storage.smart.wood_wraiths", "Wood wraiths"},
    {SmartWord::Humans, "storage.smart.humans", "Humans"},
    {SmartWord::Animals, "storage.smart.animals", "Animals"},
    {SmartWord::TreasureGoblins, "storage.smart.treasure_goblins", "Treasure goblins"},
    {SmartWord::Angels, "storage.smart.angels", "Angels"},
    {SmartWord::OtherUndead, "storage.smart.other_undead", "Other undead"},
    {SmartWord::OtherDemons, "storage.smart.other_demons", "Other demons"},
    {SmartWord::OtherBeasts, "storage.smart.other_beasts", "Other beasts"},
    {SmartWord::Heroes, "storage.smart.heroes", "Heroes"},
    {SmartWord::OtherHeroes, "storage.smart.other_heroes", "Other heroes"},
    {SmartWord::InTheMatch, "storage.smart.in_the_match", "As in the match"},
    {SmartWord::Maps, "storage.smart.maps", "Maps"},
    {SmartWord::Souvenirs, "storage.smart.souvenirs", "Souvenirs"},
    {SmartWord::Charms, "storage.smart.charms", "Weapon charms"},
    {SmartWord::NotNamed, "storage.smart.not_named", "Not named"},
};
static_assert(std::size(kRows) == static_cast<usize>(SmartWord::Count));

} // namespace

std::span<const SmartWordRow> SmartWordRows() {
    return kRows;
}

std::span<const SmartNameRow> SmartNameRows() {
    static const std::vector<SmartNameRow> kAll = [] {
        std::vector<SmartNameRow> all;
        [[maybe_unused]] const auto add = [&all](std::span<const SmartNameRow> rows) {
            all.insert(all.end(), rows.begin(), rows.end());
        };
#if WDX_ENABLE_M2
        add(wow::smart::OwnNameRows());
#endif
#if WDX_ENABLE_D2R
        add(d2r::smart::OwnNameRows());
#endif
#if WDX_ENABLE_D4
        add(d4::smart::OwnNameRows());
#endif
#if WDX_ENABLE_OVERWATCH
        add(overwatch::OwnNameRows());
#endif
        return all;
    }();
    return kAll;
}

SmartWords::SmartWords() {
    for (const SmartWordRow& row : kRows)
        words_[static_cast<usize>(row.word)] = row.english;
}

u64 SmartWords::Hash() const {
    u64 h = HashBytes(locale.data(), locale.size());
    for (const std::string& word : words_)
        h = HashBytes(word.c_str(), word.size() + 1, h);
    for (const auto& [english, text] : names_)
        for (const std::string* each : {&english, &text})
            h = HashBytes(each->c_str(), each->size() + 1, h);
    return h;
}

} // namespace whiteout::flakes::io
