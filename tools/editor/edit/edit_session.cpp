#include "edit/edit_session.h"

#include "edit/anim_curve_keys.h"
#include "edit/anim_key_ops.h"
#include "edit/anim_sample.h"
#include "edit/bone_display.h"
#include "edit/edit_journal.h"
#include "edit/edit_step.h"
#include "edit/effect_view.h"
#include "edit/element_selection.h"
#include "edit/element_view.h"
#include "edit/geometry_edits.h"
#include "edit/live_symmetry.h"
#include "edit/element_edits.h"
#include "edit/handle_table.h"
#include "edit/key_reduce_tool.h"
#include "edit/list_click.h"
#include "edit/material_preview.h"
#include "edit/mesh_view.h"
#include "edit/node_edits.h"
#include "edit/node_view.h"
#include "edit/pose_stage_edits.h"
#include "edit/skin_pose.h"
#include "edit/skin_state.h"
#include "edit/texture_set_staging.h"
#include "edit/timeline_state.h"
#include "edit/transform_options.h"
#include "edit/tvanim.h"
#include "edit/uv_state.h"

#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/skinning/points.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <atomic>
#include <type_traits>
#include <utility>

namespace whiteout::flakes::edit {

namespace {

/// A step that moves what the drawn profile holds: a mask, or the profile.
bool MovesPresence(const EditStep& step) {
    return std::holds_alternative<ProfileMaskEdit>(step.kind) || std::holds_alternative<ProfileEdit>(step.kind);
}

} // namespace

u32 ListClick(NodeSelection& picks, u32 anchor, u32 node, bool ctrl, bool shift,
              const std::vector<u32>& rows) {
    return ListClick<NodeSelection, u32>(picks, anchor, node, ctrl, shift, rows);
}

// ---- EditSession ------------------------------------------------------------

/// What the header names without defining: each workspace's state, the caches,
/// the journal, and the selection as the journal last saw it.
struct EditSession::Impl {
    NodeViewOptions view;
    MeshViewOptions meshView;
    UvViewOptions uvView;
    PhysicsViewOptions physicsView;
    EffectViewOptions effectView;
    PhysicsSelection physicsPicks;
    KeyReduceSettings keyReduce;
    ElementSelections elementPicks;
    UvSelections uvPicks;
    std::optional<LiveGesture> live;
    OpaqueCache elementCache;
    OpaqueCache uvCache;
    ElementTools elementTools;
    SkinSelection skinPicks;
    SkinViewOptions skinView;
    SkinToolState skinTool;
    PoseStripState poseStrip;
    /// The point tables and the mesh numbering they were built at. A cache of
    /// what the document already says.
    std::vector<::whiteout::models::wem::skinning::PointTable> points;
    u32 pointsNumbering = ~0u;
    /// Per mesh, the (topology, positions) counters its table was built at.
    std::vector<std::pair<u32, u32>> pointsKeys;
    TransformOptions transform;
    /// A cache of what the document says, minted on the first read.
    HandleTable handles;
    MaterialPreviewOptions preview;
    TextureSetStaging textureSets;
    MaterialSelection materialPicks;
    TimelineState timeline;
    /// `State<T>`'s objects, by their type's key.
    std::vector<std::pair<const void*, OpaqueCache>> slots;

