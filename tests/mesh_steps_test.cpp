// What each mesh tool asks for, step by step (EDIT_MODE_MODELLING_UX_DESIGN.md
// §2, §6).
//
// The workspace's tools used to behave four different ways -- fire at once,
// open an amount, arm a click mode, arm a plane -- and three of them never said
// what to do next. This file is the one shape they all have now: a left click
// closes the step it is on, a right click takes it back, and a step the
// selection can answer is already closed when the tool opens.
//
// Device-free: no ImGui, no session, no document. It drives a whole tool's click
// order with nothing built around it, as node_create_test does for a node.

#include "edit/mesh_steps.h"
#include "icon.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <set>
#include <string_view>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::MeshBack;
using edit::MeshDraft;
using edit::MeshLevel;
using edit::MeshStep;
using edit::PickKind;
using edit::ToolId;

namespace {

constexpr MeshLevel kLevels[] = {MeshLevel::Mesh, MeshLevel::Vertex, MeshLevel::Edge,
                                 MeshLevel::Border, MeshLevel::Polygon};

/// Every tool @p level's panel offers, its sections run together.
std::vector<ToolId> ToolsOffered(MeshLevel level) {
    std::vector<ToolId> tools;
    for (const edit::ToolSection& section : edit::ToolSections(level))
        tools.insert(tools.end(), section.tools.begin(), section.tools.end());
    return tools;
}

std::vector<ToolId> EveryTool() {
    std::vector<ToolId> tools;
    for (u8 i = static_cast<u8>(ToolId::None) + 1; i < static_cast<u8>(ToolId::Count); ++i)
        tools.push_back(static_cast<ToolId>(i));
    return tools;
}

std::vector<MeshStep> Shape(ToolId tool, MeshLevel level) {
    const std::span<const MeshStep> steps = edit::StepsOf(tool, level);
    return std::vector<MeshStep>(steps.begin(), steps.end());
}

/// Create's steps for one shape, which are not the same for all five.
std::vector<MeshStep> Shape(edit::PrimitiveKind kind, MeshLevel level = MeshLevel::Polygon) {
    const std::span<const MeshStep> steps = edit::StepsOf(ToolId::Primitive, level, kind);
    return std::vector<MeshStep>(steps.begin(), steps.end());
}

/// A tool in hand at @p level, with nothing selected.
MeshDraft Armed(ToolId tool, MeshLevel level) {
    return edit::BeginDraft(tool, level, false);
}

} // namespace

TEST_CASE("Every tool runs somewhere, and has steps exactly where it runs") {
    for (const ToolId tool : EveryTool()) {
        CAPTURE(static_cast<u32>(tool));
        CHECK(edit::LevelsOf(tool) != 0);
        for (const MeshLevel level : kLevels) {
            CAPTURE(static_cast<u32>(level));
            // Not offered here means no steps here. The reverse does not hold:
            // a whole-mesh press runs with nothing to ask.
            if (!edit::RunsAt(tool, level))
                CHECK(edit::StepsOf(tool, level).empty());
        }
    }
}

TEST_CASE("A tool with nothing to ask is finished the moment it is started") {
    // Retriangulate over every offered mesh: a press, and it stays one.
    REQUIRE(edit::RunsAt(ToolId::Retriangulate, MeshLevel::Mesh));
    CHECK(Shape(ToolId::Retriangulate, MeshLevel::Mesh).empty());
    CHECK(edit::Done(Armed(ToolId::Retriangulate, MeshLevel::Mesh)));
    // At the Polygon level the same tool works on faces, so it has one step --
    // and with nothing selected it asks for them.
    CHECK(Shape(ToolId::Retriangulate, MeshLevel::Polygon) == std::vector{MeshStep::Target});
    CHECK_FALSE(edit::Done(Armed(ToolId::Retriangulate, MeshLevel::Polygon)));
}

TEST_CASE("An empty draft is not a finished one") {
    // `Done` drives the commit, so `ToolId::None` must never read as ready.
    CHECK_FALSE(edit::Done(MeshDraft{}));
}

TEST_CASE("Extrude: the selection closes the first step, the shape follows the height") {
    CHECK(Shape(ToolId::Extrude, MeshLevel::Polygon) ==
          std::vector{MeshStep::Target, MeshStep::Amount, MeshStep::Segments, MeshStep::Taper,
                      MeshStep::Twist, MeshStep::Bend});

    // Nothing selected: it asks which faces, then for the height, then shapes it.
    MeshDraft cold = edit::BeginDraft(ToolId::Extrude, MeshLevel::Polygon, false);
    CHECK_FALSE(cold.fromSelection);
    CHECK(edit::StepAt(cold) == MeshStep::Target);
    CHECK_FALSE(edit::Advance(cold)); // the faces are picked
    CHECK(edit::StepAt(cold) == MeshStep::Amount);
    CHECK_FALSE(edit::Advance(cold)); // the height, then the rows on the wheel
    CHECK(edit::StepAt(cold) == MeshStep::Segments);
    CHECK(edit::WantsWheel(cold));
    CHECK(std::string_view(edit::StepKey(cold)) == "edit.mesh.step.extrude.segments");
    for (const MeshStep next : {MeshStep::Taper, MeshStep::Twist, MeshStep::Bend}) {
        CHECK_FALSE(edit::Advance(cold));
        CHECK(edit::StepAt(cold) == next);
    }
    CHECK(std::string_view(edit::RightClickKey(cold)) == "edit.mesh.right.back");
    CHECK(edit::Advance(cold)); // the bend is the last
    CHECK(edit::Done(cold));

    // Faces already selected: it opens on the height, which is the whole point.
    MeshDraft warm = edit::BeginDraft(ToolId::Extrude, MeshLevel::Polygon, true);
    CHECK(warm.fromSelection);
    CHECK(edit::StepAt(warm) == MeshStep::Amount);
    CHECK_FALSE(edit::Advance(warm));
    CHECK(edit::StepAt(warm) == MeshStep::Segments);
}

