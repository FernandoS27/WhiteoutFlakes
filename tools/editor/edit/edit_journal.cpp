#include "edit/edit_journal.h"

#include <algorithm>

namespace whiteout::flakes::edit {

void EditJournal::Clear() {
    entries_.clear();
    groups_.clear();
    serials_.clear();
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
    serials_.resize(cursor_);
    if (openGroup_ == 0) {
        ++userPushes_;
        userSelections_ += std::holds_alternative<SelectionStep>(entry) ? 1u : 0u;
    }
    entries_.push_back(std::move(entry));
    groups_.push_back(openGroup_);
    serials_.push_back(++issued_);
    cursor_ = entries_.size();
}

JournalClock EditJournal::Clock() const {
    JournalClock clock;
    clock.undo = cursor_ != 0 ? serials_[cursor_ - 1] : 0u;
    clock.redo = cursor_ < serials_.size() ? serials_[cursor_] : 0u;
    clock.issued = issued_;
    clock.applied = std::span<const u64>(serials_).first(cursor_);
    return clock;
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
    serials_.resize(size);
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

} // namespace whiteout::flakes::edit
