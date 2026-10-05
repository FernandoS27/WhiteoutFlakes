#include "edit/edit_session.h"

#include "edit/list_click.h"

#include "edit/anim_sample.h"

#include <whiteout/models/wem/rigging/detect.h>
#include <whiteout/models/wem/geometry/select.h>
#include <whiteout/models/wem/reflect_bytes.h>

#include <algorithm>
#include <atomic>
#include <utility>

namespace whiteout::flakes::edit {

// ---- SkinSelection ----------------------------------------------------------

namespace {
const IndexSelection kNoVertices;

/// A step that moves what the drawn profile holds: a mask, or the profile.
bool MovesPresence(const EditStep& step) {
    return std::holds_alternative<ProfileMaskEdit>(step) || std::holds_alternative<ProfileEdit>(step);
}
} // namespace

bool SkinSelection::Empty() const {
    for (const IndexSelection& mesh : meshes)
        if (!mesh.Empty())
            return false;
    return true;
}

usize SkinSelection::VertexCount() const {
    usize count = 0;
    for (const IndexSelection& mesh : meshes)
        count += mesh.Count();
    return count;
}

u32 SkinSelection::MeshCount() const {
    u32 count = 0;
    for (const IndexSelection& mesh : meshes)
        count += mesh.Empty() ? 0u : 1u;
    return count;
}

void SkinSelection::Clear() {
    for (IndexSelection& mesh : meshes)
        mesh.Clear();
    primaryMesh = wem::kInvalidIndex;
    primaryVertex = wem::kInvalidIndex;
}

void SkinSelection::Resize(u32 count) {
    meshes.resize(count);
    if (primaryMesh != wem::kInvalidIndex && primaryMesh >= count) {
        primaryMesh = wem::kInvalidIndex;
        primaryVertex = wem::kInvalidIndex;
    }
}

const IndexSelection& SkinSelection::Of(u32 mesh) const {
    return mesh < meshes.size() ? meshes[mesh] : kNoVertices;
}

IndexSelection& SkinSelection::Of(u32 mesh) {
    if (mesh >= meshes.size())
        meshes.resize(mesh + 1);
    return meshes[mesh];
}

bool SkinSelection::Contains(u32 mesh, u32 vertex) const {
    return Of(mesh).Contains(vertex);
}

void SkinSelection::RemapMeshes(const std::vector<u32>& remap, u32 count) {
    std::vector<IndexSelection> moved(count);
    for (u32 mesh = 0; mesh < meshes.size() && mesh < remap.size(); ++mesh) {
        const u32 to = remap[mesh];
        // A merge appends the absorbed mesh's vertices to the survivor's, so
        // its selection would name the wrong ones; only a mesh that kept its
        // vertices keeps its selection.
        if (to != wem::kInvalidIndex && to < count && to == mesh)
            moved[to] = meshes[mesh];
    }
    meshes = std::move(moved);
    const u32 primary = primaryMesh < remap.size() ? remap[primaryMesh] : wem::kInvalidIndex;
    if (primary == wem::kInvalidIndex || primary != primaryMesh) {
        primaryMesh = wem::kInvalidIndex;
        primaryVertex = wem::kInvalidIndex;
    }
}

u32 ListClick(NodeSelection& picks, u32 anchor, u32 node, bool ctrl, bool shift,
              const std::vector<u32>& rows) {
    return ListClick<NodeSelection, u32>(picks, anchor, node, ctrl, shift, rows);
}

// ---- EditJournal ------------------------------------------------------------

void EditJournal::Clear() {
    entries_.clear();
    groups_.clear();
    labels_.clear();
    openGroup_ = 0;
    cursor_ = 0;
    // The document keeps whatever the entries did to it; whether that is what
    // the file holds is no longer known, so the safe answer is "no".
    savePoint_ = kLostSavePoint;
}

void EditJournal::Push(JournalEntry entry) {
    // The branch dropped here held the save point. Selections alone leave the
    // document where it was saved, so the point moves back to the cursor.
    if (savePoint_ > cursor_)
        savePoint_ = savePoint_ <= entries_.size() && OnlySelections(cursor_, savePoint_) ? cursor_ : kLostSavePoint;
    entries_.resize(cursor_);
    groups_.resize(cursor_);
    if (openGroup_ == 0) {
        ++userPushes_;
        userSelections_ += std::holds_alternative<SelectionStep>(entry) ? 1u : 0u;
    }
    entries_.push_back(std::move(entry));
    groups_.push_back(openGroup_);
    cursor_ = entries_.size();
}

void EditJournal::OpenGroup(u32 group, std::string label) {
    openGroup_ = group;
    if (group != 0)
        labels_.emplace_back(group, std::move(label));
}

const std::string& EditJournal::LabelOf(u32 group) const {
    static const std::string kNone;
    if (group == 0)
        return kNone;
    for (const auto& [id, label] : labels_)
        if (id == group)
            return label;
    return kNone;
}

void EditJournal::Truncate(usize size) {
    if (size >= entries_.size())
        return;
    entries_.resize(size);
    groups_.resize(size);
    cursor_ = std::min(cursor_, size);
    if (savePoint_ != kLostSavePoint && savePoint_ > size)
        savePoint_ = kLostSavePoint;
}

const JournalEntry* EditJournal::Undo(wem::Document& document, u32 model) {
    if (!CanUndo())
        return nullptr;
    --cursor_;
    if (const EditStep* step = std::get_if<EditStep>(&entries_[cursor_]))
        UndoEdit(document, *step, model);
    return &entries_[cursor_];
}

const JournalEntry* EditJournal::Redo(wem::Document& document, u32 model) {
    if (!CanRedo())
        return nullptr;
    if (const EditStep* step = std::get_if<EditStep>(&entries_[cursor_]))
        RedoEdit(document, *step, model);
    return &entries_[cursor_++];
}

bool EditJournal::AtSavePoint() const {
    if (savePoint_ == kLostSavePoint)
        return false;
    return OnlySelections(std::min(cursor_, savePoint_), std::max(cursor_, savePoint_));
}

bool EditJournal::OnlySelections(usize from, usize to) const {
    for (usize i = from; i < to && i < entries_.size(); ++i)
        if (!std::holds_alternative<SelectionStep>(entries_[i]))
            return false;
    return true;
}

// ---- EditSession ------------------------------------------------------------

EditSession::EditSession(wem::Document document, wem::ProfileId profile)
    : document_(std::move(document)), profile_(profile), builtProfile_(profile) {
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
    }
}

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
    if (pointsNumbering_ != meshNumbering_ || points_.size() != meshes.size()) {
        points_.assign(meshes.size(), {});
        pointsKeys_.assign(meshes.size(), {~0u, ~0u});
        pointsNumbering_ = meshNumbering_;
    }
    for (u32 m = 0; m < meshes.size(); ++m) {
        const std::pair<u32, u32> key{TopologyNumbering(m), PositionNumbering(m)};
        if (pointsKeys_[m] == key)
            continue;
        points_[m] = wem::skinning::BuildPointTable(meshes[m]);
        pointsKeys_[m] = key;
    }
    return points_;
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
    if (auto* geometry = std::get_if<MeshGeometryEdit>(&edit))
        DropUnchanged(*geometry);
    if (auto* physics = std::get_if<PhysicsEdit>(&edit); physics != nullptr && physicsCommit_ != nullptr)
        physicsCommit_(document_, model_, physicsView_, *physics);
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
    const bool presence = MovesPresence(edit);
    journal_.Push(std::move(edit));
    ++revision_;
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
    selection.At(level).SetAll(list);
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
    if (renumbered)
        ++meshTopology_[mesh];
    ++meshPositions_[mesh];
    selectionStamps_[mesh] = {meshTopology_[mesh], meshPositions_[mesh]};
}

