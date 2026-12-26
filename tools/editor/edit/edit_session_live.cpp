// The gesture an `EditSession` holds open: its live writes, what they move on
// screen, and how it ends (EDIT_MODE_MODELLING_DESIGN.md §5.4, §7.1).

#include "edit/edit_session.h"

#include "edit/edit_session_impl.h"
#include "edit/edit_step.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/live_symmetry.h"

#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/skinning/points.h>

#include <algorithm>
#include <utility>

namespace whiteout::flakes::edit {

namespace geom = ::whiteout::models::wem::geom;

namespace {

/// @p picks' selection of @p mesh after a tool that renumbered it (§4.3): the
/// active level's is the plan's output, the other levels' are cleared. A
/// vertex selects its whole point; an output with no list at the level is
/// converted from its vertices, by the enclosed rule.
void SelectOutput(ElementSelections& picks, u32 mesh, MeshLevel level, const geom::ElementSet& output,
                  const wem::Mesh& after) {
    ElementSelection& selection = picks.Of(mesh);
    selection.Clear();
    if (level == MeshLevel::Mesh || !after.hasConnectivity())
        return;
    const geom::PointTable points = wem::skinning::BuildPointTable(after);
    const geom::ElementLevel at = level == MeshLevel::Vertex   ? geom::ElementLevel::Vertex
                                  : level == MeshLevel::Edge   ? geom::ElementLevel::Edge
                                  : level == MeshLevel::Border ? geom::ElementLevel::Border
                                                               : geom::ElementLevel::Face;
    const auto listOf = [&](const geom::ElementSet& set) -> const std::vector<u32>& {
        return level == MeshLevel::Vertex ? set.vertices : level == MeshLevel::Polygon ? set.faces : set.edges;
    };
    std::vector<u32> list = listOf(output);
    if (list.empty() && level != MeshLevel::Vertex && !output.vertices.empty()) {
        geom::ElementSet vertices;
        vertices.vertices = output.vertices;
        list = listOf(geom::Convert(after, points, vertices, geom::ElementLevel::Vertex, at,
                                    geom::ConvertRule::Enclosed));
        // A lone survivor encloses nothing -- an Edge-level Collapse's point:
        // what touches it is where the selection went (COL-9).
        if (list.empty())
            list = listOf(geom::Convert(after, points, vertices, geom::ElementLevel::Vertex, at,
                                        geom::ConvertRule::Touching));
    }
    if (level == MeshLevel::Vertex) {
        std::vector<u32> whole;
        for (const u32 v : list) {
            const u32 p = points.pointOfVertex(v);
            if (p == wem::kInvalidIndex) {
                whole.push_back(v);
                continue;
            }
            for (const u32 member : points.membersOf(p))
                whole.push_back(member);
        }
        std::sort(whole.begin(), whole.end());
        whole.erase(std::unique(whole.begin(), whole.end()), whole.end());
        list = std::move(whole);
    }
    // A strip a cap closed has a far side still, but no border there.
    if (level == MeshLevel::Border)
        std::erase_if(list, [&](u32 e) { return !after.topology().isBoundary(geom::EdgeId(e)); });
    selection.At(level).SetAll(list);
}

} // namespace

bool KeepsActor(const EditSession::DrawnStands& stands, std::span<const MeshGeometryEdit::Change> changes,
                bool forward) {
    if (!stands || changes.empty())
        return false;
    for (const MeshGeometryEdit::Change& change : changes) {
        if (!change.before || !change.after)
            return false;
        // A first edit began at the mesh its gesture prepared, not the file's
        // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.6).
        const wem::Mesh& from = forward ? (change.prepared ? *change.prepared : *change.before) : *change.after;
        if (!stands(change.mesh, from, forward ? *change.after : *change.before))
            return false;
    }
    return true;
}

std::shared_ptr<const wem::Mesh> EditSession::CaptureMesh(u32 mesh) const {
    if (model_ >= document_.models.size() || mesh >= document_.models[model_].meshes.size())
        return nullptr;
    if (mesh < shared_.size() && shared_[mesh])
        return shared_[mesh];
    return std::make_shared<const wem::Mesh>(document_.models[model_].meshes[mesh]);
}

std::shared_ptr<const wem::Mesh> EditSession::ShareMesh(u32 mesh) {
    std::shared_ptr<const wem::Mesh> now = CaptureMesh(mesh);
    if (now) {
        shared_.resize(std::max<usize>(shared_.size(), static_cast<usize>(mesh) + 1));
        shared_[mesh] = now;
    }
    return now;
}

void EditSession::MoveCounters(u32 mesh, bool renumbered) {
    const usize size = std::max<usize>(mesh + 1, meshTopology_.size());
    meshTopology_.resize(size, 0);
    meshPositions_.resize(size, 0);
    selectionStamps_.resize(size, {~0u, ~0u});
    if (renumbered)
        ++meshTopology_[mesh];
    ++meshPositions_[mesh];
    selectionStamps_[mesh] = {meshTopology_[mesh], meshPositions_[mesh]};
}

void EditSession::MoveReshaped(u32 mesh) {
    MoveCounters(mesh, true);
    NoteReshaped(mesh);
}

void EditSession::OweWrite(u32 mesh) {
    std::vector<u32>& owed = impl_->keptWrites;
    if (std::find(owed.begin(), owed.end(), mesh) == owed.end())
        owed.push_back(mesh);
}

void EditSession::NoteWritten(u32 mesh, const wem::Mesh& was) {
    const wem::Mesh& now = document_.models[model_].meshes[mesh];
    const bool first = !geom::IsModelled(was) && geom::IsModelled(now);
    const bool back = geom::IsModelled(was) && !geom::IsModelled(now);
    std::erase(impl_->swapsNoted, mesh);
    if (first)
        impl_->swapsNoted.push_back(mesh);
    ++generation_;
    ++selectionSerial_;
    ++selectionFollowed_;
    if (builtRevision_ == revision_ && impl_->drawnStands && impl_->drawnStands(mesh, was, now)) {
        MoveCounters(mesh, first || back);
        OweWrite(mesh);
        return;
    }
    MoveReshaped(mesh);
    RequestReshape();
}

void EditSession::Redraw(std::span<const u32> meshes) {
    for (const u32 mesh : meshes)
        NoteReshaped(mesh);
    if (!meshes.empty())
        RequestReshape();
}

void EditSession::BeginLive(LiveGesture gesture, bool reshaped) {
    // Every gesture finishes at the Shading section's angle, whichever path
    // opened it (X7).
    gesture.creaseAngle = ElementToolState().creaseAngle * 0.0174532925f;
    // A click that picked and opened this gesture on one frame: the pick is a
    // step of its own, before the gesture's, as a held press's is (UND-3). It
    // is read as the gesture opened on it, before a tool selected its own.
    if (impl_->recording && !impl_->live) {
        ElementSelections now = std::move(impl_->elementPicks);
        impl_->elementPicks = gesture.selectionBefore;
        RecordSelection(/*acted=*/true, /*held=*/false);
        impl_->elementPicks = std::move(now);
    }
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        // A first edit wrote the prepared mesh over the file's: its elements
        // are the view's now, which is a renumbering of the document's.
        const bool first = change.before && !geom::IsModelled(*change.before);
        if (first && !reshaped) {
            NoteWritten(change.mesh, *change.before);
        } else if (reshaped) {
            MoveReshaped(change.mesh);
            if (first)
                impl_->swapsNoted.push_back(change.mesh);
        } else {
            MoveCounters(change.mesh, false);
        }
        if (change.mesh < shared_.size())
            shared_[change.mesh].reset();
    }
    impl_->live = std::move(gesture);
    ++generation_;
    ++selectionSerial_;
    ++selectionFollowed_;
    if (reshaped)
        RequestReshape();
}