    EditJournal journal;
    /// The selection as the journal last saw it, and the change a held button
    /// is still making (`RecordSelection`).
    SelectionState recordedSelection;
    std::optional<SelectionState> heldSelection;
    /// A host records the selection: only then is there a click for a gesture's
    /// start to journal first (UND-3).
    bool recording = false;
    /// The tab's geoset view sets as the host last handed them over, and
    /// whether a step has put others in their place since (`KeepGeosetView`).
    std::vector<i32> hiddenGeosets;
    std::vector<i32> frozenGeosets;
    std::vector<i32> seeThroughGeosets;
    bool geosetsStepped = false;
    /// The journal's cursor when the open group began, and the next group id.
    usize groupStart = 0;
    u32 nextGroup = 1;
    /// Live geometry's tiers (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.3): the
    /// host's answer, the meshes owed a write, and whether the step being
    /// followed kept the actor.
    EditSession::DrawnStands drawnStands;
    std::vector<u32> keptWrites;
    bool keptStep = false;
    /// Since the last build: the meshes whose topology moved, and whether
    /// anything else the actor draws did (`ReshapedSinceBuild`).
    std::vector<u32> reshaped;
    bool wholeSinceBuild = false;
};

EditSession::EditSession(wem::Document document, wem::ProfileId profile)
    : document_(std::move(document)), profile_(profile), builtProfile_(profile), impl_(std::make_unique<Impl>()) {
    static std::atomic<u64> next{0};
    serial_ = ++next;
    // EDIT_MODE_AUTO_IK_PLAN.md P3: every model enters the editor here, whether
    // it was converted, a `.wem` or glTF, so its rig record is detected here
    // once when it has none. This is before anyone marks the save point, so an
    // old `.wem` opened here does not read as changed.
    for (u32 m = 0; m < document_.models.size(); ++m) {
        wem::RigDetectOptions options;
        options.poses = RigPosesOf(document_, m);
        wem::EnsureRig(document_.models[m], options);
        // EDIT_MODE_RIGGING_DESIGN.md §3-§4: how each bone is drawn, read off
        // the skin once, here for the same reason.
        EnsureDisplay(document_.models[m]);
    }
    OpenSymmetry(*this);
}

EditSession::EditSession(EditSession&&) noexcept = default;
EditSession& EditSession::operator=(EditSession&&) noexcept = default;
EditSession::~EditSession() = default;

wem::NodeTree* EditSession::Nodes() {
    if (model_ >= document_.models.size())
        return nullptr;
    return &document_.models[model_].nodes;
}

const wem::NodeTree* EditSession::Nodes() const {
    if (model_ >= document_.models.size())
        return nullptr;
    return &document_.models[model_].nodes;
}

std::span<const wem::NodePresence> EditSession::Presence() const {
    const wem::NodeTree* tree = Nodes();
    if (!tree)
        return {};
    if (presenceRevision_ != revision_ || presenceProfile_ != DrawnProfile()) {
        presence_ = wem::NodePresenceIn(*tree, DrawnProfile());
        // An IK goal or pole is in no written file and is edited here all the
        // same (EDIT_MODE_ANIMATION_NEXT_PLAN.md K2): the one rule this side
        // adds, which the overlay, the selection and the lists all read.
        for (u32 n = 0; n < tree->size() && n < presence_.size(); ++n) {
            const wem::Node& node = tree->nodes[n];
            if (!node.removed && wem::IsAuthoringNode(node) && wem::HasProfile(node.profiles, DrawnProfile()))
                presence_[n] = wem::NodePresence::Present;
        }
        presenceRevision_ = revision_;
        presenceProfile_ = DrawnProfile();
    }
    return presence_;
}

wem::NodePresence EditSession::PresenceOf(u32 node) const {
    const std::span<const wem::NodePresence> presence = Presence();
    return node < presence.size() ? presence[node] : wem::NodePresence::Present;
}

std::vector<u8> EditSession::AbsentNodes() const {
    const std::span<const wem::NodePresence> presence = Presence();
    std::vector<u8> out(presence.size(), 0);
    for (usize n = 0; n < presence.size(); ++n)
        out[n] = presence[n] == wem::NodePresence::Absent ? 1 : 0;
    return out;
}

bool EditSession::MeshInProfile(u32 mesh) const {
    if (model_ >= document_.models.size() || mesh >= document_.models[model_].meshes.size())
        return true;
    return MeshDrawnIn(document_.models[model_].meshes[mesh], DrawnProfile());
}

std::span<const wem::skinning::PointTable> EditSession::AllPoints() const {
    if (model_ >= document_.models.size())
        return {};
    const std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    // A merge renumbers every mesh; a geometry edit moves one mesh's counters
    // (EDIT_MODE_MODELLING_DESIGN.md §7.2), and only that table is rebuilt.
    // Weights, which every Skin command writes, the table does not read
    // (EDIT_MODE_SKIN_DESIGN.md §3.2). Still one contiguous span (plan C52).
    if (impl_->pointsNumbering != meshNumbering_ || impl_->points.size() != meshes.size()) {
        impl_->points.assign(meshes.size(), {});
        impl_->pointsKeys.assign(meshes.size(), {~0u, ~0u});
        impl_->pointsNumbering = meshNumbering_;
    }
    for (u32 m = 0; m < meshes.size(); ++m) {
        const std::pair<u32, u32> key{TopologyNumbering(m), PositionNumbering(m)};
        if (impl_->pointsKeys[m] == key)
            continue;
        impl_->points[m] = wem::skinning::BuildPointTable(meshes[m]);
        impl_->pointsKeys[m] = key;
    }
    return impl_->points;
}

std::vector<u32> EditSession::TopologyNumberings() const {
    const usize meshes = model_ < document_.models.size() ? document_.models[model_].meshes.size() : 0;
    std::vector<u32> out(meshes);
    for (u32 m = 0; m < meshes; ++m)
        out[m] = TopologyNumbering(m);
    return out;
}

std::vector<u32> EditSession::PositionNumberings() const {
    const usize meshes = model_ < document_.models.size() ? document_.models[model_].meshes.size() : 0;
    std::vector<u32> out(meshes);
    for (u32 m = 0; m < meshes; ++m)
        out[m] = PositionNumbering(m);
    return out;
}

const wem::skinning::PointTable& EditSession::Points(u32 mesh) const {
    static const wem::skinning::PointTable kEmpty;
    const std::span<const wem::skinning::PointTable> all = AllPoints();
    return mesh < all.size() ? all[mesh] : kEmpty;
}

bool EditSession::Commit(EditStep edit) {
    // The net under every builder that did not settle first (plan C45): the
    // open gesture is journalled before this entry, and before its empty check.
    Settle();
    // A press that selected and then dragged: the selection first, so the
    // first Undo takes back the drag and the second the click.
    JournalHeldSelection();
    ++selectionFollowed_;
    if (auto* geometry = std::get_if<MeshGeometryEdit>(&edit.kind)) {
        DropUnchanged(*geometry);
        if (KeepSymmetric(*this, *geometry))
            DropUnchanged(*geometry);
        // A soft body's places name faces by number: they follow the renumbering.
        FollowSoftPlaces(document_, model_, *geometry);
    }
    if (auto* physics = std::get_if<PhysicsEdit>(&edit.kind); physics != nullptr && physicsCommit_ != nullptr)
        physicsCommit_(document_, model_, impl_->physicsView, *physics);
    // An IK goal and pole rest on their limb (EDIT_MODE_LIMB_IK_DESIGN.md §5.2),
    // and an explicit rig's keys move with the rest they are the whole local of.
    if (auto* rest = std::get_if<NodeRestEdit>(&edit.kind)) {
        FollowIkControlRests(document_, model_, *rest);
        FollowRestChannels(document_, model_, *rest);
    }
    if (auto* remove = std::get_if<MeshRemoveEdit>(&edit.kind)) {
        remove->hiddenBefore = impl_->hiddenGeosets;
        remove->frozenBefore = impl_->frozenGeosets;
        remove->seeThroughBefore = impl_->seeThroughGeosets;
    }
    if (Empty(edit))
        return false;
    numbering_ += RenumbersNodes(edit) ? 1 : 0;
    materialNumbering_ += RenumbersMaterials(edit) ? 1 : 0;
    clipNumbering_ += RenumbersClips(edit) ? 1 : 0;
    meshNumbering_ += RenumbersMeshes(edit) ? 1 : 0;
    FollowMaterials(edit, true);
    FollowClips(edit, true);
    FollowMeshes(edit, true);
    FollowProfile(edit, true);
    FollowGeometry(edit, true);
    FollowSymmetryRecords();
    NoteWhole(edit);
    // The journal holds no prepared copy.
    if (auto* geometry = std::get_if<MeshGeometryEdit>(&edit.kind))
        for (MeshGeometryEdit::Change& change : geometry->changes)
            change.prepared.reset();
    const bool presence = MovesPresence(edit);
    StampRevisions(edit, revision_ + 1);
    impl_->journal.Push(std::move(edit));
    ++revision_;
    SettleKept();
    ++generation_;
    if (presence)
        FollowPresence();
    return true;
}

// ---- The open gesture (EDIT_MODE_MODELLING_DESIGN.md §5.4, §7.1) --------------

namespace {

namespace geom = ::whiteout::models::wem::geom;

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

/// Whether @p changes, stepped @p forward, keep the actor (`DrawnStands`).
bool KeepsActor(const EditSession::DrawnStands& stands, std::span<const MeshGeometryEdit::Change> changes,
                bool forward) {
    if (!stands || changes.empty())
        return false;
    for (const MeshGeometryEdit::Change& change : changes) {
        if (!change.before || !change.after)
            return false;
        // A first edit's actor was drawn again welded when its gesture began
        // (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md §4.6): what it draws is the mesh
        // the gesture prepared, not the file's.
        const wem::Mesh& from = forward ? (change.prepared ? *change.prepared : *change.before) : *change.after;
        const wem::Mesh& to = forward ? *change.after : *change.before;
        // A first edit's weld renumbers the mesh, and so does its undo.
        if (!geom::IsModelled(from) || !geom::IsModelled(to) || !stands(change.mesh, from, to))
            return false;
    }
    return true;
}

} // namespace

std::shared_ptr<const wem::Mesh> EditSession::CaptureMesh(u32 mesh) const {
    if (model_ >= document_.models.size() || mesh >= document_.models[model_].meshes.size())
        return nullptr;
    if (mesh < shared_.size() && shared_[mesh])
        return shared_[mesh];
    return std::make_shared<const wem::Mesh>(document_.models[model_].meshes[mesh]);
}

void EditSession::MoveCounters(u32 mesh, bool renumbered) {
    const usize size = std::max<usize>(mesh + 1, meshTopology_.size());
    meshTopology_.resize(size, 0);
    meshPositions_.resize(size, 0);
    selectionStamps_.resize(size, {~0u, ~0u});
    if (renumbered) {
        ++meshTopology_[mesh];
        NoteReshaped(mesh);
    }
    ++meshPositions_[mesh];
    selectionStamps_[mesh] = {meshTopology_[mesh], meshPositions_[mesh]};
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
    bool rebuild = reshaped;
    for (const MeshGeometryEdit::Change& change : gesture.captured) {
        // A first edit wrote the prepared mesh over the file's: its elements
        // are the view's now, which is a renumbering of the document's, and
        // the actor has other vertices.
        const bool first = change.before && !geom::IsModelled(*change.before);
        MoveCounters(change.mesh, reshaped || first);
        rebuild = rebuild || first;
        if (change.mesh < shared_.size())
            shared_[change.mesh].reset();
    }
    impl_->live = std::move(gesture);
    ++generation_;
    ++selectionSerial_;
    ++selectionFollowed_;
    if (rebuild)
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
    MoveCounters(mesh, true);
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
                impl_->keptWrites.push_back(change.mesh);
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
        meshes[change.mesh] = *change.before;
        MoveCounters(change.mesh, true);
        shared_.resize(std::max<usize>(shared_.size(), change.mesh + 1));
        shared_[change.mesh] = change.before;
    }
    impl_->elementPicks = std::move(impl_->live->selectionBefore);
    impl_->live.reset();
    ++selectionSerial_;
    ++selectionFollowed_;
    ++generation_;
    RequestReshape();
    return true;
}

void EditSession::DropUnchanged(MeshGeometryEdit& edit) {
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    bool restored = false;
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
        MoveCounters(change.mesh, true);
        shared_.resize(std::max<usize>(shared_.size(), change.mesh + 1));
        shared_[change.mesh] = change.before;
        restored = true;
        return true;
    });
    if (restored) {
        ++generation_;
        RequestReshape();
    }
}

void EditSession::SetDrawnStands(DrawnStands stands) {
    impl_->drawnStands = std::move(stands);
}

std::vector<u32> EditSession::TakeKeptWrites() {
    return std::exchange(impl_->keptWrites, {});
}

void EditSession::MarkBuilt() {
    builtRevision_ = revision_;
    builtProfile_ = profile_;
    meshRemapSinceBuild_.clear();
    impl_->reshaped.clear();
    impl_->wholeSinceBuild = false;
}

std::optional<std::vector<u32>> EditSession::ReshapedSinceBuild() const {
    if (impl_->wholeSinceBuild)
        return std::nullopt;
    return impl_->reshaped;
}

void EditSession::RequestRebuild() {
    impl_->wholeSinceBuild = true;
    ++rebuildSerial_;
}

void EditSession::NoteReshaped(u32 mesh) {
    const auto at = std::lower_bound(impl_->reshaped.begin(), impl_->reshaped.end(), mesh);
    if (at == impl_->reshaped.end() || *at != mesh)
        impl_->reshaped.insert(at, mesh);
}

void EditSession::NoteWhole(const EditStep& step) {
    if (DrawsNothing(step))
        return;
    // A geometry or UV step reshapes its meshes and nothing else, unless it
    // added or took one away, or moved what a section is.
    const std::vector<MeshGeometryEdit::Change>* changes = nullptr;
    if (const auto* geometry = std::get_if<MeshGeometryEdit>(&step.kind))
        changes = &geometry->changes;
    else if (const auto* uv = std::get_if<UvEdit>(&step.kind))
        changes = &uv->changes;
    bool whole = changes == nullptr;
    for (usize i = 0; changes && i < changes->size() && !whole; ++i) {
        const MeshGeometryEdit::Change& change = (*changes)[i];
        if (!change.before || !change.after || change.before->sections.size() != change.after->sections.size()) {
            whole = true;
            continue;
        }
        for (usize s = 0; s < change.before->sections.size() && !whole; ++s) {
            wem::MeshSection a = change.before->sections[s];
            a.bounds = change.after->sections[s].bounds;
            whole = !wem::SameReflected(a, change.after->sections[s]);
        }
    }
    impl_->wholeSinceBuild = impl_->wholeSinceBuild || whole;
}

void EditSession::SettleKept() {
    if (std::exchange(impl_->keptStep, false))
        builtRevision_ = revision_;
}

