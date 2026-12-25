// What an `EditSession` holds for the workspaces and for the journal's readers:
// each one's state as the header hands it out.

#include "edit/edit_session.h"

#include "edit/edit_session_impl.h"
#include "edit/element_edits.h"
#include "edit/element_view.h"
#include "edit/live_symmetry.h"
#include "edit/tvanim.h"

#include <whiteout/models/wem/reflect_bytes.h>
#include <whiteout/models/wem/rigging/detect.h>

#include <utility>

namespace whiteout::flakes::edit {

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

usize EditSession::JournalOldest() const {
    return impl_->journal.Oldest();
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

} // namespace whiteout::flakes::edit