TEST_CASE("Inset: the depth follows the inset, the corners' rounding comes last") {
    CHECK(Shape(ToolId::Inset, MeshLevel::Polygon) ==
          std::vector{MeshStep::Target, MeshStep::Amount, MeshStep::Depth, MeshStep::Segments});
    MeshDraft draft = edit::BeginDraft(ToolId::Inset, MeshLevel::Polygon, true);
    REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.depth");
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.corners");
    CHECK(edit::WantsWheel(draft));
    // A step back from a shaping step lands on the one before, not the pick.
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Depth);
    CHECK(draft.fromSelection);
}

TEST_CASE("Inset along edges asks for the width, the depth and the rows, in its own words") {
    for (const MeshLevel level : {MeshLevel::Edge, MeshLevel::Border}) {
        CHECK(Shape(ToolId::Inset, level) == Shape(ToolId::Inset, MeshLevel::Polygon));
        CHECK(edit::PickOf(ToolId::Inset, MeshStep::Target, level) ==
              (level == MeshLevel::Edge ? PickKind::Edge : PickKind::Border));
        MeshDraft draft = edit::BeginDraft(ToolId::Inset, level, true);
        REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
        CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.inset_edge");
        CHECK_FALSE(edit::Advance(draft));
        CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.inset_edge.depth");
        CHECK_FALSE(edit::Advance(draft));
        CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.inset_edge.rows");
        CHECK(edit::WantsWheel(draft));
        CHECK(edit::Advance(draft));
    }
}

TEST_CASE("The Control Gizmo runs at every level, on the level's own elements") {
    const std::pair<MeshLevel, PickKind> levels[] = {{MeshLevel::Vertex, PickKind::Vertex},
                                                     {MeshLevel::Edge, PickKind::Edge},
                                                     {MeshLevel::Border, PickKind::Border},
                                                     {MeshLevel::Polygon, PickKind::Polygon}};
    CHECK(edit::RunsAt(ToolId::ControlGizmo, MeshLevel::Mesh));
    for (const auto& [level, kind] : levels) {
        CAPTURE(static_cast<u32>(level));
        CHECK(edit::RunsAt(ToolId::ControlGizmo, level));
        CHECK(Shape(ToolId::ControlGizmo, level) == std::vector{MeshStep::Target});
        CHECK(edit::PickOf(ToolId::ControlGizmo, MeshStep::Target, level) == kind);
        const std::vector<ToolId> tools = ToolsOffered(level);
        CHECK(std::find(tools.begin(), tools.end(), ToolId::ControlGizmo) != tools.end());
    }
}

TEST_CASE("Poke: where the tip stands, then its height, then Extrude's shape") {
    CHECK(Shape(ToolId::Poke, MeshLevel::Polygon) ==
          std::vector{MeshStep::Target, MeshStep::Where, MeshStep::Amount, MeshStep::Segments,
                      MeshStep::Taper, MeshStep::Twist, MeshStep::Bend});
    // A selection answers which polygons, never where on them.
    MeshDraft draft = edit::BeginDraft(ToolId::Poke, MeshLevel::Polygon, true);
    REQUIRE(edit::StepAt(draft) == MeshStep::Where);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.poke.where");
    CHECK(edit::PickOf(ToolId::Poke, MeshStep::Where, MeshLevel::Polygon) == PickKind::None);
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.height");
    CHECK_FALSE(edit::Advance(draft));
    CHECK(edit::WantsWheel(draft));
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.poke.taper");
    // Back from the height asks where again, with the polygons kept.
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Where);
    CHECK(draft.fromSelection);
}

