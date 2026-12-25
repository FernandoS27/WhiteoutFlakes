#pragma once

// ============================================================================
// An answer kept with what it was made from, and made again only when that
// changes: the one place a cache, a background run and "is this still true?"
// are written.
//
// The key is a small struct of what the answer depends on, compared with ==:
// version numbers where the session has them, the values themselves where it
// does not. A workspace keeps its answers in `EditSession::State<T>()`, so a
// tab's go with the tab.
//
// Device-free. One thread asks; only a run's `make` is on a worker.
// ============================================================================

#include <whiteout/interfaces.h>
#include <whiteout/utils/task_chain.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <utility>

namespace whiteout::flakes::edit {

/// An answer as a view shows it. Both pointers are good until the value is
/// asked again.
template <class Key, class Value>
struct Shown {
    const Value* value = nullptr; ///< Null until there has been one.
    const Key* key = nullptr;     ///< What it was made from.
    bool fresh = false;           ///< It is the answer for the key asked for.
    bool working = false;         ///< A run is out.
    /// It has been another key's for a fifth of a second: when a view dims it,
    /// so an answer that is quick to come does not blink.
    bool late = false;

    explicit operator bool() const {
        return value != nullptr;
    }
    const Value* operator->() const {
        return value;
    }
};

template <class Key, class Value>
class DerivedValue {
public:
    DerivedValue() = default;
    DerivedValue(DerivedValue&&) = default;
    DerivedValue& operator=(DerivedValue&& other) {
        if (this != &other) {
            Drop();
            held_ = std::move(other.held_);
            run_ = std::exchange(other.run_, std::nullopt);
        }
        return *this;
    }
    /// Does not wait: a run out owns its input, and one not started yet does nothing.
    ~DerivedValue() {
        Drop();
    }

    /// The answer for @p key, made here by `make()` where the one held is
    /// another key's. Waits for a run that is out for this very key, so it is
    /// never called from a pool's task.
    template <class Make>
    const Value& Now(const Key& key, Make&& make) {
        if (held_ && held_->key == key)
            return held_->value;
        if (run_ && run_->key == key && !run_->job->unwanted) {
            run_->chain.wait();
            Land();
            if (held_ && held_->key == key)
                return held_->value;
        }
        // What is still out was asked for before this: it lands on nothing.
        if (run_)
            run_->job->unwanted = true;
        held_.emplace(Held{key, make()});
        return held_->value;
    }

    /// The last answer, at once. Where it is another key's, one for @p key is
    /// started on @p pool: `take()` copies the input here, `make(input)` sees
    /// nothing but that copy. One run at a time; without a pool it is made here.
    template <class Take, class Make>
    Shown<Key, Value> Latest(const Key& key, interfaces::WorkerPool* pool, Take&& take, Make make) {
        if (Last(key).fresh || run_)
            return Last(key);
        if (!pool) {
            held_.emplace(Held{key, make(take())});
            return Last(key);
        }
        auto input = std::make_shared<decltype(take())>(take());
        auto job = std::make_shared<Job>();
        utils::TaskChain chain(pool, /*background=*/true);
        chain.then([job, input, make = std::move(make)]() mutable {
            if (!job->unwanted)
                job->made.emplace(make(std::move(*input)));
        });
        run_.emplace(Run{key, std::move(job), std::move(chain)});
        return Last(key);
    }

    /// The last answer without asking for another: mid-drag, where the key
    /// moves every frame.
    Shown<Key, Value> Last(const Key& key) {
        if (!held_ || !(held_->key == key))
            Land();
        Shown<Key, Value> shown;
        if (held_) {
            shown.value = &held_->value;
            shown.key = &held_->key;
            shown.fresh = held_->key == key;
        }
        shown.working = run_.has_value();
        const auto now = std::chrono::steady_clock::now();
        if (shown.fresh)
            staleSince_.reset();
        else if (!staleSince_)
            staleSince_ = now;
        shown.late = staleSince_ && now - *staleSince_ > std::chrono::milliseconds(200);
        return shown;
    }

    /// Forgets the answer, and what a run still out would bring.
    void Forget() {
        held_.reset();
        if (run_)
            run_->job->unwanted = true;
    }

private:
    struct Held {
        Key key;
        Value value;
    };
    /// What a run and its asker share.
    struct Job {
        std::optional<Value> made;
        std::atomic<bool> unwanted{false};
    };
    struct Run {
        Key key;
        std::shared_ptr<Job> job;
        utils::TaskChain chain;
    };

    /// A run that is done becomes the answer held, for an older key too: it is
    /// still the newest there is.
    void Land() {
        if (!run_ || !run_->chain.done())
            return;
        if (!run_->job->unwanted && run_->job->made)
            held_.emplace(Held{std::move(run_->key), std::move(*run_->job->made)});
        run_.reset();
    }
    void Drop() {
        if (run_)
            run_->job->unwanted = true;
        run_.reset();
    }

    std::optional<Held> held_;
    std::optional<Run> run_;
    std::optional<std::chrono::steady_clock::time_point> staleSince_;
};

} // namespace whiteout::flakes::edit
