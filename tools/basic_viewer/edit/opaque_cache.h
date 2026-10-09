#pragma once

// ============================================================================
// An object the session keeps for a document and never looks into: the code
// that makes it says what it is and how it goes.
// ============================================================================


#include <utility>

namespace whiteout::flakes::edit {

/// A cache the session holds and never looks into (plan C56): the session
/// calls no element code, so the code that makes the object says how it goes.
class OpaqueCache {
public:
    OpaqueCache() = default;
    OpaqueCache(const OpaqueCache&) = delete;
    OpaqueCache& operator=(const OpaqueCache&) = delete;
    OpaqueCache(OpaqueCache&& other) noexcept {
        *this = std::move(other);
    }
    OpaqueCache& operator=(OpaqueCache&& other) noexcept {
        if (this != &other) {
            Reset();
            object_ = other.object_;
            destroy_ = other.destroy_;
            other.object_ = nullptr;
            other.destroy_ = nullptr;
        }
        return *this;
    }
    ~OpaqueCache() {
        Reset();
    }

    /// The object, typed by the one caller that made it; null when none.
    template <class T>
    T* Get() const {
        return static_cast<T*>(object_);
    }
    /// Take @p object, freed with `delete` when replaced or when the session goes.
    template <class T>
    T& Set(T* object) {
        Reset();
        object_ = object;
        destroy_ = [](void* p) { delete static_cast<T*>(p); };
        return *object;
    }
    void Reset() {
        if (object_ && destroy_)
            destroy_(object_);
        object_ = nullptr;
        destroy_ = nullptr;
    }

private:
    void* object_ = nullptr;
    void (*destroy_)(void*) = nullptr;
};

} // namespace whiteout::flakes::edit