void EditSession::StampRevisions(const EditStep& step, u32 revision) {
    if (ReadsNothing(step) || BlendsOnly(step)) {
        impl_->keptStep |= revision == builtRevision_ + 1;
        return;
    }
    if (DrawsNothing(step))
        return;
    State<DrawnRevision>().at = revision;
    if (!PhysicsDrawsNothing(step))
        State<BodiesRevision>().at = revision;
}

void EditSession::FollowSymmetryRecords() {
    for (const u32 mesh : RecordSymmetry(*this))
        if (mesh < shared_.size())
            shared_[mesh].reset();
}

void EditSession::FollowGeometry(const EditStep& step, bool forward) {
    // The snapshots a step carries. A UV step's and a set step's follow the
    // geometry step's rule (EDIT_MODE_UV_PLAN.md P4): each writes whole meshes,
    // so the views, the casts and the shared snapshot move exactly as a move's
    // do. Neither renumbers an element -- a UV edit writes corner values and
    // Bool layers -- so only a first edit's weld counts as one.
    const auto* geometry = std::get_if<MeshGeometryEdit>(&step.kind);
    const auto* uv = std::get_if<UvEdit>(&step.kind);
    const auto* sets = std::get_if<UvSetEdit>(&step.kind);
    if (geometry) {
        FollowSymmetry(*this, *geometry, forward);
        if (geometry->changes.empty()) {
            impl_->elementPicks = forward ? geometry->selectionAfter : geometry->selectionBefore;
            ++selectionSerial_;
            return;
        }
    }
    std::vector<MeshGeometryEdit::Change> setChanges;
    const std::vector<MeshGeometryEdit::Change>* changes = nullptr;
    if (geometry) {
        changes = &geometry->changes;
    } else if (uv) {
        changes = &uv->changes;
    } else if (sets) {
        for (const UvSetEdit::MeshChange& change : sets->meshes)
            setChanges.push_back({change.mesh, change.before, change.after});
        changes = &setChanges;
    } else {
        // Any other kind may write a mesh -- an extent's bounds, a slot
        // removal's sections, a merge -- and a list of the kinds that do
        // cannot be kept true (§7.1): no snapshot is shared past it.
        shared_.clear();
        // A re-bind moved every mesh and the rest the pose feed reads from: the
        // actor built before it would draw the old rest, or the pose twice.
        if (std::holds_alternative<RebindEdit>(step.kind))
            RequestRebuild();
        // So did a rescale, a merge and a placement, to the meshes they name.
        if (std::holds_alternative<SceneImageEdit>(step.kind) || std::holds_alternative<ScenePlaceEdit>(step.kind)) {
            for (const u32 mesh : ReshapesMeshes(step))
                MoveCounters(mesh, true);
            RequestRebuild();
        }
        return;
    }
    const bool renumbers = geometry && geometry->renumbers;
    const u32 count = static_cast<u32>(document_.models[model_].meshes.size());
    shared_.resize(std::max<usize>(shared_.size(), count));
    // A step the actor already draws as it now stands, but for the values its
    // live write carries, keeps the actor (EDIT_MODE_LIVE_GEOMETRY_DESIGN.md
    // §4.3): positions counters alone, a write owed, nothing rebuilt. Its
    // selection is the step's, as below.
    if (!sets && !renumbers && builtRevision_ == revision_ && KeepsActor(impl_->drawnStands, *changes, forward)) {
        for (const MeshGeometryEdit::Change& change : *changes) {
            MoveCounters(change.mesh, false);
            if (change.mesh < shared_.size())
                shared_[change.mesh] = forward ? change.after : change.before;
            // A first edit's weld renumbered the mesh when it began, and Skin
            // holds vertices (§7.3).
            if (!geom::IsModelled(*change.before) && change.mesh < impl_->skinPicks.meshes.size()) {
                impl_->skinPicks.meshes[change.mesh].Clear();
                if (impl_->skinPicks.primaryMesh == change.mesh) {
                    impl_->skinPicks.primaryMesh = wem::kInvalidIndex;
                    impl_->skinPicks.primaryVertex = wem::kInvalidIndex;
                }
            }
            if (std::find(impl_->keptWrites.begin(), impl_->keptWrites.end(), change.mesh) == impl_->keptWrites.end())
                impl_->keptWrites.push_back(change.mesh);
        }
        if (geometry)
            impl_->elementPicks = forward ? geometry->selectionAfter : geometry->selectionBefore;
        if (uv)
            impl_->uvPicks = forward ? uv->selectionAfter : uv->selectionBefore;
        ++selectionSerial_;
        impl_->keptStep = true;
        return;
    }
    const u32 numberingWas = meshNumbering_;
    u32 added = 0;
    for (const MeshGeometryEdit::Change& change : *changes) {
        if (!change.before) {
            // A mesh this entry added, or took away again: the model's list is
            // another shape, so everything keyed on it is stale (§3.16).
            ++meshNumbering_;
            ++added;
            shared_.clear();
            shared_.resize(std::max<usize>(count, static_cast<usize>(change.mesh) + 1));
        }
        // Every committed geometry change moves the topology counter (§7.2):
        // the actor, its maps, the views and the casts are all of other
        // triangles now, a move's and a row-only tool's included. Whether the
        // ELEMENTS renumbered is another question, for the selections: a first
        // edit, either way, swaps the file's mesh and the welded one.
        const bool first = change.before && !geom::IsModelled(*change.before);
        const bool renumbered = renumbers || first;
        MoveCounters(change.mesh, true);
        if (change.mesh < shared_.size())
            shared_[change.mesh] = forward ? change.after : change.before;
        // Skin holds vertices, and a renumbering moved them (§7.3).
        if (renumbered && change.mesh < impl_->skinPicks.meshes.size()) {
            impl_->skinPicks.meshes[change.mesh].Clear();
            if (impl_->skinPicks.primaryMesh == change.mesh) {
                impl_->skinPicks.primaryMesh = wem::kInvalidIndex;
                impl_->skinPicks.primaryVertex = wem::kInvalidIndex;
            }
        }
    }
    // Meshes added at the end, or taken off it again: every other index stands,
    // and with it its view and selection (UND-1).
    if (added != 0) {
        const u32 was = forward ? count - std::min(added, count) : count + added;
        std::vector<u32> through(was);
        for (u32 m = 0; m < was; ++m)
            through[m] = m < count ? m : wem::kInvalidIndex;
        FollowMeshList(through, count, numberingWas, wem::kInvalidIndex);
        // The Mesh level's picks are no step's: a mesh taken off the end
        // takes its pick with it (MIR-3).
        meshPicks_.Prune(count);
    }
    // The selection the entry carries, but never the serial: a restored serial
    // would repeat a number a publisher already saw (§4.3). A set step carries
    // none, and keeps what was selected.
    if (geometry)
        impl_->elementPicks = forward ? geometry->selectionAfter : geometry->selectionBefore;
    if (uv)
        impl_->uvPicks = forward ? uv->selectionAfter : uv->selectionBefore;
    ++selectionSerial_;
    RequestReshape();
}

namespace {

/// Where a selected row goes when a removal renumbers its list: through the
/// remap when it survived, and otherwise to the row that took its index, or
/// the one above when it was the last (§4.4).
u32 FollowRemoval(u32 picked, const std::vector<u32>& remap) {
    if (picked < remap.size() && remap[picked] != wem::kInvalidIndex)
        return remap[picked];
    return picked;
}

u32 Clamped(u32 picked, usize count) {
    if (count == 0)
        return wem::kInvalidIndex;
    if (picked == wem::kInvalidIndex)
        return 0;
    return std::min(picked, static_cast<u32>(count - 1));
}

/// @p remap read backwards: new index -> old, `kInvalidNode` for an index that
/// no node held before. What undoing a removal or a reordering link does to
/// every set of node indices the session keeps.
std::vector<u32> InverseRemap(const std::vector<u32>& remap) {
    std::vector<u32> back(remap.size(), wem::kInvalidNode);
    for (u32 old = 0; old < remap.size(); ++old)
        if (remap[old] < back.size())
            back[remap[old]] = old;
    return back;
}

} // namespace

void EditSession::PruneMaterialPicks() {
    const usize slots =
        model_ < document_.models.size() ? document_.models[model_].materialSlots.size() : 0;
    impl_->materialPicks.slot = Clamped(impl_->materialPicks.slot, slots);
    impl_->materialPicks.texture = Clamped(impl_->materialPicks.texture, document_.textures.size());
}

namespace {

/// @p strip's node indices through @p through, dropping what it maps to none.
template <class Through>
void FollowPoseNodes(PoseStripState& strip, Through&& through) {
    const auto follow = [&](std::vector<NodeDelta>& deltas) {
        std::vector<NodeDelta> kept;
        kept.reserve(deltas.size());
        for (NodeDelta delta : deltas) {
            delta.node = through(delta.node);
            if (delta.node != wem::kInvalidNode)
                kept.push_back(delta);
        }
        deltas = std::move(kept);
    };
    follow(strip.deltas);
    follow(strip.parked);
    follow(strip.flexHeld);
    follow(strip.stress.deltasBefore);
    StressState& stress = strip.stress;
    std::vector<u32> bones;
    usize at = stress.at;
    for (usize i = 0; i < stress.bones.size(); ++i) {
        const u32 bone = through(stress.bones[i]);
        if (bone != wem::kInvalidNode) {
            bones.push_back(bone);
        } else if (i < stress.at) {
            --at;
        } else if (i == stress.at) {
            // The bone being walked went: on to the next, from its start.
            stress.stage = 0;
            stress.phase = 0.0f;
        }
    }
    stress.bones = std::move(bones);
    stress.at = at;
    for (StressRow& row : stress.rows)
        row.bone = through(row.bone);
    std::erase_if(stress.rows,
                  [](const StressRow& row) { return row.bone == wem::kInvalidNode; });
}

} // namespace