TEST_CASE("Border Extrude turns the strip first, then rolls it over its rows") {
    MeshDraft draft = edit::BeginDraft(ToolId::ExtrudeBorder, MeshLevel::Border, true);
    REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
    struct Row {
        MeshStep step;
        std::string_view key;
    };
    for (const Row& row : {Row{MeshStep::Angle, "edit.mesh.step.edge.angle"},
                           Row{MeshStep::Segments, "edit.mesh.step.edge.segments"},
                           Row{MeshStep::Curl, "edit.mesh.step.edge.curl"},
                           Row{MeshStep::Taper, "edit.mesh.step.edge.taper"},
                           Row{MeshStep::Twist, "edit.mesh.step.twist"},
                           Row{MeshStep::Bend, "edit.mesh.step.bend"}}) {
        CHECK_FALSE(edit::Advance(draft));
        CHECK(edit::StepAt(draft) == row.step);
        CHECK(std::string_view(edit::StepKey(draft)) == row.key);
        CHECK(edit::WantsWheel(draft) == (row.step == MeshStep::Segments));
        CHECK(edit::PickOf(ToolId::ExtrudeBorder, row.step, MeshLevel::Border) == PickKind::None);
    }
    CHECK(edit::Advance(draft)); // the bend is the last, as Extrude's
    CHECK(edit::Done(draft));
}

TEST_CASE("Border Extrude runs at both edge levels and picks each level's own element") {
    // One tool, two levels (§3.8): the Border level hands it whole loops, the
    // Edge level the run picked edge by edge.
    CHECK(edit::RunsAt(ToolId::ExtrudeBorder, MeshLevel::Edge));
    CHECK(edit::RunsAt(ToolId::ExtrudeBorder, MeshLevel::Border));
    CHECK_FALSE(edit::RunsAt(ToolId::ExtrudeBorder, MeshLevel::Polygon));
    CHECK_FALSE(edit::RunsAt(ToolId::ExtrudeBorder, MeshLevel::Vertex));
    CHECK_FALSE(edit::RunsAt(ToolId::ExtrudeBorder, MeshLevel::Mesh));

    // Both ask the same things, and each asks for its OWN element: picking a
    // whole loop at the Edge level would leave the level nothing of its own.
    for (const MeshLevel level : {MeshLevel::Edge, MeshLevel::Border})
        CHECK(Shape(ToolId::ExtrudeBorder, level) ==
              std::vector{MeshStep::Target, MeshStep::Amount, MeshStep::Angle, MeshStep::Segments, MeshStep::Curl,
                          MeshStep::Taper, MeshStep::Twist, MeshStep::Bend});
    CHECK(edit::PickOf(ToolId::ExtrudeBorder, MeshStep::Target, MeshLevel::Edge) ==
          edit::PickKind::Edge);
    CHECK(edit::PickOf(ToolId::ExtrudeBorder, MeshStep::Target, MeshLevel::Border) ==
          edit::PickKind::Border);

    // And the Edge level offers it, so the panel and the ribbon both name it.
    const std::vector<ToolId> offered = ToolsOffered(MeshLevel::Edge);
    CHECK(std::find(offered.begin(), offered.end(), ToolId::ExtrudeBorder) != offered.end());
}

TEST_CASE("A right click goes back a step, and off the end puts the tool down") {
    MeshDraft draft = Armed(ToolId::Extrude, MeshLevel::Polygon);
    REQUIRE(edit::StepAt(draft) == MeshStep::Target);
    // Nothing to take back yet: the right click is the way out.
    CHECK(edit::Back(draft) == MeshBack::Tool);

    draft = Armed(ToolId::Extrude, MeshLevel::Polygon);
    draft.mesh = 3;
    draft.first = 7;
    edit::Advance(draft);
    REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Target);
    // Back at the Target step the picks are gone, so the next click makes them
    // again -- this is how a different target is chosen.
    CHECK(draft.mesh == edit::wem::kInvalidIndex);
    CHECK(draft.first == edit::wem::kInvalidIndex);
}

TEST_CASE("Coming back to a Target the selection closed hands it to the pointer") {
    MeshDraft draft = edit::BeginDraft(ToolId::Inset, MeshLevel::Polygon, true);
    REQUIRE(draft.fromSelection);
    REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
    // The line says so before the click does it.
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.repick");
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Target);
    CHECK_FALSE(draft.fromSelection);
    // And from there the right click is the way out again.
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.exit");
}

TEST_CASE("Cut is a chain: clicks lay points, one right click leaves") {
    const MeshLevel level = GENERATE(MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Polygon);
    MeshDraft draft = Armed(ToolId::Cut, level);
    REQUIRE(edit::StepAt(draft) == MeshStep::Chain);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.cut.first");

    // However many points go down, the chain never finishes by itself.
    for (int i = 0; i < 4; ++i) {
        CHECK_FALSE(edit::Advance(draft));
        CHECK_FALSE(edit::Done(draft));
        CHECK(draft.chaining);
    }
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.cut.next");
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.chain");

    // One right click puts the tool down, however long the chain is.
    CHECK(edit::Back(draft) == MeshBack::Tool);
    CHECK_FALSE(draft.chaining);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.cut.first");
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.exit");
}

TEST_CASE("Target Weld and Edit Triangulation are left at once, a first pick held or not") {
    const auto [tool, level] = GENERATE(std::pair{ToolId::TargetWeld, MeshLevel::Vertex},
                                        std::pair{ToolId::EditTriangulation, MeshLevel::Polygon});
    MeshDraft draft = Armed(tool, level);
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.exit");
    edit::Advance(draft);
    REQUIRE(edit::StepAt(draft) == MeshStep::Second);
    CHECK(std::string_view(edit::RightClickKey(draft)) == "edit.mesh.right.exit");
}

