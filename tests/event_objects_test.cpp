// What a Warcraft III event object plays, as the Nodes form offers it: the
// table's rows found by what is typed, and a pick written to the node without
// taking a name the user gave it. And a StarCraft II one: the engine's events,
// its name the Art Tools' way, its keys firing what it says.

#include "edit/anim_events.h"
#include "edit/event_objects.h"
#include "edit/sc2_events.h"
#include "io/sc2/sc2_event_data.h"
#include "io/sc2/sc2_sound_data.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace whiteout::flakes;
using namespace whiteout::flakes::edit;

namespace {

/// A slice of `SplatData.slk`, in its order: blood, then footprints.
std::vector<io::EventRow> Splats() {
    return {
        {"DBL0", "DemonBloodLarge0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"HBL0", "HumanBloodLarge0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"HBS0", "HumanBloodSmall0", "ReplaceableTextures\\Splats\\Splat01Mature.blp", false},
        {"FBL0", "FootprintBootLeft0", "ReplaceableTextures\\Splats\\Footprints.blp", true},
        {"FHBL", "FootprintHumanBareLeft", "ReplaceableTextures\\Splats\\Footprints.blp", true},
    };
}

std::vector<std::string> Codes(const std::vector<io::EventRow>& rows, const std::vector<u32>& found) {
    std::vector<std::string> out;
    for (const u32 r : found)
        out.push_back(rows[r].code);
    return out;
}

wem::NodeTree EventTree(const char* name, wem::EventCategory category, const char* code) {
    wem::NodeTree tree;
    wem::Node node;
    node.name = name;
    node.kind = wem::NodeKind::Event;
    node.resetPayloadForKind();
    auto& event = std::get<wem::EventPayload>(node.payload);
    event.category = category;
    event.code = code;
    tree.add(std::move(node));
    return tree;
}

const wem::EventPayload& EventOf(const NodeProps& props) {
    return std::get<wem::EventPayload>(props.payload);
}

} // namespace

TEST_CASE("a table's name for a row reads with its words apart", "[event_objects]") {
    CHECK(EventRowTitle({"HBL0", "HumanBloodLarge0", "", false}) == "Human Blood Large 0");
    CHECK(EventRowTitle({"NBAR", "NEBloodArcher", "", false}) == "NE Blood Archer");
    CHECK(EventRowTitle({"ARAR", "CineArthasArrives", "", false}) == "Cine Arthas Arrives");
    // A row the table does not name reads as its code, untouched.
    CHECK(EventRowTitle({"HBDH", "", "", false}) == "HBDH");
}

TEST_CASE("each category names the table its code is a row of", "[event_objects]") {
    CHECK(EventTableOf(wem::EventCategory::Sound) == io::EventTable::Sound);
    // A footprint is a row of the splat table, as the game reads it.
    CHECK(EventTableOf(wem::EventCategory::Splat) == io::EventTable::Splat);
    CHECK(EventTableOf(wem::EventCategory::Footprint) == io::EventTable::Splat);
    CHECK(EventTableOf(wem::EventCategory::UberSplat) == io::EventTable::UberSplat);
    CHECK(EventTableOf(wem::EventCategory::SpawnModel) == io::EventTable::Spawn);
    CHECK_FALSE(EventTableOf(wem::EventCategory::MorphShow).has_value());
    CHECK_FALSE(EventTableOf(wem::EventCategory::None).has_value());
}

TEST_CASE("an empty search lists every row, the category's own first", "[event_objects]") {
    const std::vector<io::EventRow> rows = Splats();
    CHECK(Codes(rows, SearchEventRows(rows, "", wem::EventCategory::Splat)) ==
          std::vector<std::string>{"DBL0", "HBL0", "HBS0", "FBL0", "FHBL"});
    // The same table for a footprint, with the footprints leading.
    CHECK(Codes(rows, SearchEventRows(rows, "  ", wem::EventCategory::Footprint)) ==
          std::vector<std::string>{"FBL0", "FHBL", "DBL0", "HBL0", "HBS0"});
}