void EditSession::SetPrimaryBone(u32 node) {
    if (node == primaryBone_)
        return;
    // The new primary is not recent, and the one it replaces is listed once,
    // at the front.
    std::erase(recentBones_, node);
    if (primaryBone_ != wem::kInvalidNode) {
        std::erase(recentBones_, primaryBone_);
        recentBones_.insert(recentBones_.begin(), primaryBone_);
    }
    if (recentBones_.size() > kRecentBones)
        recentBones_.resize(kRecentBones);
    primaryBone_ = node;
}

std::string EditSession::Remover() const {
    const std::string& label = impl_->journal.LabelOf(impl_->journal.OpenGroupId());
    return label.empty() ? "an edit or an undo in the editor" : "'" + label + "'";
}

const HandleTable& EditSession::Handles() const {
    impl_->handles.Sync(document_, model_, Remover());
    return impl_->handles;
}

void EditSession::FollowNodeIndices(const std::vector<u32>& remap) {
    impl_->handles.Remap(HandleKind::Node, remap, Remover());
    FollowPoseNodes(impl_->poseStrip, [&remap](u32 node) {
        return node < remap.size() ? remap[node] : wem::kInvalidNode;
    });
    selection_.Remap(remap);
    impl_->physicsPicks.Remap(remap);
    RemapNodeSets(impl_->view, remap);
    if (primaryBone_ != wem::kInvalidNode)
        primaryBone_ = primaryBone_ < remap.size() ? remap[primaryBone_] : wem::kInvalidNode;
    // The recent bones: renumbered, and a bone that is gone is forgotten.
    for (u32& bone : recentBones_)
        bone = bone < remap.size() ? remap[bone] : wem::kInvalidNode;
    std::erase(recentBones_, wem::kInvalidNode);
}

void EditSession::PruneNodeIndices(u32 count) {
    FollowPoseNodes(impl_->poseStrip,
                    [count](u32 node) { return node < count ? node : wem::kInvalidNode; });
    selection_.Prune(count);
    impl_->physicsPicks.Prune(count);
    PruneNodeSets(impl_->view, count);
    if (primaryBone_ != wem::kInvalidNode && primaryBone_ >= count)
        primaryBone_ = wem::kInvalidNode;
    std::erase_if(recentBones_, [count](u32 bone) { return bone >= count; });
}

void EditSession::FollowMaterials(const EditStep& step, bool forward) {
    if (const auto* remove = std::get_if<MaterialRemoveEdit>(&step.kind))
        impl_->handles.Remap(HandleKind::Material, forward ? remove->remap : InverseRemap(remove->remap), Remover());
    if (const auto* remove = std::get_if<TextureRemoveEdit>(&step.kind))
        impl_->handles.Remap(HandleKind::Texture, forward ? remove->remap : InverseRemap(remove->remap), Remover());
    if (const auto* add = std::get_if<MaterialAddEdit>(&step.kind); add && forward)
        impl_->materialPicks.slot = add->slot;
    if (const auto* remove = std::get_if<MaterialRemoveEdit>(&step.kind))
        impl_->materialPicks.slot =
            forward ? FollowRemoval(impl_->materialPicks.slot, remove->remap) : remove->removed.front();
    if (const auto* add = std::get_if<TextureAddEdit>(&step.kind); add && forward)
        impl_->materialPicks.texture = add->texture;
    if (const auto* remove = std::get_if<TextureRemoveEdit>(&step.kind))
        impl_->materialPicks.texture =
            forward ? FollowRemoval(impl_->materialPicks.texture, remove->remap) : remove->removed.front();
    PruneMaterialPicks();
}

void EditSession::FollowClips(const EditStep& step, bool forward) {
    // A removal shifts every clip after it down one, and its undo back up.
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step.kind)) {
        const usize held = impl_->handles.Of(HandleKind::Clip).size();
        std::vector<u32> remap(held);
        for (u32 c = 0; c < held; ++c)
            remap[c] = forward ? (c < remove->index ? c : c == remove->index ? wem::kInvalidIndex : c - 1)
                               : (c < remove->index ? c : c + 1);
        impl_->handles.Remap(HandleKind::Clip, remap, Remover());
    }
    // A reordering moves each clip to its new index, and its undo back: the
    // handles, the pose strip and the timeline stay on the clip they named.
    if (const auto* order = std::get_if<ClipOrderEdit>(&step.kind)) {
        const std::vector<u32> remap = forward ? order->remap : InverseRemap(order->remap);
        impl_->handles.Remap(HandleKind::Clip, remap, Remover());
        for (u32* clip : {&impl_->poseStrip.clip, &impl_->timeline.clip})
            if (*clip < remap.size())
                *clip = remap[*clip];
    }
    // The Skin pose strip's Animation base names a clip the same way: a removal
    // renumbers it, and a strip on the removed clip goes back to Rest rather
    // than onto whichever animation slid into its index (§11.1).
    PoseStripState& strip = impl_->poseStrip;
    if (const auto* add = std::get_if<ClipAddEdit>(&step.kind); add && !forward) {
        if (strip.clip != wem::kInvalidIndex && strip.clip >= document_.clips.size())
            strip.clip = wem::kInvalidIndex;
    }
    if ((std::holds_alternative<SceneImageEdit>(step.kind) || std::holds_alternative<ScenePlaceEdit>(step.kind)) &&
        strip.clip != wem::kInvalidIndex && strip.clip >= document_.clips.size())
        strip.clip = wem::kInvalidIndex;
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step.kind);
        remove && strip.clip != wem::kInvalidIndex) {
        if (forward && strip.clip == remove->index)
            strip.clip = wem::kInvalidIndex;
        else if (forward && strip.clip > remove->index)
            --strip.clip;
        else if (!forward && strip.clip >= remove->index)
            ++strip.clip;
    }
    if (strip.clip == wem::kInvalidIndex) {
        strip.playing = false;
        strip.ms = 0;
    }

    TimelineState& timeline = impl_->timeline;
    const u32 before = timeline.clip;
    // The next animation can take the removed one's index: that is another
    // clip even though the number did not move.
    bool replaced = false;
    if (const auto* add = std::get_if<ClipAddEdit>(&step.kind); add && !forward) {
        // The undo dropped the last clip.
        if (timeline.clip >= document_.clips.size())
            timeline.clip = wem::kInvalidIndex;
    }
    // A merge's undo takes its loops away, a placement's its frame loop.
    if ((std::holds_alternative<SceneImageEdit>(step.kind) || std::holds_alternative<ScenePlaceEdit>(step.kind)) &&
        timeline.clip != wem::kInvalidIndex && timeline.clip >= document_.clips.size())
        timeline.clip = wem::kInvalidIndex;
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step.kind)) {
        const u32 at = remove->index;
        if (forward && timeline.clip != wem::kInvalidIndex) {
            if (timeline.clip == at) {
                // The next animation takes its place on the timeline, or none
                // (§7.6): the clip now at its index, or the first after it.
                replaced = true;
                timeline.clip = wem::kInvalidIndex;
                for (u32 c = at; c < document_.clips.size(); ++c) {
                    if (document_.clips[c].model == model_ && !IsGlobalLoop(document_.clips[c])) {
                        timeline.clip = c;
                        break;
                    }
                }
            } else if (timeline.clip > at) {
                --timeline.clip;
            }
        } else if (!forward && timeline.clip != wem::kInvalidIndex && timeline.clip >= at) {
            ++timeline.clip;
        }
    }
    // Another clip, or none: the playhead and the key selection were the old
    // one's. A renumbered index is the same clip, and keeps both.
    const bool elsewhere =
        replaced || (timeline.clip == wem::kInvalidIndex && before != wem::kInvalidIndex);
    if (elsewhere) {
        timeline.keys.clear();
        timeline.ms = 0;
    }
    // The key selection names times (§6.4): it follows a move or a copy there
    // and back, and loses whatever a step took away.
    if (const auto* anim = std::get_if<AnimEdit>(&step.kind); anim && !anim->moved.empty())
        FollowMoves(timeline.keys, anim->moved, forward);
    // By what the track bar shows: the nodes, or a layer's texture animation,
    // which hands the bar back when a step took it away.
    if (timeline.subject == TimelineSubject::TextureAnimation) {
        const std::vector<TrackLane> lanes = TvLanesOf(document_, model_, profile_, timeline);
        if (!lanes.empty()) {
            PruneLaneKeys(document_, model_, timeline.clip, lanes, timeline.filter, timeline.keys);
            return;
        }
        GiveTrackBarBack(timeline);
    }
    PruneKeys(document_, model_, timeline.clip, selection_.Nodes(), timeline.filter, timeline.keys);
}

