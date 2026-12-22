// The Mesh wheel's rings, device-free (EDIT_MODE_MODELLING_DESIGN.md §5.7).
//
// The ring each level opens, in the design's order; the directions every ring
// shares, so a hand that learnt one ring has learnt them all; what refuses with
// nothing selected and what does not; that Make Planar's plane and Symmetrize's
// axis -- which no other control in the viewer reaches -- come back as the
// arguments their commands take; and that every command the enum names is
// offered somewhere, so none is unreachable.

#include "edit/mesh_wheel_commands.h"
#include "edit/shape_tools.h"
#include "edit/tool_fields.h"
#include "edit/viewport_profile.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshLevel;
using edit::MeshSubmenu;
using edit::MeshWheelItem;
using edit::MeshWheelState;
using C = edit::MeshWheelCommand;

namespace {

/// What a sector does, for comparing a ring against the design's table: the
/// command it runs, or the ring it opens.
struct Does {
    C command = C::None;
    MeshSubmenu opens = MeshSubmenu::None;
    bool operator==(const Does&) const = default;
};

Does Fire(C command) {
    return {command, MeshSubmenu::None};
}
Does Open(MeshSubmenu submenu) {
    return {C::None, submenu};
}

std::vector<Does> SectorsOf(const edit::MeshWheelRing& ring) {
    std::vector<Does> out;
    for (i32 i = 0; i < ring.sectors; ++i) {
        const MeshWheelItem& item = ring.items[static_cast<usize>(i)];
        out.push_back(item.opens != MeshSubmenu::None ? Open(item.opens)
                                                     : Fire(edit::MeshWheelCommandOf(item.id)));
    }
    return out;
}

MeshWheelState At(MeshLevel level, bool selection = true) {
    MeshWheelState state;
    state.level = level;
    state.selection = selection;
    return state;
}

/// The item a ring offers for @p command, sector or row, or null.
const MeshWheelItem* Find(const edit::MeshWheelRing& ring, C command) {
    for (const MeshWheelItem& item : ring.items)
        if (item.opens == MeshSubmenu::None && edit::MeshWheelCommandOf(item.id) == command)
            return &item;
    return nullptr;
}

constexpr MeshLevel kElementLevels[] = {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border,
                                        MeshLevel::Polygon};
constexpr MeshLevel kAllLevels[] = {MeshLevel::Mesh, MeshLevel::Vertex, MeshLevel::Edge,
                                    MeshLevel::Border, MeshLevel::Polygon};

} // namespace

TEST_CASE("every level opens a ring of eight sectors") {
    for (const MeshLevel level : kAllLevels)
        CHECK(edit::BuildMeshRing(At(level)).sectors == 8);
}

TEST_CASE("the shared directions mean the same in every ring") {
    // S is Level, NW is View, in all five; W is Select in the four element
    // rings. A hand that learnt one ring has learnt those.
    for (const MeshLevel level : kAllLevels) {
        const std::vector<Does> sectors = SectorsOf(edit::BuildMeshRing(At(level)));
        CHECK(sectors[4] == Open(MeshSubmenu::Level));
        CHECK(sectors[7] == Open(MeshSubmenu::View));
    }
    for (const MeshLevel level : kElementLevels) {
        const std::vector<Does> sectors = SectorsOf(edit::BuildMeshRing(At(level)));
        CHECK(sectors[6] == Open(MeshSubmenu::Select));
    }
}