void EditSession::NoteLiveWrite(u32 mesh) {
    const usize size = std::max<usize>(mesh + 1, meshPositions_.size());
    meshTopology_.resize(size, 0);
    meshPositions_.resize(size, 0);
    selectionStamps_.resize(size, {~0u, ~0u});
    ++meshPositions_[mesh];
    ++generation_;
}

void EditSession::NoteLiveReshape(u32 mesh) {
    MoveReshaped(mesh);
    ++generation_;
    ++selectionSerial_;
    ++selectionFollowed_;
    RequestReshape();
}

f32 FinishAngle(const EditSession& session, const LiveGesture& gesture) {
    const bool hard = gesture.tool == LiveTool::Chamfer && gesture.level == MeshLevel::Edge &&
                      session.ElementToolState().chamferHard;
    return hard ? 0.0f : gesture.creaseAngle;
}

bool EditSession::ApplyLive() {
    if (!impl_->live)
        return false;
    if (impl_->live->picture)
        return CancelLive();
    // Taken out first: the commit below must not settle it again.
    LiveGesture gesture = std::move(*impl_->live);
    impl_->live.reset();
    MeshGeometryEdit edit;
    edit.level = gesture.level;
    edit.renumbers = gesture.renumbers;
    edit.selectionBefore = std::move(gesture.selectionBefore);
    edit.symmetry = std::move(gesture.symmetry);
    ElementSelections after = impl_->elementPicks;
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    bool refused = false;
    for (usize i = 0; i < gesture.captured.size(); ++i) {
        const u32 mesh = gesture.captured[i].mesh;
        if (mesh >= meshes.size())
            continue;
        wem::Mesh& target = meshes[mesh];
        if (i < gesture.plans.size()) {
            target.ensureConnectivity();
            // A finish can refuse -- a Chamfer at 0 -- and put the mesh back
            // as it began: its output names nothing then.
            if (!gesture.finished) {
                const auto& change = gesture.captured[i];
                if (gesture.mapWalls && change.before)
                    MapWalls(target, gesture.plans[i], (change.prepared ? change.prepared : change.before)->faceCount());
                geom::FinishTool(target, gesture.plans[i], FinishAngle(*this, gesture));
                refused = refused || gesture.plans[i].refused();
            }
            edit.renumbers = edit.renumbers || gesture.plans[i].renumbers;
            if (gesture.places.empty() && gesture.planSelects && gesture.plans[i].renumbers &&
                !gesture.plans[i].refused())
                SelectOutput(after, mesh, gesture.level, gesture.plans[i].selection, target);
        }
        // A tool that keeps the selection through its renumbering finds it
        // again where it stood (cause 11).
        if (i < gesture.places.size() && !refused)
            SelectAt(after.Of(mesh), gesture.places[i], target);
        // A renumbered mesh's primary names an element of the level, or
        // nothing (XFM-1).
        const bool renumbered = i < gesture.plans.size() ? gesture.plans[i].renumbers : gesture.renumbers;
        if (renumbered && gesture.level != MeshLevel::Mesh && after.primaryMesh == mesh &&
            !after.Of(mesh).At(gesture.level).Contains(after.primaryElement)) {
            const std::vector<u32>& left = after.Of(mesh).At(gesture.level).Items();
            after.primaryElement = left.empty() ? wem::kInvalidIndex : left.front();
        }
        edit.changes.push_back({mesh, gesture.captured[i].before, std::make_shared<const wem::Mesh>(target),
                                gesture.captured[i].prepared});
    }
    std::optional<ElementSelections> restore;
    if (refused)
        restore = edit.selectionBefore;
    edit.selectionAfter = std::move(after);
    const std::vector<MeshGeometryEdit::Change> changes = edit.changes;
    LiveApplied applied;
    for (const wem::geom::ModelPlan& plan : gesture.plans)
        if (plan.refused() && applied.refused == wem::geom::ModelRefusal::None)
            applied.refused = plan.refusal;
    applied.journalled = Commit(EditStep(std::move(edit)));
    State<LiveApplied>() = applied;
    if (!applied.journalled) {
        // Nothing to journal: whatever the gesture left is the document's. A
        // mesh it left where it began is drawn as its live writes left it,
        // which the last of them may not be: it is written once more. A
        // refused finish gives the selection back as it began.
        if (restore)
            impl_->elementPicks = std::move(*restore);
        ++generation_;
        ++selectionSerial_;
        ++selectionFollowed_;
        if (builtRevision_ == revision_ && KeepsActor(impl_->drawnStands, changes, true)) {
            for (const MeshGeometryEdit::Change& change : changes)
                OweWrite(change.mesh);
        } else {
            for (const MeshGeometryEdit::Change& change : changes)
                NoteReshaped(change.mesh);
            RequestReshape();
        }
    }
    return true;
}

