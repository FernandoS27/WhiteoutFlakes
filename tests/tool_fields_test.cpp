// The tools' controls as data (EDIT_MODE_MODELLING_UX_DESIGN.md §3, §8, §11).
//
// The caddy and the Mesh panel both draw `FieldsOf`, so this is what keeps them
// honest: a tool that grows a parameter and wires only one of the two hosts
// fails here rather than shipping half-controllable. Device-free -- no ImGui, no
// session, no document.

#include "edit/geometry_edits.h"
#include "edit/symmetry_tool.h"
#include "edit/tool_fields.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <string_view>
#include <tuple>
#include <vector>

using namespace whiteout;
using namespace whiteout::flakes;
using edit::FieldKind;
using edit::MeshLevel;
using edit::ToolId;
using edit::ToolParam;

namespace {

/// Every level, for the sweeps that must hold at all of them.
constexpr MeshLevel kLevels[] = {MeshLevel::Mesh, MeshLevel::Vertex, MeshLevel::Edge, MeshLevel::Border,
                                 MeshLevel::Polygon};

/// Every tool the workspace starts, which is every enumerator but the ends.
std::vector<ToolId> EveryTool() {
    std::vector<ToolId> tools;
    for (u8 i = static_cast<u8>(ToolId::None) + 1; i < static_cast<u8>(ToolId::Count); ++i)
        tools.push_back(static_cast<ToolId>(i));
    return tools;
}

/// The ones §6 gives a caddy to. Every other tool is a press with nothing to
/// set, and the list is spelled out here rather than derived so that a tool
/// quietly losing its fields fails this file.
constexpr ToolId kWithFields[] = {
    ToolId::Extrude, ToolId::ExtrudeBorder, ToolId::Inset,      ToolId::Hinge,      ToolId::Chamfer,
    ToolId::Connect, ToolId::LoopCut, ToolId::LoopSegment,       ToolId::ToQuads,    ToolId::Weld,
    ToolId::Remove,  ToolId::Divide,        ToolId::Slice,      ToolId::Symmetrize,
    ToolId::Symmetry, ToolId::MakePlanar, ToolId::ToPolygons, ToolId::Detach,     ToolId::Primitive,
    ToolId::ControlGizmo, ToolId::Mirror, ToolId::Boolean, ToolId::Bridge,
    ToolId::Bevel, ToolId::Array, ToolId::GridFill, ToolId::Stitch, ToolId::Poke,
    ToolId::Relax, ToolId::SetFlow, ToolId::Conform, ToolId::Straighten, ToolId::SpaceEvenly,
    ToolId::Circularize, ToolId::Solidify,
};

bool HasFieldsSomewhere(ToolId tool, const edit::ElementTools& state) {
    for (const MeshLevel level : kLevels)
        if (edit::ToolHasFields(tool, level, state))
            return true;
    return false;
}

std::vector<ToolParam> ParamsOf(ToolId tool, MeshLevel level, const edit::ElementTools& state) {
    std::vector<ToolParam> params;
    for (const edit::ToolField& field : edit::FieldsOf(tool, level, state))
        params.push_back(field.param);
    return params;
}

} // namespace

TEST_CASE("Exactly the tools with something to set open a caddy") {
    const edit::ElementTools state;
    // §3's rule: a tool with nothing to set never shows a box. `ToolId` names
    // every tool the workspace starts, so the rule is a predicate rather than a
    // membership — and it has to cut the enum in exactly the right place.
    const std::vector<ToolId> expected(std::begin(kWithFields), std::end(kWithFields));
    for (const ToolId tool : EveryTool()) {
        const bool wanted = std::find(expected.begin(), expected.end(), tool) != expected.end();
        CAPTURE(static_cast<u32>(tool));
        CHECK(HasFieldsSomewhere(tool, state) == wanted);
    }
    // And every one of them can be named: the caddy's title, and the panel's
    // button. The fallback is the section's own heading, which no tool may use.
    for (const ToolId tool : EveryTool()) {
        CAPTURE(static_cast<u32>(tool));
        REQUIRE(edit::ToolNameKey(tool) != nullptr);
        CHECK(std::string_view(edit::ToolNameKey(tool)) != "edit.mesh.section.tool");
    }
    // The absence of a tool is the absence of a caddy.
    for (const MeshLevel level : kLevels) {
        CHECK(edit::FieldsOf(ToolId::None, level, state).empty());
        CHECK_FALSE(edit::ToolHasFields(ToolId::None, level, state));
    }
}