TEST_CASE("The tools that must be pointed at are never answered by a selection") {
    // A ring is found from one edge, a split is a place ON an edge, a diagonal
    // is not a selectable element, and a weld has a source and a target.
    for (const ToolId tool : {ToolId::LoopCut, ToolId::InsertVertex, ToolId::Turn,
                              ToolId::TargetWeld, ToolId::EditTriangulation}) {
        CAPTURE(static_cast<u32>(tool));
        CHECK_FALSE(edit::AnsweredBySelection(tool, MeshStep::Target));
        const MeshLevel level = tool == ToolId::EditTriangulation ? MeshLevel::Polygon
                                : tool == ToolId::TargetWeld      ? MeshLevel::Vertex
                                                                  : MeshLevel::Edge;
        // Even with a selection standing, the first step is the pointer's.
        const MeshDraft draft = edit::BeginDraft(tool, level, true);
        CHECK(draft.step == 0);
        CHECK_FALSE(draft.fromSelection);
    }
    // And the ones that work on what is selected are.
    for (const ToolId tool : {ToolId::Extrude, ToolId::Inset, ToolId::Chamfer, ToolId::Weld,
                              ToolId::Divide, ToolId::Bridge, ToolId::Detach})
        CHECK(edit::AnsweredBySelection(tool, MeshStep::Target));
    // Nothing else is ever on the table.
    for (const ToolId tool : EveryTool())
        for (const MeshStep step : {MeshStep::Second, MeshStep::Amount, MeshStep::Segments,
                                    MeshStep::Taper, MeshStep::Twist, MeshStep::Bend, MeshStep::Angle,
                                    MeshStep::Curl, MeshStep::Depth, MeshStep::Slide, MeshStep::Where, MeshStep::Aim,
                                    MeshStep::Rise, MeshStep::Chain})
            CHECK_FALSE(edit::AnsweredBySelection(tool, step));
}

TEST_CASE("A picking step picks the kind the tool means, not the level's") {
    // The defect this fixes: Edit Triangulation runs at the Polygon level and
    // picks CORNERS, so publishing its hover through the session's level lit a
    // face with the same number, or nothing at all.
    CHECK(edit::PickOf(ToolId::EditTriangulation, MeshStep::Target, MeshLevel::Polygon) ==
          PickKind::Vertex);
    CHECK(edit::PickOf(ToolId::EditTriangulation, MeshStep::Second, MeshLevel::Polygon) ==
          PickKind::Vertex);
    // Turn's diagonals are not elements the level selects either.
    CHECK(edit::PickOf(ToolId::Turn, MeshStep::Target, MeshLevel::Edge) == PickKind::Diagonal);
    // A loop cut is rung from one edge and taken as the whole ring across it.
    CHECK(edit::PickOf(ToolId::LoopCut, MeshStep::Target, MeshLevel::Edge) == PickKind::Ring);
    // Cut takes a vertex if the pointer is on one, else the edge under it.
    CHECK(edit::PickOf(ToolId::Cut, MeshStep::Chain, MeshLevel::Polygon) == PickKind::VertexOrEdge);
    // A border extrude works on the border whatever else is going on.
    CHECK(edit::PickOf(ToolId::ExtrudeBorder, MeshStep::Target, MeshLevel::Border) ==
          PickKind::Border);
    // And the ones that do follow the level, follow it.
    CHECK(edit::PickOf(ToolId::Weld, MeshStep::Target, MeshLevel::Vertex) == PickKind::Vertex);
    CHECK(edit::PickOf(ToolId::Weld, MeshStep::Target, MeshLevel::Border) == PickKind::Border);
    // A step that asks for a distance or a plane picks nothing.
    for (const MeshStep step : {MeshStep::Amount, MeshStep::Segments, MeshStep::Taper, MeshStep::Twist,
                                MeshStep::Bend, MeshStep::Depth, MeshStep::Slide, MeshStep::Where,
                                MeshStep::Aim, MeshStep::Rise})
        CHECK(edit::PickOf(ToolId::Extrude, step, MeshLevel::Polygon) == PickKind::None);
}

