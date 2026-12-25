#include "edit/boolean_edits.h"

#include "edit/edit_session.h"
#include "edit/mesh_edits.h"
#include "io/wem/wem_profiles.h"

#include <whiteout/models/wem/converters.h>
#include <whiteout/models/wem/geometry/prepare.h>

#include <algorithm>
#include <cmath>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

namespace {

/// The kernel's order: the targets (the primary first, as given), then the
/// operands. Each entry names its place in `captured`.
struct Slot {
    u32 captured = 0;
    bool operand = false;
};

std::vector<Slot> Order(const BooleanGesture& gesture) {
    std::vector<Slot> out;
    const auto place = [&](u32 mesh) {
        for (u32 c = 0; c < gesture.captured.size(); ++c) {
            if (gesture.captured[c].mesh == mesh)
                return c;
        }
        return wem::kInvalidIndex;
    };
    for (const u32 m : gesture.setup.targets)
        out.push_back({place(m), false});
    for (const u32 m : gesture.setup.operands)
        out.push_back({place(m), true});
    return out;
}

u32 FaceCount(const wem::Mesh& mesh) {
    return static_cast<u32>(mesh.faceSet().faceCount());
}

const wem::MdxConverter& Converter() {
    static const wem::MdxConverter converter;
    return converter;
}

} // namespace

geom::OperandFaces FacesFor(const wem::Model& model, const BooleanSetup& setup) {
    if (setup.faces == BooleanFaces::Join)
        return geom::OperandFaces::JoinTarget;
    if (setup.faces == BooleanFaces::Own)
        return geom::OperandFaces::OwnMesh;
    u32 material = wem::kInvalidIndex;
    if (!setup.targets.empty() && setup.targets.front() < model.meshes.size()) {
        const wem::Mesh& target = model.meshes[setup.targets.front()];
        if (!target.sections.empty())
            material = target.sections.front().materialSlot;
    }
    for (const u32 o : setup.operands) {
        if (o >= model.meshes.size())
            continue;
        for (const wem::MeshSection& section : model.meshes[o].sections) {
            if (section.materialSlot != wem::kInvalidIndex && section.materialSlot != material)
                return geom::OperandFaces::OwnMesh;
        }
    }
    return geom::OperandFaces::JoinTarget;
}

wem::Mesh MovedMesh(const wem::Mesh& mesh, const Matrix44f& move) {
    wem::Mesh out = mesh;
    for (Vector3f& p : out.attributes.edit<Vector3f>(geom::names::kPosition, geom::Domain::Vertex))
        p = ::whiteout::transform_point(p, move);
    // A normal goes through the inverse transpose, which keeps it square to its
    // face under a scale that is not uniform (BOO-10); a tangent lies in the
    // face, and goes through the move itself.
    const Matrix44f square = Matrix44f::inverse(move).transpose();
    for (Vector3f& n : out.attributes.edit<Vector3f>(geom::names::kNormal, geom::Domain::Halfedge)) {
        const Vector3f turned = ::whiteout::transform_normal(n, square);
        const f32 length = turned.length();
        n = length > 1e-12f && std::isfinite(length) ? turned * (1.0f / length) : n;
    }
    for (Vector4f& t : out.attributes.edit<Vector4f>(geom::names::kTangent, geom::Domain::Halfedge)) {
        const Vector3f turned = ::whiteout::transform_normal(Vector3f{t.x, t.y, t.z}, move);
        const f32 length = turned.length();
        if (length > 1e-12f)
            t = Vector4f{turned.x / length, turned.y / length, turned.z / length, t.w};
    }
    out.recomputeBounds();
    return out;
}

BooleanBlock OpenBoolean(EditSession& session, BooleanSetup setup, BooleanGesture& gesture) {
    gesture = {};
    if (setup.targets.empty())
        return BooleanBlock::NoTarget;
    if (setup.operands.empty())
        return BooleanBlock::NoOperand;
    wem::Model& model = session.Document().models[session.ModelIndex()];
    std::vector<u32> meshes = setup.targets;
    meshes.insert(meshes.end(), setup.operands.begin(), setup.operands.end());
    std::sort(meshes.begin(), meshes.end());
    meshes.erase(std::unique(meshes.begin(), meshes.end()), meshes.end());
    for (const u32 m : meshes) {
        if (m >= model.meshes.size())
            return BooleanBlock::Missing;
    }
    session.Settle();
    for (const u32 m : meshes) {
        std::shared_ptr<const wem::Mesh> before = session.CaptureMesh(m);
        wem::Mesh& document = model.meshes[m];
        // A first edit works on the mesh prepared for modelling (§4.2 of the
        // modelling design), as every tool's does.
        const bool first = !geom::IsModelled(document);
        if (first)
            geom::PrepareForModelling(document);
        document.ensureConnectivity();
        std::shared_ptr<const wem::Mesh> prepared =
            before && !geom::IsModelled(*before) ? std::make_shared<const wem::Mesh>(document) : nullptr;
        gesture.captured.push_back({m, std::move(before), nullptr, std::move(prepared)});
        gesture.inputs.push_back(std::make_shared<const wem::Mesh>(document));
        if (first)
            session.NoteLiveReshape(m);
    }
    gesture.setup = std::move(setup);
    gesture.open = true;
    return BooleanBlock::None;
}