TEST_CASE("a search finds rows by code, by name and by file, the nearest first", "[event_objects]") {
    const std::vector<io::EventRow> rows = Splats();
    const auto find = [&](const char* query) {
        return Codes(rows, SearchEventRows(rows, query, wem::EventCategory::Splat));
    };
    // The row whose code it is, then the codes that begin with it.
    CHECK(find("hbl0") == std::vector<std::string>{"HBL0"});
    CHECK(find("hb") == std::vector<std::string>{"HBL0", "HBS0", "FHBL"});
    // Words in any order and any case, against the name as written or spaced.
    CHECK(find("large blood") == std::vector<std::string>{"DBL0", "HBL0"});
    CHECK(find("Human Blood") == std::vector<std::string>{"HBL0", "HBS0"});
    // A name that begins with the query leads the ones that only hold it.
    CHECK(find("human") == std::vector<std::string>{"HBL0", "HBS0", "FHBL"});
    // By the file a row shows, behind any row found by name.
    CHECK(find("footprints.blp") == std::vector<std::string>{"FBL0", "FHBL"});
    CHECK(find("nothing here").empty());

    REQUIRE(FindEventRow(rows, "fbl0") != nullptr);
    CHECK(FindEventRow(rows, "fbl0")->label == "FootprintBootLeft0");
    CHECK(FindEventRow(rows, "FBL") == nullptr);
}

TEST_CASE("a pick writes the event and leaves the user's name alone", "[event_objects]") {
    const wem::NodeTree tree = EventTree("Left foot", wem::EventCategory::Footprint, "FBL0");
    const NodeProps props = WithEvent(tree, 0, wem::EventCategory::Footprint, "FHBL");
    CHECK(props.name == "Left foot");
    CHECK(EventOf(props).category == wem::EventCategory::Footprint);
    CHECK(EventOf(props).code == "FHBL");
}

TEST_CASE("a name that only spelled the old event follows to the new one", "[event_objects]") {
    // As imported: the file's own name, fourth letter and all.
    const wem::NodeTree tree = EventTree("SPLyHBL0", wem::EventCategory::Splat, "HBL0");
    const NodeProps picked = WithEvent(tree, 0, wem::EventCategory::Splat, "HBS0");
    CHECK(picked.name == "SPLyHBS0");
    const NodeProps moved = WithEvent(tree, 0, wem::EventCategory::SpawnModel, "HBL0");
    CHECK(moved.name == "SPNyHBL0");

    // By name: the name is the event again, so it stays and the code goes.
    const NodeProps named = WithEvent(tree, 0, wem::EventCategory::None, "HBL0");
    CHECK(named.name == "SPLyHBL0");
    CHECK(EventOf(named).category == wem::EventCategory::None);
    CHECK(EventOf(named).code.empty());

    // A name spelling another event than the payload's is the user's.
    const wem::NodeTree other = EventTree("SNDxAHEA", wem::EventCategory::Splat, "HBL0");
    CHECK(WithEvent(other, 0, wem::EventCategory::Splat, "HBS0").name == "SNDxAHEA");
}

TEST_CASE("an event says what it plays in a few words", "[event_objects]") {
    // No game data is mounted here, so there is no table name to add.
    CHECK(EventBrief(EventTree("Left foot", wem::EventCategory::Footprint, "FBL0").nodes[0]) == "FPT FBL0");
    CHECK(EventBrief(EventTree("New", wem::EventCategory::Sound, "").nodes[0]) == "SND");
    CHECK(EventBrief(EventTree("BuildingDeathPoint01", wem::EventCategory::None, "").nodes[0]).empty());
}

namespace {

wem::NodeTree Sc2EventTree(const char* name, const char* event, const char* option) {
    wem::NodeTree tree;
    wem::Node node;
    node.name = name;
    node.kind = wem::NodeKind::Event;
    node.resetPayloadForKind();
    auto& payload = std::get<wem::EventPayload>(node.payload);
    payload.sc2Event = event;
    payload.sc2Option = option;
    tree.add(std::move(node));
    return tree;
}

} // namespace