TEST_CASE("Extrude's and Inset's fields follow their own choices") {
    edit::ElementTools state;
    const auto has = [&](ToolId tool, ToolParam param) {
        const std::vector<ToolParam> params = ParamsOf(tool, MeshLevel::Polygon, state);
        return std::find(params.begin(), params.end(), param) != params.end();
    };
    // Even thickness is Local Normal's, and only while it goes its own ways.
    CHECK_FALSE(has(ToolId::Extrude, ToolParam::ExtrudeEven));
    state.extrudeType = edit::ExtrudeKind::LocalNormal;
    CHECK(has(ToolId::Extrude, ToolParam::ExtrudeEven));
    state.extrudeAim = edit::ExtrudeAim::MinusX;
    CHECK_FALSE(has(ToolId::Extrude, ToolParam::ExtrudeEven));
    // Project's axis is asked only while the walls are projected.
    CHECK(has(ToolId::Extrude, ToolParam::ExtrudeWallUv));
    CHECK_FALSE(has(ToolId::Extrude, ToolParam::ExtrudeProjectAxis));
    state.extrudeWallUv = 3;
    CHECK(has(ToolId::Extrude, ToolParam::ExtrudeProjectAxis));
    // A strip given a direction has no angle left to turn, a point no far edge
    // to keep even or to level, and an even width is Local Normal's.
    const auto strip = [&](ToolParam param) {
        const std::vector<ToolParam> params = ParamsOf(ToolId::ExtrudeBorder, MeshLevel::Edge, state);
        return std::find(params.begin(), params.end(), param) != params.end();
    };
    state.edgeAim = edit::ExtrudeAim::PlusZ;
    CHECK_FALSE(strip(ToolParam::EdgeAngle));
    CHECK_FALSE(strip(ToolParam::EdgeEven));
    CHECK(strip(ToolParam::EdgeLevel));
    state.edgeAim = edit::ExtrudeAim::Normal;
    state.edgeEnd = 2;
    CHECK(strip(ToolParam::EdgeAngle));
    CHECK_FALSE(strip(ToolParam::EdgeEven));
    CHECK_FALSE(strip(ToolParam::EdgeLevel));
    state.edgeEnd = 1;
    CHECK(strip(ToolParam::EdgeEven));
    state.edgeType = 2;
    CHECK_FALSE(strip(ToolParam::EdgeEven));
    CHECK_FALSE(strip(ToolParam::EdgeProjectAxis));
    state.edgeWallUv = 3;
    CHECK(strip(ToolParam::EdgeProjectAxis));
    // An outset is the group's; it keeps no boundary and rounds no corner.
    state.insetOutset = true;
    CHECK(has(ToolId::Inset, ToolParam::InsetOutset));
    CHECK_FALSE(has(ToolId::Inset, ToolParam::InsetKeepBorders));
    CHECK_FALSE(has(ToolId::Inset, ToolParam::InsetCorners));
    state.insetType = edit::InsetKind::ByPolygon;
    CHECK_FALSE(has(ToolId::Inset, ToolParam::InsetOutset));
    CHECK(has(ToolId::Inset, ToolParam::InsetKeepBorders));
    CHECK(has(ToolId::Inset, ToolParam::InsetCorners));
}

