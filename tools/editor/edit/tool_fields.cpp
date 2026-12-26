#include "edit/tool_fields.h"

#include "edit/geometry_edits.h"
#include "edit/symmetry_tool.h"
#include "icon.h"

#include <iterator>

namespace whiteout::flakes::edit {

namespace {

// The choice lists, in value order. File-scope, so the spans a `ToolField`
// carries outlive the vector it was handed back in.
constexpr const char* kExtrudeTypes[] = {"edit.mesh.tool.extrude.group", "edit.mesh.tool.extrude.local",
                                         "edit.mesh.tool.extrude.polygon"};
constexpr const char* kInsetTypes[] = {"edit.mesh.tool.inset.group", "edit.mesh.tool.inset.polygon"};
/// The side of its edges Inset goes to, as `ElementTools::insetSide`.
constexpr const char* kInsetSides[] = {"edit.mesh.tool.inset.side.inside", "edit.mesh.tool.inset.side.outside",
                                       "edit.mesh.tool.inset.side.both"};
/// Where Extrude goes, as `ExtrudeAim`.
constexpr const char* kExtrudeAims[] = {
    "edit.mesh.tool.extrude.aim.normal", "edit.mesh.tool.extrude.aim.plus_x",  "edit.mesh.tool.extrude.aim.minus_x",
    "edit.mesh.tool.extrude.aim.plus_y", "edit.mesh.tool.extrude.aim.minus_y", "edit.mesh.tool.extrude.aim.plus_z",
    "edit.mesh.tool.extrude.aim.minus_z", "edit.mesh.circle.axis.placed"};
static_assert(std::size(kExtrudeAims) == static_cast<usize>(ExtrudeAim::Custom) + 1);
/// How Extrude's walls are mapped, as `ElementTools::extrudeWallUv`.
constexpr const char* kWallUvs[] = {"edit.mesh.tool.extrude.wall_uv.preserve", "edit.mesh.tool.extrude.wall_uv.extend",
                                    "edit.mesh.tool.extrude.wall_uv.strip", "edit.mesh.tool.extrude.wall_uv.project",
                                    "edit.mesh.tool.extrude.wall_uv.automatic"};
/// The Border and Edge levels' Extrude, as `ElementTools::edgeType` and
/// `edgeEnd`.
constexpr const char* kEdgeTypes[] = {"edit.mesh.tool.extrude.local", "edit.mesh.tool.extrude.group",
                                      "edit.mesh.tool.extrude.edge"};
constexpr const char* kEdgeEnds[] = {"edit.mesh.tool.extrude.end.open", "edit.mesh.tool.extrude.end.cap",
                                     "edit.mesh.tool.extrude.end.point"};
/// Project's axis, as `ElementTools::extrudeProjectAxis`.
constexpr const char* kProjectAxes[] = {"edit.mesh.tool.extrude.aim.x", "edit.mesh.tool.extrude.aim.y",
                                        "edit.mesh.tool.extrude.aim.z"};
constexpr const char* kSliceAxes[] = {"edit.mesh.tool.slice.x", "edit.mesh.tool.slice.y",
                                      "edit.mesh.tool.slice.z"};
constexpr const char* kSliceModes[] = {"edit.mesh.tool.slice.cut", "edit.mesh.tool.slice.split",
                                       "edit.mesh.tool.slice.remove"};
constexpr const char* kPlanes[] = {"edit.mesh.wheel.plane_x", "edit.mesh.wheel.plane_y",
                                   "edit.mesh.wheel.plane_z"};
/// Symmetrize's, as `ElementTools::symmetryRadial`, `symmetryPlanes` and
/// `symmetryUvs`.
constexpr const char* kSymmetryKinds[] = {"edit.mesh.tool.mirror", "edit.mesh.tool.symmetry.radial"};
constexpr const char* kSymmetryPlanes[] = {"edit.mesh.wheel.plane_x",          "edit.mesh.wheel.plane_y",
                                           "edit.mesh.wheel.plane_z",          "edit.mesh.tool.symmetry.planes.xy",
                                           "edit.mesh.tool.symmetry.planes.yz", "edit.mesh.tool.symmetry.planes.xz",
                                           "edit.mesh.tool.symmetry.planes.all"};
constexpr const char* kSymmetryFrom[] = {"edit.mesh.tool.symmetry.from_x", "edit.mesh.tool.symmetry.from_y",
                                         "edit.mesh.tool.symmetry.from_z"};
constexpr const char* kCopyUvs[] = {"edit.mesh.tool.symmetry.uvs.same", "edit.mesh.tool.symmetry.uvs.flip_u",
                                    "edit.mesh.tool.symmetry.uvs.flip_v", "edit.mesh.tool.symmetry.uvs.offset"};
/// Make Planar's, as `ElementTools::planarAxis`: the three axes, the plane
/// fitted to the selection, its faces' mean normal and the view (§3.17).
constexpr const char* kPlanarPlanes[] = {"edit.mesh.wheel.plane_x",   "edit.mesh.wheel.plane_y",
                                         "edit.mesh.wheel.plane_z",   "edit.mesh.wheel.plane_fit",
                                         "edit.mesh.wheel.plane_normal", "edit.mesh.wheel.plane_view"};
/// Where Make Planar's plane stands along its normal, as `planarThrough`.
constexpr const char* kPlanarThrough[] = {"edit.mesh.tool.mirror.pivot.selection", "edit.mesh.tool.planar.lowest",
                                          "edit.mesh.tool.planar.highest", "edit.mesh.tool.mirror.pivot.origin"};
constexpr const char* kDetachWays[] = {"edit.mesh.tool.detach.new", "edit.mesh.tool.detach.clone",
                                       "edit.mesh.tool.detach.element"};
/// Where Create puts what it makes (§3.16): a mesh of its own, or a shell in
/// the selected mesh. Only the second is a question at an element level, since
/// the Mesh level has no selected mesh to put a shell in.
constexpr const char* kPrimitiveWays[] = {"edit.mesh.tool.primitive.new_mesh",
                                          "edit.mesh.tool.primitive.shell"};
/// Where Mirror's plane starts, as `ElementTools::mirrorPivot`.
constexpr const char* kMirrorPivots[] = {"edit.mesh.tool.mirror.pivot.selection",
                                         "edit.mesh.tool.mirror.pivot.origin"};
/// Boolean's operations and where an operand's faces go, as `booleanOp` and
/// `booleanFaces` (EDIT_MODE_BOOLEAN_DESIGN.md §5.3).
constexpr const char* kBooleanOps[] = {"edit.mesh.tool.boolean.union", "edit.mesh.tool.boolean.intersect",
                                       "edit.mesh.tool.boolean.subtract"};
constexpr const char* kBooleanFaces[] = {"edit.mesh.tool.boolean.faces.auto", "edit.mesh.tool.boolean.faces.join",
                                         "edit.mesh.tool.boolean.faces.own"};

/// `ShapeTools`' choices.
constexpr const char* kRelaxKinds[] = {"edit.mesh.relax.smooth", "edit.mesh.relax.keep_volume",
                                       "edit.mesh.relax.along"};
constexpr const char* kConformWays[] = {"edit.mesh.conform.nearest", "edit.mesh.conform.normals",
                                        "edit.mesh.tool.extrude.aim.x", "edit.mesh.tool.extrude.aim.y",
                                        "edit.mesh.tool.extrude.aim.z"};
constexpr const char* kSolidifySides[] = {"edit.mesh.solidify.inward", "edit.mesh.solidify.both",
                                          "edit.mesh.solidify.outward"};
constexpr const char* kCircleAxes[] = {"edit.mesh.circle.axis.fit",    "edit.mesh.tool.extrude.aim.x",
                                       "edit.mesh.tool.extrude.aim.y", "edit.mesh.tool.extrude.aim.z",
                                       "edit.mesh.wheel.plane_view",   "edit.mesh.circle.axis.placed"};
constexpr const char* kCircleFits[] = {"edit.mesh.circle.fit.average", "edit.mesh.circle.fit.inside",
                                       "edit.mesh.circle.fit.outside"};
static_assert(std::size(kCircleAxes) == static_cast<usize>(CircleAxis::Count));
static_assert(std::size(kCircleFits) == static_cast<usize>(CircleFit::Count));
static_assert(std::size(kRelaxKinds) == static_cast<usize>(RelaxKind::Count));
static_assert(std::size(kConformWays) == static_cast<usize>(ConformWay::Count));
static_assert(std::size(kSolidifySides) == static_cast<usize>(SolidifySide::Count));

ToolField Amount(const char* label) {
    return {.param = ToolParam::Amount, .kind = FieldKind::Amount, .label = label};
}

/// The amount of a tool whose points go a share of the way (`ShapesByShare`).
ToolField Strength() {
    return {.param = ToolParam::Amount,
            .kind = FieldKind::Amount,
            .label = "edit.mesh.tool.planar.strength",
            .tip = "edit.mesh.shape.strength.tip",
            .format = "%.0f%%"};
}

ToolField Choice(ToolParam param, const char* label, std::span<const char* const> choices, bool replans) {
    return {.param = param, .kind = FieldKind::Choice, .label = label, .choices = choices, .replans = replans};
}

ToolField Int(ToolParam param, const char* label, f32 low, f32 high, bool replans, const char* tip = nullptr) {
    return {.param = param, .kind = FieldKind::Int, .label = label, .tip = tip, .low = low, .high = high,
            .replans = replans};
}

ToolField Bool(ToolParam param, const char* label, const char* tip, bool replans) {
    return {.param = param, .kind = FieldKind::Bool, .label = label, .tip = tip, .replans = replans};
}

/// A slider that re-plans the open gesture when it is let go.
ToolField Shape(ToolParam param, const char* label, f32 low, f32 high, const char* format,
                const char* tip = nullptr) {
    return {.param = param, .kind = FieldKind::Float, .label = label, .tip = tip, .low = low, .high = high,
            .format = format, .replans = true};
}

/// How far an Inset raises or sinks what it leaves inside.
ToolField InsetDepth(ToolParam param, const char* tip) {
    return {.param = param,
            .kind = FieldKind::Float,
            .label = "edit.mesh.tool.inset.depth",
            .tip = tip,
            .low = -100000.0f,
            .high = 100000.0f,
            .step = 0.01f,
            .replans = true};
}

/// The button both Extrudes pick their direction with.
ToolField ExtrudeDirection(ToolParam param) {
    ToolField aim = Choice(param, "edit.mesh.tool.extrude.aim", kExtrudeAims, true);
    aim.tip = "edit.mesh.tool.extrude.aim.tip";
    return aim;
}

ToolField PickDirection() {
    return {.param = ToolParam::ExtrudePick,
            .kind = FieldKind::Press,
            .label = "edit.mesh.tool.extrude.pick",
            .tip = "edit.mesh.tool.extrude.pick.tip"};
}

ToolField WallUvs(ToolParam param) {
    ToolField walls = Choice(param, "edit.mesh.tool.extrude.wall_uv", kWallUvs, true);
    walls.tip = "edit.mesh.tool.extrude.wall_uv.tip";
    return walls;
}

ToolField Passes(ToolParam param) {
    return Int(param, "edit.mesh.shape.passes", 1.0f, static_cast<f32>(kMostShapePasses), true, "edit.mesh.shape.passes.tip");
}

ToolField HoldBorders(ToolParam param) {
    return Bool(param, "edit.mesh.shape.hold", "edit.mesh.shape.hold.tip", true);
}

/// The segment count Connect and Loop Cut cut with: one field, two tools, so
/// they cannot drift apart.
ToolField ConnectSegments() {
    return Int(ToolParam::ConnectSegments, "edit.mesh.tool.connect.segments", 1.0f, 8.0f, true);
}

} // namespace

std::vector<ToolField> FieldsOf(ToolId tool, MeshLevel level, const ElementTools& tools) {
    switch (tool) {
    case ToolId::Extrude: {
        // Type first: it re-plans, and the amount it re-plans is read under it.
        std::vector<ToolField> fields = {
            Choice(ToolParam::ExtrudeType, "edit.mesh.tool.type", kExtrudeTypes, true),
            Amount("edit.mesh.tool.extrude.height"),
            Int(ToolParam::ExtrudeSegments, "edit.mesh.tool.connect.segments", 1.0f, 64.0f, true),
            Shape(ToolParam::ExtrudeTaper, "edit.display.taper", -0.95f, 4.0f, "%.2f"),
            Shape(ToolParam::ExtrudeTwist, "edit.field.twist", -720.0f, 720.0f, "%.0f\xC2\xB0"),
            Shape(ToolParam::ExtrudeBend, "edit.mesh.tool.extrude.bend", -180.0f, 180.0f, "%.0f\xC2\xB0"),
            ExtrudeDirection(ToolParam::ExtrudeAim), PickDirection()};
        // One direction has no corners to keep a thickness round.
        if (tools.extrudeType == ExtrudeKind::LocalNormal && tools.extrudeAim == ExtrudeAim::Normal)
            fields.push_back(Bool(ToolParam::ExtrudeEven, "edit.mesh.tool.extrude.even",
                                  "edit.mesh.tool.extrude.even.tip", true));
        fields.push_back(WallUvs(ToolParam::ExtrudeWallUv));
        if (tools.extrudeWallUv == 3)
            fields.push_back(
                Choice(ToolParam::ExtrudeProjectAxis, "edit.mesh.tool.extrude.project_axis", kProjectAxes, true));
        return fields;
    }
    case ToolId::ExtrudeBorder: {
        // A strip goes outward IN the surface unless it is turned out of it
        // (§3.8), so what the amount sets is a distance, never a height above
        // it. The Polygon level's extrude does lift along the normal, and keeps
        // the word.
        const bool ownWay = tools.edgeAim == ExtrudeAim::Normal;
        const bool point = tools.edgeEnd == 2;
        std::vector<ToolField> fields = {Choice(ToolParam::EdgeType, "edit.mesh.tool.type", kEdgeTypes, true),
                                         Amount("edit.mesh.tool.extrude.distance")};
        // A given direction is the way already: nothing is left to turn.
        if (ownWay)
            fields.push_back(Shape(ToolParam::EdgeAngle, "edit.mesh.tool.angle", -180.0f, 180.0f, "%.0f\xC2\xB0",
                                   "edit.mesh.tool.extrude.angle.tip"));
        fields.insert(fields.end(),
                      {Int(ToolParam::EdgeSegments, "edit.mesh.tool.connect.segments", 1.0f, 64.0f, true),
                       Shape(ToolParam::EdgeCurl, "edit.mesh.tool.extrude.curl", -360.0f, 360.0f, "%.0f\xC2\xB0",
                             "edit.mesh.tool.extrude.curl.tip"),
                       Shape(ToolParam::EdgeTaper, "edit.display.taper", -0.95f, 4.0f, "%.2f"),
                       Shape(ToolParam::EdgeTwist, "edit.field.twist", -720.0f, 720.0f, "%.0f\xC2\xB0"),
                       Shape(ToolParam::EdgeBend, "edit.mesh.tool.extrude.bend", -180.0f, 180.0f, "%.0f\xC2\xB0"),
                       ExtrudeDirection(ToolParam::EdgeAim),
                       PickDirection()});
        // A point has neither a far edge to keep even nor one to level.
        if (tools.edgeType == 0 && ownWay && !point)
            fields.push_back(Bool(ToolParam::EdgeEven, "edit.mesh.tool.extrude.even_width",
                                  "edit.mesh.tool.extrude.even_width.tip", true));
        if (!point)
            fields.push_back(Bool(ToolParam::EdgeLevel, "edit.mesh.tool.extrude.level",
                                  "edit.mesh.tool.extrude.level.tip", true));
        ToolField end = Choice(ToolParam::EdgeEnd, "edit.mesh.tool.extrude.end", kEdgeEnds, true);
        end.tip = "edit.mesh.tool.extrude.end.tip";
        fields.push_back(end);
        fields.push_back(WallUvs(ToolParam::EdgeWallUv));
        if (tools.edgeWallUv == 3)
            fields.push_back(
                Choice(ToolParam::EdgeProjectAxis, "edit.mesh.tool.extrude.project_axis", kProjectAxes, true));
        return fields;
    }
    case ToolId::Inset: {
        const ToolField even =
            Bool(ToolParam::InsetEven, "edit.mesh.tool.inset.even", "edit.mesh.tool.inset.even.tip", true);
        const ToolField relative = Bool(ToolParam::InsetRelative, "edit.mesh.tool.inset.relative",
                                        "edit.mesh.tool.inset.relative.tip", true);
        const ToolField clamp =
            Bool(ToolParam::InsetClamp, "edit.mesh.tool.inset.clamp", "edit.mesh.tool.inset.clamp.tip", true);
        if (level != MeshLevel::Polygon) {
            std::vector<ToolField> fields = {
                Amount("edit.mesh.tool.inset.amount"),
                Int(ToolParam::InsetRows, "edit.mesh.tool.connect.segments", 1.0f, 64.0f, true),
                InsetDepth(ToolParam::InsetEdgeDepth, "edit.mesh.tool.inset.edge_depth.tip"), even, relative, clamp};
            // A border has polygons on one side alone.
            if (level == MeshLevel::Edge) {
                ToolField side = Choice(ToolParam::InsetSide, "edit.mesh.tool.inset.side", kInsetSides, true);
                side.tip = "edit.mesh.tool.inset.side.tip";
                fields.insert(fields.begin(), side);
            }
            return fields;
        }
        std::vector<ToolField> fields = {Choice(ToolParam::InsetType, "edit.mesh.tool.type", kInsetTypes, true),
                                         Amount("edit.mesh.tool.inset.amount"),
                                         InsetDepth(ToolParam::InsetDepth, "edit.mesh.tool.inset.depth.tip"), even,
                                         relative};
        // An outset is one ring round the group: a polygon on its own has none.
        const bool outset = tools.insetOutset && tools.insetType == InsetKind::Group;
        if (tools.insetType == InsetKind::Group)
            fields.push_back(
                Bool(ToolParam::InsetOutset, "edit.mesh.tool.inset.outset", "edit.mesh.tool.inset.outset.tip", true));
        // An outset never runs along a hole, nor rounds what it keeps the size of.
        if (!outset)
            fields.push_back(Bool(ToolParam::InsetKeepBorders, "edit.mesh.tool.inset.keep_borders",
                                  "edit.mesh.tool.inset.keep_borders.tip", true));
        fields.push_back(clamp);
        if (!outset)
            fields.push_back(Int(ToolParam::InsetCorners, "edit.mesh.tool.inset.corners", 0.0f, 16.0f, true,
                                 "edit.mesh.tool.inset.corners.tip"));
        return fields;
    }
    case ToolId::Hinge:
        // One amount, and it is an angle in degrees (§3.8): a tenth of one is
        // as fine as a hand sets it, where a height shows thousandths.
        return {{.param = ToolParam::Amount,
                 .kind = FieldKind::Amount,
                 .label = "edit.mesh.tool.angle",
                 .format = "%.1f"}};
    case ToolId::Chamfer:
        // A vertex is cut off with a polygon or, Open, a hole (3ds Max's).
        if (level == MeshLevel::Vertex)
            return {Amount("edit.mesh.tool.chamfer.amount"),
                    Bool(ToolParam::ChamferOpen, "edit.mesh.tool.chamfer.open", "edit.mesh.tool.chamfer.open.tip",
                         true)};
        // At an edge Segments cuts the strip across (CHF-7); Open is §3.9's
        // unbuilt one, described so the caddy and the panel both say so.
        return {Amount("edit.mesh.tool.chamfer.amount"),
                {.param = ToolParam::ChamferSegments,
                 .kind = FieldKind::Int,
                 .label = "edit.mesh.tool.chamfer.segments",
                 .low = 1.0f,
                 .high = 8.0f,
                 .replans = true},
                {.param = ToolParam::ChamferOpen,
                 .kind = FieldKind::Bool,
                 .label = "edit.mesh.tool.chamfer.open",
                 .built = false}};
    case ToolId::Connect:
        // At the Vertex level Connect joins the selected vertices and has no
        // slide; at the Edge level it cuts loops that slide (§3.14).
        if (level == MeshLevel::Edge)
            return {ConnectSegments(), Amount("edit.mesh.tool.connect.slide")};
        return {ConnectSegments()};
    case ToolId::LoopSegment:
    case ToolId::LoopCut:
        return {ConnectSegments(), Amount("edit.mesh.tool.connect.slide")};
    case ToolId::ToQuads:
        return {{.param = ToolParam::JoinFaceAngle,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.face_angle",
                 .low = 0.0f,
                 .high = 180.0f,
                 .replans = true},
                {.param = ToolParam::JoinShapeAngle,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.shape_angle",
                 .low = 0.0f,
                 .high = 180.0f,
                 .replans = true},
                Bool(ToolParam::JoinFlagged, "edit.mesh.tool.flagged_edges",
                     "edit.mesh.tool.flagged_edges.tip", true)};
    case ToolId::ToPolygons:
        return {{.param = ToolParam::DissolveAngle,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.angle",
                 .low = 0.0f,
                 .high = 90.0f,
                 .format = "%.1f",
                 .replans = true},
                Bool(ToolParam::DissolveFlagged, "edit.mesh.tool.flagged_edges",
                     "edit.mesh.tool.flagged_edges.tip", true)};
    case ToolId::Weld:
        // A distance in the model's own units: a drag, not a slider, because
        // 0 to 1000 is no scale to aim on.
        return {{.param = ToolParam::WeldThreshold,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.weld.threshold",
                 .low = 0.0f,
                 .high = 1000.0f,
                 .step = 0.01f}};
    case ToolId::Remove:
        return {Bool(ToolParam::CleanVertices, "edit.mesh.tool.clean_vertices",
                     "edit.mesh.tool.clean_vertices.tip", false)};
    case ToolId::Divide:
        return {Int(ToolParam::DivideSegments, "edit.mesh.tool.divide.segments", 2.0f, 8.0f, false)};
    case ToolId::Slice: {
        std::vector<ToolField> fields;
        // The axis is where the plane starts, through the selection; at an
        // element level the gizmo moves and turns it from there. The Mesh level
        // presses at once, with no viewport to place one in (§4.2).
        fields.push_back(Choice(ToolParam::SliceAxis, "edit.mesh.tool.slice.axis", kSliceAxes, true));
        fields.push_back(Choice(ToolParam::SliceMode, "edit.mesh.tool.slice", kSliceModes, true));
        // Which half is kept is only a question when one is thrown away.
        if (tools.sliceMode == 2)
            fields.push_back(Bool(ToolParam::SliceKeep, "edit.mesh.tool.slice.keep", nullptr, true));
        return fields;
    }
    case ToolId::Symmetrize:
    case ToolId::Symmetry: {
        // What it is made of and the pivot place it, as Mirror's do; the gizmo
        // moves it from there.
        std::vector<ToolField> fields = {
            Choice(ToolParam::SymmetryRadial, "edit.mesh.tool.type", kSymmetryKinds, true)};
        const ToolField pivot = Choice(ToolParam::SymmetryPivot, "edit.mesh.tool.mirror.pivot", kMirrorPivots, true);
        if (tools.symmetryRadial) {
            fields.push_back(Choice(ToolParam::SymmetryAround, "edit.mesh.tool.symmetry.around", kProjectAxes, true));
            fields.push_back(pivot);
            fields.push_back(Int(ToolParam::SymmetryCount, "edit.mesh.tool.symmetry.count", 2.0f, 64.0f, true,
                                 "edit.mesh.tool.symmetry.count.tip"));
            // Live Symmetry's always are (`SymmetryAt`).
            if (tool == ToolId::Symmetrize)
                fields.push_back(Bool(ToolParam::SymmetryWedges, "edit.mesh.tool.symmetry.wedges",
                                      "edit.mesh.tool.symmetry.wedges.tip", true));
        } else {
            fields.push_back(Choice(ToolParam::SymmetryPlanes, "edit.mesh.tool.plane", kSymmetryPlanes, true));
            fields.push_back(pivot);
            const std::vector<u32> axes = SymmetryAxes(tools);
            for (const u32 axis : axes)
                fields.push_back(Bool(static_cast<ToolParam>(static_cast<u32>(ToolParam::SymmetryFromX) + axis),
                                      axes.size() == 1 ? "edit.mesh.wheel.mirror_side" : kSymmetryFrom[axis], nullptr,
                                      true));
        }
        ToolField weld = Shape(ToolParam::SymmetryWeld, "edit.mesh.tool.symmetry.weld", 0.0f, 5.0f, "%.2f%%");
        weld.tip = "edit.mesh.tool.symmetry.weld.tip";
        fields.push_back(weld);
        ToolField uvs = Choice(ToolParam::SymmetryUvs, "edit.mesh.tool.symmetry.uvs", kCopyUvs, true);
        uvs.tip = "edit.mesh.tool.symmetry.uvs.tip";
        fields.push_back(uvs);
        // A wedge turned round stays on its own bones.
        if (!tools.symmetryRadial)
            fields.push_back(Bool(ToolParam::SymmetryBones, "edit.mesh.tool.mirror.bones",
                                  "edit.mesh.tool.symmetry.bones.tip", true));
        return fields;
    }
    case ToolId::MakePlanar: {
        // Which way the plane faces and where it stands place it; the gizmo
        // moves it from there. The strength is read at Apply.
        ToolField through = Choice(ToolParam::PlanarThrough, "edit.mesh.tool.planar.through", kPlanarThrough, true);
        through.tip = "edit.mesh.tool.planar.through.tip";
        return {Choice(ToolParam::PlanarAxis, "edit.mesh.tool.plane", kPlanarPlanes, true), through,
                Bool(ToolParam::PlanarEachPart, "edit.mesh.tool.planar.each_part",
                     "edit.mesh.tool.planar.each_part.tip", true),
                {.param = ToolParam::PlanarStrength,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.planar.strength",
                 .tip = "edit.mesh.tool.planar.strength.tip",
                 .low = 1.0f,
                 .high = 100.0f,
                 .format = "%.0f%%"}};
    }
    case ToolId::Detach:
        return {Choice(ToolParam::DetachTo, "edit.mesh.tool.detach.to", kDetachWays, false)};
    case ToolId::Primitive: {
        // Size per axis, as the shape's own `size` is: a drag lays out the base
        // and the height is its own number (§3.16, UX §7.6).
        std::vector<ToolField> fields = {{.param = ToolParam::PrimitiveSize,
                                          .kind = FieldKind::Float3,
                                          .label = "edit.mesh.tool.primitive.size",
                                          .tip = "edit.mesh.tool.primitive.size.tip",
                                          .low = 0.01f,
                                          .high = 10000.0f,
                                          .step = 0.1f,
                                          .format = "%.2f",
                                          .replans = true},
                                         Int(ToolParam::PrimitiveSides, "edit.mesh.tool.primitive.sides",
                                             3.0f, 64.0f, true, "edit.mesh.tool.primitive.sides.tip"),
                                         Int(ToolParam::PrimitiveSegments,
                                             "edit.mesh.tool.primitive.segments", 1.0f, 32.0f, true,
                                             "edit.mesh.tool.primitive.segments.tip")};
        // A shell goes into the selected mesh, and the Mesh level has none.
        if (level != MeshLevel::Mesh)
            fields.push_back(
                Choice(ToolParam::PrimitiveTo, "edit.mesh.tool.primitive.to", kPrimitiveWays, false));
        return fields;
    }
    case ToolId::ControlGizmo:
        // A new count is a new lattice, fitted again at rest: 3ds Max's Set
        // Number of Points does the same.
        return {{.param = ToolParam::LatticeDivisions,
                 .kind = FieldKind::Int3,
                 .label = "edit.mesh.tool.lattice.divisions",
                 .tip = "edit.mesh.tool.lattice.divisions.tip",
                 .low = 1.0f,
                 .high = 12.0f,
                 .replans = true},
                {.param = ToolParam::LatticeReset,
                 .kind = FieldKind::Press,
                 .label = "edit.mesh.tool.lattice.reset",
                 .tip = "edit.mesh.tool.lattice.reset.tip"}};
    case ToolId::Mirror:
        // The axis and the pivot place the plane; the gizmo moves it from there.
        return {Choice(ToolParam::MirrorAxis, "edit.mesh.tool.plane", kPlanes, true),
                Choice(ToolParam::MirrorPivot, "edit.mesh.tool.mirror.pivot", kMirrorPivots, true),
                Bool(ToolParam::MirrorCopy, "edit.mesh.tool.mirror.copy", "edit.mesh.tool.mirror.copy.tip", false),
                Bool(ToolParam::MirrorBones, "edit.mesh.tool.mirror.bones", "edit.mesh.tool.mirror.bones.tip",
                     false)};
    case ToolId::Boolean: {
        // Every row re-plans: the preview is the result, worked out again.
        ToolField faces = Choice(ToolParam::BooleanFaces, "edit.mesh.tool.boolean.faces", kBooleanFaces, true);
        faces.tip = "edit.mesh.tool.boolean.faces.tip";
        std::vector<ToolField> fields = {Choice(ToolParam::BooleanOp, "edit.mesh.tool.boolean.op", kBooleanOps, true),
                                         faces};
        // A union has no inside to close.
        if (tools.booleanOp != 0)
            fields.push_back(Bool(ToolParam::BooleanCloseCut, "edit.mesh.tool.boolean.close_cut",
                                  "edit.mesh.tool.boolean.close_cut.tip", true));
        fields.push_back(Bool(ToolParam::BooleanKeepOperands, "edit.mesh.tool.boolean.keep",
                              "edit.mesh.tool.boolean.keep.tip", true));
        return fields;
    }
    // The construction tools draw their result from these each frame, so none
    // of them re-plans a gesture.
    case ToolId::Bridge: {
        std::vector<ToolField> fields = {
            Int(ToolParam::BridgeSegments, "edit.mesh.tool.connect.segments", 1.0f, 64.0f, false),
            Int(ToolParam::BridgeTwist, "edit.field.twist", -32.0f, 32.0f, false,
                level == MeshLevel::Edge ? "edit.mesh.tool.bridge_edge.twist.tip" : "edit.mesh.tool.bridge.twist.tip")};
        // A taper bends the rings between the ends, and one segment has none.
        if (tools.bridgeSegments > 1)
            fields.push_back({.param = ToolParam::BridgeTaper,
                              .kind = FieldKind::Float,
                              .label = "edit.display.taper",
                              .low = -0.95f,
                              .high = 2.0f,
                              .format = "%.2f"});
        return fields;
    }
    case ToolId::Bevel:
        return {{.param = ToolParam::BevelHeight,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.extrude.height",
                 .low = -100000.0f,
                 .high = 100000.0f,
                 .step = 0.01f},
                {.param = ToolParam::BevelOutline,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.inset",
                 .low = 0.0f,
                 .high = 100000.0f,
                 .step = 0.01f}};
    case ToolId::Array:
        return {Int(ToolParam::ArrayCount, "viewport.weights.count", 2.0f, 128.0f, false,
                    "edit.mesh.tool.array.count.tip"),
                {.param = ToolParam::ArrayOffset,
                 .kind = FieldKind::Float3,
                 .label = "edit.panel.offset",
                 .low = -100000.0f,
                 .high = 100000.0f,
                 .step = 0.1f,
                 .format = "%.2f"},
                {.param = ToolParam::ArrayRotation,
                 .kind = FieldKind::Float,
                 .label = "edit.panel.rotation",
                 .low = -360.0f,
                 .high = 360.0f,
                 .format = "%.1f\xC2\xB0 Z"},
                {.param = ToolParam::ArrayScale,
                 .kind = FieldKind::Float,
                 .label = "edit.panel.scale",
                 .low = 0.01f,
                 .high = 10.0f,
                 .step = 0.01f,
                 .format = "%.2f"},
                Choice(ToolParam::ArrayPivot, "edit.mesh.tool.mirror.pivot", kMirrorPivots, false)};
    case ToolId::GridFill:
        return {Int(ToolParam::GridSpan, "edit.panel.width", 1.0f, 64.0f, false),
                Int(ToolParam::GridOffset, "edit.panel.offset", -64.0f, 64.0f, false,
                    "edit.mesh.tool.grid_fill.offset.tip")};
    case ToolId::Stitch:
        return {{.param = ToolParam::StitchMeet,
                 .kind = FieldKind::Float,
                 .label = "edit.mesh.tool.stitch.meet",
                 .tip = "edit.mesh.tool.stitch.meet.tip",
                 .low = 0.0f,
                 .high = 1.0f,
                 .format = "%.2f"}};
    // The spike: its height, then Extrude's shape, whose taper and twist need
    // rows to show; the offset is where the click on the polygon put the tip.
    case ToolId::Poke: {
        ToolField taper = Shape(ToolParam::PokeTaper, "edit.display.taper", -0.95f, 4.0f, "%.2f");
        taper.tip = "edit.mesh.tool.poke.taper.tip";
        return {Amount("edit.mesh.tool.extrude.height"),
                Int(ToolParam::PokeSegments, "edit.mesh.tool.connect.segments", 1.0f, 64.0f, true),
                taper,
                Shape(ToolParam::PokeTwist, "edit.field.twist", -720.0f, 720.0f, "%.0f\xC2\xB0"),
                Shape(ToolParam::PokeBend, "edit.mesh.tool.extrude.bend", -180.0f, 180.0f, "%.0f\xC2\xB0"),
                {.param = ToolParam::PokeOffset,
                 .kind = FieldKind::Float3,
                 .label = "edit.panel.offset",
                 .tip = "edit.mesh.tool.poke.offset.tip",
                 .low = -100000.0f,
                 .high = 100000.0f,
                 .step = 0.01f,
                 .format = "%.2f",
                 .replans = true}};
    }
    case ToolId::Relax: {
        ToolField kind = Choice(ToolParam::RelaxKind, "edit.mesh.relax.kind", kRelaxKinds, true);
        kind.tip = "edit.mesh.relax.kind.tip";
        std::vector<ToolField> fields = {Strength(), Passes(ToolParam::RelaxPasses), kind};
        // The Border level's own points are all on one.
        if (level != MeshLevel::Border)
            fields.push_back(HoldBorders(ToolParam::RelaxHold));
        return fields;
    }
    case ToolId::SetFlow:
        return {Strength(), Passes(ToolParam::FlowPasses), HoldBorders(ToolParam::FlowHold)};
    case ToolId::Conform: {
        ToolField way = Choice(ToolParam::ConformWay, "edit.mesh.conform.way", kConformWays, true);
        way.tip = "edit.mesh.conform.way.tip";
        return {Strength(),
                way,
                {.param = ToolParam::ConformOffset,
                 .kind = FieldKind::Float,
                 .label = "edit.panel.offset",
                 .tip = "edit.mesh.conform.offset.tip",
                 .low = -100000.0f,
                 .high = 100000.0f,
                 .step = 0.01f,
                 .replans = true},
                {.param = ToolParam::ConformPick,
                 .kind = FieldKind::Press,
                 .label = "edit.mesh.conform.pick",
                 .tip = "edit.mesh.conform.pick.tip"}};
    }
    case ToolId::Straighten:
        return {Strength(),
                Bool(ToolParam::StraightenEven, "edit.mesh.straighten.even", "edit.mesh.straighten.even.tip", true)};
    case ToolId::SpaceEvenly:
        return {Strength()};
    case ToolId::Circularize: {
        ToolField radius = Amount("edit.panel.radius");
        radius.tip = "edit.mesh.circle.radius.tip";
        ToolField axis = Choice(ToolParam::CircleAxis, "edit.mesh.circle.axis", kCircleAxes, true);
        axis.tip = "edit.mesh.circle.axis.tip";
        ToolField fit = Choice(ToolParam::CircleFit, "edit.mesh.circle.fit", kCircleFits, true);
        fit.tip = "edit.mesh.circle.fit.tip";
        std::vector<ToolField> fields = {axis,
                                         {.param = ToolParam::CirclePick,
                                          .kind = FieldKind::Press,
                                          .label = "edit.mesh.circle.pick",
                                          .tip = "edit.mesh.circle.pick.tip"},
                                         radius,
                                         fit};
        // One circle has nothing to share.
        if (tools.shape.circleCount > 1) {
            fields.push_back(Bool(ToolParam::CircleOneAxis, "edit.mesh.circle.one_axis",
                                  "edit.mesh.circle.one_axis.tip", true));
            fields.push_back(Bool(ToolParam::CircleOneRadius, "edit.mesh.circle.one_radius",
                                  "edit.mesh.circle.one_radius.tip", true));
        }
        fields.push_back(Shape(ToolParam::CircleStrength, "edit.mesh.tool.planar.strength", 0.0f, 100.0f, "%.0f%%",
                               "edit.mesh.shape.strength.tip"));
        fields.push_back(Shape(ToolParam::CircleRotation, "edit.panel.rotation", -180.0f, 180.0f, "%.0f\xC2\xB0",
                               "edit.mesh.circle.rotation.tip"));
        fields.push_back(Bool(ToolParam::CircleFlatten, "edit.mesh.flatten", "edit.mesh.circle.flatten.tip", true));
        fields.push_back(Bool(ToolParam::CircleEven, "edit.mesh.circle.even", "edit.mesh.circle.even.tip", true));
        fields.push_back({.param = ToolParam::CircleReset,
                          .kind = FieldKind::Press,
                          .label = "edit.mesh.circle.reset",
                          .tip = "edit.mesh.circle.reset.tip"});
        return fields;
    }
    case ToolId::Solidify: {
        ToolField thickness = Amount("fracture.thickness");
        thickness.tip = "edit.mesh.solidify.thickness.tip";
        ToolField side = Choice(ToolParam::SolidifySide, "edit.mesh.tool.inset.side", kSolidifySides, true);
        side.tip = "edit.mesh.solidify.side.tip";
        return {thickness, side,
                Bool(ToolParam::SolidifyEven, "edit.mesh.solidify.even", "edit.mesh.solidify.even.tip", true)};
    }
    // Nothing to set: a press, or a tool whose whole answer is where it was
    // clicked. These have steps and a name and never a caddy (§3).
    case ToolId::Cut:
    case ToolId::TargetWeld:
    case ToolId::Turn:
    case ToolId::EditTriangulation:
    case ToolId::InsertVertex:
    case ToolId::Cap:
    case ToolId::Flip:
    case ToolId::Delete:
    case ToolId::Collapse:
    case ToolId::Duplicate:
    case ToolId::CreatePolygon:
    case ToolId::Retriangulate:
    case ToolId::Triangulate:
    case ToolId::Hard:
    case ToolId::Soft:
    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return {};
}

bool ToolHasFields(ToolId tool, MeshLevel level, const ElementTools& tools) {
    return !FieldsOf(tool, level, tools).empty();
}

std::span<const ToolId> ToolsAt(MeshLevel level) {
    // What the panel used to draw by hand at each level, now said once. A tool
    // whose only field is the amount is here too: it contributes nothing until
    // it runs, and leaving it out would mean two lists to keep in step.
    static constexpr ToolId kMesh[] = {ToolId::Slice};
    static constexpr ToolId kVertex[] = {ToolId::Weld, ToolId::Remove, ToolId::Connect, ToolId::Chamfer};
    static constexpr ToolId kEdge[] = {ToolId::Chamfer, ToolId::Connect, ToolId::Divide, ToolId::Remove};
    static constexpr ToolId kBorder[] = {ToolId::Weld};
    static constexpr ToolId kPolygon[] = {ToolId::Extrude, ToolId::Inset, ToolId::Slice, ToolId::LoopSegment};
    switch (level) {
    case MeshLevel::Mesh:
        return kMesh;
    case MeshLevel::Vertex:
        return kVertex;
    case MeshLevel::Edge:
        return kEdge;
    case MeshLevel::Border:
        return kBorder;
    case MeshLevel::Polygon:
        return kPolygon;
    }
    return {};
}

const char* ToolNameKey(ToolId tool) {
    switch (tool) {
    case ToolId::Extrude:
    case ToolId::ExtrudeBorder:
        return "edit.mesh.tool.extrude";
    case ToolId::Inset:
        return "edit.mesh.tool.inset";
    case ToolId::Hinge:
        return "edit.mesh.tool.hinge";
    case ToolId::Chamfer:
        return "edit.mesh.tool.chamfer";
    case ToolId::Connect:
        return "edit.mesh.tool.connect";
    case ToolId::LoopSegment:
        return "edit.mesh.tool.loop_segment";
    case ToolId::LoopCut:
        return "edit.mesh.tool.loop_cut";
    case ToolId::ToQuads:
        return "edit.mesh.tool.to_quads";
    case ToolId::Weld:
        return "edit.mesh.tool.weld";
    case ToolId::Remove:
        return "edit.mesh.tool.remove";
    case ToolId::Divide:
        return "edit.mesh.tool.divide";
    case ToolId::Slice:
        return "edit.mesh.tool.slice";
    case ToolId::Symmetrize:
        return "edit.mesh.tool.symmetrize";
    case ToolId::Symmetry:
        return "edit.mesh.tool.symmetry";
    case ToolId::MakePlanar:
        return "edit.mesh.tool.make_planar";
    case ToolId::ToPolygons:
        return "edit.mesh.tool.to_polygons";
    case ToolId::Detach:
        return "edit.mesh.tool.detach";
    case ToolId::Primitive:
        return "edit.mesh.tool.primitive";
    case ToolId::ControlGizmo:
        return "edit.mesh.tool.lattice";
    case ToolId::Mirror:
        return "edit.mesh.tool.mirror";
    case ToolId::Boolean:
        return "edit.mesh.tool.boolean";
    case ToolId::Cut:
        return "edit.mesh.tool.cut";
    case ToolId::TargetWeld:
        return "edit.mesh.tool.target_weld";
    case ToolId::Turn:
        return "edit.mesh.tool.turn";
    case ToolId::EditTriangulation:
        return "edit.mesh.tool.edit_triangulation";
    case ToolId::InsertVertex:
        return "edit.mesh.tool.insert_vertex";
    case ToolId::Bridge:
        return "edit.mesh.tool.bridge";
    case ToolId::Bevel:
        return "edit.mesh.tool.bevel";
    case ToolId::Array:
        return "edit.mesh.tool.array";
    case ToolId::GridFill:
        return "edit.mesh.tool.grid_fill";
    case ToolId::Stitch:
        return "edit.mesh.tool.stitch";
    case ToolId::Poke:
        return "edit.mesh.tool.poke";
    case ToolId::Relax:
        return "edit.mesh.tool.relax";
    case ToolId::SetFlow:
        return "edit.mesh.tool.flow";
    case ToolId::Conform:
        return "edit.mesh.tool.conform";
    case ToolId::Straighten:
        return "edit.mesh.tool.straighten";
    case ToolId::SpaceEvenly:
        return "edit.mesh.tool.space_evenly";
    case ToolId::Circularize:
        return "edit.mesh.tool.circularize";
    case ToolId::Solidify:
        return "edit.mesh.tool.solidify";
    case ToolId::Cap:
        return "edit.mesh.tool.cap";
    case ToolId::Flip:
        return "edit.mesh.tool.flip";
    case ToolId::Delete:
        return "edit.mesh.tool.delete";
    case ToolId::Collapse:
        return "edit.mesh.tool.collapse";
    case ToolId::Duplicate:
        return "edit.mesh.tool.duplicate";
    case ToolId::CreatePolygon:
        return "edit.mesh.tool.create_polygon";
    case ToolId::Retriangulate:
        return "edit.mesh.tool.retriangulate";
    case ToolId::Triangulate:
        return "edit.mesh.tool.triangulate";
    case ToolId::Hard:
        return "edit.mesh.tool.hard";
    case ToolId::Soft:
        return "edit.mesh.tool.soft";
    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return "edit.mesh.section.tool";
}

ui::Icon ToolIcon(ToolId tool) {
    switch (tool) {
    case ToolId::Extrude:
    case ToolId::ExtrudeBorder:
        return ui::Icon::Extrude;
    case ToolId::Inset:
        return ui::Icon::Inset;
    case ToolId::Hinge:
        return ui::Icon::Hinge;
    case ToolId::Chamfer:
        return ui::Icon::Chamfer;
    case ToolId::Connect:
        return ui::Icon::Connect;
    case ToolId::LoopCut:
        return ui::Icon::LoopCut;
    case ToolId::ToQuads:
        return ui::Icon::ToQuads;
    case ToolId::Weld:
        return ui::Icon::Weld;
    case ToolId::Remove:
        return ui::Icon::Remove;
    case ToolId::Divide:
        return ui::Icon::Divide;
    case ToolId::Slice:
        return ui::Icon::Slice;
    case ToolId::Symmetrize:
        return ui::Icon::Symmetrize;
    case ToolId::Symmetry:
        return ui::Icon::Symmetry;
    case ToolId::MakePlanar:
        return ui::Icon::MakePlanar;
    case ToolId::ToPolygons:
        return ui::Icon::ToPolygons;
    case ToolId::Detach:
        return ui::Icon::Detach;
    case ToolId::Primitive:
        return ui::Icon::Primitive;
    case ToolId::ControlGizmo:
        return ui::Icon::Lattice;
    case ToolId::Mirror:
        return ui::Icon::Mirror;
    case ToolId::Boolean:
        return ui::Icon::BooleanSubtract;
    case ToolId::Bridge:
        return ui::Icon::Bridge;
    case ToolId::Bevel:
        return ui::Icon::Bevel;
    case ToolId::Array:
        return ui::Icon::Array;
    case ToolId::GridFill:
        return ui::Icon::GridFill;
    case ToolId::Stitch:
        return ui::Icon::Stitch;
    case ToolId::Poke:
        return ui::Icon::Poke;
    case ToolId::Relax:
        return ui::Icon::Smooth;
    case ToolId::SetFlow:
        return ui::Icon::Flow;
    case ToolId::Conform:
        return ui::Icon::Conform;
    case ToolId::Straighten:
        return ui::Icon::Straighten;
    case ToolId::SpaceEvenly:
        return ui::Icon::SpaceEvenly;
    case ToolId::Circularize:
        return ui::Icon::Circularize;
    case ToolId::Solidify:
        return ui::Icon::Solidify;
    case ToolId::Cut:
        return ui::Icon::Cut;
    case ToolId::TargetWeld:
        return ui::Icon::TargetWeld;
    case ToolId::Turn:
        return ui::Icon::Turn;
    case ToolId::EditTriangulation:
        return ui::Icon::EditTriangulation;
    case ToolId::InsertVertex:
        return ui::Icon::InsertVertex;
    case ToolId::Cap:
        return ui::Icon::Cap;
    case ToolId::Flip:
        return ui::Icon::Flip;
    case ToolId::Delete:
        return ui::Icon::Delete;
    case ToolId::Collapse:
        return ui::Icon::Collapse;
    case ToolId::Duplicate:
        return ui::Icon::Duplicate;
    case ToolId::CreatePolygon:
        return ui::Icon::CreatePolygon;
    case ToolId::Retriangulate:
        return ui::Icon::Retriangulate;
    case ToolId::Triangulate:
        return ui::Icon::Triangulate;
    case ToolId::Hard:
        return ui::Icon::Hard;
    case ToolId::Soft:
        return ui::Icon::Soft;
    case ToolId::LoopSegment:
        return ui::Icon::LoopSegment;
    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return ui::Icon::None;
}

const char* ToolTipKey(ToolId tool, MeshLevel level) {
    switch (tool) {
    case ToolId::ExtrudeBorder:
        return level == MeshLevel::Edge ? "edit.mesh.tool.extrude_edge.tip" : "edit.mesh.tool.extrude_border.tip";
    case ToolId::TargetWeld:
        return level == MeshLevel::Border ? "edit.mesh.tool.target_weld_edge.tip" : "edit.mesh.tool.target_weld.tip";
    case ToolId::Extrude:
        return "edit.mesh.tool.extrude.tip";
    case ToolId::Inset:
        return level == MeshLevel::Polygon ? "edit.mesh.tool.inset.tip"
               : level == MeshLevel::Border ? "edit.mesh.tool.inset_border.tip"
                                            : "edit.mesh.tool.inset_edge.tip";
    case ToolId::Hinge:
        return "edit.mesh.tool.hinge.tip";
    case ToolId::Chamfer:
        return level == MeshLevel::Vertex ? "edit.mesh.tool.chamfer_vertex.tip" : "edit.mesh.tool.chamfer.tip";
    case ToolId::Connect:
        return "edit.mesh.tool.connect.tip";
    case ToolId::LoopSegment:
        return "edit.mesh.tool.loop_segment.tip";
    case ToolId::LoopCut:
        return "edit.mesh.tool.loop_cut.tip";
    case ToolId::ToQuads:
        return "edit.mesh.tool.to_quads.tip";
    case ToolId::Weld:
        return "edit.mesh.tool.weld.tip";
    case ToolId::Remove:
        return "edit.mesh.tool.remove.tip";
    case ToolId::Divide:
        return "edit.mesh.tool.divide.tip";
    case ToolId::Slice:
        return "edit.mesh.tool.slice.tip";
    case ToolId::Symmetrize:
        return "edit.mesh.tool.symmetrize.tip";
    case ToolId::Symmetry:
        return "edit.mesh.tool.symmetry.tip";
    case ToolId::MakePlanar:
        return "edit.mesh.tool.make_planar.tip";
    case ToolId::ToPolygons:
        return "edit.mesh.tool.to_polygons.tip";
    case ToolId::Detach:
        return "edit.mesh.tool.detach.tip";
    case ToolId::ControlGizmo:
        return level == MeshLevel::Mesh      ? "edit.mesh.tool.lattice.tip"
               : level == MeshLevel::Polygon ? "edit.mesh.tool.lattice.polygon.tip"
                                             : "edit.mesh.tool.lattice.elements.tip";
    case ToolId::Mirror:
        return "edit.mesh.tool.mirror.tip";
    case ToolId::Boolean:
        return "edit.mesh.tool.boolean.tip";
    case ToolId::Cut:
        return "edit.mesh.tool.cut.tip";
    case ToolId::Turn:
        return "edit.mesh.tool.turn.tip";
    case ToolId::EditTriangulation:
        return "edit.mesh.tool.edit_triangulation.tip";
    case ToolId::InsertVertex:
        return "edit.mesh.tool.insert_vertex.tip";
    case ToolId::Bridge:
        return level == MeshLevel::Edge ? "edit.mesh.tool.bridge_edge.tip" : "edit.mesh.tool.bridge.tip";
    case ToolId::Bevel:
        return "edit.mesh.tool.bevel.tip";
    case ToolId::Array:
        return "edit.mesh.tool.array.tip";
    case ToolId::GridFill:
        return "edit.mesh.tool.grid_fill.tip";
    case ToolId::Stitch:
        return "edit.mesh.tool.stitch.tip";
    case ToolId::Poke:
        return "edit.mesh.tool.poke.tip";
    case ToolId::Relax:
        return "edit.mesh.tool.relax.tip";
    case ToolId::SetFlow:
        return "edit.mesh.tool.flow.tip";
    case ToolId::Conform:
        return "edit.mesh.tool.conform.tip";
    case ToolId::Straighten:
        return "edit.mesh.tool.straighten.tip";
    case ToolId::SpaceEvenly:
        return "edit.mesh.tool.space_evenly.tip";
    case ToolId::Circularize:
        return "edit.mesh.tool.circularize.tip";
    case ToolId::Solidify:
        return "edit.mesh.tool.solidify.tip";
    case ToolId::Cap:
        return "edit.mesh.tool.cap.tip";
    case ToolId::Flip:
        return "edit.mesh.tool.flip.tip";
    case ToolId::Delete:
        return level == MeshLevel::Vertex   ? "edit.mesh.tool.delete_vertex.tip"
               : level == MeshLevel::Polygon ? "edit.mesh.tool.delete.tip"
                                             : "edit.mesh.tool.delete_edge.tip";
    case ToolId::Collapse:
        return "edit.mesh.tool.collapse.tip";
    case ToolId::Duplicate:
        return "edit.mesh.tool.duplicate.tip";
    case ToolId::CreatePolygon:
        return "edit.mesh.tool.create_polygon.tip";
    case ToolId::Retriangulate:
        return "edit.mesh.tool.retriangulate.tip";
    case ToolId::Triangulate:
        return "edit.mesh.tool.triangulate.tip";
    case ToolId::Primitive:
    case ToolId::Hard:
    case ToolId::Soft:
    case ToolId::None:
    case ToolId::Count:
        break;
    }
    return nullptr;
}

ToolId ToolOf(LiveTool tool, MeshLevel level) {
    return tool == LiveTool::Connect && level == MeshLevel::Polygon ? ToolId::LoopSegment : ToolOf(tool);
}

ToolId ToolOf(LiveTool tool) {
    switch (tool) {
    case LiveTool::Extrude:
        return ToolId::Extrude;
    case LiveTool::ExtrudeBorder:
        return ToolId::ExtrudeBorder;
    case LiveTool::Hinge:
        return ToolId::Hinge;
    case LiveTool::Inset:
        return ToolId::Inset;
    case LiveTool::Chamfer:
        return ToolId::Chamfer;
    case LiveTool::Connect:
        return ToolId::Connect;
    case LiveTool::LoopCut:
        return ToolId::LoopCut;
    case LiveTool::ToQuads:
        return ToolId::ToQuads;
    // A cut has nothing to set, so it opens no caddy — but it IS a tool that is
    // running, and naming it is what stops the panel offering the level's other
    // tools while a chain of clicks is still open.
    case LiveTool::Cut:
        return ToolId::Cut;
    case LiveTool::Lattice:
        return ToolId::ControlGizmo;
    case LiveTool::Poke:
        return ToolId::Poke;
    case LiveTool::Relax:
        return ToolId::Relax;
    case LiveTool::SetFlow:
        return ToolId::SetFlow;
    case LiveTool::Conform:
        return ToolId::Conform;
    case LiveTool::Straighten:
        return ToolId::Straighten;
    case LiveTool::SpaceEvenly:
        return ToolId::SpaceEvenly;
    case LiveTool::Circularize:
        return ToolId::Circularize;
    case LiveTool::Solidify:
        return ToolId::Solidify;
    case LiveTool::Symmetry:
        return ToolId::Symmetry;
    case LiveTool::Symmetrize:
        return ToolId::Symmetrize;
    case LiveTool::Mirror:
        return ToolId::Mirror;
    // A move has a gizmo rather than a caddy.
    case LiveTool::Move:
        break;
    }
    return ToolId::None;
}

} // namespace whiteout::flakes::edit
