// Event-data SLK tables are cached per render mode.
//
// SD and HD read the same paths through a different CASC prefix order, so the
// two modes can legitimately parse to different rows — but a flip back to a
// mode this session has already been in must re-read nothing. Before the
// tables were mode-keyed, every SD<->HD flip forced a full re-parse of all
// eighteen SLKs, so a tab switch between two documents in different modes paid
// for it twice on the round trip.
//
// The whole file is one TEST_CASE on purpose: the tables live in a process-
// global cache with no reset hook, so the steps below are ordered and each one
// depends on the state the previous left behind.

#include <catch2/catch_test_macros.hpp>

#include "whiteout/flakes/content_provider.h"
#include "whiteout/flakes/event_data.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using whiteout::flakes::ContentRef;
using whiteout::flakes::Wc3ArtTier;
namespace io = whiteout::flakes::io;

namespace {

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::replace(s.begin(), s.end(), '/', '\\');
    return s;
}

// A header row plus one data row, in the record shape real .slk files use.
std::string OneRow(std::string_view colA, std::string_view colB, std::string_view colC,
                   std::string_view a, std::string_view b, std::string_view c) {
    std::string s = "ID;PWXL;N;E\n";
    s += "C;Y1;X1;K\"" + std::string(colA) + "\"\n";
    s += "C;X2;K\"" + std::string(colB) + "\"\n";
    s += "C;X3;K\"" + std::string(colC) + "\"\n";
    s += "C;Y2;X1;K\"" + std::string(a) + "\"\n";
    s += "C;X2;K\"" + std::string(b) + "\"\n";
    s += "C;X3;K\"" + std::string(c) + "\"\n";
    s += "E\n";
    return s;
}

/// Serves the three splat SLKs with mode-dependent contents and an empty table
/// for every other one the loader asks for, and counts every read. Reads are
/// the measurement: a mode the cache already holds must cost zero.
class ModeProvider final : public io::IContentProvider {
public:
    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        ++reads;
        io::RequestResult r;
        r.ok = true;
        r.actualExt = ".slk";
        const std::string body = Body(ref.IsFileId() ? std::string{} : Lower(ref.path));
        r.data.assign(reinterpret_cast<const whiteout::u8*>(body.data()),
                      reinterpret_cast<const whiteout::u8*>(body.data() + body.size()));
        cb(std::move(r));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
    // The tier is what a provider actually implements; SetHdMode/HdMode are
    // the two-state view the base class expresses in terms of it. This test
    // only cares about "classic vs not", which is exactly what HdMode() means.
    void SetArtTier(Wc3ArtTier tier) override {
        hd_ = tier != Wc3ArtTier::Classic;
    }
    Wc3ArtTier ArtTier() const override {
        return hd_ ? Wc3ArtTier::Reforged : Wc3ArtTier::Classic;
    }

    std::size_t reads = 0;

private:
    std::string Body(const std::string& path) const {
        const std::string tag = hd_ ? "Hd" : "Sd";
        if (path == "splats\\spawndata.slk")
            return OneRow("ID", "Model", "Pad", "footprint", "Units\\" + tag + "\\Foo.mdl", "");
        if (path == "splats\\splatdata.slk")
            return OneRow("ID", "Dir", "file", "blood", "ReplaceableTextures\\Splats",
                          "Blood" + tag);
        if (path == "splats\\ubersplatdata.slk")
            return OneRow("ID", "Dir", "file", "scorch", "ReplaceableTextures\\Splats",
                          "Scorch" + tag);
        return "ID;PWXL;N;E\nE\n";
    }

    bool hd_ = false;
};

/// A table of any size in the same record shape: the header, then each row.
std::string Table(std::initializer_list<std::string_view> header,
                  std::initializer_list<std::initializer_list<std::string_view>> rows) {
    std::string s = "ID;PWXL;N;E\n";
    int y = 1;
    const auto row = [&](std::initializer_list<std::string_view> cells) {
        int x = 1;
        for (const std::string_view cell : cells) {
            s += "C;" + (x == 1 ? "Y" + std::to_string(y) + ";" : std::string()) + "X" + std::to_string(x) +
                 ";K\"" + std::string(cell) + "\"\n";
            ++x;
        }
        ++y;
    };
    row(header);
    for (const auto& cells : rows)
        row(cells);
    return s + "E\n";
}