void EditSession::BeginHostGesture(HostGesture gesture) {
    Settle();
    host_ = std::move(gesture);
}

void EditSession::EndHostGesture(const void* token) {
    if (host_ && host_->token == token)
        host_.reset();
}

bool EditSession::ApplyHost() {
    if (!host_)
        return false;
    HostGesture gesture = std::move(*host_);
    host_.reset();
    if (gesture.apply)
        gesture.apply(*this);
    return true;
}

bool EditSession::CancelHost() {
    if (!host_)
        return false;
    HostGesture gesture = std::move(*host_);
    host_.reset();
    if (gesture.cancel)
        gesture.cancel(*this);
    return true;
}

bool EditSession::CancelLive() {
    if (!impl_->live)
        return false;
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    for (const MeshGeometryEdit::Change& change : impl_->live->captured) {
        if (change.mesh >= meshes.size() || !change.before)
            continue;
        const wem::Mesh was = std::exchange(meshes[change.mesh], *change.before);
        NoteWritten(change.mesh, was);
        shared_.resize(std::max<usize>(shared_.size(), change.mesh + 1));
        shared_[change.mesh] = change.before;
    }
    impl_->elementPicks = std::move(impl_->live->selectionBefore);
    impl_->live.reset();
    ++selectionSerial_;
    ++selectionFollowed_;
    ++generation_;
    return true;
}

