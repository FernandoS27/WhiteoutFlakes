//===----------------------------------------------------------------------===//
// snowball/alloc.h -- every allocation Snowball makes, through one hook, and none that throws.
//
// Domino allocates through a host-supplied pair of functions; Snowball does the same, and adds
// the guarantee Domino never made: an allocation cannot throw (DOMINO_SPEC.md 1.8). The hook
// returns memory or null, and null goes to a fatal handler -- std::abort unless the host
// installs its own -- instead of becoming std::bad_alloc.
//
// The containers are the standard ones with this allocator plugged in, so they behave exactly
// as std::vector and friends do; only where the bytes come from differs. The hook and handler
// are process-wide and must be set before the first allocation they are meant to serve.
//===----------------------------------------------------------------------===//
#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>

#include "snowball/common_types.h"

namespace snowball {

/// Returns `size` bytes aligned to `alignment` (a power of two, at most 64), or null.
using AllocateFn = void* (*)(usize size, usize alignment, void* user);
/// Releases memory from the matching AllocateFn; never called with null.
using FreeFn = void (*)(void* memory, void* user);
/// Called when an allocation fails. Must not return.
using FatalFn = void (*)(const char* what, void* user);

/// Install the host's allocator; null for either function restores the default (malloc/free).
void SetAllocator(AllocateFn allocate, FreeFn free, void* user);
/// Install the host's out-of-memory handler; null restores the default (std::abort).
void SetFatalHandler(FatalFn fatal, void* user);

void* Allocate(usize size, usize alignment);
void Free(void* memory);
[[noreturn]] void Fatal(const char* what);

/// The standard allocator interface over the hook. Stateless: every instance is equal.
template <typename T>
struct Allocator {
    using value_type = T;

    Allocator() = default;
    template <typename U>
    Allocator(const Allocator<U>&) noexcept {}

    T* allocate(usize count) {
        if (count > static_cast<usize>(-1) / sizeof(T)) {
            Fatal("allocation size overflow");
        }
        return static_cast<T*>(Allocate(count * sizeof(T), alignof(T)));
    }
    void deallocate(T* memory, usize) noexcept { Free(memory); }

    template <typename U>
    bool operator==(const Allocator<U>&) const noexcept { return true; }
    template <typename U>
    bool operator!=(const Allocator<U>&) const noexcept { return false; }
};

template <typename T>
using Vector = std::vector<T, Allocator<T>>;
template <typename T>
using Deque = std::deque<T, Allocator<T>>;
template <typename K, typename V, typename Less = std::less<K>>
using Map = std::map<K, V, Less, Allocator<std::pair<const K, V>>>;
template <typename K, typename Less = std::less<K>>
using Set = std::set<K, Less, Allocator<K>>;
template <typename K, typename Hash = std::hash<K>, typename Eq = std::equal_to<K>>
using UnorderedSet = std::unordered_set<K, Hash, Eq, Allocator<K>>;

/// `std::unique_ptr` whose object lives in hooked memory.
template <typename T>
struct Deleter {
    void operator()(T* object) const noexcept {
        if (object != nullptr) {
            object->~T();
            Free(object);
        }
    }
};
template <typename T>
using UniquePtr = std::unique_ptr<T, Deleter<T>>;

template <typename T, typename... Args>
UniquePtr<T> MakeUnique(Args&&... args) {
    void* memory = Allocate(sizeof(T), alignof(T));
    return UniquePtr<T>(new (memory) T(std::forward<Args>(args)...));
}

}  // namespace snowball