/// Serves the tables an event object's code names a row of, laid out as
/// Warcraft III 3.0's are, and an empty table for every other one.
class RowsProvider final : public io::IContentProvider {
public:
    io::RequestId Request(const ContentRef& ref, io::CompletionCallback cb) override {
        io::RequestResult r;
        r.ok = true;
        r.actualExt = ".slk";
        const std::string body = Body(ref.IsFileId() ? std::string{} : Lower(ref.path));
        r.data.assign(reinterpret_cast<const whiteout::u8*>(body.data()),
                      reinterpret_cast<const whiteout::u8*>(body.data() + body.size()));
        cb(std::move(r));
        return 1;
    }
    void Wait(io::RequestId) override {}
    void Cancel(io::RequestId) override {}
    void Pump() override {}
    void SetArtTier(Wc3ArtTier) override {}
    Wc3ArtTier ArtTier() const override {
        return Wc3ArtTier::Classic;
    }

private:
    static std::string Body(const std::string& path) {
        if (path == "splats\\spawndata.slk")
            return Table({"Name", "Model"},
                         {{"INIT", "INIT"},
                          {"UEGG", "Objects\\Spawnmodels\\Undead\\CryptFiendEggsack\\CryptFiendEggsack.mdl"},
                          {"HBDH", "_"}});
        if (path == "splats\\splatdata.slk")
            return Table({"Name", "comment", "Dir", "file"},
                         {{"INIT", "INIT", "ReplaceableTextures\\Splats", "Splat01Mature"},
                          {"HBL0", "HumanBloodLarge0", "ReplaceableTextures\\Splats", "Splat01Mature"},
                          {"FSL0", "FooprintSkeletonRight", "ReplaceableTextures\\Splats", "Footprints"}});
        if (path == "splats\\ubersplatdata.slk")
            return Table({"Name", "comment", "Dir", "file"},
                         {{"USC0", "Consecration0", "ReplaceableTextures\\Splats", "ConsecrationRuneCircle"}});
        if (path == "ui\\soundinfo\\animsounds.slk")
            return Table({"SoundName", "AnimationEventCode", "FileNames"},
                         {{"Heal", "AHEA", "Abilities/Heal1.flac,Abilities/Heal2.flac"},
                          {"Unkeyed", "_", "None.flac"}});
        if (path == "ui\\soundinfo\\cinematicsounds.slk")
            return Table({"SoundName", "AnimationEventCode", "FileNames"},
                         {{"CineArthasArrives", "ARAR", "Sound/Cinematics/ArthasArrives.ogg"}});
        return "ID;PWXL;N;E\nE\n";
    }
};

} // namespace