void EditSession::BeginLive(LiveGesture gesture, bool reshaped) {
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
    live_ = std::move(gesture);
    ++generation_;
    ++selectionSerial_;
    ++selectionFollowed_;
    if (rebuild)
        RequestRebuild();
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
    RequestRebuild();
}

bool EditSession::ApplyLive() {
    if (!live_)
        return false;
    // Taken out first: the commit below must not settle it again.
    LiveGesture gesture = std::move(*live_);
    live_.reset();
    MeshGeometryEdit edit;
    edit.level = gesture.level;
    edit.renumbers = gesture.renumbers;
    edit.selectionBefore = std::move(gesture.selectionBefore);
    ElementSelections after = elementPicks_;
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    for (usize i = 0; i < gesture.captured.size(); ++i) {
        const u32 mesh = gesture.captured[i].mesh;
        if (mesh >= meshes.size())
            continue;
        wem::Mesh& target = meshes[mesh];
        if (i < gesture.plans.size()) {
            target.ensureConnectivity();
            if (!gesture.finished)
                geom::FinishTool(target, gesture.plans[i], gesture.creaseAngle);
            edit.renumbers = edit.renumbers || gesture.plans[i].renumbers;
            if (gesture.planSelects && gesture.plans[i].renumbers)
                SelectOutput(after, mesh, gesture.level, gesture.plans[i].selection, target);
        }
        edit.changes.push_back({mesh, gesture.captured[i].before, std::make_shared<const wem::Mesh>(target)});
    }
    edit.selectionAfter = std::move(after);
    if (!Commit(EditStep(std::move(edit)))) {
        // Nothing to journal: whatever the gesture left is the document's.
        ++generation_;
        ++selectionSerial_;
        ++selectionFollowed_;
        RequestRebuild();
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
    if (!live_)
        return false;
    std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    for (const MeshGeometryEdit::Change& change : live_->captured) {
        if (change.mesh >= meshes.size() || !change.before)
            continue;
        meshes[change.mesh] = *change.before;
        MoveCounters(change.mesh, true);
        shared_.resize(std::max<usize>(shared_.size(), change.mesh + 1));
        shared_[change.mesh] = change.before;
    }
    elementPicks_ = std::move(live_->selectionBefore);
    live_.reset();
    ++selectionSerial_;
    ++selectionFollowed_;
    ++generation_;
    RequestRebuild();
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
        // A first edit: `before` is the file's unwelded mesh, which a welded
        // one never equals, so it is compared with that mesh prepared. Equal,
        // and the file's mesh goes back: a mesh nobody modified is never left
        // welded (U2).
        wem::Mesh prepared = *change.before;
        geom::PrepareForModelling(prepared);
        if (!wem::SameReflected(prepared, *change.after))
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
        RequestRebuild();
    }
}