void EditSession::DropUnchanged(MeshGeometryEdit& edit) {
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    std::erase_if(edit.changes, [&](const MeshGeometryEdit::Change& change) {
        if (!change.before && change.after)
            return false; // a mesh this entry added (§3.16): there is nothing to compare
        if (!change.before || !change.after || change.mesh >= meshes.size())
            return true;
        if (geom::IsModelled(*change.before))
            return wem::SameReflected(*change.before, *change.after);
        // A first edit is compared with its mesh untouched, the one its gesture
        // wrote where it kept it. Equal, and the file's mesh goes back: a mesh
        // nobody modified is never left welded (U2).
        const bool same = change.prepared
                              ? wem::SameReflected(*change.prepared, *change.after)
                              : wem::SameReflected(UntouchedMesh(*change.before), *change.after);
        // Live Symmetry keeps the numbering its copies are found by, which the
        // file's own mesh does not have.
        const bool kept = std::any_of(edit.symmetry.begin(), edit.symmetry.end(), [&](const SymmetryChange& one) {
            return one.mesh == change.mesh && one.after;
        });
        if (!same || kept)
            return false;
        meshes[change.mesh] = *change.before;
        NoteWritten(change.mesh, *change.after);
        shared_.resize(std::max<usize>(shared_.size(), change.mesh + 1));
        shared_[change.mesh] = change.before;
        return true;
    });
}

} // namespace whiteout::flakes::edit