TEST_CASE("Both Extrudes offer every direction an aim can be") {
    const edit::ElementTools state;
    for (const auto& [tool, param, level] : {std::tuple{ToolId::Extrude, ToolParam::ExtrudeAim, MeshLevel::Polygon},
                                             std::tuple{ToolId::ExtrudeBorder, ToolParam::EdgeAim, MeshLevel::Edge}}) {
        const std::vector<edit::ToolField> fields = edit::FieldsOf(tool, level, state);
        const auto aim = std::find_if(fields.begin(), fields.end(),
                                      [param](const edit::ToolField& field) { return field.param == param; });
        REQUIRE(aim != fields.end());
        CHECK(aim->choices.size() == static_cast<usize>(edit::ExtrudeAim::Custom) + 1);
        CHECK(aim->tip != nullptr);
    }
}

TEST_CASE("Each tool's fields are the ones the design lists") {
    const edit::ElementTools state;
    // §6's table, tool by tool. Extrude aims and then goes; an edge's strip has
    // Extrude's shape and what only a strip has, at both its levels.
    CHECK(ParamsOf(ToolId::Extrude, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::ExtrudeType, ToolParam::Amount, ToolParam::ExtrudeSegments,
                                 ToolParam::ExtrudeTaper, ToolParam::ExtrudeTwist, ToolParam::ExtrudeBend,
                                 ToolParam::ExtrudeAim, ToolParam::ExtrudePick, ToolParam::ExtrudeWallUv});
    for (const MeshLevel level : {MeshLevel::Edge, MeshLevel::Border})
        CHECK(ParamsOf(ToolId::ExtrudeBorder, level, state) ==
              std::vector<ToolParam>{ToolParam::EdgeType, ToolParam::Amount, ToolParam::EdgeAngle,
                                     ToolParam::EdgeSegments, ToolParam::EdgeCurl, ToolParam::EdgeTaper,
                                     ToolParam::EdgeTwist, ToolParam::EdgeBend, ToolParam::EdgeAim,
                                     ToolParam::ExtrudePick, ToolParam::EdgeEven, ToolParam::EdgeLevel,
                                     ToolParam::EdgeEnd, ToolParam::EdgeWallUv});
    CHECK(ParamsOf(ToolId::Inset, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::InsetType, ToolParam::Amount, ToolParam::InsetDepth,
                                 ToolParam::InsetEven, ToolParam::InsetRelative, ToolParam::InsetOutset,
                                 ToolParam::InsetKeepBorders, ToolParam::InsetClamp, ToolParam::InsetCorners});
    // Along edges it is a rim beside them: a side, where an edge has two, and
    // rows; none of the polygons' own choices.
    CHECK(ParamsOf(ToolId::Inset, MeshLevel::Edge, state) ==
          std::vector<ToolParam>{ToolParam::InsetSide, ToolParam::Amount, ToolParam::InsetRows,
                                 ToolParam::InsetEdgeDepth, ToolParam::InsetEven, ToolParam::InsetRelative,
                                 ToolParam::InsetClamp});
    CHECK(ParamsOf(ToolId::Inset, MeshLevel::Border, state) ==
          std::vector<ToolParam>{ToolParam::Amount, ToolParam::InsetRows, ToolParam::InsetEdgeDepth,
                                 ToolParam::InsetEven, ToolParam::InsetRelative, ToolParam::InsetClamp});
    CHECK(ParamsOf(ToolId::Weld, MeshLevel::Vertex, state) ==
          std::vector<ToolParam>{ToolParam::WeldThreshold});
    CHECK(ParamsOf(ToolId::Remove, MeshLevel::Vertex, state) ==
          std::vector<ToolParam>{ToolParam::CleanVertices});
    CHECK(ParamsOf(ToolId::Divide, MeshLevel::Edge, state) ==
          std::vector<ToolParam>{ToolParam::DivideSegments});
    CHECK(ParamsOf(ToolId::ToQuads, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::JoinFaceAngle, ToolParam::JoinShapeAngle,
                                 ToolParam::JoinFlagged});
    CHECK(ParamsOf(ToolId::ToPolygons, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::DissolveAngle, ToolParam::DissolveFlagged});
    CHECK(ParamsOf(ToolId::Symmetrize, MeshLevel::Mesh, state) ==
          std::vector<ToolParam>{ToolParam::SymmetryRadial, ToolParam::SymmetryPlanes, ToolParam::SymmetryPivot,
                                 ToolParam::SymmetryFromY, ToolParam::SymmetryWeld, ToolParam::SymmetryUvs,
                                 ToolParam::SymmetryBones});
    CHECK(ParamsOf(ToolId::Symmetry, MeshLevel::Vertex, state) == ParamsOf(ToolId::Symmetrize, MeshLevel::Mesh, state));
    {
        edit::ElementTools other = state;
        other.symmetryPlanes = 5;
        CHECK(ParamsOf(ToolId::Symmetry, MeshLevel::Vertex, other) ==
              std::vector<ToolParam>{ToolParam::SymmetryRadial, ToolParam::SymmetryPlanes, ToolParam::SymmetryPivot,
                                     ToolParam::SymmetryFromX, ToolParam::SymmetryFromZ, ToolParam::SymmetryWeld,
                                     ToolParam::SymmetryUvs, ToolParam::SymmetryBones});
        other.symmetryRadial = true;
        CHECK(ParamsOf(ToolId::Symmetrize, MeshLevel::Mesh, other) ==
              std::vector<ToolParam>{ToolParam::SymmetryRadial, ToolParam::SymmetryAround, ToolParam::SymmetryPivot,
                                     ToolParam::SymmetryCount, ToolParam::SymmetryWedges, ToolParam::SymmetryWeld,
                                     ToolParam::SymmetryUvs});
        // Live, the wedges are always mirrored, so there is nothing to ask.
        CHECK(ParamsOf(ToolId::Symmetry, MeshLevel::Mesh, other).size() == 6);
    }
    CHECK(ParamsOf(ToolId::MakePlanar, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::PlanarAxis, ToolParam::PlanarThrough, ToolParam::PlanarEachPart,
                                 ToolParam::PlanarStrength});
    CHECK(ParamsOf(ToolId::Detach, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::DetachTo});
    CHECK(ParamsOf(ToolId::Primitive, MeshLevel::Mesh, state) ==
          std::vector<ToolParam>{ToolParam::PrimitiveSize, ToolParam::PrimitiveSides,
                                 ToolParam::PrimitiveSegments});
    // And at an element level, where the shape can go into the selected mesh as
    // a shell instead of becoming a mesh of its own (§3.16). The Mesh level has
    // no selected mesh to put one in, so it is not asked there.
    CHECK(ParamsOf(ToolId::Primitive, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::PrimitiveSize, ToolParam::PrimitiveSides,
                                 ToolParam::PrimitiveSegments, ToolParam::PrimitiveTo});
    // The Control Gizmo's subdivisions and its Reset, at every level; a new
    // count re-plans, which is what refits the lattice.
    for (const MeshLevel level : kLevels) {
        CHECK(ParamsOf(ToolId::ControlGizmo, level, state) ==
              std::vector<ToolParam>{ToolParam::LatticeDivisions, ToolParam::LatticeReset});
        const std::vector<edit::ToolField> fields = edit::FieldsOf(ToolId::ControlGizmo, level, state);
        CHECK(fields[0].kind == FieldKind::Int3);
        CHECK(fields[0].replans);
        CHECK(fields[0].low >= 1.0f);
        CHECK(fields[1].kind == FieldKind::Press);
    }
    CHECK(ParamsOf(ToolId::Mirror, MeshLevel::Mesh, state) ==
          std::vector<ToolParam>{ToolParam::MirrorAxis, ToolParam::MirrorPivot, ToolParam::MirrorCopy,
                                 ToolParam::MirrorBones});
    // 3ds Max's FFD 4x4x4 by default, and Mirror across the model's sides.
    for (const u32 cells : state.latticeDivisions)
        CHECK(cells == 3);
    CHECK(state.mirrorAxis == 1);
}

