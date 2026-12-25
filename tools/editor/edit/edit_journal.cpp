#include "edit/edit_journal.h"

#include "edit/held_memory.h"

#include <algorithm>
#include <cstddef>

namespace whiteout::flakes::edit {

void EditJournal::Clear() {
    entries_.clear();
    groups_.clear();
    serials_.clear();
    held_.clear();
    holders_.clear();
    bytes_ = 0;
    labels_.clear();
    openGroup_ = 0;
    cursor_ = 0;
    oldest_ = 0;
    droppedSerial_ = 0;
    // The document keeps whatever the entries did to it; whether that is what
    // the file holds is no longer known, so the safe answer is "no".
    savePoint_ = kLostSavePoint;
}

void EditJournal::Push(JournalEntry entry) {
    // The branch dropped here held the save point. Selections alone leave the
    // document where it was saved, so the point moves back to the cursor.
    if (savePoint_ > cursor_)
        savePoint_ = savePoint_ <= Size() && OnlySelections(cursor_, savePoint_) ? cursor_ : kLostSavePoint;
    Cut(cursor_);
    if (openGroup_ == 0) {
        ++userPushes_;
        userSelections_ += std::holds_alternative<SelectionStep>(entry) ? 1u : 0u;
    }
    entries_.push_back(std::move(entry));
    groups_.push_back(openGroup_);
    serials_.push_back(++issued_);
    held_.push_back(MemoryOf(entries_.back()));
    Hold(held_.back());
    cursor_ = Size();
    DropOldest();
}

void EditJournal::Hold(const HeldMemory& held) {
    bytes_ += held.own;
    for (const HeldMemory::Piece& piece : held.shared)
        if (++holders_[piece.of] == 1)
            bytes_ += piece.bytes;
}

void EditJournal::Release(const HeldMemory& held) {
    bytes_ -= held.own;
    for (const HeldMemory::Piece& piece : held.shared)
        if (const auto at = holders_.find(piece.of); --at->second == 0) {
            bytes_ -= piece.bytes;
            holders_.erase(at);
        }
}

void EditJournal::Cut(usize size) {
    while (Size() > size) {
        Release(held_.back());
        held_.pop_back();
        entries_.pop_back();
        groups_.pop_back();
        serials_.pop_back();
    }
}

void EditJournal::DropOldest() {
    if (openGroup_ != 0 || bytes_ <= limit_.bytes)
        return;
    // One step of Undo: a group's run, or one entry.
    struct Step {
        usize size = 0; ///< In entries.
        bool edits = false;
    };
    std::vector<Step> steps;
    usize edits = 0;
    for (usize i = 0; i < entries_.size(); ++i) {
        if (i == 0 || groups_[i] == 0 || groups_[i] != groups_[i - 1])
            steps.emplace_back();
        Step& step = steps.back();
        ++step.size;
        if (!step.edits && std::holds_alternative<EditStep>(entries_[i])) {
            step.edits = true;
            ++edits;
        }
    }
    usize gone = 0;
    for (const Step& step : steps) {
        // What was undone stays for Redo, whose steps start from here.
        if (bytes_ <= limit_.bytes || (step.edits && edits <= limit_.edits) || oldest_ + gone + step.size > cursor_)
            break;
        for (usize i = gone; i < gone + step.size; ++i)
            Release(held_[i]);
        gone += step.size;
        edits -= step.edits ? 1 : 0;
    }
    if (gone == 0)
        return;
    const auto count = static_cast<std::ptrdiff_t>(gone);
    // Selections leave the document where it was saved.
    if (savePoint_ < oldest_ + gone)
        savePoint_ = OnlySelections(savePoint_, oldest_ + gone) ? oldest_ + gone : kLostSavePoint;
    droppedSerial_ = serials_[gone - 1];
    std::erase_if(labels_, [&](const auto& label) {
        return std::find(groups_.begin(), groups_.begin() + count, label.first) != groups_.begin() + count;
    });
    entries_.erase(entries_.begin(), entries_.begin() + count);
    groups_.erase(groups_.begin(), groups_.begin() + count);
    serials_.erase(serials_.begin(), serials_.begin() + count);
    held_.erase(held_.begin(), held_.begin() + count);
    oldest_ += gone;
}

JournalClock EditJournal::Clock() const {
    JournalClock clock;
    clock.undo = CanUndo() ? serials_[cursor_ - oldest_ - 1] : 0u;
    clock.redo = CanRedo() ? serials_[cursor_ - oldest_] : 0u;
    clock.issued = issued_;
    clock.dropped = droppedSerial_;
    clock.applied = std::span<const u64>(serials_).first(cursor_ - oldest_);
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
    if (size >= Size())
        return;
    Cut(size);
    cursor_ = std::min(cursor_, size);
    if (savePoint_ != kLostSavePoint && savePoint_ > size)
        savePoint_ = kLostSavePoint;
}

const JournalEntry* EditJournal::Undo(wem::Document& document, u32 model) {
    if (!CanUndo())
        return nullptr;
    --cursor_;
    const JournalEntry& entry = entries_[cursor_ - oldest_];
    if (const EditStep* step = std::get_if<EditStep>(&entry))
        UndoEdit(document, *step, model);
    return &entry;
}

const JournalEntry* EditJournal::Redo(wem::Document& document, u32 model) {
    if (!CanRedo())
        return nullptr;
    const JournalEntry& entry = entries_[cursor_ - oldest_];
    if (const EditStep* step = std::get_if<EditStep>(&entry))
        RedoEdit(document, *step, model);
    ++cursor_;
    return &entry;
}

bool EditJournal::AtSavePoint() const {
    if (savePoint_ == kLostSavePoint)
        return false;
    return OnlySelections(std::min(cursor_, savePoint_), std::max(cursor_, savePoint_));
}

bool EditJournal::OnlySelections(usize from, usize to) const {
    for (usize i = from; i < to && i < Size(); ++i)
        if (!SelectionAt(i))
            return false;
    return true;
}

} // namespace whiteout::flakes::edit
