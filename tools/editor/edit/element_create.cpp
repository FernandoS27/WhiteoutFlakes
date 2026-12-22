// Make Planar, and new meshes: a primitive or arrays into the model. The
// rest of the element verbs: element_edits.cpp.

#include "edit/element_edits.h"
#include "edit/element_edits_shared.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/mesh_pose.h"
#include "whiteout/flakes/types.h"
#include "whiteout/vector_types.h"

#include <whiteout/models/wem/geometry/attributes.h>
#include <whiteout/models/wem/geometry/builder.h>
#include <whiteout/models/wem/geometry/element_set.h>
#include <whiteout/models/wem/geometry/ids.h>
#include <whiteout/models/wem/geometry/kernel.h>
#include <whiteout/models/wem/geometry/merge.h>
#include <whiteout/models/wem/geometry/mesh.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/primitives.h>
#include <whiteout/models/wem/geometry/repair.h>
#include <whiteout/models/wem/geometry/skin.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/geometry/triangulation.h>
#include <whiteout/models/wem/model.h>
#include <whiteout/models/wem/profile.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;
namespace skinning = ::whiteout::models::wem::skinning;

using element_detail::ModelOf;
using element_detail::VerticesOf;
using element_detail::MovedMeshes;
using element_detail::FacesAround;
using element_detail::CaptureAndWrite;
using element_detail::SelectionSetOf;
using element_detail::PressOverSelection;
using element_detail::AppendMesh;
using element_detail::BindWhole;
using element_detail::PlacesOf;

namespace {

/// The summed area normal of the faces @p vertices (sorted) cover, every
/// corner in it -- or, when it covers none, of the faces it touches: what a
/// Vertex or an Edge selection stands on.
Vector3f FacesNormalOf(const wem::Mesh& mesh, std::span<const u32> vertices) {
    if (!mesh.hasConnectivity())
        return {0, 0, 0};
    const geom::Topology& topology = mesh.topology();
    const std::span<const Vector3f> at = mesh.attributes.get<const Vector3f>(geom::names::kPosition,
                                                                             geom::Domain::Vertex);
    Vector3f covered{0, 0, 0};
    Vector3f touched{0, 0, 0};
    for (const u32 f : FacesAround(mesh, std::vector<u32>(vertices.begin(), vertices.end()))) {
        // The face's Newell normal, area-weighted.
        Vector3f n{0, 0, 0};
        bool all = true;
        for (const geom::HalfedgeId h : topology.fh(geom::FaceId(f))) {
            const Vector3f& a = at[topology.from(h).value()];
            const Vector3f& b = at[topology.to(h).value()];
            n = n + Vector3f{(a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)};
            all = all && std::binary_search(vertices.begin(), vertices.end(), topology.from(h).value());
        }
        touched = touched + n;
        if (all)
            covered = covered + n;
    }
    return covered.length() > 1e-12f ? covered : touched;
}

} // namespace

namespace element_detail {

/// @p vertices' places, once per point: a crack's twins do not weigh twice.
std::vector<Vector3f> PlacesOf(const wem::Mesh& mesh, const skinning::PointTable& points,
                               std::span<const u32> vertices) {
    const std::span<const Vector3f> at = mesh.attributes.get<const Vector3f>(geom::names::kPosition,
                                                                             geom::Domain::Vertex);
    std::vector<Vector3f> out;
    std::vector<u32> seen;
    for (const u32 v : vertices) {
        const u32 p = points.pointOfVertex(v);
        if (v >= at.size() || std::find(seen.begin(), seen.end(), p) != seen.end())
            continue;
        seen.push_back(p);
        out.push_back(at[v]);
    }
    return out;
}

} // namespace element_detail