void EditSession::FollowGeometry(const EditStep& step, bool forward) {
    // The snapshots a step carries. A UV step's and a set step's follow the
    // geometry step's rule (EDIT_MODE_UV_PLAN.md P4): each writes whole meshes,
    // so the views, the casts and the shared snapshot move exactly as a move's
    // do. Neither renumbers an element -- a UV edit writes corner values and
    // Bool layers -- so only a first edit's weld counts as one.
    const auto* geometry = std::get_if<MeshGeometryEdit>(&step);
    const auto* uv = std::get_if<UvEdit>(&step);
    const auto* sets = std::get_if<UvSetEdit>(&step);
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
        if (std::holds_alternative<RebindEdit>(step))
            RequestRebuild();
        // So did a rescale, a merge and a placement, to the meshes they name.
        if (std::holds_alternative<SceneImageEdit>(step) || std::holds_alternative<ScenePlaceEdit>(step)) {
            for (const u32 mesh : ReshapesMeshes(step))
                MoveCounters(mesh, true);
            RequestRebuild();
        }
        return;
    }
    const bool renumbers = geometry && geometry->renumbers;
    const u32 count = static_cast<u32>(document_.models[model_].meshes.size());
    shared_.resize(std::max<usize>(shared_.size(), count));
    for (const MeshGeometryEdit::Change& change : *changes) {
        if (!change.before) {
            // A mesh this entry added, or took away again: the model's list is
            // another shape, so everything keyed on it is stale (§3.16).
            ++meshNumbering_;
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
        if (renumbered && change.mesh < skinPicks_.meshes.size()) {
            skinPicks_.meshes[change.mesh].Clear();
            if (skinPicks_.primaryMesh == change.mesh) {
                skinPicks_.primaryMesh = wem::kInvalidIndex;
                skinPicks_.primaryVertex = wem::kInvalidIndex;
            }
        }
    }
    // The selection the entry carries, but never the serial: a restored serial
    // would repeat a number a publisher already saw (§4.3). A set step carries
    // none, and keeps what was selected.
    if (geometry)
        elementPicks_ = forward ? geometry->selectionAfter : geometry->selectionBefore;
    if (uv)
        uvPicks_ = forward ? uv->selectionAfter : uv->selectionBefore;
    ++selectionSerial_;
    RequestRebuild();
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
    materialPicks_.slot = Clamped(materialPicks_.slot, slots);
    materialPicks_.texture = Clamped(materialPicks_.texture, document_.textures.size());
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
    const std::string& label = journal_.LabelOf(journal_.OpenGroupId());
    return label.empty() ? "an edit or an undo in the editor" : "'" + label + "'";
}

const HandleTable& EditSession::Handles() const {
    handles_.Sync(document_, model_, Remover());
    return handles_;
}

