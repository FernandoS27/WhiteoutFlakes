#include "edit/live_symmetry.h"

#include "edit/edit_session.h"
#include "edit/geometry_edits.h"

#include <whiteout/models/wem/document.h>
#include <whiteout/models/wem/geometry/modelling.h>
#include <whiteout/models/wem/geometry/prepare.h>
#include <whiteout/models/wem/geometry/topology.h>
#include <whiteout/models/wem/skinning/mirror.h>

#include <algorithm>
#include <optional>
#include <span>

namespace whiteout::flakes::edit {

namespace {

namespace geom = ::whiteout::models::wem::geom;

LiveSymmetry::Row* RowOf(EditSession& session, u32 mesh) {
    std::vector<LiveSymmetry::Row>& rows = session.State<LiveSymmetry>().meshes;
    return mesh < rows.size() && rows[mesh].setting ? &rows[mesh] : nullptr;
}

/// Whether two meshes hold the same faces over the same vertices, so no element
/// of one has another number in the other.
bool SameNumbering(const wem::Mesh& a, const wem::Mesh& b) {
    const geom::FaceSet& x = a.faceSet();
    const geom::FaceSet& y = b.faceSet();
    return x.vertexCount == y.vertexCount && x.faceValence == y.faceValence && x.cornerVertex == y.cornerVertex;
}

bool SameForm(const geom::SymmetryForm& a, const geom::SymmetryForm& b) {
    const auto samePlane = [](const geom::SymmetryPlane& x, const geom::SymmetryPlane& y) {
        return x.origin == y.origin && x.normal == y.normal;
    };
    if (a.uvs != b.uvs || a.turns.has_value() != b.turns.has_value())
        return false;
    if (a.turns)
        return a.turns->origin == b.turns->origin && a.turns->axis == b.turns->axis &&
               a.turns->start == b.turns->start && a.turns->count == b.turns->count &&
               a.turns->mirrored == b.turns->mirrored;
    return std::equal(a.planes.begin(), a.planes.end(), b.planes.begin(), b.planes.end(), samePlane);
}

/// Where @p mesh's copies lie by @p setting, its form read again where the
/// whole mesh was moved.
std::optional<geom::SymmetryLayout> LayoutBy(const SymmetrySetting& setting, const wem::Mesh& mesh) {
    // One read from a file has no connectivity until a tool asks for it.
    if (!mesh.hasConnectivity()) {
        wem::Mesh built = mesh;
        return built.ensureConnectivity().ok() ? LayoutBy(setting, built) : std::nullopt;
    }
    std::optional<geom::SymmetryLayout> layout = geom::FindCopies(mesh, setting.form);
    if (layout && !geom::StandsMirrored(mesh, *layout) && !geom::RefitForm(mesh, *layout))
        layout.reset();
    return layout;
}

/// @p selection as the library's set, its borders in the edges' place.
geom::ElementSet SetOf(const ElementSelection& selection, bool borders) {
    geom::ElementSet set;
    set.vertices = selection.vertices.Items();
    set.edges = borders ? selection.borders.Items() : selection.edges.Items();
    set.faces = selection.polygons.Items();
    return set;
}

} // namespace

std::shared_ptr<const SymmetrySetting> SymmetryOf(EditSession& session, u32 mesh) {
    const LiveSymmetry::Row* row = RowOf(session, mesh);
    return row ? row->setting : nullptr;
}

bool AnySymmetry(EditSession& session) {
    const std::vector<LiveSymmetry::Row>& rows = session.State<LiveSymmetry>().meshes;
    return std::any_of(rows.begin(), rows.end(), [](const LiveSymmetry::Row& row) { return row.setting != nullptr; });
}

const geom::SymmetryForm* SymmetryFormOf(EditSession& session, u32 mesh) {
    const LiveSymmetry::Row* row = RowOf(session, mesh);
    if (!row)
        return nullptr;
    return row->form ? &*row->form : &row->setting->form;
}

SymmetrySetting SymmetryAbout(u32 axis, bool fromPositive, const Vector3f& origin, const Vector3f& normal) {
    axis = std::min(2u, axis);
    const Vector3f cardinal{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f};
    SymmetrySetting setting;
    setting.form.planes = {{origin, (normal.length() > 0.0f ? normal : cardinal) * (fromPositive ? 1.0f : -1.0f)}};
    setting.axes = {axis};
    return setting;
}

bool SameSymmetry(const SymmetrySetting& a, const SymmetrySetting& b) {
    return a.axes == b.axes && a.bones == b.bones && a.weld == b.weld && SameForm(a.form, b.form);
}

std::optional<geom::SymmetryLayout> SymmetryIn(EditSession& session, u32 mesh, const wem::Mesh& document) {
    LiveSymmetry::Row* row = RowOf(session, mesh);
    if (!row)
        return std::nullopt;
    std::optional<geom::SymmetryLayout> layout = LayoutBy(*row->setting, document);
    if (layout)
        row->form = layout->form;
    return layout;
}

const geom::SymmetryLayout* SymmetryLayoutOf(EditSession& session, u32 mesh) {
    LiveSymmetry::Row* row = RowOf(session, mesh);
    const std::vector<wem::Mesh>& meshes = std::as_const(session).Document().models[session.ModelIndex()].meshes;
    if (!row || mesh >= meshes.size())
        return nullptr;
    // A move changes no topology, and the layout names elements: it stands
    // through one, whose frames write both halves.
    if (const u32 topology = session.TopologyNumbering(mesh); row->readAt != topology) {
        row->readAt = topology;
        row->layout = SymmetryIn(session, mesh, meshes[mesh]).value_or(geom::SymmetryLayout{});
    }
    return row->layout.empty() ? nullptr : &row->layout;
}

std::vector<std::vector<u32>> BoneMirrorsOf(const wem::Model& model, const SymmetrySetting& setting) {
    std::vector<std::vector<u32>> out;
    if (!setting.bones)
        return out;
    for (const u32 axis : setting.axes) {
        std::vector<u32>& map = out.emplace_back();
        for (const wem::skinning::BoneMirror& one : wem::skinning::BuildBoneMirror(
                 model.nodes, static_cast<wem::skinning::MirrorAxis>(std::min(2u, axis))))
            map.push_back(one.node == wem::kInvalidNode ? geom::kInvalidId : one.node);
    }
    return out;
}

bool MeetsSeam(const wem::Mesh& mesh, const geom::SymmetryLayout& layout, const geom::ElementSet& set) {
    const geom::Topology& topology = mesh.topology();
    const auto on = [&](u32 v) {
        for (u32 i = 0; i < layout.across.size(); ++i)
            if (layout.onSeam(v, i))
                return true;
        return false;
    };
    if (std::any_of(set.vertices.begin(), set.vertices.end(), on))
        return true;
    for (const u32 e : set.edges) {
        const geom::HalfedgeId h = geom::Topology::halfedge(geom::EdgeId(e), 0);
        if (e < topology.edgeCount() && (on(topology.from(h).value()) || on(topology.to(h).value())))
            return true;
    }
    for (const u32 f : set.faces)
        if (f < topology.faceCount())
            for (const geom::VertexId v : topology.fv(geom::FaceId(f)))
                if (on(v.value()))
                    return true;
    return false;
}

void MirrorPlan(EditSession& session, u32 mesh, const wem::Mesh& document, geom::ModelPlan& plan) {
    if (const geom::SymmetryForm* form = SymmetryFormOf(session, mesh); form && !plan.refused())
        geom::MirrorMotions(plan, *form, geom::CoincidenceTolerance(document));
}

std::vector<u8> CopyFaces(EditSession& session, u32 mesh, const wem::Mesh& view) {
    const geom::SymmetryForm* form = SymmetryFormOf(session, mesh);
    if (!form || !view.hasConnectivity())
        return {};
    std::vector<u8> copies(view.faceCount(), 0);
    if (const geom::SymmetryLayout* layout = SymmetryLayoutOf(session, mesh)) {
        for (u32 f = layout->faces; f < copies.size(); ++f)
            copies[f] = 1;
        return copies;
    }
    const std::vector<geom::SymmetryPlane> sides = geom::SymmetrySides(*form);
    const auto places = view.attributes.get<const Vector3f>(geom::names::kPosition, geom::Domain::Vertex);
    const f32 slack = geom::CoincidenceTolerance(view);
    const geom::Topology& topology = view.topology();
    for (u32 f = 0; f < copies.size() && f < topology.faceCount(); ++f) {
        if (topology.isDeleted(geom::FaceId(f)))
            continue;
        copies[f] = std::any_of(sides.begin(), sides.end(), [&](const geom::SymmetryPlane& side) {
            f32 nearest = -slack;
            for (const geom::VertexId v : topology.fv(geom::FaceId(f)))
                nearest = std::max(nearest, (places[v.value()] - side.origin).dot(side.normal));
            return nearest <= slack;
        });
    }
    return copies;
}

void KeepSource(ElementSelection& selection, const wem::Mesh& mesh, const geom::SymmetryLayout& layout) {
    const geom::ElementSet kept = geom::SourceOnly(mesh, layout, SetOf(selection, false));
    const geom::ElementSet borders = geom::SourceOnly(mesh, layout, SetOf(selection, true));
    selection.vertices.SetAll(kept.vertices);
    selection.edges.SetAll(kept.edges);
    selection.polygons.SetAll(kept.faces);
    selection.borders.SetAll(borders.edges);
}

bool Resymmetrize(EditSession& session, u32 mesh, wem::Mesh& made, const geom::SymmetryForm* form) {
    const LiveSymmetry::Row* row = RowOf(session, mesh);
    if (!row)
        return false;
    if (!form)
        form = SymmetryFormOf(session, mesh);
    const wem::Model& model = std::as_const(session).Document().models[session.ModelIndex()];
    wem::Mesh whole = made;
    geom::ModelPlan plan = geom::PlanSymmetrize(whole, *form, row->setting->weld,
                                                BoneMirrorsOf(model, *row->setting), /*keepSeams=*/true);
    if (plan.refused())
        return false;
    geom::FinishTool(whole, plan);
    made = std::move(whole);
    return true;
}

bool KeepSymmetric(EditSession& session, MeshGeometryEdit& edit) {
    if (!edit.mirrors || !AnySymmetry(session))
        return false;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    bool any = false;
    for (MeshGeometryEdit::Change& change : edit.changes) {
        const LiveSymmetry::Row* row = RowOf(session, change.mesh);
        const bool set = std::any_of(edit.symmetry.begin(), edit.symmetry.end(),
                                     [&](const SymmetryChange& one) { return one.mesh == change.mesh; });
        if (!row || set || !change.before || !change.after || change.mesh >= model.meshes.size())
            continue;
        const std::shared_ptr<const SymmetrySetting> setting = row->setting;
        std::optional<geom::SymmetryLayout> stood = LayoutBy(*setting, *change.before);
        wem::Mesh made = *change.after;
        // The whole mesh moved: its form goes with it. Any other move leaves
        // that, and what it took off a seam is put back on it.
        if (stood && SameNumbering(*change.before, *change.after) && !geom::StandsMirrored(made, *stood) &&
            !(edit.level == MeshLevel::Mesh && geom::RefitForm(made, *stood)))
            geom::PlaceCopies(made, *stood);
        if (!stood || !Resymmetrize(session, change.mesh, made, &stood->form)) {
            edit.symmetry.push_back({change.mesh, setting, nullptr});
            session.State<LiveSymmetry>().lost = true;
            continue;
        }
        if (!SameForm(stood->form, setting->form)) {
            auto moved = std::make_shared<SymmetrySetting>(*setting);
            moved->form = stood->form;
            edit.symmetry.push_back({change.mesh, setting, std::move(moved)});
        }
        const std::optional<geom::SymmetryLayout> layout = geom::FindSymmetry(made, stood->form);
        if (layout) {
            ElementSelection* selection = &edit.selectionAfter.Of(change.mesh);
            if (!SameNumbering(*change.after, made)) {
                edit.renumbers = true;
                SelectAt(*selection, PlacesOf(*selection, *change.after), made);
            }
            KeepSource(*selection, made, *layout);
            if (edit.level != MeshLevel::Mesh && edit.selectionAfter.primaryMesh == change.mesh &&
                !selection->At(edit.level).Contains(edit.selectionAfter.primaryElement)) {
                const std::vector<u32>& left = selection->At(edit.level).Items();
                edit.selectionAfter.primaryElement = left.empty() ? wem::kInvalidIndex : left.front();
            }
        }
        model.meshes[change.mesh] = made;
        change.after = std::make_shared<const wem::Mesh>(std::move(made));
        any = true;
    }
    return any;
}

void FollowSymmetry(EditSession& session, const MeshGeometryEdit& edit, bool forward) {
    if (edit.symmetry.empty())
        return;
    std::vector<LiveSymmetry::Row>& rows = session.State<LiveSymmetry>().meshes;
    for (const SymmetryChange& change : edit.symmetry) {
        if (rows.size() <= change.mesh)
            rows.resize(static_cast<usize>(change.mesh) + 1);
        rows[change.mesh] = {};
        rows[change.mesh].setting = forward ? change.after : change.before;
    }
}

void OpenSymmetry(EditSession& session) {
    const std::vector<wem::Model>& models = std::as_const(session).Document().models;
    if (session.ModelIndex() >= models.size())
        return;
    const std::vector<wem::Mesh>& meshes = models[session.ModelIndex()].meshes;
    std::vector<LiveSymmetry::Row>& rows = session.State<LiveSymmetry>().meshes;
    rows.assign(meshes.size(), {});
    for (u32 m = 0; m < meshes.size(); ++m)
        if (const std::optional<SymmetrySetting>& record = meshes[m].symmetry;
            record && geom::IsModelled(meshes[m]) && LayoutBy(*record, meshes[m]))
            rows[m].setting = std::make_shared<const SymmetrySetting>(*record);
    RecordSymmetry(session);
}

std::vector<u32> RecordSymmetry(EditSession& session) {
    std::vector<wem::Model>& models = session.Document().models;
    std::vector<u32> changed;
    if (session.ModelIndex() >= models.size())
        return changed;
    std::vector<wem::Mesh>& meshes = models[session.ModelIndex()].meshes;
    for (u32 m = 0; m < meshes.size(); ++m) {
        const LiveSymmetry::Row* row = RowOf(session, m);
        std::optional<SymmetrySetting>& record = meshes[m].symmetry;
        if (row ? record && SameSymmetry(*record, *row->setting) : !record)
            continue;
        record = row ? std::optional(*row->setting) : std::nullopt;
        changed.push_back(m);
    }
    return changed;
}

} // namespace whiteout::flakes::edit