TEST_CASE("The plane tools put their plane up for the gizmo") {
    // Each plane is up at once where the caddy's choices put it, and the gizmo
    // moves and turns it: no step asks the pointer where it goes.
    for (const MeshLevel level : {MeshLevel::Mesh, MeshLevel::Polygon}) {
        CHECK(Shape(ToolId::Slice, level).empty());
        CHECK(edit::Done(edit::BeginDraft(ToolId::Symmetrize, level, true)));
    }
    // Symmetrize mirrors the meshes the selection is in, and below the Mesh
    // level asks for one when nothing is selected (SYM-7).
    CHECK(Shape(ToolId::Symmetrize, MeshLevel::Mesh).empty());
    CHECK(Shape(ToolId::Symmetrize, MeshLevel::Polygon) == std::vector{MeshStep::Target});
    CHECK_FALSE(edit::Done(edit::BeginDraft(ToolId::Symmetrize, MeshLevel::Polygon, false)));
    // Live Symmetry takes every mesh its plane reaches when nothing is selected,
    // so it has nothing to ask for.
    for (const MeshLevel level : {MeshLevel::Mesh, MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border,
                                  MeshLevel::Polygon}) {
        CHECK(edit::RunsAt(ToolId::Symmetry, level));
        CHECK(Shape(ToolId::Symmetry, level).empty());
        CHECK(edit::Done(edit::BeginDraft(ToolId::Symmetry, level, false)));
    }
    // Make Planar flattens what is selected, and asks for it when nothing is,
    // at every level that has a surface to flatten.
    for (const MeshLevel level : {MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Polygon}) {
        CAPTURE(static_cast<u32>(level));
        CHECK(edit::RunsAt(ToolId::MakePlanar, level));
        CHECK(Shape(ToolId::MakePlanar, level) == std::vector{MeshStep::Target});
        CHECK(edit::PickOf(ToolId::MakePlanar, MeshStep::Target, level) ==
              (level == MeshLevel::Vertex ? PickKind::Vertex
               : level == MeshLevel::Edge ? PickKind::Edge
                                          : PickKind::Polygon));
        CHECK(edit::Done(edit::BeginDraft(ToolId::MakePlanar, level, true)));
        CHECK_FALSE(edit::Done(edit::BeginDraft(ToolId::MakePlanar, level, false)));
    }
    CHECK_FALSE(edit::RunsAt(ToolId::MakePlanar, MeshLevel::Border));
    CHECK_FALSE(edit::RunsAt(ToolId::MakePlanar, MeshLevel::Mesh));
}

TEST_CASE("Chamfer cuts a vertex off as well as an edge") {
    CHECK(edit::RunsAt(ToolId::Chamfer, MeshLevel::Vertex));
    CHECK(edit::RunsAt(ToolId::Chamfer, MeshLevel::Edge));
    CHECK_FALSE(edit::RunsAt(ToolId::Chamfer, MeshLevel::Polygon));
    // What it cuts is the level's own element, and then a width.
    CHECK(Shape(ToolId::Chamfer, MeshLevel::Vertex) == std::vector{MeshStep::Target, MeshStep::Amount});
    CHECK(edit::PickOf(ToolId::Chamfer, MeshStep::Target, MeshLevel::Vertex) == PickKind::Vertex);
    CHECK(edit::PickOf(ToolId::Chamfer, MeshStep::Target, MeshLevel::Edge) == PickKind::Edge);
    const std::vector<ToolId> vertex = ToolsOffered(MeshLevel::Vertex);
    CHECK(std::find(vertex.begin(), vertex.end(), ToolId::Chamfer) != vertex.end());
    CHECK(std::find(vertex.begin(), vertex.end(), ToolId::MakePlanar) != vertex.end());
}

TEST_CASE("The Control Gizmo asks for its polygons, and Mirror is the Mesh level's plane") {
    // Whole meshes up there, what is selected down here: the target only.
    CHECK(Shape(ToolId::ControlGizmo, MeshLevel::Mesh).empty());
    CHECK(Shape(ToolId::ControlGizmo, MeshLevel::Polygon) == std::vector{MeshStep::Target});
    CHECK(edit::PickOf(ToolId::ControlGizmo, MeshStep::Target, MeshLevel::Polygon) == PickKind::Polygon);
    CHECK(edit::Done(edit::BeginDraft(ToolId::ControlGizmo, MeshLevel::Polygon, true)));
    CHECK_FALSE(edit::Done(Armed(ToolId::ControlGizmo, MeshLevel::Polygon)));
    // Mirror's plane is the gizmo's to move, as Slice's is.
    CHECK(edit::LevelsOf(ToolId::Mirror) == (1u << static_cast<u8>(MeshLevel::Mesh)));
    CHECK(Shape(ToolId::Mirror, MeshLevel::Mesh).empty());
    // Both are offered where they run.
    const auto offered = [](MeshLevel level, ToolId tool) {
        const std::vector<ToolId> tools = ToolsOffered(level);
        return std::find(tools.begin(), tools.end(), tool) != tools.end();
    };
    CHECK(offered(MeshLevel::Mesh, ToolId::ControlGizmo));
    CHECK(offered(MeshLevel::Polygon, ToolId::ControlGizmo));
    CHECK(offered(MeshLevel::Mesh, ToolId::Mirror));
    CHECK_FALSE(offered(MeshLevel::Polygon, ToolId::Mirror));
}

TEST_CASE("The panel's sections hold each tool of a level once, under a glyph of its own") {
    for (const MeshLevel level : kLevels) {
        CAPTURE(static_cast<u32>(level));
        std::set<edit::ToolGroup> groups;
        std::set<ToolId> tools;
        std::set<ui::Icon> icons;
        for (const edit::ToolSection& section : edit::ToolSections(level)) {
            CHECK(groups.insert(section.group).second);
            CHECK_FALSE(section.tools.empty());
            CHECK_FALSE(std::string_view(edit::ToolGroupKey(section.group)).empty());
            for (const ToolId tool : section.tools) {
                CAPTURE(static_cast<u32>(tool));
                CHECK(edit::RunsAt(tool, level));
                CHECK(tools.insert(tool).second);
                CHECK(icons.insert(edit::ToolIcon(tool)).second);
            }
        }
        CHECK_FALSE(tools.empty());
    }
    for (const ToolId tool : EveryTool()) {
        CAPTURE(static_cast<u32>(tool));
        CHECK(edit::ToolIcon(tool) != ui::Icon::None);
    }
}