void EditSession::FollowNodeIndices(const std::vector<u32>& remap) {
    handles_.Remap(HandleKind::Node, remap, Remover());
    FollowPoseNodes(poseStrip_, [&remap](u32 node) {
        return node < remap.size() ? remap[node] : wem::kInvalidNode;
    });
    selection_.Remap(remap);
    physicsPicks_.Remap(remap);
    view_.hidden.Remap(remap);
    view_.frozen.Remap(remap);
    if (primaryBone_ != wem::kInvalidNode)
        primaryBone_ = primaryBone_ < remap.size() ? remap[primaryBone_] : wem::kInvalidNode;
    // The recent bones: renumbered, and a bone that is gone is forgotten.
    for (u32& bone : recentBones_)
        bone = bone < remap.size() ? remap[bone] : wem::kInvalidNode;
    std::erase(recentBones_, wem::kInvalidNode);
}

void EditSession::PruneNodeIndices(u32 count) {
    FollowPoseNodes(poseStrip_,
                    [count](u32 node) { return node < count ? node : wem::kInvalidNode; });
    selection_.Prune(count);
    physicsPicks_.Prune(count);
    view_.hidden.Prune(count);
    view_.frozen.Prune(count);
    if (primaryBone_ != wem::kInvalidNode && primaryBone_ >= count)
        primaryBone_ = wem::kInvalidNode;
    std::erase_if(recentBones_, [count](u32 bone) { return bone >= count; });
}

void EditSession::FollowMaterials(const EditStep& step, bool forward) {
    if (const auto* remove = std::get_if<MaterialRemoveEdit>(&step))
        handles_.Remap(HandleKind::Material, forward ? remove->remap : InverseRemap(remove->remap), Remover());
    if (const auto* remove = std::get_if<TextureRemoveEdit>(&step))
        handles_.Remap(HandleKind::Texture, forward ? remove->remap : InverseRemap(remove->remap), Remover());
    if (const auto* add = std::get_if<MaterialAddEdit>(&step); add && forward)
        materialPicks_.slot = add->slot;
    if (const auto* remove = std::get_if<MaterialRemoveEdit>(&step))
        materialPicks_.slot =
            forward ? FollowRemoval(materialPicks_.slot, remove->remap) : remove->removed.front();
    if (const auto* add = std::get_if<TextureAddEdit>(&step); add && forward)
        materialPicks_.texture = add->texture;
    if (const auto* remove = std::get_if<TextureRemoveEdit>(&step))
        materialPicks_.texture =
            forward ? FollowRemoval(materialPicks_.texture, remove->remap) : remove->removed.front();
    PruneMaterialPicks();
}

void EditSession::FollowClips(const EditStep& step, bool forward) {
    // A removal shifts every clip after it down one, and its undo back up.
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step)) {
        const usize held = handles_.Of(HandleKind::Clip).size();
        std::vector<u32> remap(held);
        for (u32 c = 0; c < held; ++c)
            remap[c] = forward ? (c < remove->index ? c : c == remove->index ? wem::kInvalidIndex : c - 1)
                               : (c < remove->index ? c : c + 1);
        handles_.Remap(HandleKind::Clip, remap, Remover());
    }
    // The Skin pose strip's Animation base names a clip the same way: a removal
    // renumbers it, and a strip on the removed clip goes back to Rest rather
    // than onto whichever animation slid into its index (§11.1).
    PoseStripState& strip = poseStrip_;
    if (const auto* add = std::get_if<ClipAddEdit>(&step); add && !forward) {
        if (strip.clip != wem::kInvalidIndex && strip.clip >= document_.clips.size())
            strip.clip = wem::kInvalidIndex;
    }
    if ((std::holds_alternative<SceneImageEdit>(step) || std::holds_alternative<ScenePlaceEdit>(step)) &&
        strip.clip != wem::kInvalidIndex && strip.clip >= document_.clips.size())
        strip.clip = wem::kInvalidIndex;
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step);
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

    TimelineState& timeline = timeline_;
    const u32 before = timeline.clip;
    // The next animation can take the removed one's index: that is another
    // clip even though the number did not move.
    bool replaced = false;
    if (const auto* add = std::get_if<ClipAddEdit>(&step); add && !forward) {
        // The undo dropped the last clip.
        if (timeline.clip >= document_.clips.size())
            timeline.clip = wem::kInvalidIndex;
    }
    // A merge's undo takes its loops away, a placement's its frame loop.
    if ((std::holds_alternative<SceneImageEdit>(step) || std::holds_alternative<ScenePlaceEdit>(step)) &&
        timeline.clip != wem::kInvalidIndex && timeline.clip >= document_.clips.size())
        timeline.clip = wem::kInvalidIndex;
    if (const auto* remove = std::get_if<ClipRemoveEdit>(&step)) {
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
    if (const auto* anim = std::get_if<AnimEdit>(&step); anim && !anim->moved.empty())
        FollowMoves(timeline.keys, anim->moved, forward);
    PruneKeys(document_, model_, timeline.clip, selection_.Nodes(), timeline.filter, timeline.keys);
}