void EditSession::FollowMeshes(const EditStep& step, bool forward) {
    // The two steps that renumber a mesh: a merge and a delete. They move the
    // numbering the same way -- a remap forward, its inverse back -- and differ
    // only in what they leave selected.
    const auto* merge = std::get_if<MeshMergeEdit>(&step.kind);
    const auto* remove = std::get_if<MeshRemoveEdit>(&step.kind);
    if (!merge && !remove)
        return;
    const std::vector<u32>& remap = merge ? merge->meshRemap : remove->meshRemap;
    // This step's own numbering move: the remap forward, its inverse back —
    // where a mesh that is gone at the build stays gone.
    std::vector<u32> through;
    if (forward) {
        through = remap;
    } else {
        u32 surviving = 0;
        for (const u32 to : remap)
            surviving += to != wem::kInvalidIndex ? 1u : 0u;
        through.assign(surviving, wem::kInvalidIndex);
        for (u32 from = 0; from < remap.size(); ++from)
            if (remap[from] < through.size())
                through[remap[from]] = from;
    }
    impl_->handles.Remap(HandleKind::Mesh, through, Remover());
    if (meshRemapSinceBuild_.empty()) {
        meshRemapSinceBuild_.resize(through.size());
        for (u32 i = 0; i < meshRemapSinceBuild_.size(); ++i)
            meshRemapSinceBuild_[i] = i;
    }
    for (u32& at : meshRemapSinceBuild_)
        at = at < through.size() ? through[at] : wem::kInvalidIndex;

    // The selection is the merged mesh after a merge, and the meshes that went
    // into it again after its undo, the primary still primary. A delete leaves
    // nothing selected going forward -- what it selected is not there any more,
    // and the caller picks what stands in its place -- and selects the meshes
    // it took back again on its undo.
    if (forward) {
        meshPicks_.Remap(remap);
    } else if (merge) {
        meshPicks_.SetAll(merge->meshes);
        meshPicks_.Add(merge->keep);
    } else {
        meshPicks_.SetAll(remove->meshes);
    }
    // The skin selection is in vertices, and a merge moves the absorbed mesh's
    // (EDIT_MODE_SKIN_DESIGN.md §3.1): only a mesh that kept its own keeps them.
    const u32 count = model_ < document_.models.size()
                          ? static_cast<u32>(document_.models[model_].meshes.size())
                          : 0;
    impl_->skinPicks.RemapMeshes(through, count);
    impl_->skinPicks.Resize(count);
    for (u32 mesh = 0; mesh < count; ++mesh)
        impl_->skinPicks.Of(mesh).Prune(document_.models[model_].meshes[mesh].vertexCount());
    if (impl_->skinPicks.primaryMesh < count &&
        impl_->skinPicks.primaryVertex >= document_.models[model_].meshes[impl_->skinPicks.primaryMesh].vertexCount()) {
        impl_->skinPicks.primaryMesh = wem::kInvalidIndex;
        impl_->skinPicks.primaryVertex = wem::kInvalidIndex;
    }
    // The element levels' selections too, but for the merged mesh, whose
    // elements are another numbering on either side of the step (DOC-1).
    u32 merged = wem::kInvalidIndex;
    if (merge && merge->keep < merge->meshRemap.size())
        merged = forward ? merge->meshRemap[merge->keep] : merge->keep;
    FollowMeshList(through, count, meshNumbering_ - 1, merged);
}

void EditSession::FollowMeshList(const std::vector<u32>& through, u32 count, u32 was, u32 changed) {
    // Each list is re-laid by the remap; an index that is new holds nothing.
    const auto carry = [&](auto& list, auto fill) {
        using List = std::remove_reference_t<decltype(list)>;
        List out(count);
        std::vector<u8> held(count, 0);
        for (u32 from = 0; from < list.size() && from < through.size(); ++from)
            if (through[from] < count) {
                out[through[from]] = std::move(list[from]);
                held[through[from]] = 1;
            }
        for (u32 at = 0; at < count; ++at)
            if (!held[at])
                fill(out[at]);
        list = std::move(out);
    };
    const auto none = [](auto&) {};
    const auto primary = [&](u32& mesh, u32& element) {
        mesh = mesh < through.size() ? through[mesh] : wem::kInvalidIndex;
        if (mesh == wem::kInvalidIndex || mesh == changed)
            mesh = element = wem::kInvalidIndex;
    };
    carry(impl_->elementPicks.meshes, none);
    primary(impl_->elementPicks.primaryMesh, impl_->elementPicks.primaryElement);
    carry(impl_->uvPicks.meshes, none);
    primary(impl_->uvPicks.primaryMesh, impl_->uvPicks.primaryElement);
    carry(meshTopology_, none);
    carry(meshPositions_, none);
    carry(selectionStamps_, [](std::pair<u32, u32>& stamp) { stamp = {~0u, ~0u}; });
    std::vector<LiveSymmetry::Row>& mirrored = State<LiveSymmetry>().meshes;
    carry(mirrored, none);
    if (changed < mirrored.size())
        mirrored[changed] = {};
    // The prepared views, when they are of the numbering the step started from:
    // a mesh it did not touch is the same mesh at another index, and its view
    // and selection stand. A task still preparing one is dropped and asked
    // again; the drawn maps are of the old actor.
    ElementViews* views = impl_->elementCache.Get<ElementViews>();
    if (views && views->meshNumbering == was) {
        carry(views->views, none);
        for (std::unique_ptr<PreparedMesh>& view : views->views)
            if (view)
                view->key.meshNumbering = meshNumbering_;
        views->pending.assign(count, ViewKey{});
        views->preparing.assign(count, 0);
        views->wanted.assign(count, ViewKey{});
        views->drawn.clear();
        views->drawnKeys.clear();
        views->drawnGeneration = ~0u;
        views->printGeneration = ~0u;
        views->meshNumbering = meshNumbering_;
        if (changed < count)
            views->views[changed].reset();
    }
    if (changed < count) {
        if (changed < impl_->elementPicks.meshes.size())
            impl_->elementPicks.meshes[changed].Clear();
        if (changed < impl_->uvPicks.meshes.size())
            impl_->uvPicks.meshes[changed] = {};
        MoveCounters(changed, true);
    }
}

void EditSession::FollowProfile(const EditStep& step, bool forward) {
    const auto* profile = std::get_if<ProfileEdit>(&step.kind);
    if (!profile)
        return;
    profile_ = forward ? profile->activeAfter : profile->activeBefore;
    // A move to another game restated every length; the size a shape is made
    // at is one of the document's.
    if (profile->rescale != 1.0f) {
        Vector3f& size = ElementToolState().primitiveSize;
        size = size * (forward ? profile->rescale : 1.0f / profile->rescale);
    }
}

void EditSession::FollowPresence() {
    const std::span<const wem::NodePresence> presence = Presence();
    std::vector<u32> gone;
    for (u32 n = 0; n < presence.size(); ++n)
        if (presence[n] == wem::NodePresence::Absent)
            gone.push_back(n);
    for (const u32 node : gone) {
        selection_.Remove(node);
        if (primaryBone_ == node)
            primaryBone_ = wem::kInvalidNode;
    }
    std::erase_if(recentBones_, [&](u32 bone) { return PresenceOf(bone) == wem::NodePresence::Absent; });
    if (model_ < document_.models.size())
        for (u32 m = 0; m < document_.models[model_].meshes.size(); ++m)
            if (!MeshInProfile(m))
                meshPicks_.Remove(m);
    RequestRebuild();
}

bool EditSession::RemoveSelected() {
    NodeRemoveEdit remove = RemoveNodes(document_, model_, selection_.Nodes());
    if (remove.empty())
        return false;
    FollowNodeIndices(remove.remap);
    return Commit(std::move(remove));
}

bool EditSession::CopySelected(std::optional<MirrorAxis> mirror) {
    wem::NodeTree* tree = Nodes();
    if (!tree || selection_.Empty())
        return false;
    // `CopyNodes` takes exactly what is selected, not the subtrees (§4.1), and
    // sorts what it is given — so the copy of the old primary is at the
    // primary's own place in that ascending order.
    const std::vector<u32> sources = selection_.Nodes();
    const u32 primary = selection_.Primary();
    NodeCopyEdit copy = CopyNodes(document_, model_, sources, mirror);
    if (copy.empty())
        return false;
    std::vector<u32> made(copy.nodes.size());
    for (usize i = 0; i < made.size(); ++i)
        made[i] = copy.first + static_cast<u32>(i);
    selection_.SetAll(made);
    const auto at = std::lower_bound(sources.begin(), sources.end(), primary);
    if (at != sources.end() && *at == primary) {
        const usize slot = static_cast<usize>(at - sources.begin());
        if (slot < made.size())
            selection_.Add(made[slot]); // already in: this only moves the primary
    }
    return Commit(std::move(copy));
}

bool EditSession::LinkSelected(u32 parent) {
    NodeLinkEdit link = LinkNodes(document_, model_, selection_.Nodes(), parent);
    if (link.empty())
        return false;
    if (!link.remap.empty())
        FollowNodeIndices(link.remap);
    return Commit(std::move(link));
}