TEST_CASE("each level's ring is the design's table") {
    CHECK(SectorsOf(edit::BuildMeshRing(At(MeshLevel::Mesh))) ==
          std::vector<Does>{Fire(C::ToQuads), Fire(C::ToPolygons), Fire(C::Retriangulate),
                            Open(MeshSubmenu::Create), Open(MeshSubmenu::Level),
                            Open(MeshSubmenu::Symmetry), Fire(C::Merge), Open(MeshSubmenu::View)});
    CHECK(SectorsOf(edit::BuildMeshRing(At(MeshLevel::Vertex))) ==
          std::vector<Does>{Fire(C::Weld), Fire(C::TargetWeld), Fire(C::Connect), Fire(C::Cut),
                            Open(MeshSubmenu::Level), Fire(C::Collapse), Open(MeshSubmenu::Select),
                            Open(MeshSubmenu::View)});
    // Extrude took the sixth sector from Collapse on 2026-09-24, when Extrude
    // came to the Edge level (MODELLING §3.8): it is a sector at the Border and
    // Polygon levels and it is the same verb here, so the list below -- where
    // Collapse now sits, as it does on the Polygon ring -- would have been the
    // one level whose wheel hid it.
    CHECK(SectorsOf(edit::BuildMeshRing(At(MeshLevel::Edge))) ==
          std::vector<Does>{Fire(C::Chamfer), Fire(C::Connect), Fire(C::LoopCut), Fire(C::Cut),
                            Open(MeshSubmenu::Level), Fire(C::Extrude), Open(MeshSubmenu::Select),
                            Open(MeshSubmenu::View)});
    CHECK(SectorsOf(edit::BuildMeshRing(At(MeshLevel::Border))) ==
          std::vector<Does>{Fire(C::Extrude), Fire(C::Cap), Fire(C::Bridge), Fire(C::CreatePolygon),
                            Open(MeshSubmenu::Level), Fire(C::Weld), Open(MeshSubmenu::Select),
                            Open(MeshSubmenu::View)});
    CHECK(SectorsOf(edit::BuildMeshRing(At(MeshLevel::Polygon))) ==
          std::vector<Does>{Fire(C::Extrude), Fire(C::Inset), Fire(C::Bridge), Fire(C::Cut),
                            Open(MeshSubmenu::Level), Fire(C::Delete), Open(MeshSubmenu::Select),
                            Open(MeshSubmenu::View)});
}

TEST_CASE("Inset is offered where it runs, and the Control Gizmo at every element level") {
    for (const MeshLevel level : kElementLevels) {
        const edit::MeshWheelRing ring = edit::BuildMeshRing(At(level));
        CHECK(Find(ring, C::ControlGizmo) != nullptr);
        CHECK((Find(ring, C::Inset) != nullptr) == (level != MeshLevel::Vertex));
    }
}

TEST_CASE("nothing selected refuses the tools that need one and says so") {
    const edit::MeshWheelRing ring = edit::BuildMeshRing(At(MeshLevel::Polygon, false));
    const MeshWheelItem* extrude = Find(ring, C::Extrude);
    REQUIRE(extrude != nullptr);
    CHECK_FALSE(extrude->enabled);
    CHECK_FALSE(extrude->note.empty());
    // A click mode takes its own picks, so it is not refused for want of one.
    const MeshWheelItem* cut = Find(ring, C::Cut);
    REQUIRE(cut != nullptr);
    CHECK(cut->enabled);
    CHECK(cut->note.empty());
    // And with a selection the tool is live and says nothing.
    const MeshWheelItem* withSome = Find(edit::BuildMeshRing(At(MeshLevel::Polygon)), C::Extrude);
    REQUIRE(withSome != nullptr);
    CHECK(withSome->enabled);
    CHECK(withSome->note.empty());
}

TEST_CASE("a refused sector keeps its direction") {
    // Dim, never absent: the ring with nothing selected has the same eight
    // sectors in the same order as the ring with a selection.
    for (const MeshLevel level : kAllLevels)
        CHECK(SectorsOf(edit::BuildMeshRing(At(level, false))) ==
              SectorsOf(edit::BuildMeshRing(At(level, true))));
}

TEST_CASE("Level offers every level and checks the one it is on") {
    for (const MeshLevel level : kAllLevels) {
        const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Level, At(level));
        REQUIRE(ring.sectors == 5);
        i32 on = 0;
        for (i32 i = 0; i < ring.sectors; ++i) {
            const MeshWheelItem& item = ring.items[static_cast<usize>(i)];
            CHECK(edit::MeshWheelCommandOf(item.id) == C::SetLevel);
            CHECK(edit::MeshWheelArgOf(item.id) == static_cast<u32>(i));
            if (item.check == tools::WheelCheck::On)
                ++on;
        }
        CHECK(on == 1);
        CHECK(ring.items[static_cast<usize>(level)].check == tools::WheelCheck::On);
    }
}