TEST_CASE("A join over the whole mesh has nothing to point at first") {
    for (const ToolId tool : {ToolId::ToQuads, ToolId::ToPolygons}) {
        CAPTURE(static_cast<u32>(tool));
        CHECK(Shape(tool, MeshLevel::Mesh) == std::vector{MeshStep::Amount});
        CHECK(Shape(tool, MeshLevel::Polygon) == std::vector{MeshStep::Target, MeshStep::Amount});
        // Its amount is an angle, and says so.
        MeshDraft draft = Armed(tool, MeshLevel::Mesh);
        CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.angle");
    }
}

TEST_CASE("The wheel belongs to a count step and to nothing else") {
    MeshDraft draft = Armed(ToolId::LoopCut, MeshLevel::Edge);
    REQUIRE(Shape(ToolId::LoopCut, MeshLevel::Edge) ==
            std::vector{MeshStep::Target, MeshStep::Segments, MeshStep::Slide});
    CHECK_FALSE(edit::WantsWheel(draft)); // picking the ring
    edit::Advance(draft);
    CHECK(edit::WantsWheel(draft)); // the count
    edit::Advance(draft);
    CHECK_FALSE(edit::WantsWheel(draft)); // sliding it
    edit::Advance(draft);
    CHECK(edit::Done(draft));
    CHECK_FALSE(edit::WantsWheel(draft)); // and never once it is finished
    // A tool with no count never claims it.
    CHECK_FALSE(edit::WantsWheel(Armed(ToolId::Extrude, MeshLevel::Polygon)));
    CHECK_FALSE(edit::WantsWheel(MeshDraft{}));
}

TEST_CASE("Every step of every tool has a sentence and a right-click line") {
    for (const ToolId tool : EveryTool()) {
        for (const MeshLevel level : kLevels) {
            if (!edit::RunsAt(tool, level))
                continue;
            MeshDraft draft = Armed(tool, level);
            for (u32 guard = 0; !edit::Done(draft) && guard < 8; ++guard) {
                CAPTURE(static_cast<u32>(tool), static_cast<u32>(level), draft.step);
                const char* step = edit::StepKey(draft);
                const char* right = edit::RightClickKey(draft);
                REQUIRE(step != nullptr);
                REQUIRE(right != nullptr);
                CHECK(std::string_view(step).rfind("edit.mesh.step.", 0) == 0);
                CHECK(std::string_view(right).rfind("edit.mesh.right.", 0) == 0);
                if (edit::StepAt(draft) == MeshStep::Chain)
                    break; // a chain never advances
                edit::Advance(draft);
            }
        }
    }
}

TEST_CASE("Two picks name what each pick is for") {
    // "Click a vertex" twice running says nothing about which one moves.
    MeshDraft weld = Armed(ToolId::TargetWeld, MeshLevel::Vertex);
    CHECK(std::string_view(edit::StepKey(weld)) == "edit.mesh.step.weld.from");
    edit::Advance(weld);
    CHECK(std::string_view(edit::StepKey(weld)) == "edit.mesh.step.weld.onto");

    MeshDraft bridge = Armed(ToolId::Bridge, MeshLevel::Border);
    CHECK(std::string_view(edit::StepKey(bridge)) == "edit.mesh.step.bridge.from");
    edit::Advance(bridge);
    CHECK(std::string_view(edit::StepKey(bridge)) == "edit.mesh.step.bridge.to");

    MeshDraft tri = Armed(ToolId::EditTriangulation, MeshLevel::Polygon);
    CHECK(std::string_view(edit::StepKey(tri)) == "edit.mesh.step.corner.from");
    edit::Advance(tri);
    CHECK(std::string_view(edit::StepKey(tri)) == "edit.mesh.step.corner.to");
    // The second pick goes away when the step is taken back.
    tri.second = 4;
    CHECK(edit::Back(tri) == MeshBack::Step);
    CHECK(tri.second == edit::wem::kInvalidIndex);
}