TEST_CASE("A primitive's size is three numbers, because the shape's own size is") {
    // One number fanned into three made every cylinder exactly as tall as it was
    // wide, and no drag could lay out a rectangle. `PrimitiveParams::size` was
    // always a vector; the control that sets it is one now too (§3.16, UX §7.6).
    const edit::ElementTools state;
    for (const MeshLevel level : {MeshLevel::Mesh, MeshLevel::Polygon}) {
        const std::vector<edit::ToolField> fields = edit::FieldsOf(ToolId::Primitive, level, state);
        const auto size = std::find_if(fields.begin(), fields.end(), [](const edit::ToolField& f) {
            return f.param == ToolParam::PrimitiveSize;
        });
        REQUIRE(size != fields.end());
        CHECK(size->kind == FieldKind::Float3);
        CHECK(size->replans); // a new size is a new shape, not a moved one
        CHECK(size->low > 0.0f); // a shape of no size at all is not a shape
    }
    // The state it stands for is a vector, and its default is uniform.
    CHECK(state.primitiveSize.x == state.primitiveSize.y);
    CHECK(state.primitiveSize.y == state.primitiveSize.z);
    CHECK(state.primitiveSize.x > 0.0f);
}

TEST_CASE("Circularize asks what several circles share only when it makes several") {
    edit::ElementTools state;
    const auto asks = [&](ToolParam param) {
        const std::vector<ToolParam> params = ParamsOf(ToolId::Circularize, MeshLevel::Polygon, state);
        return std::find(params.begin(), params.end(), param) != params.end();
    };
    state.shape.circleCount = 1;
    CHECK_FALSE(asks(ToolParam::CircleOneAxis));
    CHECK_FALSE(asks(ToolParam::CircleOneRadius));
    state.shape.circleCount = 2;
    CHECK(asks(ToolParam::CircleOneAxis));
    CHECK(asks(ToolParam::CircleOneRadius));
    // The axis first: the radius is read along it.
    const std::vector<edit::ToolField> fields = edit::FieldsOf(ToolId::Circularize, MeshLevel::Edge, state);
    CHECK(fields.front().param == ToolParam::CircleAxis);
    CHECK(fields.front().choices.size() == static_cast<usize>(edit::CircleAxis::Count));
    CHECK(fields.back().param == ToolParam::CircleReset);
}