bool EditSession::UnlinkSelected() {
    return LinkSelected(wem::kInvalidNode);
}

bool EditSession::RemoveNodeSet(const std::vector<u32>& nodes) {
    NodeRemoveEdit remove = RemoveNodes(document_, model_, nodes);
    if (remove.empty())
        return false;
    FollowNodeIndices(remove.remap);
    return Commit(std::move(remove));
}

bool EditSession::LinkNodeSet(const std::vector<u32>& nodes, u32 parent) {
    NodeLinkEdit link = LinkNodes(document_, model_, nodes, parent);
    if (link.empty())
        return false;
    if (!link.remap.empty())
        FollowNodeIndices(link.remap);
    return Commit(std::move(link));
}

bool EditSession::CopyNodeSet(const std::vector<u32>& nodes, std::optional<MirrorAxis> mirror,
                              std::vector<u32>* made) {
    NodeCopyEdit copy = CopyNodes(document_, model_, nodes, mirror);
    if (copy.empty())
        return false;
    if (made) {
        made->resize(copy.nodes.size());
        for (usize i = 0; i < made->size(); ++i)
            (*made)[i] = copy.first + static_cast<u32>(i);
    }
    return Commit(std::move(copy));
}

bool EditSession::MergeSelectedMeshes() {
    // Settled before the indices are read: an open Boolean renumbers the meshes
    // when it applies, and Commit's own settle would come after the merge
    // (X21).
    Settle();
    MeshMergeEdit merge = MergeMeshes(document_, model_, meshPicks_);
    if (merge.empty())
        return false;
    return Commit(std::move(merge));
}

bool EditSession::DeleteSelectedMeshes() {
    Settle(); // as Merge, before the indices are read (X21)
    const std::vector<u32> going = meshPicks_.Items();
    MeshRemoveEdit remove = RemoveMeshes(document_, model_, going);
    if (remove.empty())
        return false;
    // Where the selection lands: the first mesh at or after the lowest index
    // that went, which is what a list leaves selected when a row is deleted.
    // `FollowMeshes` renumbers it through the removal's remap first.
    const bool committed = Commit(std::move(remove));
    if (committed) {
        const u32 count = model_ < document_.models.size()
                              ? static_cast<u32>(document_.models[model_].meshes.size())
                              : 0;
        if (meshPicks_.Empty() && count != 0)
            meshPicks_.Set(std::min(going.front(), count - 1));
    }
    return committed;
}

bool EditSession::Undo() {
    // Under a gesture, Undo cancels it and nothing else (§5.4).
    if (CancelLive() || CancelHost())
        return true;
    const u32 group = impl_->journal.UndoGroup();
    if (!UndoOne())
        return false;
    while (group != 0 && impl_->journal.UndoGroup() == group)
        if (!UndoOne())
            break;
    return true;
}

bool EditSession::Redo() {
    if (CancelLive() || CancelHost())
        return true;
    const u32 group = impl_->journal.RedoGroup();
    if (!RedoOne())
        return false;
    while (group != 0 && impl_->journal.RedoGroup() == group)
        if (!RedoOne())
            break;
    return true;
}

void EditSession::BeginGroup(std::string label) {
    if (GroupOpen())
        EndGroup();
    Settle();
    // The user's own held selection is theirs, not the group's.
    JournalHeldSelection();
    impl_->groupStart = impl_->journal.Cursor();
    impl_->journal.OpenGroup(impl_->nextGroup++, std::move(label));
}

void EditSession::EndGroup() {
    if (!GroupOpen())
        return;
    Settle();
    impl_->journal.CloseGroup();
}

void EditSession::AbortGroup() {
    if (!GroupOpen())
        return;
    CancelLive();
    CancelHost();
    while (impl_->journal.Cursor() > impl_->groupStart && UndoOne()) {
    }
    // Only the group's own entries go: a group that pushed nothing leaves the
    // redo branch past it, which is the user's.
    const bool pushed = impl_->journal.GroupAt(impl_->groupStart) == impl_->journal.OpenGroupId();
    impl_->journal.CloseGroup();
    if (pushed)
        impl_->journal.Truncate(impl_->groupStart);
}

void EditSession::SetSelectionAsStep(const std::function<void()>& change) {
    Settle();
    RecordSelection(/*acted=*/false, /*held=*/false);
    change();
    RecordSelection(/*acted=*/true, /*held=*/false);
}

bool EditSession::UndoOne() {
    impl_->heldSelection.reset();
    wem::NodeTree* tree = Nodes();
    const JournalEntry* stepped = tree ? impl_->journal.Undo(document_, model_) : nullptr;
    if (!stepped)
        return false;
    ++selectionFollowed_;
    if (const auto* selection = std::get_if<SelectionStep>(stepped)) {
        StepSelection(*selection, true);
        return true;
    }
    const EditStep* entry = &std::get<EditStep>(*stepped);
    if (const auto* remove = std::get_if<NodeRemoveEdit>(&entry->kind)) {
        // The removal's remap read backwards: every index that survived it is
        // where it was again. A node that was hidden or frozen and then deleted
        // does not come back either — it was dropped from those sets when it
        // went (EDIT_MODE_WHEEL_PLAN.md §3.6).
        FollowNodeIndices(InverseRemap(remove->remap));
        // The selection alone is rebuilt rather than renumbered: the nodes the
        // user deleted, selected again where they were.
        selection_.SetAll(remove->removed);
    }
    if (const auto* link = std::get_if<NodeLinkEdit>(&entry->kind); link && !link->remap.empty()) {
        // A permutation, so the way back is its inverse: the same nodes stay
        // selected, at the indices they had.
        FollowNodeIndices(InverseRemap(link->remap));
    }
    // The meshes a removal gives back are hidden, frozen and seen through as
    // they were; the host takes the sets at its next `KeepGeosetView` (MDL-3).
    if (const auto* remove = std::get_if<MeshRemoveEdit>(&entry->kind)) {
        impl_->hiddenGeosets = remove->hiddenBefore;
        impl_->frozenGeosets = remove->frozenBefore;
        impl_->seeThroughGeosets = remove->seeThroughBefore;
        impl_->geosetsStepped = true;
    }
    // Undoing a creation drops the node the Create button had just selected.
    PruneNodeIndices(tree->size());
    numbering_ += RenumbersNodes(*entry) ? 1 : 0;
    materialNumbering_ += RenumbersMaterials(*entry) ? 1 : 0;
    clipNumbering_ += RenumbersClips(*entry) ? 1 : 0;
    meshNumbering_ += RenumbersMeshes(*entry) ? 1 : 0;
    FollowMaterials(*entry, false);
    FollowClips(*entry, false);
    FollowMeshes(*entry, false);
    FollowProfile(*entry, false);
    FollowGeometry(*entry, false);
    FollowSymmetryRecords();
    NoteWhole(*entry);
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    steppedReshapes_ = ReshapesMeshes(*entry);
    ++stepSerial_;
    ++selectionSerial_;
    StampRevisions(*entry, revision_ + 1);
    ++revision_;
    SettleKept();
    ++generation_;
    if (MovesPresence(*entry))
        FollowPresence();
    return true;
}

bool EditSession::RedoOne() {
    impl_->heldSelection.reset();
    wem::NodeTree* tree = Nodes();
    const JournalEntry* stepped = tree ? impl_->journal.Redo(document_, model_) : nullptr;
    if (!stepped)
        return false;
    ++selectionFollowed_;
    if (const auto* selection = std::get_if<SelectionStep>(stepped)) {
        StepSelection(*selection, false);
        return true;
    }
    const EditStep* entry = &std::get<EditStep>(*stepped);
    if (const auto* remove = std::get_if<NodeRemoveEdit>(&entry->kind))
        FollowNodeIndices(remove->remap);
    if (const auto* link = std::get_if<NodeLinkEdit>(&entry->kind); link && !link->remap.empty())
        FollowNodeIndices(link->remap);
    PruneNodeIndices(tree->size());
    numbering_ += RenumbersNodes(*entry) ? 1 : 0;
    materialNumbering_ += RenumbersMaterials(*entry) ? 1 : 0;
    clipNumbering_ += RenumbersClips(*entry) ? 1 : 0;
    meshNumbering_ += RenumbersMeshes(*entry) ? 1 : 0;
    FollowMaterials(*entry, true);
    FollowClips(*entry, true);
    FollowMeshes(*entry, true);
    FollowProfile(*entry, true);
    FollowGeometry(*entry, true);
    FollowSymmetryRecords();
    NoteWhole(*entry);
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    steppedReshapes_ = ReshapesMeshes(*entry);
    ++stepSerial_;
    ++selectionSerial_;
    StampRevisions(*entry, revision_ + 1);
    ++revision_;
    SettleKept();
    ++generation_;
    if (MovesPresence(*entry))
        FollowPresence();
    return true;
}

// ---- Each workspace's state, as the header's callers ask for it -----------------

NodeViewOptions& EditSession::View() {
    return impl_->view;
}

const NodeViewOptions& EditSession::View() const {
    return impl_->view;
}