TEST_CASE("Make Planar hands back the six ways its plane can face") {
    const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Planar, At(MeshLevel::Polygon));
    REQUIRE(ring.sectors == 6);
    for (i32 i = 0; i < 6; ++i) {
        const MeshWheelItem& item = ring.items[static_cast<usize>(i)];
        CHECK(edit::MeshWheelCommandOf(item.id) == C::MakePlanar);
        // 0-2 the axes, 3 the fit, 4 the faces' normal, 5 the view.
        CHECK(edit::MeshWheelArgOf(item.id) == static_cast<u32>(i));
    }
    // And it is offered wherever the tool runs.
    for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Polygon}) {
        const edit::MeshWheelRing levelRing = edit::BuildMeshRing(At(level));
        bool found = false;
        for (const MeshWheelItem& item : levelRing.items)
            found = found || item.opens == MeshSubmenu::Planar;
        CHECK(found);
    }
}

TEST_CASE("Symmetry hands back an axis and a side that stays up") {
    const MeshWheelState state = At(MeshLevel::Polygon);
    const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Symmetry, state);
    REQUIRE(ring.sectors == 4); // the axes, and round a line
    for (i32 i = 0; i < 4; ++i) {
        const MeshWheelItem& item = ring.items[static_cast<usize>(i)];
        CHECK(edit::MeshWheelCommandOf(item.id) == C::Symmetrize);
        CHECK(edit::MeshWheelArgOf(item.id) == static_cast<u32>(i));
    }
    // The side is a toggle, and it fires without closing the ring so an axis
    // can follow it.
    const MeshWheelItem* side = Find(ring, C::MirrorFlip);
    REQUIRE(side != nullptr);
    CHECK(side->sticky);
    CHECK(side->check == tools::WheelCheck::On);
    MeshWheelState other = state;
    other.mirrorFromPositive = false;
    CHECK(Find(edit::BuildMeshSubmenu(MeshSubmenu::Symmetry, other), C::MirrorFlip)->check ==
          tools::WheelCheck::Off);
}

TEST_CASE("Create offers the five primitives in PrimitiveKind order") {
    const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Create, At(MeshLevel::Mesh));
    REQUIRE(ring.sectors == 5);
    for (i32 i = 0; i < 5; ++i) {
        CHECK(edit::MeshWheelCommandOf(ring.items[static_cast<usize>(i)].id) == C::Primitive);
        CHECK(edit::MeshWheelArgOf(ring.items[static_cast<usize>(i)].id) == static_cast<u32>(i));
    }
}

TEST_CASE("Detach offers its three ways in DetachTo order") {
    const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Detach, At(MeshLevel::Polygon));
    REQUIRE(ring.sectors == 3);
    for (i32 i = 0; i < 3; ++i) {
        CHECK(edit::MeshWheelCommandOf(ring.items[static_cast<usize>(i)].id) == C::Detach);
        CHECK(edit::MeshWheelArgOf(ring.items[static_cast<usize>(i)].id) == static_cast<u32>(i));
    }
}

TEST_CASE("Show All is refused while nothing is hidden") {
    MeshWheelState state = At(MeshLevel::Polygon);
    CHECK_FALSE(Find(edit::BuildMeshSubmenu(MeshSubmenu::View, state), C::ShowAll)->enabled);
    state.anyHidden = true;
    CHECK(Find(edit::BuildMeshSubmenu(MeshSubmenu::View, state), C::ShowAll)->enabled);
}