TEST_CASE("Connect has a slide where it cuts loops and none where it joins vertices") {
    const edit::ElementTools state;
    // §3.14: at the Edge level Connect cuts loops that slide; at the Vertex
    // level it joins the selected vertices and there is nothing to slide.
    CHECK(ParamsOf(ToolId::Connect, MeshLevel::Edge, state) ==
          std::vector<ToolParam>{ToolParam::ConnectSegments, ToolParam::Amount});
    CHECK(ParamsOf(ToolId::Connect, MeshLevel::Vertex, state) ==
          std::vector<ToolParam>{ToolParam::ConnectSegments});
    // Loop Cut is Connect over a ring, so it slides at the one level it has.
    CHECK(ParamsOf(ToolId::LoopCut, MeshLevel::Edge, state) ==
          std::vector<ToolParam>{ToolParam::ConnectSegments, ToolParam::Amount});
}

TEST_CASE("Slice asks which half to keep only when it throws one away") {
    edit::ElementTools state;
    state.sliceMode = 0; // Cut
    CHECK(ParamsOf(ToolId::Slice, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::SliceAxis, ToolParam::SliceMode});
    state.sliceMode = 1; // Split: both halves stay
    CHECK(ParamsOf(ToolId::Slice, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::SliceAxis, ToolParam::SliceMode});
    state.sliceMode = 2; // Remove: now there is a side to name
    CHECK(ParamsOf(ToolId::Slice, MeshLevel::Polygon, state) ==
          std::vector<ToolParam>{ToolParam::SliceAxis, ToolParam::SliceMode, ToolParam::SliceKeep});
}