MeshViewOptions& EditSession::MeshView() {
    return impl_->meshView;
}

const MeshViewOptions& EditSession::MeshView() const {
    return impl_->meshView;
}

UvViewOptions& EditSession::UvView() {
    return impl_->uvView;
}

const UvViewOptions& EditSession::UvView() const {
    return impl_->uvView;
}

KeyReduceSettings& EditSession::KeyReduce() {
    return impl_->keyReduce;
}

const KeyReduceSettings& EditSession::KeyReduce() const {
    return impl_->keyReduce;
}

const ElementSelections& EditSession::ElementPicks() const {
    return impl_->elementPicks;
}

ElementSelections& EditSession::ElementPicksToChange() {
    ++selectionSerial_;
    return impl_->elementPicks;
}

const UvSelections& EditSession::UvPicks() const {
    return impl_->uvPicks;
}

UvSelections& EditSession::UvPicksToChange() {
    ++selectionSerial_;
    return impl_->uvPicks;
}

OpaqueCache& EditSession::UvCache() {
    return impl_->uvCache;
}

OpaqueCache& EditSession::ElementCache() {
    return impl_->elementCache;
}

ElementTools& EditSession::ElementToolState() {
    return impl_->elementTools;
}

const ElementTools& EditSession::ElementToolState() const {
    return impl_->elementTools;
}

TransformOptions& EditSession::Gizmo() {
    return impl_->transform;
}

const TransformOptions& EditSession::Gizmo() const {
    return impl_->transform;
}

PoseStripState& EditSession::PoseStrip() {
    return impl_->poseStrip;
}

const PoseStripState& EditSession::PoseStrip() const {
    return impl_->poseStrip;
}

SkinSelection& EditSession::SkinPicks() {
    return impl_->skinPicks;
}

const SkinSelection& EditSession::SkinPicks() const {
    return impl_->skinPicks;
}

SkinViewOptions& EditSession::SkinView() {
    return impl_->skinView;
}

const SkinViewOptions& EditSession::SkinView() const {
    return impl_->skinView;
}

PhysicsSelection& EditSession::PhysicsPicks() {
    return impl_->physicsPicks;
}

const PhysicsSelection& EditSession::PhysicsPicks() const {
    return impl_->physicsPicks;
}

PhysicsViewOptions& EditSession::PhysicsView() {
    return impl_->physicsView;
}

const PhysicsViewOptions& EditSession::PhysicsView() const {
    return impl_->physicsView;
}

EffectViewOptions& EditSession::EffectView() {
    return impl_->effectView;
}

const EffectViewOptions& EditSession::EffectView() const {
    return impl_->effectView;
}

SkinToolState& EditSession::SkinTools() {
    return impl_->skinTool;
}

const SkinToolState& EditSession::SkinTools() const {
    return impl_->skinTool;
}

MaterialSelection& EditSession::MaterialPicks() {
    return impl_->materialPicks;
}

const MaterialSelection& EditSession::MaterialPicks() const {
    return impl_->materialPicks;
}

MaterialPreviewOptions& EditSession::PreviewOptions() {
    return impl_->preview;
}

const MaterialPreviewOptions& EditSession::PreviewOptions() const {
    return impl_->preview;
}

TextureSetStaging& EditSession::TextureSets() {
    return impl_->textureSets;
}

const TextureSetStaging& EditSession::TextureSets() const {
    return impl_->textureSets;
}

TimelineState& EditSession::Timeline() {
    return impl_->timeline;
}

const TimelineState& EditSession::Timeline() const {
    return impl_->timeline;
}

bool EditSession::HasLive() const {
    return impl_->live.has_value();
}

const LiveGesture* EditSession::Live() const {
    return impl_->live ? &*impl_->live : nullptr;
}

LiveGesture* EditSession::LiveToChange() {
    return impl_->live ? &*impl_->live : nullptr;
}

OpaqueCache& EditSession::Slot(const void* key) {
    for (auto& [held, slot] : impl_->slots)
        if (held == key)
            return slot;
    return impl_->slots.emplace_back(key, OpaqueCache{}).second;
}

// ---- The journal, as the header's callers ask about it ---------------------------

bool EditSession::CanUndo() const {
    return impl_->journal.CanUndo() || HasLive() || host_.has_value();
}

bool EditSession::CanRedo() const {
    return impl_->journal.CanRedo();
}

bool EditSession::GroupOpen() const {
    return impl_->journal.OpenGroupId() != 0;
}

usize EditSession::GroupSize() const {
    return GroupOpen() ? impl_->journal.Cursor() - impl_->groupStart : 0;
}

const std::string& EditSession::JournalLabelAt(usize index) const {
    return impl_->journal.LabelOf(impl_->journal.GroupAt(index));
}

u32 EditSession::JournalGroupAt(usize index) const {
    return impl_->journal.GroupAt(index);
}

bool EditSession::JournalSelectionAt(usize index) const {
    return impl_->journal.SelectionAt(index);
}

u64 EditSession::UserPushes() const {
    return impl_->journal.UserPushes();
}

u64 EditSession::UserSelections() const {
    return impl_->journal.UserSelections();
}

const std::string& EditSession::UndoLabel() const {
    return impl_->journal.LabelOf(impl_->journal.UndoGroup());
}

const std::string& EditSession::RedoLabel() const {
    return impl_->journal.LabelOf(impl_->journal.RedoGroup());
}

bool EditSession::HoldsSelection() const {
    return impl_->heldSelection.has_value();
}

JournalClock EditSession::Clock() const {
    JournalClock clock = impl_->journal.Clock();
    clock.gesture = HasLive() || host_.has_value();
    return clock;
}

usize EditSession::JournalSize() const {
    return impl_->journal.Size();
}

usize EditSession::JournalCursor() const {
    return impl_->journal.Cursor();
}

bool EditSession::Unsaved() const {
    // A preview is an edit the file lacks (C47), a host's open projector too.
    return !impl_->journal.AtSavePoint() || HasLive() || host_.has_value();
}

void EditSession::MarkSaved(std::filesystem::path path) {
    savePath_ = std::move(path);
    impl_->journal.MarkSavePoint();
}

const EditJournal& EditSession::Journal() const {
    return impl_->journal;
}

// ---- The selection's journal -------------------------------------------------

namespace {

bool Same(const IndexSelection& a, const IndexSelection& b) {
    return a.Primary() == b.Primary() && a.Items() == b.Items();
}

/// Per-mesh lists compared as long as the longer: a mesh a list has not grown
/// to yet selects nothing, as an empty entry does.
template <class T, class Eq>
bool SameMeshes(const std::vector<T>& a, const std::vector<T>& b, Eq&& same) {
    static const T kNone{};
    for (usize m = 0; m < std::max(a.size(), b.size()); ++m)
        if (!same(m < a.size() ? a[m] : kNone, m < b.size() ? b[m] : kNone))
            return false;
    return true;
}

bool Same(const ElementSelections& a, const ElementSelections& b) {
    return a.primaryMesh == b.primaryMesh && a.primaryElement == b.primaryElement &&
           SameMeshes(a.meshes, b.meshes, [](const ElementSelection& x, const ElementSelection& y) {
               return Same(x.vertices, y.vertices) && Same(x.edges, y.edges) && Same(x.borders, y.borders) &&
                      Same(x.polygons, y.polygons);
           });
}

bool Same(const UvSelections& a, const UvSelections& b) {
    return a.primaryMesh == b.primaryMesh && a.primaryElement == b.primaryElement &&
           SameMeshes(a.meshes, b.meshes, [](const UvSelection& x, const UvSelection& y) {
               return Same(x.corners, y.corners) && Same(x.edges, y.edges) && Same(x.faces, y.faces);
           });
}

bool Same(const SkinSelection& a, const SkinSelection& b) {
    return a.primaryMesh == b.primaryMesh && a.primaryVertex == b.primaryVertex &&
           SameMeshes(a.meshes, b.meshes, [](const IndexSelection& x, const IndexSelection& y) { return Same(x, y); });
}

} // namespace

SelectionState EditSession::CaptureSelection() const {
    return {selection_,
            meshPicks_,
            impl_->elementPicks,
            impl_->uvPicks,
            impl_->uvView.set,
            impl_->skinPicks,
            primaryBone_,
            impl_->timeline.keys,
            impl_->physicsPicks,
            TestPoseOf(impl_->poseStrip),
            {impl_->view.hidden, impl_->view.frozen, impl_->view.seeThrough, impl_->physicsView.hidden,
             impl_->hiddenGeosets, impl_->frozenGeosets, impl_->seeThroughGeosets}};
}

bool EditSession::SelectionIs(const SelectionState& state) const {
    return Same(selection_, state.nodes) && Same(meshPicks_, state.meshes) && Same(impl_->elementPicks, state.elements) &&
           Same(impl_->uvPicks, state.uv) && Same(impl_->skinPicks, state.skin) && primaryBone_ == state.primaryBone &&
           impl_->timeline.keys == state.keys && impl_->physicsPicks == state.physics &&
           TestPoseOf(impl_->poseStrip) == state.pose && impl_->view.hidden.Items() == state.hiding.nodes.Items() &&
           impl_->view.frozen.Items() == state.hiding.frozenNodes.Items() &&
           impl_->view.seeThrough.Items() == state.hiding.seeThroughNodes.Items() &&
           impl_->physicsView.hidden == state.hiding.physics && impl_->hiddenGeosets == state.hiding.geosets &&
           impl_->frozenGeosets == state.hiding.frozenGeosets &&
           impl_->seeThroughGeosets == state.hiding.seeThroughGeosets;
}

