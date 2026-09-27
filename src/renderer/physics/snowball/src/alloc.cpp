#include "snowball/alloc.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#if defined(_WIN32)
#include <malloc.h>
#endif

namespace snowball {
namespace {

void* DefaultAllocate(usize size, usize alignment, void*) {
    const usize bytes = size != 0 ? size : 1;
#if defined(_WIN32)
    // One pair for every request, so the free side never has to know the alignment.
    return _aligned_malloc(bytes, alignment < 16 ? 16 : alignment);
#else
    if (alignment <= alignof(std::max_align_t)) {
        return std::malloc(bytes);
    }
    return std::aligned_alloc(alignment, (bytes + alignment - 1) / alignment * alignment);
#endif
}

void DefaultFree(void* memory, void*) {
#if defined(_WIN32)
    _aligned_free(memory);
#else
    std::free(memory);
#endif
}

[[noreturn]] void DefaultFatal(const char* what, void*) {
    std::fprintf(stderr, "snowball: %s\n", what);
    std::abort();
}

struct Hooks {
    AllocateFn allocate{DefaultAllocate};
    FreeFn free{DefaultFree};
    FatalFn fatal{nullptr};
    void* user{nullptr};
    void* fatalUser{nullptr};
};

Hooks& State() {
    static Hooks hooks;
    return hooks;
}

}  // namespace

void SetAllocator(AllocateFn allocate, FreeFn free, void* user) {
    Hooks& h = State();
    const bool custom = allocate != nullptr && free != nullptr;
    h.allocate = custom ? allocate : DefaultAllocate;
    h.free = custom ? free : DefaultFree;
    h.user = custom ? user : nullptr;
}

void SetFatalHandler(FatalFn fatal, void* user) {
    State().fatal = fatal;
    State().fatalUser = user;
}

void* Allocate(usize size, usize alignment) {
    Hooks& h = State();
    void* memory = h.allocate(size, alignment, h.user);
    if (memory == nullptr) {
        Fatal("out of memory");
    }
    return memory;
}

void Free(void* memory) {
    if (memory != nullptr) {
        Hooks& h = State();
        h.free(memory, h.user);
    }
}

void Fatal(const char* what) {
    Hooks& h = State();
    if (h.fatal != nullptr) {
        h.fatal(what, h.fatalUser);
    }
    DefaultFatal(what, nullptr);
}

}  // namespace snowball
