// A face's lines as sets (FACE_PLAYER_DESIGN.md §6): how StarCraft II's
// one-line files group, and which set a model is offered first.

#include <catch2/catch_test_macros.hpp>

#include "face/face_library.h"

#include <string>
#include <vector>

using namespace whiteout::flakes;

namespace {

face::FaceLine Line(const std::string& folder, const std::string& name) {
    std::string file;
    for (const char c : name)
        file += c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    return {file, name, name, folder + "/" + file + ".fxe", ""};
}

face::FaceSet Set(const std::string& path, usize lines) {
    face::FaceSet set;
    set.path = path;
    set.lines.resize(lines);
    return set;
}

i32 Default(const std::vector<face::FaceSet>& sets, const char* model) {
    std::vector<const face::FaceSet*> at;
    for (const face::FaceSet& set : sets)
        at.push_back(&set);
    return face::DefaultSet(at, model);
}

const std::string kSwarm = "campaigns/swarm.sc2campaign/enus.sc2assets/localizeddata/sounds/vo";
const std::string kNova = "mods/liberty.sc2mod/enus.sc2assets/localizeddata/sounds/terranunitvo/nova";

} // namespace

TEST_CASE("face sets: StarCraft II's lines group by the name before their number") {
    const std::vector<face::FaceSet> sets = face::GroupStarCraft2Lines(
        {Line(kSwarm, "zMission_Char02_Kerrigan_010"), Line(kSwarm, "zMission_Char02_Kerrigan_002"),
         Line(kSwarm, "zMission_Char02_Kerrigan_002b"), Line(kSwarm, "zMission_Char10_Kerrigan_001"),
         Line(kSwarm, "KerriganVoid_Death"), Line(kNova, "Nova_What00"), Line(kNova, "Nova_What01")},
        "kerrigan");
    REQUIRE(sets.size() == 4);
    CHECK(sets[0].name == "KerriganVoid_Death");
    CHECK(sets[1].name == "Nova_What");
    CHECK(sets[1].place == "liberty/terranunitvo/nova");
    CHECK(sets[2].name == "zMission_Char02_Kerrigan");
    CHECK(sets[2].place == "swarm");
    CHECK(sets[2].rig == "kerrigan");
    REQUIRE(sets[2].lines.size() == 3);
    CHECK(sets[2].lines[0].label == "zmission_char02_kerrigan_002");
    CHECK(sets[2].lines[1].label == "zmission_char02_kerrigan_002b");
    CHECK(sets[2].lines[2].label == "zmission_char02_kerrigan_010");
    CHECK(sets[3].name == "zMission_Char10_Kerrigan");
}

TEST_CASE("face sets: one name in two folders is two sets, and a bare number is its own name") {
    const std::vector<face::FaceSet> sets =
        face::GroupStarCraft2Lines({Line(kSwarm, "Nova_What00"), Line(kNova, "Nova_What01"), Line(kNova, "012")}, "nova");
    REQUIRE(sets.size() == 3);
    CHECK(sets[0].name == "012");
    CHECK(sets[1].name == "Nova_What");
    CHECK(sets[2].name == "Nova_What");
    CHECK(sets[1].path != sets[2].path);
}

TEST_CASE("face sets: a model is offered its own set first") {
    // The Apothecary and the Abomination share a rig; the larger set is neither's.
    const std::vector<face::FaceSet> sets = {
        Set("sound/dialogue/faceanimation/undeadre01/facialanimation/abomination.animset_ingame", 60),
        Set("units/undead/abomination/abomination_portrait.sd.animset_ingame", 20),
        Set("units/forsaken/apothecary/apothecary_portrait.sd.animset_ingame", 17)};
    CHECK(Default(sets, "units/forsaken/apothecary/apothecary_portrait.mdx") == 2);
    CHECK(Default(sets, "Units\\Undead\\Abomination\\Abomination_Portrait.mdx") == 1);
    // The unit beside its portrait; then a copy of the portrait on disk.
    CHECK(Default(sets, "units/undead/abomination/abomination.mdx") == 1);
    CHECK(Default(sets, "D:/Work/apothecary_portrait.mdx") == 2);
    // Nothing to tell by: the one with the most to play.
    CHECK(Default(sets, "D:/Work/other.mdx") == 0);
    CHECK(Default({}, "units/undead/abomination/abomination.mdx") == -1);

    CHECK(face::IsSetOfModel(sets[1], "Units\\Undead\\Abomination\\Abomination_Portrait.mdx"));
    CHECK_FALSE(face::IsSetOfModel(sets[1], "units/undead/abomination/abomination.mdx"));
    CHECK_FALSE(face::IsSetOfModel(sets[2], "D:/Work/apothecary_portrait.mdx"));
}