TEST_CASE("The axis to slice on is where the plane starts, at every level") {
    // At an element level the gizmo moves and turns the plane from the axis;
    // at the Mesh level there is no viewport (§4.2), and the axis is all of it.
    const edit::ElementTools state;
    for (const MeshLevel level : {MeshLevel::Mesh, MeshLevel::Polygon})
        CHECK(ParamsOf(ToolId::Slice, level, state) ==
              std::vector<ToolParam>{ToolParam::SliceAxis, ToolParam::SliceMode});
}

TEST_CASE("Chamfer says which of its controls the kernel has not built") {
    const edit::ElementTools state;
    const std::vector<edit::ToolField> fields = edit::FieldsOf(ToolId::Chamfer, MeshLevel::Edge, state);
    REQUIRE(fields.size() == 3);
    // The amount and Segments (CHF-7) are real; Open at an edge is §3.9's
    // unbuilt one, described so both hosts draw it disabled. Hiding it would be
    // a panel claiming the tool is simpler than it is.
    CHECK(fields[0].param == ToolParam::Amount);
    CHECK(fields[0].built);
    CHECK(fields[1].param == ToolParam::ChamferSegments);
    CHECK(fields[1].built);
    CHECK(fields[2].param == ToolParam::ChamferOpen);
    CHECK_FALSE(fields[2].built);
    // At a vertex Open is built, and Segments not asked: a vertex has no strip.
    const std::vector<edit::ToolField> vertex = edit::FieldsOf(ToolId::Chamfer, MeshLevel::Vertex, state);
    REQUIRE(vertex.size() == 2);
    CHECK(vertex[0].param == ToolParam::Amount);
    CHECK(vertex[1].param == ToolParam::ChamferOpen);
    CHECK(vertex[1].built);
    // And nothing else anywhere claims to be unbuilt.
    for (const ToolId tool : EveryTool())
        for (const MeshLevel level : kLevels)
            for (const edit::ToolField& field : edit::FieldsOf(tool, level, state))
                if (!field.built)
                    CHECK(tool == ToolId::Chamfer);
}

TEST_CASE("Only a gesture with an amount has an amount field") {
    const edit::ElementTools state;
    // A press has no amount to set: its fields are read before it runs, and an
    // Amount row would be a slider for a gesture that never opened.
    const std::set<ToolId> withAmount = {ToolId::Extrude, ToolId::ExtrudeBorder, ToolId::Inset,   ToolId::Hinge,
                                         ToolId::Chamfer, ToolId::Connect, ToolId::LoopCut, ToolId::LoopSegment,
                                         ToolId::Poke, ToolId::Relax, ToolId::SetFlow, ToolId::Conform,
                                         ToolId::Straighten, ToolId::SpaceEvenly, ToolId::Circularize,
                                         ToolId::Solidify};
    for (const ToolId tool : EveryTool())
        for (const MeshLevel level : kLevels) {
            const std::vector<ToolParam> params = ParamsOf(tool, level, state);
            const bool has = std::find(params.begin(), params.end(), ToolParam::Amount) != params.end();
            if (has)
                CHECK(withAmount.count(tool) == 1);
        }
    // To Quads is the re-plannable gesture with no amount (§5.4).
    const std::vector<ToolParam> join = ParamsOf(ToolId::ToQuads, MeshLevel::Mesh, state);
    CHECK(std::find(join.begin(), join.end(), ToolParam::Amount) == join.end());
}

