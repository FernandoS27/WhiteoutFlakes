#include "io/smart/smart_words.h"

#include "io/smart/wow/wow_names.h"
#include "io/storage_list.h" // HashBytes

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
    {SmartWord::WorldBosses, "storage.smart.world_bosses", "World bosses"},
    {SmartWord::Bosses, "storage.smart.bosses", "Bosses"},
    {SmartWord::OtherMonsters, "storage.smart.other_monsters", "Other monsters"},
    {SmartWord::Characters, "storage.smart.characters", "Characters"},
    {SmartWord::Guards, "storage.smart.guards", "Guards and soldiers"},
    {SmartWord::Townspeople, "storage.smart.townspeople", "Townspeople"},
    {SmartWord::Mounts, "storage.smart.mounts", "Mounts"},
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
    {SmartWord::Headstones, "storage.smart.headstones", "Headstones"},
    {SmartWord::Carried, "storage.smart.carried", "Things to carry"},
    {SmartWord::Traps, "storage.smart.traps", "Traps"},
    {SmartWord::Stash, "storage.smart.stash", "Stash"},
    {SmartWord::Waypoints, "storage.smart.waypoints", "Waypoints"},
    {SmartWord::Seats, "storage.smart.seats", "Seats"},
    {SmartWord::Corpses, "storage.smart.corpses", "Corpses and remains"},
    {SmartWord::Spawners, "storage.smart.spawners", "Spawners"},
    {SmartWord::Workshops, "storage.smart.workshops", "Workshops"},
    {SmartWord::OtherObjects, "storage.smart.other_objects", "Other objects"},
    {SmartWord::Scenery, "storage.smart.scenery", "Scenery"},
    {SmartWord::Environment, "storage.smart.environment", "Environment"},
    {SmartWord::Plants, "storage.smart.plants", "Plants"},
    {SmartWord::Props, "storage.smart.props", "Props"},
    {SmartWord::MapPieces, "storage.smart.map_pieces", "Map pieces"},
    {SmartWord::SkillsAndEffects, "storage.smart.skills_effects", "Skills and effects"},
    {SmartWord::Effects, "storage.smart.effects", "Effects"},
    {SmartWord::Projectiles, "storage.smart.projectiles", "Projectiles"},
    {SmartWord::Interface, "storage.smart.interface", "Interface"},
    {SmartWord::Particles, "storage.smart.particles", "Particle systems"},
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
    {SmartWord::Allies, "storage.smart.allies", "Allies"},
    {SmartWord::Heroes, "storage.smart.heroes", "Heroes"},
    {SmartWord::OtherHeroes, "storage.smart.other_heroes", "Other heroes"},
    {SmartWord::InTheMatch, "storage.smart.in_the_match", "As in the match"},
    {SmartWord::SkinModels, "storage.smart.skin_models", "Models of the skins"},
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
#if WDX_ENABLE_M2
    return wow::smart::OwnNameRows();
#else
    return {};
#endif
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