TEST_CASE("StarCraft II offers its events but the three no artist keys", "[event_objects][sc2]") {
    const std::vector<std::string_view> offered = Sc2OfferedEvents(wem::ProfileId::Sc2);
    const auto has = [&](std::string_view name) {
        return std::find(offered.begin(), offered.end(), name) != offered.end();
    };
    CHECK(has("Evt_Sound"));
    CHECK(has("Evt_Simulate"));
    CHECK(has("Evt_SeqBegin"));
    CHECK_FALSE(has("Evt_SeqEnd"));
    CHECK_FALSE(has("Evt_AtRest"));
    CHECK_FALSE(has("Evt_ModelData"));
    CHECK(offered.size() == Sc2OfferedEvents(wem::ProfileId::Heroes).size());
    CHECK(Sc2OfferedEvents(wem::ProfileId::Wc3Reforged).empty());
    // Each offered one says what it does.
    for (const std::string_view name : offered)
        CHECK(Sc2EventTipKey(name) != nullptr);
}

TEST_CASE("a new StarCraft II event is named as the Art Tools number one", "[event_objects][sc2]") {
    wem::NodeTree tree;
    CHECK(Sc2EventNodeName(tree, "Evt_Sound") == "Evt_Sound");
    tree = Sc2EventTree("Evt_Sound", "Evt_Sound", "");
    CHECK(Sc2EventNodeName(tree, "Evt_Sound") == "Evt_Sound 01");
}

TEST_CASE("a StarCraft II event's name follows its event, and the user's stays", "[event_objects][sc2]") {
    const wem::NodeTree tree = Sc2EventTree("Evt_Sound 01", "Evt_Sound", "Terran_ExplosionLarge");
    const NodeProps picked = WithSc2Event(tree, 0, "Evt_Splat", "Splat_ProtossBuildingDeath.m3");
    CHECK(picked.name == "Evt_Splat 01");
    CHECK(EventOf(picked).sc2Event == "Evt_Splat");
    CHECK(EventOf(picked).sc2Option == "Splat_ProtossBuildingDeath.m3");
    // The option alone leaves the name.
    CHECK(WithSc2Event(tree, 0, "Evt_Sound", "UI_TerranConsole_In").name == "Evt_Sound 01");

    const wem::NodeTree own = Sc2EventTree("Left foot", "Evt_FootPrintLeft", "");
    CHECK(WithSc2Event(own, 0, "Evt_FootPrintRight", "").name == "Left foot");

    // Where the name it would take is another node's, the next one free.
    wem::NodeTree two = Sc2EventTree("Evt_Sound", "Evt_Sound", "");
    wem::Node splat = two.nodes[0];
    splat.name = "Evt_Splat";
    two.add(std::move(splat));
    CHECK(WithSc2Event(two, 0, "Evt_Splat", "").name == "Evt_Splat 01");
}

TEST_CASE("a StarCraft II event says what it fires in a few words", "[event_objects][sc2]") {
    CHECK(Sc2EventBrief(Sc2EventTree("Evt_Sound 01", "Evt_Sound", "Terran_ExplosionLarge").nodes[0]) ==
          "Evt_Sound  Terran_ExplosionLarge");
    CHECK(Sc2EventBrief(Sc2EventTree("Evt_Simulate", "Evt_Simulate", "").nodes[0]) == "Evt_Simulate");
    CHECK(Sc2EventBrief(EventTree("SNDxAHEA", wem::EventCategory::Sound, "AHEA").nodes[0]).empty());
}