bool PlanarPlaneOf(std::span<const Vector3f> points, const Vector3f& faces, const PlanarRule& rule,
                   SelectionFrame& plane) {
    plane = {};
    if (points.empty())
        return false;
    Vector3f centre{0, 0, 0};
    for (const Vector3f& p : points)
        centre = centre + p;
    centre = centre * (1.0f / static_cast<f32>(points.size()));
    Vector3f normal{0, 0, 1};
    switch (rule.facing) {
    case 0:
    case 1:
    case 2:
        normal = Vector3f{0, 0, 0};
        (&normal.x)[rule.facing] = 1.0f;
        break;
    case 3: {
        if (!geom::FitPlane(points, &centre, &normal))
            return false; // a line or a point fits no plane
        // The fit has no side of its own: the surface's says which is up, so
        // Lowest and Highest mean below and above it. With no surface, the
        // positive side of the axis it leans on most.
        Vector3f up = faces;
        if (!(up.length() > 1e-12f)) {
            const Vector3f size{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
            up = Vector3f{0, 0, 0};
            (&up.x)[size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2] = 1.0f;
        }
        if (normal.dot(up) < 0.0f)
            normal = normal * -1.0f;
        break;
    }
    case 4:
        if (!(faces.length() > 1e-12f))
            return false;
        normal = faces.normalized();
        break;
    default:
        if (!(rule.view.length() > 1e-12f))
            return false;
        normal = rule.view.normalized() * -1.0f; // toward the eye
        break;
    }
    f32 lowest = FLT_MAX;
    f32 highest = -FLT_MAX;
    for (const Vector3f& p : points) {
        lowest = std::min(lowest, p.dot(normal));
        highest = std::max(highest, p.dot(normal));
    }
    // Always over the selection: the plane's place along its normal is what the
    // choice moves, and the gizmo stands where the hand is working.
    const f32 height = centre.dot(normal);
    const f32 to = rule.through == 1 ? lowest : rule.through == 2 ? highest : rule.through == 3 ? 0.0f : height;
    plane.origin = centre + normal * (to - height);
    plane.axis[2] = normal;
    if (rule.facing < 3) {
        plane.axis[0] = Vector3f{0, 0, 0};
        plane.axis[1] = Vector3f{0, 0, 0};
        (&plane.axis[0].x)[(rule.facing + 1) % 3] = 1.0f;
        (&plane.axis[1].x)[(rule.facing + 2) % 3] = 1.0f;
    } else {
        const Vector3f other = std::abs(normal.x) < 0.9f ? Vector3f{1, 0, 0} : Vector3f{0, 1, 0};
        plane.axis[0] = cross(other, normal).normalized();
        plane.axis[1] = cross(normal, plane.axis[0]).normalized();
    }
    for (const Vector3f& p : points)
        plane.radius = std::max(plane.radius, (p - centre).length());
    plane.any = true;
    return true;
}

SelectionFrame PlanarStart(const ElementScope& scope, MeshLevel level, const PlanarRule& rule) {
    std::vector<Vector3f> points;
    Vector3f faces{0, 0, 0};
    const wem::Model& model = ModelOf(scope.session);
    for (const u32 m : SelectedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const wem::Mesh& mesh = view.View(model, m);
        std::vector<u32> vertices = VerticesOf(scope, m, level);
        std::sort(vertices.begin(), vertices.end());
        const std::vector<Vector3f> places = PlacesOf(mesh, view.points, vertices);
        points.insert(points.end(), places.begin(), places.end());
        faces = faces + FacesNormalOf(mesh, vertices);
    }
    SelectionFrame plane;
    PlanarPlaneOf(points, faces, rule, plane);
    return plane;
}

std::vector<PlanarPiece> PlanarPiecesOf(const wem::Mesh& mesh, const skinning::PointTable& points,
                                        const geom::ElementSet& set, const PlanarRule& rule) {
    std::vector<PlanarPiece> pieces;
    for (std::vector<u32>& part : geom::SelectionParts(mesh, points, set)) {
        PlanarPiece piece;
        if (!PlanarPlaneOf(PlacesOf(mesh, points, part), FacesNormalOf(mesh, part), rule, piece.plane))
            continue;
        piece.vertices = std::move(part);
        pieces.push_back(std::move(piece));
    }
    return pieces;
}

std::vector<PlanarMeshPieces> PlanarPiecesAt(const ElementScope& scope, MeshLevel level, const PlanarRule& rule) {
    std::vector<PlanarMeshPieces> out;
    const wem::Model& model = ModelOf(scope.session);
    for (const u32 m : SelectedMeshes(scope, level)) {
        const PreparedMesh& view = *scope.views.Of(m);
        const geom::ElementSet set = SelectionSetOf(scope.session.ElementPicks(), m, level);
        out.push_back({m, PlanarPiecesOf(view.View(model, m), view.points, set, rule)});
    }
    return out;
}

SelectionFrame PlacedLike(const SelectionFrame& plane, const SelectionFrame& start, const SelectionFrame& placed) {
    // The gizmo's turn is the one taking the start's axes onto the placed ones,
    // and its move is how far the start's origin went.
    const auto turn = [&](const Vector3f& v) {
        Vector3f out{0, 0, 0};
        for (i32 a = 0; a < 3; ++a)
            out = out + placed.axis[a] * start.axis[a].dot(v);
        return out;
    };
    SelectionFrame out = plane;
    for (i32 a = 0; a < 3; ++a)
        out.axis[a] = turn(plane.axis[a]);
    out.origin = plane.origin + (placed.origin - start.origin);
    return out;
}

ToolRefusal RunMakePlanar(const ElementScope& scope, MeshLevel level, PlanarRun run) {
    if (level == MeshLevel::Mesh)
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (!run.placed.any) {
        run.start = PlanarStart(scope, level, run.rule);
        run.placed = run.start;
    }
    if (SelectedMeshes(scope, level).empty())
        return {.model = wem::geom::ModelRefusal::EmptySelection};
    if (!run.eachPart && !run.placed.any)
        return {.viewer = ViewerRefusal::NoPlane};
    const f32 strength = std::clamp(run.strength, 0.0f, 1.0f);
    const ToolRefusal done = PressOverSelection(scope, level, false, [&](wem::Mesh& mesh, const geom::ElementSet& set) {
        const skinning::PointTable points = skinning::BuildPointTable(mesh);
        wem::geom::ModelPlan made;
        if (run.eachPart) {
            std::vector<geom::PlanarPart> parts;
            for (PlanarPiece& piece : PlanarPiecesOf(mesh, points, set, run.rule)) {
                const SelectionFrame plane = PlacedLike(piece.plane, run.start, run.placed);
                parts.push_back({std::move(piece.vertices), plane.origin, plane.axis[2]});
            }
            made = geom::PlanMakePlanar(mesh, parts);
        } else {
            made = geom::PlanMakePlanar(mesh, points, set, run.placed.origin, run.placed.axis[2]);
        }
        // A press goes as far as the strength says, at once: Make Planar has
        // its preview before the press, not a handle after it (§3.17).
        if (!made.refused())
            geom::ApplyAmount(mesh, made, strength);
        return made;
    }, element_detail::Twins::None);
    // The kernel's "nothing moves" is about a tool with a size; here it means
    // every point is already on its plane.
    if (done.model == wem::geom::ModelRefusal::ZeroAmount)
        return {.viewer = ViewerRefusal::AlreadyFlat};
    ToolRefusal said = done;
    if (said.keptKey == RefusalKey(wem::geom::ModelRefusal::ZeroAmount))
        said.keptKey = RefusalKey({.viewer = ViewerRefusal::AlreadyFlat});
    return said;
}

ToolRefusal RunPrimitive(const ElementScope& scope, PrimitiveKind kind,
                         const wem::geom::PrimitiveParams& params, const Vector3f& at, PrimitiveTo to,
                         u32 material) {
    return RunMadeMesh(scope,
                       kind == PrimitiveKind::Box        ? geom::MakeBox(params)
                       : kind == PrimitiveKind::Plane    ? geom::MakePlane(params)
                       : kind == PrimitiveKind::Cylinder ? geom::MakeCylinder(params)
                       : kind == PrimitiveKind::Cone     ? geom::MakeCone(params)
                                                         : geom::MakeSphere(params),
                       at, to, material);
}

ToolRefusal RunMadeMesh(const ElementScope& scope, wem::Mesh made, const Vector3f& at, PrimitiveTo to,
                        u32 material) {
    EditSession& session = scope.session;
    session.Settle();
    if (made.faceCount() == 0)
        return {.model = wem::geom::ModelRefusal::WouldFold};
    // It is built round the origin and put where the gizmo is (§3.16).
    {
        const std::span<Vector3f> places =
            made.attributes.get<Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
        for (Vector3f& place : places)
            place = place + at;
        made.recomputeBounds();
    }
    // Into the selected mesh, as a shell of its own (§3.16): the host keeps its
    // identity, so nothing downstream -- a geoset, a material, a Skin binding --
    // has to learn about a new mesh.
    if (to == PrimitiveTo::Shell) {
        // Which mesh it goes into: the one the level's selection is in, or --
        // when nothing is selected, which is an ordinary way to be standing
        // when you reach for Create -- the one mesh on offer. Asking for a
        // polygon to be picked before a shell can be added would be asking for
        // a thing the shell does not use.
        // The selection is the current level's: a vertex picked says which
        // mesh as well as a polygon does (PRM-3), and at the Mesh level the
        // picked mesh does.
        ToolRefusal refusal;
        u32 host = wem::kInvalidIndex;
        const MeshLevel level = session.Level();
        if (const std::vector<u32> picked = MovedMeshes(scope, level); !picked.empty()) {
            if (picked.size() > 1)
                return {.model = wem::geom::ModelRefusal::DifferentMeshes};
            host = picked.front();
        } else {
            for (u32 m = 0; m < scope.offered.size(); ++m) {
                if (scope.offered[m] == 0 || scope.views.Of(m) == nullptr)
                    continue;
                if (host != wem::kInvalidIndex)
                    return {.model = wem::geom::ModelRefusal::DifferentMeshes};
                host = m;
            }
            if (host == wem::kInvalidIndex)
                return {.model = wem::geom::ModelRefusal::EmptySelection};
        }
        if (refusal.Refused())
            return refusal;
        std::vector<MeshGeometryEdit::Change> written;
        const ToolRefusal captured = CaptureAndWrite(scope, {host}, written);
        if (captured.Refused())
            return captured;
        wem::Mesh& document = ModelOf(session).meshes[host];
        // The shell wears one of the host's sections -- the first selected
        // polygon's, else the first -- so the fold below adds no draw and the
        // two cannot disagree about a rigid node or a visibility gate (PRM-2).
        u32 wear = 0;
        {
            const std::vector<u32> faces = SelectionSetOf(session.ElementPicks(), host, MeshLevel::Polygon).faces;
            const std::span<const u32> sectionOf =
                document.attributes.get<const u32>(geom::names::kSection, geom::Domain::Face);
            if (!faces.empty() && faces.front() < sectionOf.size() && sectionOf[faces.front()] < document.sections.size())
                wear = sectionOf[faces.front()];
        }
        if (!document.sections.empty())
            made.sections = {document.sections[std::min<usize>(wear, document.sections.size() - 1)]};
        // Asked for a material of its own, it wears it, in the host's section
        // of that slot where there is one (PRM-5).
        u32 into = wear;
        if (material != wem::kInvalidIndex && !made.sections.empty()) {
            made.sections.front().materialSlot = material;
            into = wem::kInvalidIndex;
            for (u32 s = 0; s < document.sections.size() && into == wem::kInvalidIndex; ++s)
                if (document.sections[s].materialSlot == material)
                    into = s;
        }
        // And the influences of the host's point nearest where it was put: a
        // shell bound to nothing would sit still while the model moved.
        if (!document.skin.empty()) {
            const std::span<const Vector3f> at2 =
                document.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
            u32 nearest = wem::geom::kInvalidId;
            f32 closest = 0.0f;
            for (u32 v = 0; v < at2.size(); ++v) {
                const f32 span = (at2[v] - at).length();
                if (nearest == wem::geom::kInvalidId || span < closest) {
                    nearest = v;
                    closest = span;
                }
            }
            if (nearest != wem::geom::kInvalidId) {
                const std::span<const geom::Influence> like = document.skin.forVertex(nearest);
                made.skin.reset(made.vertexCount());
                for (u32 v = 0; v < made.vertexCount(); ++v)
                    made.skin.assignVertex(v, like);
            }
        }
        // The host's identity, which `MergeMeshes` does not carry: it builds a
        // mesh out of several and has no way to know which one the result IS.
        // A shell must leave the mesh the same mesh -- same name in the list,
        // same level of detail -- or it is not a shell, it is a replacement.
        const std::string name = document.name;
        const u32 lodLevel = document.lodLevel;
        std::vector<wem::Mesh> parts;
        parts.push_back(std::move(document));
        parts.push_back(std::move(made));
        wem::Mesh merged = geom::MergeMeshes(parts);
        merged.name = name;
        merged.lodLevel = lodLevel;
        // One draw: `MergeMeshes` keeps every input's section, the shell's last,
        // and two sections that came from one are two draws of one material.
        // Only the shell's is folded: the host's own stay as they were (PRM-1).
        if (merged.sections.size() > 1 && into < merged.sections.size() - 1) {
            const u32 shell = static_cast<u32>(merged.sections.size() - 1);
            geom::MergeSections(merged, std::span<const u32>(&shell, 1), into);
        }
        merged.ensureConnectivity();
        merged.recomputeBounds();
        document = std::move(merged);
        MeshGeometryEdit shell;
        shell.level = session.Level();
        shell.selectionBefore = session.ElementPicks();
        shell.changes = std::move(written);
        for (MeshGeometryEdit::Change& change : shell.changes)
            change.after = session.CaptureMesh(change.mesh);
        shell.selectionAfter = shell.selectionBefore;
        session.Commit(std::move(shell));
        return {};
    }
    // A new mesh wears NO MATERIAL, and says so (`kInvalidIndex`): it is drawn
    // in the editor's no-material colour until one is chosen for it in the
    // Material section. It used to inherit the selected mesh's, which meant a
    // box came out wearing a face's texture stretched over it -- a material
    // nobody asked for, and one that reads as a choice already made.
    if (!made.sections.empty())
        made.sections.front().materialSlot = wem::kInvalidIndex;
    // It is bound to something, though -- the shell path says the same about a
    // shell that would "sit still while the model moved". The model's first
    // BONE, which is the one the Skin workspace opens on and where this is
    // changed.
    BindWhole(ModelOf(session), made, wem::kInvalidIndex);
    MeshGeometryEdit edit;
    edit.level = session.Level();
    edit.selectionBefore = session.ElementPicks();
    AppendMesh(session, edit, std::move(made));
    edit.selectionAfter = edit.selectionBefore;
    session.Commit(std::move(edit));
    return {};
}

CreateMeshOutcome RunCreateMesh(const ElementScope& scope, const MeshArrays& arrays, f32 creaseAngle) {
    EditSession& session = scope.session;
    CreateMeshOutcome outcome;
    const u32 points = static_cast<u32>(arrays.positions.size());
    usize corners = 0;
    if (points < 3 || arrays.faces.empty()) {
        outcome.error = "a mesh needs three positions and one face at least";
        return outcome;
    }
    // Every index checked before anything is built, so the error can name it.
    for (usize f = 0; f < arrays.faces.size(); ++f) {
        const std::vector<u32>& face = arrays.faces[f];
        if (face.size() < 3) {
            outcome.error = "faces[" + std::to_string(f) + "] has " + std::to_string(face.size()) +
                            " corners; a face needs three or more";
            return outcome;
        }
        for (usize c = 0; c < face.size(); ++c) {
            if (face[c] >= points) {
                outcome.error = "faces[" + std::to_string(f) + "][" + std::to_string(c) + "] is " +
                                std::to_string(face[c]) + ", past the " + std::to_string(points) +
                                " positions (indices start at 0)";
                return outcome;
            }
            for (usize d = 0; d < c; ++d)
                if (face[d] == face[c]) {
                    outcome.error = "faces[" + std::to_string(f) + "] visits vertex " + std::to_string(face[c]) +
                                    " twice";
                    return outcome;
                }
        }
        corners += face.size();
    }
    const bool uvPerCorner = !arrays.uvs.empty() && arrays.uvs.size() == corners && corners != points;
    if (!arrays.uvs.empty() && arrays.uvs.size() != points && arrays.uvs.size() != corners) {
        outcome.error = "uvs has " + std::to_string(arrays.uvs.size()) + " entries; give one per position (" +
                        std::to_string(points) + ") or one per face corner (" + std::to_string(corners) + ")";
        return outcome;
    }
    if (!arrays.shells.empty() && arrays.shells.size() != arrays.faces.size()) {
        outcome.error = "shells has " + std::to_string(arrays.shells.size()) + " entries; give one per face (" +
                        std::to_string(arrays.faces.size()) + ")";
        return outcome;
    }
    // A position is one vertex, so it is in one shell: two shells that share
    // one would be joined there by the index, whatever the weld is told.
    std::vector<u32> shellOf;
    if (!arrays.shells.empty()) {
        shellOf.assign(points, ~0u);
        for (usize f = 0; f < arrays.faces.size(); ++f)
            for (const u32 v : arrays.faces[f]) {
                if (shellOf[v] == ~0u)
                    shellOf[v] = arrays.shells[f];
                else if (shellOf[v] != arrays.shells[f]) {
                    outcome.error = "positions[" + std::to_string(v) + "] is a corner in shells " +
                                    std::to_string(shellOf[v]) + " and " + std::to_string(arrays.shells[f]) +
                                    "; give each shell its own copy of a shared position";
                    return outcome;
                }
            }
    }
    if (!arrays.normals.empty() && arrays.normals.size() != corners) {
        outcome.error = "normals has " + std::to_string(arrays.normals.size()) + " entries; give one per face corner (" +
                        std::to_string(corners) + ")";
        return outcome;
    }
    // A point nowhere or a normal with no direction builds a mesh nothing can
    // draw or shade (CRM-3).
    const auto finite = [](const Vector3f& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    for (usize i = 0; i < arrays.positions.size(); ++i)
        if (!finite(arrays.positions[i])) {
            outcome.error = "positions[" + std::to_string(i) + "] is not a finite number";
            return outcome;
        }
    for (usize i = 0; i < arrays.normals.size(); ++i)
        if (!finite(arrays.normals[i]) || !(arrays.normals[i].length() > 1e-12f)) {
            outcome.error = "normals[" + std::to_string(i) + "] has no direction; give a non-zero vector";
            return outcome;
        }
    session.Settle();
    geom::MeshBuilder builder;
    std::vector<geom::VertexId> ids;
    ids.reserve(points);
    for (const Vector3f& p : arrays.positions)
        ids.push_back(builder.addVertex(p));
    // Each shell its own `apart` stamp (0 is a vertex no tool set apart), which
    // the weld and the point table both keep apart (Q8).
    for (u32 v = 0; v < shellOf.size(); ++v)
        if (shellOf[v] != ~0u)
            builder.setVertexAttr(ids[v], geom::names::kApart, shellOf[v] + 1u);
    wem::MeshSection section;
    section.name = arrays.name;
    section.materialSlot = arrays.material;
    builder.addSection(std::move(section));
    const std::string uvName = geom::names::uv(0);
    usize corner = 0;
    for (const std::vector<u32>& face : arrays.faces) {
        std::vector<geom::VertexId> loop;
        for (const u32 v : face)
            loop.push_back(ids[v]);
        const geom::FaceId made = builder.addFace(loop, 0);
        for (u32 c = 0; c < face.size(); ++c, ++corner) {
            if (!arrays.uvs.empty())
                builder.setCornerAttr(made, c, uvName, uvPerCorner ? arrays.uvs[corner] : arrays.uvs[face[c]]);
            if (!arrays.normals.empty())
                builder.setCornerAttr(made, c, geom::names::kNormal, arrays.normals[corner].normalized());
        }
    }
    geom::MeshBuilder::BuildOutcome built = builder.build(geom::RepairPolicy::RepairAndRecord);
    if (built.refused || built.mesh.faceCount() == 0) {
        outcome.refusal = {.model = wem::geom::ModelRefusal::WouldFold};
        return outcome;
    }
    outcome.repairs = built.repairStats;
    wem::Mesh mesh = std::move(built.mesh);
    mesh.name = arrays.name;
    // Prepared as a first edit prepares a file's mesh: coincident corners
    // welded into one surface, seams and hard edges marked where the arrays'
    // corner values part.
    outcome.verticesWelded = geom::PrepareForModelling(mesh).verticesWelded;
    mesh.ensureConnectivity();
    if (arrays.normals.empty()) {
        // The angle goes in as flags, which are all a modelled mesh shades by.
        geom::MarkSharpByAngle(mesh, creaseAngle);
        geom::RecomputeNormals(mesh, geom::ShadingAngle(mesh));
    }
    geom::Canonicalize(mesh);
    geom::MaterialiseRows(mesh);
    mesh.recomputeBounds();
    BindWhole(ModelOf(session), mesh, arrays.bone);
    MeshGeometryEdit edit;
    edit.level = session.Level();
    edit.selectionBefore = session.ElementPicks();
    outcome.mesh = static_cast<u32>(ModelOf(session).meshes.size());
    AppendMesh(session, edit, std::move(mesh));
    edit.selectionAfter = edit.selectionBefore;
    session.Commit(std::move(edit));
    return outcome;
}

} // namespace whiteout::flakes::edit