BooleanJob JobOf(const EditSession& session, const BooleanGesture& gesture) {
    BooleanJob job;
    const wem::Model& model = session.Document().models[session.ModelIndex()];
    for (const Slot& slot : Order(gesture)) {
        job.meshes.push_back(slot.captured < gesture.inputs.size() ? gesture.inputs[slot.captured] : nullptr);
        job.operand.push_back(slot.operand ? 1 : 0);
    }
    job.options.op = gesture.setup.op;
    job.options.faces = FacesFor(model, gesture.setup);
    job.options.closeCut = gesture.setup.closeCut;
    job.options.creaseAngle = gesture.setup.creaseAngle;
    job.move = gesture.setup.move;
    job.serial = gesture.serial;
    return job;
}

geom::BooleanResult SolveBoolean(const BooleanJob& job) {
    std::vector<wem::Mesh> moved;
    moved.reserve(job.meshes.size());
    std::vector<geom::BooleanInput> inputs;
    const bool moves = job.move.data != Matrix44f::identity().data;
    for (std::size_t i = 0; i < job.meshes.size(); ++i) {
        const wem::Mesh* mesh = job.meshes[i].get();
        if (mesh && job.operand[i] != 0 && moves) {
            moved.push_back(MovedMesh(*mesh, job.move));
            mesh = &moved.back();
        }
        inputs.push_back({mesh, job.operand[i] != 0});
    }
    return geom::BooleanMeshes(inputs, job.options);
}

void ShowBoolean(EditSession& session, BooleanGesture& gesture, geom::BooleanResult result, u32 serial) {
    if (!gesture.open || serial != gesture.serial)
        return;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    wem::Model& model = document.models[modelIndex];
    const std::vector<Slot> order = Order(gesture);
    gesture.block = BooleanBlock::None;
    gesture.blockCount = 0;
    const bool ok = result.ok() && result.meshes.size() == order.size();
    if (ok) {
        // A geoset past the file's index width would be written truncated
        // (EDIT_MODE_FRACTURE_NEXT_DESIGN.md §10.8): asked as Merge asks.
        const u32 version = io::MdxVersionForWemProfile(session.DrawnProfile());
        for (std::size_t k = 0; k < order.size(); ++k) {
            if (FaceCount(result.meshes[k]) == 0)
                continue;
            u32 written = 0;
            const wem::Diagnostics said =
                Converter().checkGeoset(document, modelIndex, result.meshes[k], session.DrawnProfile(), version,
                                        &written);
            if (said.countOf(wem::DiagCode::IndexWidthExceeded) != 0) {
                gesture.block = BooleanBlock::Vertices;
                gesture.blockCount = std::max(gesture.blockCount, written);
            }
        }
    }
    for (std::size_t k = 0; k < order.size(); ++k) {
        const Slot& slot = order[k];
        if (slot.captured >= gesture.captured.size())
            continue;
        const u32 m = gesture.captured[slot.captured].mesh;
        if (m >= model.meshes.size())
            continue;
        wem::Mesh& mesh = model.meshes[m];
        const wem::Mesh& input = *gesture.inputs[slot.captured];
        if (!ok)
            mesh = slot.operand ? MovedMesh(input, gesture.setup.move) : input;
        else
            mesh = result.meshes[k];
        mesh.ensureConnectivity();
        session.NoteLiveReshape(m);
    }
    gesture.shown = std::move(result);
    gesture.shownSerial = serial;
}

bool CanApply(const BooleanGesture& gesture) {
    return gesture.open && gesture.shown && gesture.shown->ok() && gesture.shownSerial == gesture.serial &&
           gesture.block == BooleanBlock::None;
}

const char* BooleanRefusalKey(const BooleanGesture& gesture) {
    if (gesture.block == BooleanBlock::Vertices)
        return "edit.mesh.refused.boolean_vertices";
    if (!gesture.shown || gesture.shownSerial != gesture.serial)
        return nullptr;
    switch (gesture.shown->refusal) {
    case geom::BooleanRefusal::None:
        return nullptr;
    case geom::BooleanRefusal::NoTarget:
        return "edit.mesh.refused.boolean_no_target";
    case geom::BooleanRefusal::NoOperand:
        return "edit.mesh.refused.boolean_no_operand";
    case geom::BooleanRefusal::OperandHoldsNothing:
        return "edit.mesh.refused.boolean_holds_nothing";
    case geom::BooleanRefusal::NothingToSubtract:
        return "edit.mesh.refused.boolean_nothing_to_subtract";
    case geom::BooleanRefusal::NothingLeft:
        return "edit.mesh.refused.boolean_nothing_left";
    case geom::BooleanRefusal::CutFailed:
        return "edit.mesh.refused.boolean_cut_failed";
    }
    return nullptr;
}