void EditSession::StepSelection(const SelectionStep& step, bool undo) {
    const SelectionState& from = undo ? step.after : step.before;
    const SelectionState& to = undo ? step.before : step.after;
    if (!Same(from.nodes, to.nodes))
        selection_ = to.nodes;
    if (!Same(from.meshes, to.meshes))
        meshPicks_ = to.meshes;
    if (!Same(from.elements, to.elements))
        impl_->elementPicks = to.elements;
    // Corners and edges are one set's numbering; under another set they would
    // name other wedges, so the entry leaves the UV selection alone there.
    if (!Same(from.uv, to.uv) && impl_->uvView.set == to.uvSet)
        impl_->uvPicks = to.uv;
    if (!Same(from.skin, to.skin))
        impl_->skinPicks = to.skin;
    if (from.primaryBone != to.primaryBone)
        primaryBone_ = to.primaryBone;
    if (from.keys != to.keys)
        impl_->timeline.keys = to.keys;
    if (from.physics != to.physics)
        impl_->physicsPicks = to.physics;
    if (!(from.pose == to.pose))
        SetTestPose(impl_->poseStrip, to.pose);
    const ViewHiding& was = from.hiding;
    const ViewHiding& now = to.hiding;
    if (was.nodes.Items() != now.nodes.Items())
        impl_->view.hidden = now.nodes;
    if (was.frozenNodes.Items() != now.frozenNodes.Items())
        impl_->view.frozen = now.frozenNodes;
    if (was.seeThroughNodes.Items() != now.seeThroughNodes.Items())
        impl_->view.seeThrough = now.seeThroughNodes;
    if (was.physics != now.physics)
        impl_->physicsView.hidden = now.physics;
    if (was.geosets != now.geosets || was.frozenGeosets != now.frozenGeosets ||
        was.seeThroughGeosets != now.seeThroughGeosets) {
        impl_->hiddenGeosets = now.geosets;
        impl_->frozenGeosets = now.frozenGeosets;
        impl_->seeThroughGeosets = now.seeThroughGeosets;
        impl_->geosetsStepped = true;
    }
    ++selectionSerial_;
}

void EditSession::KeepGeosetView(std::vector<i32>& hidden, std::vector<i32>& frozen, std::vector<i32>& seeThrough) {
    if (impl_->geosetsStepped) {
        hidden = impl_->hiddenGeosets;
        frozen = impl_->frozenGeosets;
        seeThrough = impl_->seeThroughGeosets;
        impl_->geosetsStepped = false;
        return;
    }
    impl_->hiddenGeosets = hidden;
    impl_->frozenGeosets = frozen;
    impl_->seeThroughGeosets = seeThrough;
}

void EditSession::FollowGeosetView(const std::vector<i32>& hidden, const std::vector<i32>& frozen,
                                   const std::vector<i32>& seeThrough) {
    impl_->hiddenGeosets = hidden;
    impl_->frozenGeosets = frozen;
    impl_->seeThroughGeosets = seeThrough;
    impl_->geosetsStepped = false;
    for (SelectionState* state : {&impl_->recordedSelection, impl_->heldSelection ? &*impl_->heldSelection : nullptr}) {
        if (!state)
            continue;
        state->hiding.geosets = hidden;
        state->hiding.frozenGeosets = frozen;
        state->hiding.seeThroughGeosets = seeThrough;
    }
}

void EditSession::JournalHeldSelection() {
    if (!impl_->heldSelection)
        return;
    impl_->journal.Push(SelectionStep{std::move(impl_->recordedSelection), *impl_->heldSelection});
    impl_->recordedSelection = std::move(*impl_->heldSelection);
    impl_->heldSelection.reset();
}

void EditSession::RecordSelection(bool acted, bool held) {
    impl_->recording = true;
    const bool followed = selectionFollowed_ != recordedFollowed_;
    recordedFollowed_ = selectionFollowed_;
    // A UV set switch keeps the faces and drops the rest (EDIT_MODE_UV_DESIGN.md
    // §9.1): the switch's doing, like a step's, and not a selection to undo.
    if (followed || HasLive() || impl_->uvView.set != impl_->recordedSelection.uvSet) {
        impl_->recordedSelection = CaptureSelection();
        impl_->heldSelection.reset();
        return;
    }
    if (SelectionIs(impl_->recordedSelection)) {
        impl_->heldSelection.reset();
        return;
    }
    if (held) {
        impl_->heldSelection = CaptureSelection();
        return;
    }
    SelectionState now = CaptureSelection();
    if (acted || impl_->heldSelection)
        impl_->journal.Push(SelectionStep{std::move(impl_->recordedSelection), now});
    impl_->recordedSelection = std::move(now);
    impl_->heldSelection.reset();
}

// ---- Commit, by kind -----------------------------------------------------------
//
// The header declares `Commit` for any type and this defines it for each kind of
// `EditStep`: a caller holding one kind needs that kind's header and no other.

template <class Kind>
bool EditSession::Commit(Kind edit) {
    return Commit(EditStep(std::move(edit)));
}

static_assert(std::variant_size_v<EditStep::Kinds> == 45, "a kind added to EditStep needs its Commit line below");
template bool EditSession::Commit<NodeRestEdit>(NodeRestEdit);
template bool EditSession::Commit<NodePropsEdit>(NodePropsEdit);
template bool EditSession::Commit<NodeAddEdit>(NodeAddEdit);
template bool EditSession::Commit<NodeCopyEdit>(NodeCopyEdit);
template bool EditSession::Commit<NodeRemoveEdit>(NodeRemoveEdit);
template bool EditSession::Commit<NodeLinkEdit>(NodeLinkEdit);
template bool EditSession::Commit<MaterialAddEdit>(MaterialAddEdit);
template bool EditSession::Commit<MaterialBindEdit>(MaterialBindEdit);
template bool EditSession::Commit<MaterialRenameEdit>(MaterialRenameEdit);
template bool EditSession::Commit<MaterialValueEdit>(MaterialValueEdit);
template bool EditSession::Commit<MaterialRemoveEdit>(MaterialRemoveEdit);
template bool EditSession::Commit<SectionMaterialEdit>(SectionMaterialEdit);
template bool EditSession::Commit<TextureAddEdit>(TextureAddEdit);
template bool EditSession::Commit<TextureValueEdit>(TextureValueEdit);
template bool EditSession::Commit<TextureRemoveEdit>(TextureRemoveEdit);
template bool EditSession::Commit<AnimEdit>(AnimEdit);
template bool EditSession::Commit<ClipAddEdit>(ClipAddEdit);
template bool EditSession::Commit<ClipRemoveEdit>(ClipRemoveEdit);
template bool EditSession::Commit<ClipOrderEdit>(ClipOrderEdit);
template bool EditSession::Commit<ExtentEdit>(ExtentEdit);
template bool EditSession::Commit<MeshPropsEdit>(MeshPropsEdit);
template bool EditSession::Commit<MeshMergeEdit>(MeshMergeEdit);
template bool EditSession::Commit<MeshRemoveEdit>(MeshRemoveEdit);
template bool EditSession::Commit<SkinEdit>(SkinEdit);
template bool EditSession::Commit<SkinSetupEdit>(SkinSetupEdit);
template bool EditSession::Commit<NewPartEdit>(NewPartEdit);
template bool EditSession::Commit<ProfileEdit>(ProfileEdit);
template bool EditSession::Commit<RigEdit>(RigEdit);
template bool EditSession::Commit<DisplayEdit>(DisplayEdit);
template bool EditSession::Commit<LodExportEdit>(LodExportEdit);
template bool EditSession::Commit<MeshGeometryEdit>(MeshGeometryEdit);
template bool EditSession::Commit<RebindEdit>(RebindEdit);
template bool EditSession::Commit<UvSetEdit>(UvSetEdit);
template bool EditSession::Commit<UvEdit>(UvEdit);
template bool EditSession::Commit<AnimTransferEdit>(AnimTransferEdit);
template bool EditSession::Commit<TrackSetEdit>(TrackSetEdit);
template bool EditSession::Commit<StageEdit>(StageEdit);
template bool EditSession::Commit<PhysicsEdit>(PhysicsEdit);
template bool EditSession::Commit<SceneImageEdit>(SceneImageEdit);
template bool EditSession::Commit<ScenePlaceEdit>(ScenePlaceEdit);
template bool EditSession::Commit<PortraitCameraEdit>(PortraitCameraEdit);
template bool EditSession::Commit<ProfileMaskEdit>(ProfileMaskEdit);
template bool EditSession::Commit<EffectValueEdit>(EffectValueEdit);
template bool EditSession::Commit<PoseLibraryEdit>(PoseLibraryEdit);
template bool EditSession::Commit<NodeGroupEdit>(NodeGroupEdit);


} // namespace whiteout::flakes::edit
