// U8 -- the UV wheel's rings (EDIT_MODE_UV_DESIGN.md §10.5; EDIT_MODE_UV_PLAN.md
// §13.5): one ring per level, eight sectors whose four fixed directions never
// move, the list under them, a command the selection refuses dim with its
// sentence, and one the level lacks absent.

#include "edit/uv_wheel_commands.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

using C = edit::UvWheelCommand;

const edit::UvWheelItem* Find(const edit::UvWheelRing& ring, C command) {
    for (const edit::UvWheelItem& item : ring.items)
        if (item.id != 0 && edit::UvWheelCommandOf(item.id) == command)
            return &item;
    return nullptr;
}

bool InSectors(const edit::UvWheelRing& ring, C command) {
    for (i32 i = 0; i < ring.sectors; ++i)
        if (ring.items[static_cast<usize>(i)].id != 0 && edit::UvWheelCommandOf(ring.items[static_cast<usize>(i)].id) == command)
            return true;
    return false;
}

} // namespace

TEST_CASE("uv wheel: one ring per level, the directions fixed", "[edit][uv][wheel]") {
    for (const edit::UvLevel level :
         {edit::UvLevel::Vertex, edit::UvLevel::Edge, edit::UvLevel::Face, edit::UvLevel::Island}) {
        edit::UvWheelState state;
        state.level = level;
        state.selection = true;
        const edit::UvWheelRing ring = edit::BuildUvRing(state);
        INFO("level " << static_cast<int>(level));
        REQUIRE(ring.sectors == 8);
        // N Unwrap, SE Pin, SW Pack, and S, W, NW open Level, Select, View.
        CHECK(edit::UvWheelCommandOf(ring.items[0].id) == C::Unwrap);
        CHECK(edit::UvWheelCommandOf(ring.items[3].id) == C::Pin);
        CHECK(ring.items[4].opens == edit::UvSubmenu::Level);
        CHECK(edit::UvWheelCommandOf(ring.items[5].id) == C::Pack);
        CHECK(ring.items[6].opens == edit::UvSubmenu::Select);
        CHECK(ring.items[7].opens == edit::UvSubmenu::View);
        // The list under the ring is never empty: Free, Seams, Unpin all, Sets.
        CHECK(ring.items.size() > 8u);
        CHECK(Find(ring, C::FreeLock) != nullptr);
        CHECK(Find(ring, C::UnpinAll) != nullptr);
    }
}

TEST_CASE("uv wheel: a command the level lacks is absent", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.selection = true;
    state.level = edit::UvLevel::Vertex;
    const edit::UvWheelRing vertex = edit::BuildUvRing(state);
    // No edges to cut at the Vertex level: Relax and Rotate take NE and E.
    CHECK(Find(vertex, C::Cut) == nullptr);
    CHECK(Find(vertex, C::Sew) == nullptr);
    CHECK(InSectors(vertex, C::Relax));
    CHECK(Find(vertex, C::Straighten) == nullptr);
    CHECK(Find(vertex, C::Rectangle) == nullptr);

    state.level = edit::UvLevel::Edge;
    const edit::UvWheelRing edge = edit::BuildUvRing(state);
    CHECK(InSectors(edge, C::Cut));
    CHECK(InSectors(edge, C::Sew));
    CHECK(Find(edge, C::Straighten) != nullptr);
    CHECK(Find(edge, C::Stack) == nullptr);

    state.level = edit::UvLevel::Island;
    const edit::UvWheelRing island = edit::BuildUvRing(state);
    CHECK(Find(island, C::Rectangle) != nullptr);
    CHECK(Find(island, C::Stack) != nullptr);
    CHECK(Find(island, C::MatchDensity) != nullptr);
    CHECK(Find(island, C::Straighten) == nullptr);

    // Loop and Ring are the Edge level's alone.
    state.level = edit::UvLevel::Face;
    CHECK(Find(edit::BuildUvSubmenu(edit::UvSubmenu::Select, state), C::Loop) == nullptr);
    state.level = edit::UvLevel::Edge;
    CHECK(Find(edit::BuildUvSubmenu(edit::UvSubmenu::Select, state), C::Loop) != nullptr);
}

TEST_CASE("uv wheel: a command the selection refuses is dim with its sentence", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.level = edit::UvLevel::Edge;
    state.selection = false;
    const edit::UvWheelRing ring = edit::BuildUvRing(state);
    const edit::UvWheelItem* cut = Find(ring, C::Cut);
    REQUIRE(cut != nullptr);
    CHECK_FALSE(cut->enabled);
    CHECK(cut->note == "edit.uv.refused.empty_selection");
    // Unwrap and Pack run with nothing selected: every pending island, every
    // free one.
    CHECK(Find(ring, C::Unwrap)->enabled);
    CHECK(Find(ring, C::Pack)->enabled);

    // Charts by shape without xatlas is dim with its own sentence.
    state.shapeCharts = false;
    const edit::UvWheelRing seams = edit::BuildUvSubmenu(edit::UvSubmenu::Seams, state);
    const edit::UvWheelItem* shape = Find(seams, C::SeamsFromShape);
    REQUIRE(shape != nullptr);
    CHECK_FALSE(shape->enabled);
    CHECK(shape->note == "edit.uv.seams.from_shape.unavailable");
}

TEST_CASE("uv wheel: the sets, the active lit, authoring ones noted", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.sets = 3;
    state.activeSet = 1;
    state.exportedSets = 2;
    const edit::UvWheelRing sets = edit::BuildUvSubmenu(edit::UvSubmenu::Sets, state);
    u32 rows = 0;
    for (const edit::UvWheelItem& item : sets.items) {
        if (edit::UvWheelCommandOf(item.id) != C::SetActive)
            continue;
        const u32 set = edit::UvWheelArgOf(item.id);
        CHECK((item.check == tools::WheelCheck::On) == (set == 1));
        CHECK(item.note.empty() == (set < 2));
        ++rows;
    }
    CHECK(rows == 3u);
    CHECK(Find(sets, C::AddSet) != nullptr);
    CHECK(Find(sets, C::Transfer) != nullptr);
    CHECK(Find(sets, C::Occlusion) != nullptr);
}