TEST_CASE("View puts each display verb across the ring from its undoing") {
    // Hide and Unhide All, Freeze and Unfreeze All, See-Through and Clear,
    // Isolate and Frame: four apart, so the way back is the opposite throw.
    MeshWheelState state = At(MeshLevel::Mesh);
    const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::View, state);
    CHECK(SectorsOf(ring) == std::vector<Does>{Fire(C::Hide), Fire(C::Freeze), Fire(C::SeeThrough),
                                               Fire(C::Isolate), Fire(C::ShowAll), Fire(C::UnfreezeAll),
                                               Fire(C::ClearSeeThrough), Fire(C::Frame)});
    // An undoing waits for something to undo; See-Through says which way it
    // is thrown for the selection.
    CHECK_FALSE(Find(ring, C::UnfreezeAll)->enabled);
    CHECK_FALSE(Find(ring, C::ClearSeeThrough)->enabled);
    CHECK(Find(ring, C::SeeThrough)->check == tools::WheelCheck::Off);
    state.anyFrozen = true;
    state.anySeeThrough = true;
    state.selectionSeeThrough = true;
    const edit::MeshWheelRing lit = edit::BuildMeshSubmenu(MeshSubmenu::View, state);
    CHECK(Find(lit, C::UnfreezeAll)->enabled);
    CHECK(Find(lit, C::ClearSeeThrough)->enabled);
    CHECK(Find(lit, C::SeeThrough)->check == tools::WheelCheck::On);
    // Freeze and See-Through act on the selection, and say so without one.
    const edit::MeshWheelRing bare = edit::BuildMeshSubmenu(MeshSubmenu::View, At(MeshLevel::Mesh, false));
    CHECK_FALSE(Find(bare, C::Freeze)->enabled);
    CHECK_FALSE(Find(bare, C::SeeThrough)->enabled);
}

TEST_CASE("Merge is refused when the panel's own check refuses it") {
    MeshWheelState state = At(MeshLevel::Mesh);
    CHECK_FALSE(Find(edit::BuildMeshRing(state), C::Merge)->enabled);
    state.canMerge = true;
    CHECK(Find(edit::BuildMeshRing(state), C::Merge)->enabled);
}

TEST_CASE("Select offers Loop, Ring and Sharp only where the level has them") {
    const auto has = [](MeshLevel level, C command) {
        return Find(edit::BuildMeshSubmenu(MeshSubmenu::Select, At(level)), command) != nullptr;
    };
    CHECK(has(MeshLevel::Edge, C::Loop));
    CHECK(has(MeshLevel::Edge, C::Ring));
    CHECK(has(MeshLevel::Edge, C::Sharp));
    CHECK(has(MeshLevel::Polygon, C::Loop));
    CHECK_FALSE(has(MeshLevel::Polygon, C::Ring));
    CHECK_FALSE(has(MeshLevel::Vertex, C::Loop));
    CHECK_FALSE(has(MeshLevel::Border, C::Loop));
    // The six that every level has keep their directions whatever the level.
    for (const MeshLevel level : kElementLevels)
        CHECK(SectorsOf(edit::BuildMeshSubmenu(MeshSubmenu::Select, At(level))) ==
              std::vector<Does>{Fire(C::SelectAll), Fire(C::SelectNone), Fire(C::SelectInvert),
                                Fire(C::Grow), Fire(C::Shrink), Fire(C::Linked)});
}

TEST_CASE("the shaping ring is the panel's section, Make Planar beside it") {
    const auto tools = [](MeshLevel level) {
        std::set<edit::ToolId> out;
        const edit::MeshWheelRing ring = edit::BuildMeshSubmenu(MeshSubmenu::Align, At(level));
        for (const MeshWheelItem& item : ring.items)
            out.insert(static_cast<edit::ToolId>(edit::MeshWheelArgOf(item.id)));
        CHECK(static_cast<usize>(ring.sectors) == out.size());
        return out;
    };
    using T = edit::ToolId;
    CHECK(tools(MeshLevel::Edge) ==
          std::set{T::Relax, T::SetFlow, T::Conform, T::Straighten, T::SpaceEvenly, T::Circularize});
    CHECK(tools(MeshLevel::Vertex) == tools(MeshLevel::Edge));
    CHECK(tools(MeshLevel::Border) == std::set{T::Relax, T::Conform, T::SpaceEvenly, T::Circularize});
    CHECK(tools(MeshLevel::Polygon) == tools(MeshLevel::Border));
    CHECK(tools(MeshLevel::Mesh).empty());
    // Solidify builds, so the panel has it beside Extrude, and the ring in its list.
    CHECK(Find(edit::BuildMeshRing(At(MeshLevel::Polygon)), C::Shape)->id ==
          edit::PackMeshWheel(C::Shape, static_cast<u32>(T::Solidify)));
    for (const MeshLevel level : kElementLevels) {
        const edit::MeshWheelRing ring = edit::BuildMeshRing(At(level));
        CHECK(std::count_if(ring.items.begin(), ring.items.end(),
                            [](const MeshWheelItem& item) { return item.opens == MeshSubmenu::Align; }) == 1);
    }
}

