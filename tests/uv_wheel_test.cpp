// R4 -- the UV wheel's rings (EDIT_MODE_UV_REDESIGN.md §14.8): one ring per kind
// of selection, a verb at one direction in every ring it is in, a command the
// selection refuses dim with its sentence, the centre repeating the last one.

#include "edit/uv_wheel_commands.h"
#include "edit/viewport_profile.h"

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;

namespace {

using C = edit::UvWheelCommand;
using K = edit::UvRingKind;

const edit::UvWheelItem* Find(const edit::UvWheelRing& ring, C command) {
    for (const edit::UvWheelItem& item : ring.items)
        if (item.id != 0 && edit::UvWheelCommandOf(item.id) == command)
            return &item;
    return nullptr;
}

edit::UvWheelRing RingOf(K kind) {
    edit::UvWheelState state;
    state.kind = kind;
    return edit::BuildUvRing(state);
}

/// A sector's key: its command, or the ring it opens, so both can be compared.
i32 KeyOf(const edit::UvWheelItem& item) {
    if (item.opens != edit::UvSubmenu::None)
        return 1000 + static_cast<i32>(item.opens);
    return item.id != 0 ? static_cast<i32>(edit::UvWheelCommandOf(item.id)) : -1;
}

} // namespace

TEST_CASE("uv wheel: six directions shared by every ring", "[edit][uv][wheel]") {
    for (const K kind : {K::Nothing, K::Vertices, K::Edges, K::Faces}) {
        INFO("kind " << static_cast<int>(kind));
        const edit::UvWheelRing ring = RingOf(kind);
        REQUIRE(ring.sectors == 8);
        CHECK(edit::UvWheelCommandOf(ring.items[0].id) == C::Unwrap);       // N
        CHECK(ring.items[4].opens == edit::UvSubmenu::Level);               // S
        CHECK(edit::UvWheelCommandOf(ring.items[5].id) == C::Pack);         // SW
        CHECK(ring.items[6].opens == edit::UvSubmenu::Select);              // W
        CHECK(ring.items[7].opens == edit::UvSubmenu::View);                // NW
    }
}

TEST_CASE("uv wheel: a verb never moves between rings", "[edit][uv][wheel]") {
    // Every sector verb, wherever it appears, is at the same direction.
    std::map<i32, i32> directionOf;
    for (const K kind : {K::Nothing, K::Vertices, K::Edges, K::Faces}) {
        const edit::UvWheelRing ring = RingOf(kind);
        for (i32 d = 0; d < ring.sectors; ++d) {
            const i32 key = KeyOf(ring.items[static_cast<usize>(d)]);
            if (key < 0)
                continue;
            INFO("kind " << static_cast<int>(kind) << " direction " << d << " key " << key);
            const auto [it, fresh] = directionOf.emplace(key, d);
            CHECK(it->second == d);
        }
    }
    // Mark seam at NE with edges and faces; the vertex ring leaves NE empty.
    CHECK(edit::UvWheelCommandOf(RingOf(K::Edges).items[1].id) == C::Cut);
    CHECK(edit::UvWheelCommandOf(RingOf(K::Faces).items[1].id) == C::Cut);
    CHECK(RingOf(K::Vertices).items[1].id == 0);
    CHECK_FALSE(RingOf(K::Vertices).items[1].enabled);
    CHECK(RingOf(K::Nothing).items[1].opens == edit::UvSubmenu::QuickUnwrap);
}

TEST_CASE("uv wheel: each ring's own directions", "[edit][uv][wheel]") {
    const edit::UvWheelRing edges = RingOf(K::Edges);
    CHECK(edit::UvWheelCommandOf(edges.items[2].id) == C::ClearSeam);
    CHECK(edit::UvWheelCommandOf(edges.items[3].id) == C::PathToHere);
    const edit::UvWheelRing faces = RingOf(K::Faces);
    CHECK(faces.items[2].opens == edit::UvSubmenu::Project);
    CHECK(edit::UvWheelCommandOf(faces.items[3].id) == C::Relax);
    const edit::UvWheelRing vertices = RingOf(K::Vertices);
    CHECK(edit::UvWheelCommandOf(vertices.items[2].id) == C::Pin);
    CHECK(edit::UvWheelCommandOf(vertices.items[3].id) == C::Relax);
    const edit::UvWheelRing nothing = RingOf(K::Nothing);
    CHECK(nothing.items[2].opens == edit::UvSubmenu::Problems);
    CHECK(nothing.items[3].opens == edit::UvSubmenu::AutoSeams);
    // The list: Loop and Ring stay the Select ring's edge rows.
    edit::UvWheelState state;
    state.kind = K::Faces;
    CHECK(Find(edit::BuildUvSubmenu(edit::UvSubmenu::Select, state), C::Loop) == nullptr);
    state.kind = K::Edges;
    CHECK(Find(edit::BuildUvSubmenu(edit::UvSubmenu::Select, state), C::Loop) != nullptr);
}