TEST_CASE("The construction tools pick, then set what they build") {
    // Bridge's two loops, then its segments; Stitch's two chains, then where
    // they meet; Bevel's height, then its inset; Array's spacing, then its count.
    CHECK(Shape(ToolId::Bridge, MeshLevel::Border) ==
          std::vector{MeshStep::Target, MeshStep::Second, MeshStep::Segments});
    CHECK(Shape(ToolId::Bridge, MeshLevel::Edge) == Shape(ToolId::Bridge, MeshLevel::Border));
    CHECK(edit::PickOf(ToolId::Bridge, MeshStep::Second, MeshLevel::Edge) == PickKind::Edge);
    CHECK(Shape(ToolId::Stitch, MeshLevel::Edge) == std::vector{MeshStep::Target, MeshStep::Second, MeshStep::Slide});
    CHECK(Shape(ToolId::GridFill, MeshLevel::Border) == std::vector{MeshStep::Target, MeshStep::Segments});
    CHECK(Shape(ToolId::Bevel, MeshLevel::Polygon) == std::vector{MeshStep::Target, MeshStep::Amount, MeshStep::Outline});
    CHECK(Shape(ToolId::Array, MeshLevel::Polygon) == std::vector{MeshStep::Target, MeshStep::Offset, MeshStep::Segments});
    // Each value step says what it sets.
    MeshDraft bevel = Armed(ToolId::Bevel, MeshLevel::Polygon);
    edit::Advance(bevel);
    CHECK(std::string_view(edit::StepKey(bevel)) == "edit.mesh.step.bevel.height");
    edit::Advance(bevel);
    CHECK(std::string_view(edit::StepKey(bevel)) == "edit.mesh.step.bevel.inset");
    MeshDraft stitch = Armed(ToolId::Stitch, MeshLevel::Border);
    CHECK(std::string_view(edit::StepKey(stitch)) == "edit.mesh.step.stitch.from");
    edit::Advance(stitch);
    CHECK(std::string_view(edit::StepKey(stitch)) == "edit.mesh.step.stitch.to");
    edit::Advance(stitch);
    CHECK(std::string_view(edit::StepKey(stitch)) == "edit.mesh.step.stitch.meet");
    // A count is the wheel's.
    MeshDraft array = Armed(ToolId::Array, MeshLevel::Polygon);
    edit::Advance(array);
    CHECK_FALSE(edit::WantsWheel(array));
    edit::Advance(array);
    CHECK(edit::WantsWheel(array));
}

TEST_CASE("Hinge asks for its edge after the selection and before the angle") {
    // §3.8: the polygons, the edge they swing on, the angle -- the one amount
    // tool with a pick of its own in the middle. The edge is picked at the
    // Polygon level and answers the tool, not the selection.
    CHECK(edit::RunsAt(ToolId::Hinge, MeshLevel::Polygon));
    CHECK_FALSE(edit::RunsAt(ToolId::Hinge, MeshLevel::Edge));
    CHECK_FALSE(edit::RunsAt(ToolId::Hinge, MeshLevel::Mesh));
    MeshDraft draft = edit::BeginDraft(ToolId::Hinge, MeshLevel::Polygon, true);
    REQUIRE(draft.fromSelection);
    REQUIRE(edit::StepAt(draft) == MeshStep::Second);
    CHECK(edit::PickOf(ToolId::Hinge, MeshStep::Target, MeshLevel::Polygon) == PickKind::Polygon);
    CHECK(edit::PickOf(ToolId::Hinge, MeshStep::Second, MeshLevel::Polygon) == PickKind::Edge);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.hinge.edge");
    CHECK(edit::PickAnswersTool(ToolId::Hinge, MeshStep::Second));
    CHECK_FALSE(edit::PickAnswersTool(ToolId::Hinge, MeshStep::Target));
    CHECK_FALSE(edit::PickAnswersTool(ToolId::Bridge, MeshStep::Second));
    CHECK_FALSE(edit::Advance(draft));
    REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.angle");
    CHECK(edit::Advance(draft));
    CHECK(edit::Done(draft));
    // Without a selection the first step is the polygons themselves.
    const MeshDraft bare = edit::BeginDraft(ToolId::Hinge, MeshLevel::Polygon, false);
    CHECK(edit::StepAt(bare) == MeshStep::Target);
    CHECK(edit::StepCount(bare) == 3);
    // And the panel offers it where Extrude and Inset are.
    const std::vector<ToolId> offered = ToolsOffered(MeshLevel::Polygon);
    CHECK(std::find(offered.begin(), offered.end(), ToolId::Hinge) != offered.end());
}

TEST_CASE("Each amount says which amount it is") {
    struct Row {
        ToolId tool;
        MeshLevel level;
        std::string_view key;
    };
    // §1.1's complaint was that a tool with an amount drew nothing and said
    // nothing. Each one now names its own.
    const Row kRows[] = {
        {ToolId::Extrude, MeshLevel::Polygon, "edit.mesh.step.height"},
        // A border extrude runs OUTWARD in the surface rather than up off it
        // (MODELLING §3.8, changed 2026-09-24), so its amount is a distance
        // across the surface and stopped calling itself a height. Both levels
        // it runs at say the same thing, because it is the same motion.
        {ToolId::ExtrudeBorder, MeshLevel::Border, "edit.mesh.step.distance"},
        {ToolId::ExtrudeBorder, MeshLevel::Edge, "edit.mesh.step.distance"},
        {ToolId::Inset, MeshLevel::Polygon, "edit.mesh.step.inset"},
        {ToolId::Chamfer, MeshLevel::Edge, "edit.mesh.step.chamfer"},
        {ToolId::Weld, MeshLevel::Vertex, "edit.mesh.step.radius"},
        {ToolId::Circularize, MeshLevel::Edge, "edit.mesh.step.circle"},
    };
    for (const Row& row : kRows) {
        CAPTURE(static_cast<u32>(row.tool));
        MeshDraft draft = edit::BeginDraft(row.tool, row.level, true);
        REQUIRE(edit::StepAt(draft) == MeshStep::Amount);
        CHECK(std::string_view(edit::StepKey(draft)) == row.key);
    }
}