TEST_CASE("every command the enum names is offered somewhere") {
    std::set<u8> offered;
    const auto sweep = [&offered](const edit::MeshWheelRing& ring) {
        for (const MeshWheelItem& item : ring.items)
            if (item.opens == MeshSubmenu::None)
                offered.insert(static_cast<u8>(edit::MeshWheelCommandOf(item.id)));
    };
    constexpr MeshSubmenu kSubmenus[] = {MeshSubmenu::Level,  MeshSubmenu::View,   MeshSubmenu::Select,
                                        MeshSubmenu::Create, MeshSubmenu::Detach, MeshSubmenu::Planar,
                                        MeshSubmenu::Symmetry, MeshSubmenu::Align};
    for (const MeshLevel level : kAllLevels) {
        sweep(edit::BuildMeshRing(At(level)));
        for (const MeshSubmenu submenu : kSubmenus)
            sweep(edit::BuildMeshSubmenu(submenu, At(level)));
    }
    for (u8 command = static_cast<u8>(C::None) + 1; command < static_cast<u8>(C::Count); ++command)
        CHECK(offered.count(command) == 1);
}

TEST_CASE("no ring hands back a command with an argument out of its range") {
    // A sector whose argument the dispatch would cast past the end of its enum.
    constexpr MeshSubmenu kSubmenus[] = {MeshSubmenu::Level,  MeshSubmenu::View,   MeshSubmenu::Select,
                                        MeshSubmenu::Create, MeshSubmenu::Detach, MeshSubmenu::Planar,
                                        MeshSubmenu::Symmetry, MeshSubmenu::Align};
    const auto check = [](const edit::MeshWheelRing& ring) {
        for (const MeshWheelItem& item : ring.items) {
            if (item.opens != MeshSubmenu::None)
                continue;
            const u32 arg = edit::MeshWheelArgOf(item.id);
            switch (edit::MeshWheelCommandOf(item.id)) {
            case C::SetLevel:
                CHECK(arg <= static_cast<u32>(MeshLevel::Polygon));
                break;
            case C::Primitive:
                CHECK(arg <= 4); // PrimitiveKind::Sphere
                break;
            case C::Detach:
                CHECK(arg <= 2); // DetachTo::Element
                break;
            case C::MakePlanar:
                CHECK(arg <= 5); // the view
                break;
            case C::Symmetrize:
                CHECK(arg <= 3); // round a line
                break;
            case C::Sharpen:
                CHECK(arg <= 1);
                break;
            case C::Shape:
                CHECK(edit::ShapeOf(static_cast<edit::ToolId>(arg)).has_value());
                break;
            default:
                CHECK(arg == 0);
                break;
            }
        }
    };
    for (const MeshLevel level : kAllLevels) {
        check(edit::BuildMeshRing(At(level)));
        for (const MeshSubmenu submenu : kSubmenus)
            check(edit::BuildMeshSubmenu(submenu, At(level)));
    }
}

TEST_CASE("the wheel holds every row the viewport bar lists for it", "[viewport][wheel]") {
    // VIEWPORT_MENU_REDESIGN.md §9.3: a display option is a row of the bar,
    // repeated at the pointer. A row the table gives this workspace's wheel
    // and no ring offers fails here, as does one with no command named below.
    MeshWheelState state = At(MeshLevel::Mesh);
    state.hiddenMeshes = false;
    const edit::MeshWheelRing view = edit::BuildMeshSubmenu(MeshSubmenu::View, state);
    for (const edit::ViewRow row : edit::RowsOf(Workspace::Mesh)) {
        if (!edit::InfoOf(row).wheel)
            continue;
        INFO(edit::InfoOf(row).key);
        switch (row) {
        case edit::ViewRow::HiddenMeshes: {
            const MeshWheelItem* item = Find(view, C::HiddenMeshes);
            REQUIRE(item != nullptr);
            // A toggle that says which way it is thrown and stays up.
            CHECK(item->check == tools::WheelCheck::Off);
            CHECK(item->sticky);
            CHECK(item->enabled);
            break;
        }
        default:
            FAIL("no command on the Mesh wheel for this row");
        }
    }
}
