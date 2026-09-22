#include "edit/edit_session.h"

#include "edit/anim_sample.h"

#include <whiteout/models/wem/rigging/detect.h>

#include <algorithm>
#include <atomic>
#include <utility>

namespace whiteout::flakes::edit {

// ---- SkinSelection ----------------------------------------------------------

namespace {
const IndexSelection kNoVertices;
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

// ---- NodeSelection ----------------------------------------------------------

bool IndexSelection::Contains(u32 node) const {
    return std::binary_search(nodes_.begin(), nodes_.end(), node);
}

void IndexSelection::Clear() {
    nodes_.clear();
    primary_ = wem::kInvalidNode;
}

void IndexSelection::Set(u32 node) {
    nodes_.assign(1, node);
    primary_ = node;
}

void IndexSelection::Add(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        nodes_.insert(at, node);
    primary_ = node;
}

void IndexSelection::Toggle(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at != nodes_.end() && *at == node) {
        nodes_.erase(at);
        if (primary_ == node)
            primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
        return;
    }
    nodes_.insert(at, node);
    primary_ = node;
}

void IndexSelection::Remove(u32 node) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), node);
    if (at == nodes_.end() || *at != node)
        return;
    nodes_.erase(at);
    if (primary_ == node)
        primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

void IndexSelection::AddAll(const std::vector<u32>& nodes) {
    for (const u32 node : nodes)
        Add(node);
}

void IndexSelection::SetAll(const std::vector<u32>& nodes) {
    Clear();
    AddAll(nodes);
}