TEST_CASE("Every field is drawable: a label, and a choice has choices") {
    const edit::ElementTools state;
    for (const ToolId tool : EveryTool())
        for (const MeshLevel level : kLevels)
            for (const edit::ToolField& field : edit::FieldsOf(tool, level, state)) {
                CHECK(field.label != nullptr);
                CHECK(field.param != ToolParam::None);
                if (field.kind == FieldKind::Choice)
                    CHECK(field.choices.size() >= 2);
                else
                    CHECK(field.choices.empty());
                // A bounded number needs its ends the right way round.
                if (field.kind == FieldKind::Int || field.kind == FieldKind::Float)
                    CHECK(field.high > field.low);
            }
}

TEST_CASE("Every level's panel list names tools that have something to show there") {
    const edit::ElementTools state;
    for (const MeshLevel level : kLevels) {
        const std::span<const ToolId> tools = edit::ToolsAt(level);
        CHECK_FALSE(tools.empty());
        for (const ToolId tool : tools) {
            CHECK(tool != ToolId::None);
            CHECK(edit::ToolHasFields(tool, level, state));
        }
        // No tool twice: it would draw its rows twice under two headings.
        const std::set<ToolId> unique(tools.begin(), tools.end());
        CHECK(unique.size() == tools.size());
    }
    // The levels' own tools, as §5.1's ribbon groups have them: Weld where
    // there are points or a border to weld, Slice where there are faces.
    const auto at = [&](MeshLevel level, ToolId tool) {
        const std::span<const ToolId> tools = edit::ToolsAt(level);
        return std::find(tools.begin(), tools.end(), tool) != tools.end();
    };
    CHECK(at(MeshLevel::Vertex, ToolId::Weld));
    CHECK(at(MeshLevel::Border, ToolId::Weld));
    CHECK_FALSE(at(MeshLevel::Polygon, ToolId::Weld));
    CHECK(at(MeshLevel::Edge, ToolId::Chamfer));
    CHECK(at(MeshLevel::Edge, ToolId::Divide));
    CHECK_FALSE(at(MeshLevel::Vertex, ToolId::Divide));
    CHECK(at(MeshLevel::Polygon, ToolId::Slice));
    CHECK(at(MeshLevel::Mesh, ToolId::Slice));
}

TEST_CASE("A running gesture maps to the tool whose controls it is") {
    CHECK(edit::ToolOf(edit::LiveTool::Extrude) == ToolId::Extrude);
    CHECK(edit::ToolOf(edit::LiveTool::ExtrudeBorder) == ToolId::ExtrudeBorder);
    CHECK(edit::ToolOf(edit::LiveTool::Inset) == ToolId::Inset);
    CHECK(edit::ToolOf(edit::LiveTool::Hinge) == ToolId::Hinge);
    CHECK(edit::ToolOf(edit::LiveTool::Chamfer) == ToolId::Chamfer);
    CHECK(edit::ToolOf(edit::LiveTool::Connect, MeshLevel::Polygon) == ToolId::LoopSegment);
    CHECK(edit::ToolOf(edit::LiveTool::Connect) == ToolId::Connect);
    CHECK(edit::ToolOf(edit::LiveTool::LoopCut) == ToolId::LoopCut);
    CHECK(edit::ToolOf(edit::LiveTool::ToQuads) == ToolId::ToQuads);
    // A cut has nothing to set, so it opens no caddy -- but it IS a tool that
    // is running, and naming it is what stops the panel offering the level's
    // other tools while a chain of clicks is still open.
    CHECK(edit::ToolOf(edit::LiveTool::Cut) == ToolId::Cut);
    const edit::ElementTools state;
    for (const MeshLevel level : kLevels)
        CHECK_FALSE(edit::ToolHasFields(ToolId::Cut, level, state));
    // A move has the gizmo instead of a tool.
    CHECK(edit::ToolOf(edit::LiveTool::Move) == ToolId::None);
}