void EditSession::FollowMeshes(const EditStep& step, bool forward) {
    // The two steps that renumber a mesh: a merge and a delete. They move the
    // numbering the same way -- a remap forward, its inverse back -- and differ
    // only in what they leave selected.
    const auto* merge = std::get_if<MeshMergeEdit>(&step);
    const auto* remove = std::get_if<MeshRemoveEdit>(&step);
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
    handles_.Remap(HandleKind::Mesh, through, Remover());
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
    skinPicks_.RemapMeshes(through, count);
    skinPicks_.Resize(count);
    for (u32 mesh = 0; mesh < count; ++mesh)
        skinPicks_.Of(mesh).Prune(document_.models[model_].meshes[mesh].vertexCount());
    if (skinPicks_.primaryMesh < count &&
        skinPicks_.primaryVertex >= document_.models[model_].meshes[skinPicks_.primaryMesh].vertexCount()) {
        skinPicks_.primaryMesh = wem::kInvalidIndex;
        skinPicks_.primaryVertex = wem::kInvalidIndex;
    }
}

void EditSession::FollowProfile(const EditStep& step, bool forward) {
    if (const auto* profile = std::get_if<ProfileEdit>(&step))
        profile_ = forward ? profile->activeAfter : profile->activeBefore;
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
    MeshMergeEdit merge = MergeMeshes(document_, model_, meshPicks_);
    if (merge.empty())
        return false;
    return Commit(std::move(merge));
}

bool EditSession::DeleteSelectedMeshes() {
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
    const u32 group = journal_.UndoGroup();
    if (!UndoOne())
        return false;
    while (group != 0 && journal_.UndoGroup() == group)
        if (!UndoOne())
            break;
    return true;
}

bool EditSession::Redo() {
    if (CancelLive() || CancelHost())
        return true;
    const u32 group = journal_.RedoGroup();
    if (!RedoOne())
        return false;
    while (group != 0 && journal_.RedoGroup() == group)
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
    groupStart_ = journal_.Cursor();
    journal_.OpenGroup(nextGroup_++, std::move(label));
}

void EditSession::EndGroup() {
    if (!GroupOpen())
        return;
    Settle();
    journal_.CloseGroup();
}

void EditSession::AbortGroup() {
    if (!GroupOpen())
        return;
    CancelLive();
    CancelHost();
    while (journal_.Cursor() > groupStart_ && UndoOne()) {
    }
    // Only the group's own entries go: a group that pushed nothing leaves the
    // redo branch past it, which is the user's.
    const bool pushed = journal_.GroupAt(groupStart_) == journal_.OpenGroupId();
    journal_.CloseGroup();
    if (pushed)
        journal_.Truncate(groupStart_);
}

void EditSession::SetSelectionAsStep(const std::function<void()>& change) {
    Settle();
    RecordSelection(/*acted=*/false, /*held=*/false);
    change();
    RecordSelection(/*acted=*/true, /*held=*/false);
}