TEST_CASE("a key on a StarCraft II event fires the event's own name and option", "[event_objects][sc2]") {
    wem::Document document;
    document.defaultProfile = wem::ProfileId::Sc2;
    wem::Model model;
    model.nodes = Sc2EventTree("Evt_Sound 01", "Evt_Sound", "Terran_ExplosionLarge");
    document.models.push_back(std::move(model));
    wem::Clip clip;
    clip.name = "Death";
    clip.model = 0;
    clip.duration = 1.0f;
    document.clips.push_back(clip);

    REQUIRE_FALSE(AddEvent(document, 0, 0, 0, 250).empty());
    REQUIRE(document.clips[0].events.size() == 1);
    CHECK(document.clips[0].events[0].name == "Evt_Sound");
    CHECK(document.clips[0].events[0].option == "Terran_ExplosionLarge");

    // The object says what its keys fire, whatever a key held as read.
    auto& payload = std::get<wem::EventPayload>(document.models[0].nodes.nodes[0].payload);
    payload.sc2Option = "Protoss_ExplosionLarge";
    const std::optional<EventFields> fields = EventFieldsOf(document, 0, EventRef{0, 250});
    REQUIRE(fields.has_value());
    CHECK(fields->name == "Evt_Sound");
    CHECK(fields->option == "Protoss_ExplosionLarge");
    CHECK(Sc2EventObject(document, 0, 0) == &payload);
}

TEST_CASE("a StarCraft II event's option is offered as what it names", "[event_objects][sc2]") {
    CHECK(Sc2OptionKindOf("Evt_Sound") == Sc2OptionKind::Sound);
    CHECK(Sc2OptionKindOf("Evt_Light") == Sc2OptionKind::Light);
    CHECK(Sc2OptionKindOf("Evt_Splat") == Sc2OptionKind::Splat);
    CHECK(Sc2OptionKindOf("Evt_Spawn") == Sc2OptionKind::Model);
    CHECK(Sc2OptionKindOf("Evt_RTT") == Sc2OptionKind::Camera);
    CHECK(Sc2OptionKindOf("Evt_MovieRestart") == Sc2OptionKind::Video);
    CHECK(Sc2OptionKindOf("Evt_Fade") == Sc2OptionKind::Fade);
    CHECK(Sc2OptionKindOf("Evt_Fog") == Sc2OptionKind::Fog);
    CHECK(Sc2OptionKindOf("Evt_FootPrintLeft") == Sc2OptionKind::Free);
    CHECK(Sc2OptionKindOf("Evt_Nonsense") == Sc2OptionKind::Free);
    // A spawn of nothing is nothing; a movie event with none plays them all.
    CHECK(Sc2OptionNeeded("Evt_Spawn"));
    CHECK(Sc2OptionNeeded("Evt_Fade"));
    CHECK_FALSE(Sc2OptionNeeded("Evt_MoviePlay"));
    CHECK_FALSE(Sc2OptionNeeded("Evt_Simulate"));
}

TEST_CASE("a fade reads as the game reads it and is written as its files spell it", "[event_objects][sc2]") {
    // Nothing is a cut to black, as the game takes it.
    const Sc2Fade none = ParseSc2Fade("");
    CHECK_FALSE(none.in);
    CHECK(none.ms == 0);
    CHECK(none.argb == 0xFF000000u);

    const Sc2Fade out = ParseSc2Fade("OUT 1333 FF000000");
    CHECK_FALSE(out.in);
    CHECK(out.ms == 1333);
    CHECK(FormatSc2Fade(out) == "OUT 1333 FF000000");

    const Sc2Fade in = ParseSc2Fade("in 300 sqrt");
    CHECK(in.in);
    CHECK(in.ms == 300);
    CHECK(in.curve == 3);
    CHECK(FormatSc2Fade(in) == "IN 300 SQRT");

    Sc2Fade white;
    white.ms = 33;
    white.argb = 0xFFFFFFFFu;
    white.curve = 1;
    CHECK(FormatSc2Fade(white) == "OUT 33 FFFFFFFF EXP");
    CHECK(ParseSc2Fade(FormatSc2Fade(white)).curve == 1);
}