TEST_CASE("Symmetrize's choices and the place its gizmo is at make a setting, and are read back from it") {
    // Somewhere no default is: moved, and turned off every axis.
    const auto turned = [](edit::SelectionFrame place) {
        place.origin = {1, 2, 3};
        for (Vector3f& axis : place.axis)
            axis = Vector3f{0.8f * axis.x - 0.6f * axis.y, 0.6f * axis.x + 0.8f * axis.y, axis.z};
        return place;
    };
    const auto near = [](const Vector3f& a, const Vector3f& b) { return (a - b).length() < 1e-5f; };
    for (u32 choice = 0; choice < 10; ++choice) {
        INFO("choice " << choice);
        edit::ElementTools tools;
        tools.symmetryRadial = choice > 6;
        tools.symmetryPlanes = tools.symmetryRadial ? 1 : choice;
        tools.symmetryAround = tools.symmetryRadial ? choice - 7 : 2;
        tools.symmetryFrom[choice % 3] = false;
        tools.symmetryCount = 5;
        tools.symmetryWeld = 1.5f;
        tools.symmetryUvs = 3;
        tools.symmetryBones = false;
        const edit::SelectionFrame place = turned(edit::SymmetryStart(tools, {}));
        const edit::SymmetrySetting setting = edit::SymmetryAt(tools, place, true);
        CHECK(setting.form.turns.has_value() == tools.symmetryRadial);
        CHECK(setting.axes == (tools.symmetryRadial ? std::vector<u32>{} : edit::SymmetryAxes(tools)));
        CHECK(setting.form.planes.size() == setting.axes.size());
        edit::ElementTools read;
        const edit::SelectionFrame at = edit::ReadSymmetry(read, setting, setting.form);
        CHECK(near(at.origin, place.origin));
        // How one plane is turned in itself is nothing it holds.
        for (u32 a = choice > 2 ? 0 : 2; a < 3; ++a)
            CHECK(near(at.axis[a], place.axis[a]));
        const edit::SymmetrySetting again = edit::SymmetryAt(read, at, true);
        CHECK(again.axes == setting.axes);
        CHECK(again.form.uvs == setting.form.uvs);
        CHECK(again.bones == setting.bones);
        CHECK(std::abs(again.weld - setting.weld) < 1e-6f);
        for (usize i = 0; i < setting.form.planes.size(); ++i)
            CHECK(near(again.form.planes[i].normal, setting.form.planes[i].normal));
        if (tools.symmetryRadial) {
            CHECK(again.form.turns->count == 5);
            CHECK(near(again.form.turns->axis, setting.form.turns->axis));
            CHECK(near(again.form.turns->start, setting.form.turns->start));
        }
    }
}

TEST_CASE("Live Symmetry keeps the side, or the wedge, that is being worked on") {
    edit::ElementTools tools;
    tools.symmetryPlanes = 3; // X and Y
    edit::SelectionFrame place = edit::SymmetryStart(tools, {});
    edit::KeepWhere(tools, place, {-3, 0.001f, 5}, 0.01f);
    CHECK_FALSE(tools.symmetryFrom[0]);
    CHECK(tools.symmetryFrom[1]); // on the plane: no side of it
    tools.symmetryRadial = true;
    tools.symmetryCount = 3;
    for (const Vector3f at : {Vector3f{1, 0.2f, 0}, Vector3f{-1, 0.3f, 2}, Vector3f{-0.1f, -2, 0}, Vector3f{1, -0.1f, 0}}) {
        place = edit::SymmetryStart(tools, {});
        edit::KeepWhere(tools, place, at, 0.01f);
        const edit::SymmetrySetting setting = edit::SymmetryAt(tools, place, true);
        for (const auto& side : edit::wem::geom::SymmetrySides(setting.form))
            CHECK((at - side.origin).dot(side.normal) > 0.0f);
        // Turned by whole parts: the seams are where they were.
        const f32 parts = std::atan2(place.axis[0].y, place.axis[0].x) / (3.14159265f / 3.0f);
        CHECK(std::abs(parts - std::round(parts)) < 1e-3f);
    }
}