bool EditSession::UndoOne() {
    heldSelection_.reset();
    wem::NodeTree* tree = Nodes();
    const JournalEntry* stepped = tree ? journal_.Undo(document_, model_) : nullptr;
    if (!stepped)
        return false;
    ++selectionFollowed_;
    if (const auto* selection = std::get_if<SelectionStep>(stepped)) {
        StepSelection(*selection, true);
        return true;
    }
    const EditStep* entry = &std::get<EditStep>(*stepped);
    if (const auto* remove = std::get_if<NodeRemoveEdit>(entry)) {
        // The removal's remap read backwards: every index that survived it is
        // where it was again. A node that was hidden or frozen and then deleted
        // does not come back either — it was dropped from those sets when it
        // went (EDIT_MODE_WHEEL_PLAN.md §3.6).
        FollowNodeIndices(InverseRemap(remove->remap));
        // The selection alone is rebuilt rather than renumbered: the nodes the
        // user deleted, selected again where they were.
        selection_.SetAll(remove->removed);
    }
    if (const auto* link = std::get_if<NodeLinkEdit>(entry); link && !link->remap.empty()) {
        // A permutation, so the way back is its inverse: the same nodes stay
        // selected, at the indices they had.
        FollowNodeIndices(InverseRemap(link->remap));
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
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    steppedReshapes_ = ReshapesMeshes(*entry);
    ++stepSerial_;
    ++selectionSerial_;
    ++revision_;
    ++generation_;
    if (MovesPresence(*entry))
        FollowPresence();
    return true;
}

bool EditSession::RedoOne() {
    heldSelection_.reset();
    wem::NodeTree* tree = Nodes();
    const JournalEntry* stepped = tree ? journal_.Redo(document_, model_) : nullptr;
    if (!stepped)
        return false;
    ++selectionFollowed_;
    if (const auto* selection = std::get_if<SelectionStep>(stepped)) {
        StepSelection(*selection, false);
        return true;
    }
    const EditStep* entry = &std::get<EditStep>(*stepped);
    if (const auto* remove = std::get_if<NodeRemoveEdit>(entry))
        FollowNodeIndices(remove->remap);
    if (const auto* link = std::get_if<NodeLinkEdit>(entry); link && !link->remap.empty())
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
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    steppedReshapes_ = ReshapesMeshes(*entry);
    ++stepSerial_;
    ++selectionSerial_;
    ++revision_;
    ++generation_;
    if (MovesPresence(*entry))
        FollowPresence();
    return true;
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
    return {selection_,  meshPicks_,   elementPicks_,  uvPicks_,     uvView_.set,
            skinPicks_, primaryBone_, timeline_.keys, physicsPicks_};
}

bool EditSession::SelectionIs(const SelectionState& state) const {
    return Same(selection_, state.nodes) && Same(meshPicks_, state.meshes) && Same(elementPicks_, state.elements) &&
           Same(uvPicks_, state.uv) && Same(skinPicks_, state.skin) && primaryBone_ == state.primaryBone &&
           timeline_.keys == state.keys && physicsPicks_ == state.physics;
}

void EditSession::StepSelection(const SelectionStep& step, bool undo) {
    const SelectionState& from = undo ? step.after : step.before;
    const SelectionState& to = undo ? step.before : step.after;
    if (!Same(from.nodes, to.nodes))
        selection_ = to.nodes;
    if (!Same(from.meshes, to.meshes))
        meshPicks_ = to.meshes;
    if (!Same(from.elements, to.elements))
        elementPicks_ = to.elements;
    // Corners and edges are one set's numbering; under another set they would
    // name other wedges, so the entry leaves the UV selection alone there.
    if (!Same(from.uv, to.uv) && uvView_.set == to.uvSet)
        uvPicks_ = to.uv;
    if (!Same(from.skin, to.skin))
        skinPicks_ = to.skin;
    if (from.primaryBone != to.primaryBone)
        primaryBone_ = to.primaryBone;
    if (from.keys != to.keys)
        timeline_.keys = to.keys;
    if (from.physics != to.physics)
        physicsPicks_ = to.physics;
    ++selectionSerial_;
}

void EditSession::JournalHeldSelection() {
    if (!heldSelection_)
        return;
    journal_.Push(SelectionStep{std::move(recordedSelection_), *heldSelection_});
    recordedSelection_ = std::move(*heldSelection_);
    heldSelection_.reset();
}

void EditSession::RecordSelection(bool acted, bool held) {
    const bool followed = selectionFollowed_ != recordedFollowed_;
    recordedFollowed_ = selectionFollowed_;
    // A UV set switch keeps the faces and drops the rest (EDIT_MODE_UV_DESIGN.md
    // §9.1): the switch's doing, like a step's, and not a selection to undo.
    if (followed || HasLive() || uvView_.set != recordedSelection_.uvSet) {
        recordedSelection_ = CaptureSelection();
        heldSelection_.reset();
        return;
    }
    if (SelectionIs(recordedSelection_)) {
        heldSelection_.reset();
        return;
    }
    if (held) {
        heldSelection_ = CaptureSelection();
        return;
    }
    SelectionState now = CaptureSelection();
    if (acted || heldSelection_)
        journal_.Push(SelectionStep{std::move(recordedSelection_), now});
    recordedSelection_ = std::move(now);
    heldSelection_.reset();
}

} // namespace whiteout::flakes::edit