TEST_CASE("a fog, a light and a render target read and write back", "[event_objects][sc2]") {
    const Sc2Fog fog = ParseSc2Fog("In 1.3 782710 22.0 0");
    CHECK(fog.in);
    CHECK(fog.density == 1.3f);
    CHECK(fog.rgb == 0x782710u);
    CHECK(fog.falloff == 22.0f);
    CHECK(fog.height == 0.0f);
    CHECK(FormatSc2Fog(fog) == "In 1.3 782710 22 0");
    CHECK_FALSE(ParseSc2Fog("OUT").in);
    CHECK(FormatSc2Fog(ParseSc2Fog("Out")) == "Out");

    // Two spaces ship in one; the words are what count.
    const Sc2LightPick light = ParseSc2Light("CutsceneTerran18  0");
    CHECK(light.id == "CutsceneTerran18");
    CHECK(light.blendMs == 0);
    CHECK(FormatSc2Light({"StoryModeMarSaraBar", 500}) == "StoryModeMarSaraBar 500");
    CHECK(FormatSc2Light({}).empty());

    const Sc2RttPick rtt = ParseSc2Rtt("PHPC_090_TychusReflection_Camera 2");
    CHECK(rtt.camera == "PHPC_090_TychusReflection_Camera");
    CHECK(rtt.channel == 2);
    CHECK(ParseSc2Rtt("Cam 9").channel == kSc2RttChannels);
    CHECK(FormatSc2Rtt({"PT15_Cam_Reflection", 1}) == "PT15_Cam_Reflection 1");
}

TEST_CASE("a StarCraft II event names the model's own cameras and videos", "[event_objects][sc2]") {
    wem::Document document;
    wem::Model model;
    wem::Node camera;
    camera.name = "PT15_Cam_Reflection";
    camera.kind = wem::NodeKind::Camera;
    model.nodes.nodes.push_back(camera);
    wem::Node bone;
    bone.name = "Root";
    bone.kind = wem::NodeKind::Bone;
    model.nodes.nodes.push_back(bone);
    document.models.push_back(std::move(model));
    wem::TextureRef video;
    video.path = "Assets/Textures/SM_PT05_TV.ogv";
    document.textures.push_back(video);
    wem::TextureRef still;
    still.path = "Assets/Textures/SM_TVStatic03.dds";
    document.textures.push_back(still);

    CHECK(Sc2ModelCameras(document.models[0].nodes) == std::vector<std::string>{"PT15_Cam_Reflection"});
    // As the layer spells it: the game matches it exactly.
    CHECK(Sc2ModelVideos(document) == std::vector<std::string>{"SM_PT05_TV.ogv"});
    // A spawn names an asset, not the mod the storage keeps it in.
    CHECK(Sc2AssetPath("mods/swarm.sc2mod/base.sc2assets/assets/units/zerg/broodling/broodling.m3") ==
          "assets/units/zerg/broodling/broodling.m3");
    CHECK(Sc2AssetPath("Units/Footman.m3") == "Units/Footman.m3");
}

TEST_CASE("a GameData catalog's ids are its records but its defaults and templates", "[event_objects][sc2]") {
    const std::string xml = R"(<?xml version="1.0" encoding="us-ascii"?>
<Catalog>
    <CSound default="1" id="War3Sound" parent="WORLD"/>
    <CSound id="MoonWellHeal" parent="war3AnimSoundsSpellsEAX">
        <AssetArray File="Sound\Buildings\MoonWell.wav"/>
    </CSound>
    <!-- <CSound id="Commented"/> -->
    <CSound id="##id##Death" parent="Death"/>
    <CLight id="NotASound"/>
    <CSoundDummy id="NotOneEither"/>
    <CSound id="TestFootstep"/>
</Catalog>
)";
    CHECK(io::GameDataIds(xml, "CSound") == std::vector<std::string>{"MoonWellHeal", "TestFootstep"});
    CHECK(io::GameDataIds(xml, "CLight") == std::vector<std::string>{"NotASound"});
}