TEST_CASE("Create places a shape, sizes it and raises it") {
    // UX §7.6's second stage, which the first rounds left open -- and the node
    // editor's own table (`node_create.h`): a box is a base and a height, a
    // sphere is one radius, and a shape with no height stops at its base. The
    // hand that learns one workspace has learnt the other.
    using edit::PrimitiveKind;
    CHECK(Shape(PrimitiveKind::Box) ==
          std::vector{MeshStep::Where, MeshStep::Base, MeshStep::Rise});
    CHECK(Shape(PrimitiveKind::Plane) == std::vector{MeshStep::Where, MeshStep::Base});
    CHECK(Shape(PrimitiveKind::Cylinder) ==
          std::vector{MeshStep::Where, MeshStep::Radius, MeshStep::Rise});
    CHECK(Shape(PrimitiveKind::Cone) ==
          std::vector{MeshStep::Where, MeshStep::Radius, MeshStep::Rise});
    CHECK(Shape(PrimitiveKind::Sphere) == std::vector{MeshStep::Where, MeshStep::Radius});
    // The same table at the MESH level, which is where a new mesh is most often
    // made: which shape it is decides its steps, never which level started it.
    // Create was a press up there for a round -- pick Box and a box appeared --
    // and the level is the one thing that must not change the answer.
    for (const PrimitiveKind kind : {PrimitiveKind::Box, PrimitiveKind::Plane,
                                     PrimitiveKind::Cylinder, PrimitiveKind::Cone,
                                     PrimitiveKind::Sphere}) {
        CHECK(Shape(kind, MeshLevel::Mesh) == Shape(kind, MeshLevel::Polygon));
        CHECK_FALSE(Shape(kind, MeshLevel::Mesh).empty());
    }

    // A box, clicked out: a corner, the opposite corner, height -- and the
    // words beside the pointer name what THIS click does, not what some other
    // shape's would.
    MeshDraft draft = edit::BeginDraft(ToolId::Primitive, MeshLevel::Polygon, true,
                                       PrimitiveKind::Box);
    CHECK(edit::StepCount(draft) == 3u);
    CHECK(edit::StepNumber(draft) == 1u);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.corner");
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.base");
    CHECK_FALSE(edit::Advance(draft));
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.rise");
    CHECK(edit::StepNumber(draft) == 3u);
    CHECK(edit::Advance(draft));
    CHECK(edit::Done(draft));

    // A sphere is finished one click sooner, and its middle step is a radius.
    // A selection answers none of this: there is nothing to work ON.
    draft = edit::BeginDraft(ToolId::Primitive, MeshLevel::Polygon, true, PrimitiveKind::Sphere);
    CHECK_FALSE(draft.fromSelection);
    CHECK(edit::StepCount(draft) == 2u);
    CHECK_FALSE(edit::Advance(draft));
    CHECK(edit::StepAt(draft) == MeshStep::Radius);
    CHECK(std::string_view(edit::StepKey(draft)) == "edit.mesh.step.primitive.radius");
    CHECK(edit::Advance(draft));
    CHECK(edit::Done(draft));

    // And a right click walks it back, step by step, to the tool itself -- the
    // one contract every tool in the workspace keeps.
    draft = edit::BeginDraft(ToolId::Primitive, MeshLevel::Polygon, false, PrimitiveKind::Cylinder);
    edit::Advance(draft);
    edit::Advance(draft);
    REQUIRE(edit::StepAt(draft) == MeshStep::Rise);
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Radius);
    CHECK(edit::Back(draft) == MeshBack::Step);
    CHECK(edit::StepAt(draft) == MeshStep::Where);
    CHECK(edit::Back(draft) == MeshBack::Tool);
}

TEST_CASE("A shape's steps are measured, never picked or wheeled") {
    // Create points at empty space, so no step of it picks an element -- and
    // nothing it asks for is a count, so the wheel stays the camera's zoom the
    // whole way through (UX §7.3).
    using edit::PrimitiveKind;
    for (const PrimitiveKind kind : {PrimitiveKind::Box, PrimitiveKind::Plane,
                                     PrimitiveKind::Cylinder, PrimitiveKind::Cone,
                                     PrimitiveKind::Sphere}) {
        CAPTURE(static_cast<u32>(kind));
        MeshDraft draft = edit::BeginDraft(ToolId::Primitive, MeshLevel::Polygon, true, kind);
        while (!edit::Done(draft)) {
            const MeshStep step = edit::StepAt(draft);
            CHECK(edit::PickOf(ToolId::Primitive, step, MeshLevel::Polygon) == PickKind::None);
            CHECK_FALSE(edit::AnsweredBySelection(ToolId::Primitive, step));
            CHECK_FALSE(edit::WantsWheel(draft));
            edit::Advance(draft);
        }
    }
}