TEST_CASE("uv wheel: a refused sector is dim with its sentence", "[edit][uv][wheel]") {
    // Path to here with no edge under the pointer.
    edit::UvWheelState state;
    state.kind = K::Edges;
    const edit::UvWheelRing edges = edit::BuildUvRing(state);
    const edit::UvWheelItem* path = Find(edges, C::PathToHere);
    REQUIRE(path != nullptr);
    CHECK_FALSE(path->enabled);
    CHECK(path->note == "uv.wheel.path.no_edge");
    state.edgeAtPointer = true;
    CHECK(Find(edit::BuildUvRing(state), C::PathToHere)->enabled);

    // Unwrap with nothing selected and nothing pending.
    state = {};
    state.pending = false;
    const edit::UvWheelRing nothing = edit::BuildUvRing(state);
    const edit::UvWheelItem& unwrap = nothing.items[0];
    CHECK_FALSE(unwrap.enabled);
    CHECK(unwrap.note == "uv.wheel.unwrap.nothing");
    // With nothing selected Pack still runs over everything.
    CHECK(Find(nothing, C::Pack)->enabled);

    // Charts by shape without xatlas is dim with its own sentence.
    state.shapeCharts = false;
    const edit::UvWheelRing seams = edit::BuildUvSubmenu(edit::UvSubmenu::AutoSeams, state);
    const edit::UvWheelItem* shape = Find(seams, C::SeamsFromShape);
    REQUIRE(shape != nullptr);
    CHECK_FALSE(shape->enabled);
    CHECK(shape->note == "edit.uv.seams.from_shape.unavailable");
}

TEST_CASE("uv wheel: the centre repeats, dim without a selection", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.kind = K::Nothing;
    const edit::UvWheelItem refused = edit::UvWheelCentre(state, "Relax again", true);
    CHECK(refused.label == "Relax again");
    CHECK_FALSE(refused.enabled);
    CHECK(refused.note == "edit.uv.refused.empty_selection");
    CHECK(edit::UvWheelCentre(state, "Pack again", false).enabled);
    state.kind = K::Faces;
    CHECK(edit::UvWheelCentre(state, "Relax again", true).enabled);

    CHECK(edit::UvWheelRepeatable(C::Relax));
    CHECK_FALSE(edit::UvWheelRepeatable(C::Mirror));
    CHECK_FALSE(edit::UvWheelRepeatable(C::SetActive));
    CHECK_FALSE(edit::UvWheelRepeatable(C::Grow));
}

TEST_CASE("uv wheel: the Problems ring keeps a sector per row", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.problems[0] = 3; // overlapping
    state.problems[4] = 1; // no map
    const edit::UvWheelRing ring = edit::BuildUvSubmenu(edit::UvSubmenu::Problems, state);
    REQUIRE(ring.sectors == static_cast<i32>(edit::kUvCheckRows));
    for (u32 row = 0; row < edit::kUvCheckRows; ++row) {
        INFO("row " << row);
        const edit::UvWheelItem& item = ring.items[row];
        if (state.problems[row] == 0) {
            CHECK(item.id == 0);
            CHECK_FALSE(item.enabled);
        } else {
            CHECK(edit::UvWheelCommandOf(item.id) == C::SelectProblem);
            CHECK(edit::UvWheelArgOf(item.id) == row);
        }
    }
    CHECK(ring.items[0].label == "uv.check.overlapping  3");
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
    CHECK(Find(sets, C::DeleteSet) != nullptr);
    CHECK(Find(sets, C::Occlusion) != nullptr);
}

TEST_CASE("uv wheel: Project puts the last shape at N", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    state.kind = K::Faces;
    state.lastProject = edit::kProjectView;
    const edit::UvWheelRing ring = edit::BuildUvSubmenu(edit::UvSubmenu::Project, state);
    REQUIRE(ring.sectors == 5);
    CHECK(edit::UvWheelArgOf(ring.items[0].id) == edit::kProjectView);
}

TEST_CASE("uv wheel: the Level ring ends with Mesh, the one checked while it is on", "[edit][uv][wheel]") {
    edit::UvWheelState state;
    const auto checked = [&] {
        std::vector<i32> out;
        const edit::UvWheelRing ring = edit::BuildUvSubmenu(edit::UvSubmenu::Level, state);
        for (i32 i = 0; i < ring.sectors; ++i)
            if (ring.items[i].check == tools::WheelCheck::On)
                out.push_back(i);
        return out;
    };
    const edit::UvWheelRing ring = edit::BuildUvSubmenu(edit::UvSubmenu::Level, state);
    REQUIRE(ring.sectors == 6);
    // Auto at N and the four levels where they were.
    CHECK(edit::UvWheelCommandOf(ring.items[0].id) == C::SetAuto);
    CHECK(edit::UvWheelCommandOf(ring.items[3].id) == C::SetLevel);
    CHECK(edit::UvWheelCommandOf(ring.items[5].id) == C::SetMesh);
    CHECK(checked() == std::vector<i32>{0});
    state.meshLevel = true;
    CHECK(checked() == std::vector<i32>{5});
    state.autoLevel = false;
    CHECK(checked() == std::vector<i32>{5});
    state.meshLevel = false;
    CHECK(checked() == std::vector<i32>{3}); // the Face level
}

TEST_CASE("uv wheel: it holds every row the viewport bar lists for it", "[edit][uv][wheel][viewport]") {
    edit::UvWheelState state;
    const edit::UvWheelRing view = edit::BuildUvSubmenu(edit::UvSubmenu::View, state);
    for (const edit::ViewRow row : edit::RowsOf(Workspace::Uv)) {
        if (!edit::InfoOf(row).wheel)
            continue;
        INFO(edit::InfoOf(row).key);
        switch (row) {
        case edit::ViewRow::UvChecker:
            CHECK(Find(view, C::Checker) != nullptr);
            break;
        case edit::ViewRow::Stretch:
            CHECK(Find(view, C::Stretch) != nullptr);
            break;
        default:
            FAIL("no command on the UV wheel for this row");
        }
    }
}