TEST_CASE("an Evt_Sound's CSound resolves through its parents, as the game's data spells it",
          "[event_objects][sc2]") {
    // Shapes from liberty's sounddata.xml: a template parent naming `##id##`,
    // a parent with three files, and a child that edits one by index and
    // empties the rest.
    io::Sc2SoundCatalog catalog;
    catalog.Add(R"(<Catalog>
    <CSound default="1"><Volume value="0,0"/></CSound>
    <CSound default="1" id="Foley">
        <Volume value="-12.000000,-12.000000"/>
        <AssetArray File="Assets\Sounds\Uni\Foley\##id##.wav"/>
    </CSound>
    <CSound id="Foley_Step" parent="Foley"/>
    <CSound id="Boom" parent="Combat">
        <AssetArray File="Assets\Boom0.wav"/>
        <AssetArray File="Assets\Boom1.wav" Volume="-6,-2"/>
        <AssetArray File="Assets\Boom2.wav"/>
        <Volume value="-1.000000,0.000000"/>
    </CSound>
    <CSound id="Boom_Forged" parent="Boom">
        <AssetArray index="0" File="Assets\Forged0.wav"/>
        <AssetArray index="1" removed="1"/>
        <AssetArray index="2" removed="1"/>
    </CSound>
    <CSound id="Narrated">
        <AssetArray><File value="LocalizedData\Sounds\Line.ogg"/></AssetArray>
    </CSound>
    <CSound id="Voiced"><AssetArray File="LocalizedData\Sounds\##Line##.ogg"/></CSound>
</Catalog>)");
    // A later mod edits the same record, field by field.
    catalog.Add(R"(<Catalog><CSound id="Boom"><Volume value="-3,-3"/></CSound></Catalog>)");

    const auto step = catalog.Resolve("Foley_Step");
    REQUIRE(step);
    REQUIRE(step->files.size() == 1);
    CHECK(step->files[0].path == R"(Assets\Sounds\Uni\Foley\Foley_Step.wav)");
    CHECK(step->volumeDb == -12.0f);

    const auto boom = catalog.Resolve("Boom");
    REQUIRE(boom);
    REQUIRE(boom->files.size() == 3);
    CHECK(boom->files[1].volumeDb == -4.0f);
    CHECK(boom->volumeDb == -3.0f);

    const auto forged = catalog.Resolve("Boom_Forged");
    REQUIRE(forged);
    REQUIRE(forged->files.size() == 1);
    CHECK(forged->files[0].path == R"(Assets\Forged0.wav)");

    const auto narrated = catalog.Resolve("Narrated");
    REQUIRE(narrated);
    CHECK(narrated->files[0].path == R"(LocalizedData\Sounds\Line.ogg)");

    // A token only a conversation fills names no file; an unknown id is none.
    CHECK_FALSE(catalog.Resolve("Voiced"));
    CHECK_FALSE(catalog.Resolve("Nothing"));
}

TEST_CASE("the GameData catalogs load core first, then mods, then campaigns, and no map's",
          "[event_objects][sc2]") {
    const std::vector<std::string> listing{
        "campaigns/liberty.sc2campaign/base.sc2data/gamedata/sounddata.xml",
        "mods/balancemulti.sc2mod/base.sc2data/gamedata/sounddata.xml",
        "mods/core.sc2mod/base.sc2data/gamedata/sounddata.xml",
        "mods/core.sc2mod/base.sc2data/gamedata/lightdata.xml",
        "maps/x.sc2map/base.sc2data/gamedata/sounddata.xml",
        "mods/heroes.stormmod/base.stormdata/gamedata/sounddata.xml",
    };
    CHECK(io::Sc2GameDataCatalogs(listing, false, "sounddata.xml") ==
          std::vector<std::string>{"mods/core.sc2mod/base.sc2data/gamedata/sounddata.xml",
                                   "mods/balancemulti.sc2mod/base.sc2data/gamedata/sounddata.xml",
                                   "campaigns/liberty.sc2campaign/base.sc2data/gamedata/sounddata.xml"});
    CHECK(io::Sc2GameDataCatalogs(listing, true, "sounddata.xml") ==
          std::vector<std::string>{"mods/heroes.stormmod/base.stormdata/gamedata/sounddata.xml"});
}
