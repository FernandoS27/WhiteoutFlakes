#pragma once

// ============================================================================
// A Workshop tool's own undo (EDIT_MODE_REFINEMENT_PLAN.md §4.3): its settings
// step back and forward in one order with the model's journal, the last thing
// done undone first.
//
// A step remembers what the journal had given out when it was made
// (`JournalClock::issued`), so any entry with a later serial is newer than it.
// A step can also belong to an entry -- what a Create did to the tool's own
// settings -- and then moves with it: the journal is what steps, and `Follow`
// brings the settings after it, whoever stepped the journal.
// ============================================================================

#include "edit/journal_clock.h"
#include "whiteout/flakes/types.h"

#include <optional>
#include <utility>
#include <vector>

namespace whiteout::flakes::edit {

/// Who the next Undo or Redo belongs to.
enum class StepOwner : u8 { None, Model, Tool };

template <class T>
class ToolHistory {
public:
    static constexpr usize kDepth = 64;

    /// A change of the settings, which were @p before. Several in one press --
    /// a slider dragged -- are one step: @p press is the press's number, 0 for
    /// a change that is always its own.
    void Push(T before, const JournalClock& clock, u64 press = 0) {
        redo_.clear();
        if (press != 0 && press == press_ && !undo_.empty() && undo_.back().with == 0 &&
            undo_.back().stamp == clock.issued)
            return;
        press_ = press;
        Add({std::move(before), clock.issued, 0});
    }
    /// What the entry just committed did to the settings, which were
    /// @p before: undone and redone with it.
    void PushWith(T before, const JournalClock& clock) {
        redo_.clear();
        press_ = 0;
        if (clock.undo != 0)
            Add({std::move(before), clock.issued, clock.undo});
    }

    /// Press @p press put back what it had changed, Esc on a drag: its step is
    /// dropped. @p same tells the settings as they stood before one.
    template <class Same>
    bool TakeBack(u64 press, const Same& same) {
        if (press == 0 || press != press_ || undo_.empty() || undo_.back().with != 0 || !same(undo_.back().value))
            return false;
        undo_.pop_back();
        press_ = 0;
        return true;
    }

    StepOwner NextUndo(const JournalClock& clock) const {
        if (clock.gesture)
            return StepOwner::Model;
        const StepOwner model = clock.undo != 0 ? StepOwner::Model : StepOwner::None;
        if (undo_.empty() || undo_.back().with != 0)
            return model;
        return clock.undo > undo_.back().stamp ? StepOwner::Model : StepOwner::Tool;
    }
    StepOwner NextRedo(const JournalClock& clock) const {
        if (clock.gesture)
            return StepOwner::Model;
        const StepOwner model = clock.redo != 0 ? StepOwner::Model : StepOwner::None;
        if (redo_.empty() || redo_.back().with != 0 || clock.issued != undoneAt_)
            return model;
        // The older of the two was done first, so it comes back first.
        return clock.redo != 0 && clock.redo <= redo_.back().stamp ? StepOwner::Model : StepOwner::Tool;
    }

    /// The tool's own step, back or forward. False when the next is not its.
    bool Undo(T& current, const JournalClock& clock) {
        if (NextUndo(clock) != StepOwner::Tool)
            return false;
        Swap(undo_, redo_, current);
        undoneAt_ = clock.issued;
        return true;
    }
    bool Redo(T& current, const JournalClock& clock) {
        if (NextRedo(clock) != StepOwner::Tool)
            return false;
        Swap(redo_, undo_, current);
        return true;
    }

    /// The steps that belong to an entry, after the journal moved: back with
    /// one that is undone, forward with one that is there again. True when
    /// @p current changed.
    bool Follow(T& current, const JournalClock& clock) {
        // A new entry closes the branch, as it closes the journal's.
        if (!redo_.empty() && clock.issued != undoneAt_)
            redo_.clear();
        bool moved = false;
        while (!undo_.empty() && undo_.back().with != 0 && !clock.Applied(undo_.back().with)) {
            Swap(undo_, redo_, current);
            undoneAt_ = clock.issued;
            moved = true;
        }
        while (!redo_.empty() && redo_.back().with != 0 && clock.Applied(redo_.back().with)) {
            Swap(redo_, undo_, current);
            moved = true;
        }
        return moved;
    }

    void Clear() {
        undo_.clear();
        redo_.clear();
        press_ = 0;
    }
    usize Steps() const {
        return undo_.size();
    }

private:
    struct Step {
        T value;
        u64 stamp = 0; ///< The last serial given out when it was made.
        u64 with = 0;  ///< The entry it belongs to, or 0.
    };

    void Add(Step step) {
        undo_.push_back(std::move(step));
        if (undo_.size() > kDepth)
            undo_.erase(undo_.begin());
    }
    static void Swap(std::vector<Step>& from, std::vector<Step>& to, T& current) {
        Step step = std::move(from.back());
        from.pop_back();
        std::swap(step.value, current);
        to.push_back(std::move(step));
    }

    std::vector<Step> undo_;
    std::vector<Step> redo_;
    /// The journal's last serial when the redo branch was made: a later one
    /// means something was done since.
    u64 undoneAt_ = 0;
    u64 press_ = 0;
};

/// The history of a tool whose panel and strip write its settings where they
/// stand: a look at them once both are drawn makes the step. `T::Same` says
/// whether two are the same settings; what it leaves out, a picked row, goes
/// with a step and never makes one.
template <class T>
class WatchedHistory {
public:
    /// The settings as the frame leaves them. Changes of one @p press are one step.
    void Look(const T& now, const JournalClock& clock, u64 press) {
        if (seen_ && !now.Same(*seen_) &&
            !history_.TakeBack(press, [&](const T& before) { return now.Same(before); }))
            history_.Push(*seen_, clock, press);
        seen_ = now;
    }
    /// Something that is no step moved them: the model was renumbered.
    void Moved(const T& now) {
        seen_ = now;
    }
    /// One step back (@p undo) or forward. False when the next is not the tool's.
    bool Step(T& current, const JournalClock& clock, bool undo) {
        if (!(undo ? history_.Undo(current, clock) : history_.Redo(current, clock)))
            return false;
        seen_ = current;
        return true;
    }
    StepOwner NextUndo(const JournalClock& clock) const {
        return history_.NextUndo(clock);
    }
    StepOwner NextRedo(const JournalClock& clock) const {
        return history_.NextRedo(clock);
    }

private:
    ToolHistory<T> history_;
    std::optional<T> seen_;
};

} // namespace whiteout::flakes::edit