bool ApplyBoolean(EditSession& session, BooleanGesture& gesture) {
    if (!CanApply(gesture))
        return false;
    gesture.open = false;
    wem::Document& document = session.Document();
    const u32 modelIndex = session.ModelIndex();
    std::vector<wem::Mesh>& meshes = document.models[modelIndex].meshes;
    const std::vector<Slot> order = Order(gesture);
    const geom::BooleanResult& result = *gesture.shown;
    const bool own = FacesFor(document.models[modelIndex], gesture.setup) == geom::OperandFaces::OwnMesh;
    std::vector<wem::Mesh> walls;
    std::vector<u32> remove;
    for (std::size_t k = 0; k < order.size(); ++k) {
        const Slot& slot = order[k];
        if (slot.captured >= gesture.captured.size())
            continue;
        const u32 m = gesture.captured[slot.captured].mesh;
        wem::Mesh& mesh = meshes[m];
        if (!slot.operand) {
            // A target a Union joined into the first is left with no face: it
            // goes, as a used-up operand does (BOO-3). So does the first when
            // the kernel says its faces went elsewhere -- an Intersect whose
            // result is the operand's own mesh: no mesh here is kept faceless.
            if (result.consumed[k] || (k != 0 && FaceCount(mesh) == 0))
                remove.push_back(m);
            continue;
        }
        if (gesture.setup.keepOperands) {
            // Kept where it was moved to; walls of its own become a mesh beside it.
            if (own && !result.consumed[k] && FaceCount(mesh) != 0)
                walls.push_back(mesh);
            mesh = MovedMesh(*gesture.inputs[slot.captured], gesture.setup.move);
            mesh.ensureConnectivity();
        } else if (result.consumed[k] || FaceCount(mesh) == 0) {
            remove.push_back(m);
        }
    }
    // One step: its own group, or the open one (an MCP call's), as Paste does.
    const bool ownGroup = !session.GroupOpen();
    if (ownGroup)
        session.BeginGroup("Boolean");
    MeshGeometryEdit edit;
    edit.level = MeshLevel::Mesh;
    edit.renumbers = true;
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        if (change.mesh < meshes.size())
            edit.changes.push_back(
                {change.mesh, change.before, std::make_shared<const wem::Mesh>(meshes[change.mesh]), change.prepared});
    }
    session.Commit(std::move(edit));
    if (!walls.empty()) {
        MeshGeometryEdit added;
        added.level = MeshLevel::Mesh;
        for (wem::Mesh& wall : walls) {
            const u32 at = static_cast<u32>(meshes.size());
            meshes.push_back(std::move(wall));
            added.changes.push_back({at, nullptr, std::make_shared<const wem::Mesh>(meshes.back())});
        }
        const std::vector<MeshGeometryEdit::Change> made = added.changes;
        if (session.Commit(std::move(added))) {
            // Made, so selected beside the targets, which stay primary (BOO-11).
            const u32 primary = session.MeshPicks().Primary();
            for (const MeshGeometryEdit::Change& change : made)
                session.MeshPicks().Add(change.mesh);
            if (primary != wem::kInvalidIndex)
                session.MeshPicks().Add(primary);
        }
    }
    if (!remove.empty()) {
        std::sort(remove.begin(), remove.end());
        MeshRemoveEdit removed = RemoveMeshes(document, modelIndex, remove);
        if (!removed.empty())
            session.Commit(std::move(removed));
    }
    if (ownGroup)
        session.EndGroup();
    return true;
}

void CancelBoolean(EditSession& session, BooleanGesture& gesture) {
    if (!gesture.open)
        return;
    gesture.open = false;
    std::vector<wem::Mesh>& meshes = session.Document().models[session.ModelIndex()].meshes;
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        if (change.before && change.mesh < meshes.size()) {
            meshes[change.mesh] = *change.before;
            session.NoteLiveReshape(change.mesh);
        }
    }
}

BooleanRun RunBoolean(EditSession& session, const BooleanSetup& setup) {
    BooleanRun run;
    BooleanGesture gesture;
    run.block = OpenBoolean(session, setup, gesture);
    if (run.block != BooleanBlock::None)
        return run;
    const BooleanJob job = JobOf(session, gesture);
    ShowBoolean(session, gesture, SolveBoolean(job), job.serial);
    run.result = gesture.shown ? *gesture.shown : geom::BooleanResult{};
    run.block = gesture.block;
    run.blockCount = gesture.blockCount;
    if (!ApplyBoolean(session, gesture))
        CancelBoolean(session, gesture);
    return run;
}

} // namespace whiteout::flakes::edit