TEST_CASE("event-data tables are cached per render mode") {
    ModeProvider cp;

    // ---- SD, first visit: everything is read. ----
    cp.SetHdMode(false);
    io::LoadEventDataFiles(&cp, /*force=*/false);
    const std::size_t firstPass = cp.reads;
    REQUIRE(firstPass > 0);
    REQUIRE(io::IsSplCachePopulated());
    REQUIRE(io::FindSpn("footprint") != nullptr);
    CHECK(io::FindSpn("footprint")->modelPath == "Units\\Sd\\Foo.mdx");
    CHECK(io::FindSpl("blood")->file == "ReplaceableTextures\\Splats\\BloodSd.blp");
    CHECK(io::FindUbr("scorch")->file == "ReplaceableTextures\\Splats\\ScorchSd.blp");
    // The rows a host lists follow the same tables, and say when they moved.
    REQUIRE(io::ListEventRows(io::EventTable::Spawn).size() == 1);
    CHECK(io::ListEventRows(io::EventTable::Spawn)[0].asset == "Units\\Sd\\Foo.mdx");
    const whiteout::u64 revision = io::EventDataRevision();

    // ---- SD again: the load is a no-op, as it always was. ----
    io::LoadEventDataFiles(&cp, /*force=*/false);
    CHECK(cp.reads == firstPass);
    CHECK(io::EventDataRevision() == revision);

    // ---- HD, first visit: its own tables, parsed from scratch. ----
    cp.SetHdMode(true);
    io::LoadEventDataFiles(&cp, /*force=*/false);
    CHECK(cp.reads == firstPass * 2);
    REQUIRE(io::FindSpn("footprint") != nullptr);
    CHECK(io::FindSpn("footprint")->modelPath == "Units\\Hd\\Foo.mdx");
    CHECK(io::FindSpl("blood")->file == "ReplaceableTextures\\Splats\\BloodHd.blp");
    CHECK(io::EventDataRevision() != revision);
    CHECK(io::ListEventRows(io::EventTable::Spawn)[0].asset == "Units\\Hd\\Foo.mdx");

    // ---- Back to SD: this is the fix. Nothing is re-read, and the rows are
    //      the ones SD parsed the first time, not HD's. ----
    const std::size_t beforeFlipBack = cp.reads;
    cp.SetHdMode(false);
    io::LoadEventDataFiles(&cp, /*force=*/false);
    CHECK(cp.reads == beforeFlipBack);
    CHECK(io::FindSpn("footprint")->modelPath == "Units\\Sd\\Foo.mdx");
    CHECK(io::FindSpl("blood")->file == "ReplaceableTextures\\Splats\\BloodSd.blp");

    // ---- A force re-parse applies to the mode being served and no other. ----
    io::LoadEventDataFiles(&cp, /*force=*/true);
    CHECK(cp.reads == beforeFlipBack + firstPass);
    cp.SetHdMode(true);
    io::LoadEventDataFiles(&cp, /*force=*/false);
    CHECK(cp.reads == beforeFlipBack + firstPass); // HD's tables still stand
    CHECK(io::FindSpn("footprint")->modelPath == "Units\\Hd\\Foo.mdx");

    // ---- The rows a host lists for picking, off tables shaped as 3.0's are:
    //      in the table's order and spelling, each with the table's own name
    //      for it, and without the row that only types the columns. ----
    RowsProvider rows;
    io::LoadEventDataFiles(&rows, /*force=*/true);

    const std::vector<io::EventRow> splats = io::ListEventRows(io::EventTable::Splat);
    REQUIRE(splats.size() == 2);
    CHECK(splats[0].code == "HBL0");
    CHECK(splats[0].label == "HumanBloodLarge0");
    CHECK(splats[0].asset == "ReplaceableTextures\\Splats\\Splat01Mature.blp");
    CHECK_FALSE(splats[0].footprint);
    // The table's own spelling of it, and a footprint all the same.
    CHECK(splats[1].label == "FooprintSkeletonRight");
    CHECK(splats[1].footprint);

    const std::vector<io::EventRow> spawns = io::ListEventRows(io::EventTable::Spawn);
    REQUIRE(spawns.size() == 2);
    CHECK(spawns[0].code == "UEGG");
    CHECK(spawns[0].label == "CryptFiendEggsack");
    CHECK(spawns[0].asset == "Objects\\Spawnmodels\\Undead\\CryptFiendEggsack\\CryptFiendEggsack.mdx");
    // A row the table gives no model is listed, with none.
    CHECK(spawns[1].code == "HBDH");
    CHECK(spawns[1].asset.empty());

    REQUIRE(io::ListEventRows(io::EventTable::UberSplat).size() == 1);
    CHECK(io::ListEventRows(io::EventTable::UberSplat)[0].label == "Consecration0");

    // A sound is an event by its code, whichever table holds it: the animation
    // sounds, and the cinematic ones Warcraft III 3.0 added.
    const std::vector<io::EventRow> sounds = io::ListEventRows(io::EventTable::Sound);
    REQUIRE(sounds.size() == 2);
    CHECK(sounds[0].code == "AHEA");
    CHECK(sounds[0].label == "Heal");
    CHECK(sounds[0].asset == "Abilities/Heal1.flac");
    CHECK(sounds[1].code == "ARAR");
    CHECK(io::FindSnd("ARAR") != nullptr);
}
