#pragma once

// ============================================================================
// A session at a moment, for what is made from it and kept until it moves
// (MAINTAINABILITY_REDESIGN.md §4.10). Compared by value: no hashing, so no two
// moments meet as the shifted XORs these replaced could.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <array>
#include <optional>

namespace whiteout::flakes::edit {

struct SessionKey {
    /// Which of the session's counters `at` is: the generation, which a live
    /// write moves, or the revision, which a commit does.
    enum class Counter : u8 { Generation, Revision };
    u64 session = 0; ///< `EditSession::Serial()`.
    Counter counter = Counter::Generation;
    u32 at = 0;
    /// What else the value hangs on: a clip, a part count.
    std::array<u64, 2> terms{};

    bool operator==(const SessionKey&) const = default;
};

// Templates, so a header that only keeps a key need not see the session.
template <class Session>
SessionKey AtGeneration(const Session& session, u64 term = 0, u64 more = 0) {
    return {session.Serial(), SessionKey::Counter::Generation, session.Generation(), {term, more}};
}

template <class Session>
SessionKey AtRevision(const Session& session, u64 term = 0, u64 more = 0) {
    return {session.Serial(), SessionKey::Counter::Revision, session.Revision(), {term, more}};
}

/// What something was last made, or asked, for.
class KeyMark {
public:
    /// Whether @p key is not it: always, before the first `Mark`.
    bool Stale(const SessionKey& key) const {
        return !at_ || *at_ != key;
    }
    void Mark(const SessionKey& key) {
        at_ = key;
    }

private:
    std::optional<SessionKey> at_;
};

/// A value with the key it was made for.
template <class T>
struct Keyed {
    KeyMark mark;
    T value{};
};

} // namespace whiteout::flakes::edit