void IndexSelection::Prune(u32 count) {
    const auto at = std::lower_bound(nodes_.begin(), nodes_.end(), count);
    if (at != nodes_.end())
        nodes_.erase(at, nodes_.end());
    if (primary_ != wem::kInvalidNode && primary_ >= count)
        primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

void IndexSelection::Remap(const std::vector<u32>& remap) {
    const auto through = [&](u32 node) {
        return node < remap.size() ? remap[node] : wem::kInvalidNode;
    };
    std::vector<u32> kept;
    kept.reserve(nodes_.size());
    for (const u32 node : nodes_)
        if (through(node) != wem::kInvalidNode)
            kept.push_back(through(node));
    // A removal keeps the order and a link's reorder does not.
    std::sort(kept.begin(), kept.end());
    nodes_ = std::move(kept);
    primary_ = primary_ == wem::kInvalidNode ? wem::kInvalidNode : through(primary_);
    if (primary_ == wem::kInvalidNode && !nodes_.empty())
        primary_ = nodes_.front();
}

void IndexSelection::Invert(u32 count) {
    std::vector<u32> flipped;
    flipped.reserve(count);
    for (u32 i = 0; i < count; ++i)
        if (!Contains(i))
            flipped.push_back(i);
    nodes_ = std::move(flipped);
    primary_ = nodes_.empty() ? wem::kInvalidNode : nodes_.front();
}

u32 ListClick(NodeSelection& picks, u32 anchor, u32 node, bool ctrl, bool shift,
              const std::vector<u32>& rows) {
    const auto rowOf = [&](u32 n) { return std::find(rows.begin(), rows.end(), n); };
    const auto from = rowOf(anchor);
    const auto to = rowOf(node);
    if (!shift || from == rows.end() || to == rows.end()) {
        if (ctrl)
            picks.Toggle(node);
        else
            picks.Set(node);
        return node;
    }
    std::vector<u32> run(std::min(from, to), std::max(from, to) + 1);
    if (ctrl)
        picks.AddAll(run);
    else
        picks.SetAll(run);
    picks.Add(node); // the row clicked is the primary, whichever end it is
    return anchor;
}

// ---- EditJournal ------------------------------------------------------------

void EditJournal::Clear() {
    entries_.clear();
    cursor_ = 0;
    // The document keeps whatever the entries did to it; whether that is what
    // the file holds is no longer known, so the safe answer is "no".
    savePoint_ = kLostSavePoint;
}

void EditJournal::Push(EditStep edit) {
    if (savePoint_ > cursor_)
        savePoint_ = kLostSavePoint;
    entries_.resize(cursor_);
    entries_.push_back(std::move(edit));
    cursor_ = entries_.size();
}

const EditStep* EditJournal::Undo(wem::Document& document, u32 model) {
    if (!CanUndo())
        return nullptr;
    --cursor_;
    UndoEdit(document, entries_[cursor_], model);
    return &entries_[cursor_];
}

const EditStep* EditJournal::Redo(wem::Document& document, u32 model) {
    if (!CanRedo())
        return nullptr;
    RedoEdit(document, entries_[cursor_], model);
    return &entries_[cursor_++];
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

std::span<const wem::skinning::PointTable> EditSession::AllPoints() const {
    if (model_ >= document_.models.size())
        return {};
    const std::vector<wem::Mesh>& meshes = document_.models[model_].meshes;
    // A merge is the only step in the editor that moves a vertex or a face, and
    // it bumps the mesh numbering; everything else writes weights, which the
    // table does not read (EDIT_MODE_SKIN_DESIGN.md §3.2).
    if (pointsNumbering_ != meshNumbering_ || points_.size() != meshes.size()) {
        points_.clear();
        points_.reserve(meshes.size());
        for (const wem::Mesh& mesh : meshes)
            points_.push_back(wem::skinning::BuildPointTable(mesh));
        pointsNumbering_ = meshNumbering_;
    }
    return points_;
}

const wem::skinning::PointTable& EditSession::Points(u32 mesh) const {
    static const wem::skinning::PointTable kEmpty;
    const std::span<const wem::skinning::PointTable> all = AllPoints();
    return mesh < all.size() ? all[mesh] : kEmpty;
}

bool EditSession::Commit(EditStep edit) {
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
    journal_.Push(std::move(edit));
    ++revision_;
    ++generation_;
    return true;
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

void EditSession::FollowNodeIndices(const std::vector<u32>& remap) {
    FollowPoseNodes(poseStrip_, [&remap](u32 node) {
        return node < remap.size() ? remap[node] : wem::kInvalidNode;
    });
    selection_.Remap(remap);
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
    view_.hidden.Prune(count);
    view_.frozen.Prune(count);
    if (primaryBone_ != wem::kInvalidNode && primaryBone_ >= count)
        primaryBone_ = wem::kInvalidNode;
    std::erase_if(recentBones_, [count](u32 bone) { return bone >= count; });
}

void EditSession::FollowMaterials(const EditStep& step, bool forward) {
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
    // The Skin pose strip's Animation base names a clip the same way: a removal
    // renumbers it, and a strip on the removed clip goes back to Rest rather
    // than onto whichever animation slid into its index (§11.1).
    PoseStripState& strip = poseStrip_;
    if (const auto* add = std::get_if<ClipAddEdit>(&step); add && !forward) {
        if (strip.clip != wem::kInvalidIndex && strip.clip >= document_.clips.size())
            strip.clip = wem::kInvalidIndex;
    }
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
    const auto* merge = std::get_if<MeshMergeEdit>(&step);
    if (!merge)
        return;
    // This step's own numbering move: the merge's remap forward, its inverse
    // back — where an absorbed mesh, gone at the build, stays gone.
    std::vector<u32> through;
    if (forward) {
        through = merge->meshRemap;
    } else {
        u32 surviving = 0;
        for (const u32 to : merge->meshRemap)
            surviving += to != wem::kInvalidIndex ? 1u : 0u;
        through.assign(surviving, wem::kInvalidIndex);
        for (u32 from = 0; from < merge->meshRemap.size(); ++from)
            if (merge->meshRemap[from] < through.size())
                through[merge->meshRemap[from]] = from;
    }
    if (meshRemapSinceBuild_.empty()) {
        meshRemapSinceBuild_.resize(through.size());
        for (u32 i = 0; i < meshRemapSinceBuild_.size(); ++i)
            meshRemapSinceBuild_[i] = i;
    }
    for (u32& at : meshRemapSinceBuild_)
        at = at < through.size() ? through[at] : wem::kInvalidIndex;

    // The selection is the merged mesh after a merge, and the meshes that went
    // into it again after its undo, the primary still primary.
    if (forward) {
        meshPicks_.Remap(merge->meshRemap);
    } else {
        meshPicks_.SetAll(merge->meshes);
        meshPicks_.Add(merge->keep);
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

bool EditSession::MergeSelectedMeshes() {
    MeshMergeEdit merge = MergeMeshes(document_, model_, meshPicks_);
    if (merge.empty())
        return false;
    return Commit(std::move(merge));
}

bool EditSession::Undo() {
    wem::NodeTree* tree = Nodes();
    const EditStep* entry = tree ? journal_.Undo(document_, model_) : nullptr;
    if (!entry)
        return false;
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
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    ++stepSerial_;
    ++revision_;
    ++generation_;
    return true;
}

bool EditSession::Redo() {
    wem::NodeTree* tree = Nodes();
    const EditStep* entry = tree ? journal_.Redo(document_, model_) : nullptr;
    if (!entry)
        return false;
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
    steppedSkinMeshes_ = SkinMeshesOf(*entry);
    ++stepSerial_;
    ++revision_;
    ++generation_;
    return true;
}

} // namespace whiteout::flakes::edit
