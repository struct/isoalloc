// iso_alloc.cpp - A secure memory allocator
// Copyright 2023 - chris.rohlf@gmail.com

#include "iso_alloc.h"
#include "iso_alloc_internal.h"

#if CPP_SUPPORT
#if MALLOC_HOOK

#include <new>

#if !ABORT_ON_NULL
#define NEW_EXCEPT noexcept(false)

void iso_cpp_handler() {
    throw std::bad_alloc();
}

extern "C" __attribute__((constructor(FIRST_CTOR + 1))) void iso_cpp(void) {
    std::set_new_handler(iso_cpp_handler);
}
#else
#define NEW_EXCEPT
#endif

// A throwing operator new may never return NULL. The
// standard requires that we retry through the installed
// new handler and throw bad_alloc if there is none
static inline void *iso_cpp_new(size_t size) {
    void *p = iso_alloc(size);

    while(UNLIKELY(p == NULL)) {
        std::new_handler h = std::get_new_handler();

        if(h == nullptr) {
            throw std::bad_alloc();
        }

        h();
        p = iso_alloc(size);
    }

    return p;
}

static inline void *iso_cpp_new_aligned(size_t size, std::align_val_t val) {
    const size_t alignment = static_cast<size_t>(val);

    if(is_pow2(alignment) == false) {
        throw std::bad_alloc();
    }

    void *p = _iso_alloc_aligned(size, alignment);

    while(UNLIKELY(p == NULL)) {
        std::new_handler h = std::get_new_handler();

        if(h == nullptr) {
            throw std::bad_alloc();
        }

        h();
        p = _iso_alloc_aligned(size, alignment);
    }

    return p;
}

// On macOS a delete may name a chunk from the system allocator,
// see malloc_hook.c, so the frees go through the hook layer
static inline void iso_cpp_delete(void *p) noexcept {
#if __APPLE__
    _iso_alloc_darwin_free(p);
#else
    iso_free(p);
#endif
}

static inline void iso_cpp_delete_sized(void *p, size_t size) noexcept {
#if __APPLE__
    _iso_alloc_darwin_free_size(p, size);
#else
    iso_free_size(p, size);
#endif
}

// An aligned new rounds the size up to the alignment and may
// use a big zone for alignments above a page, so the sized
// delete has to present the same size, or no size at all
static inline void iso_cpp_delete_sized_aligned(void *p, size_t size, std::align_val_t val) noexcept {
    const size_t alignment = static_cast<size_t>(val);

    if(alignment > g_page_size || alignment == 0) {
        iso_cpp_delete(p);
        return;
    }

    const size_t s = ((size + (alignment - 1)) & ~(alignment - 1));

    if(s < size) {
        iso_cpp_delete(p);
        return;
    }

    iso_cpp_delete_sized(p, s);
}

#if __APPLE__
// With a two level namespace a program's operator new binds
// to libc++ by name, so like malloc the C++ operators are
// taken over by interposing libc++'s symbols. They are named
// here by their mangled names; declaring our own operators
// would define the same symbols and leave nothing to interpose.
// The typed memory operation overloads libc++ added are left
// alone, they call the typed malloc entry points which are
// interposed in malloc_hook.c
extern "C" {
void *_Znwm(size_t);
void *_Znam(size_t);
void *_ZnwmRKSt9nothrow_t(size_t, const std::nothrow_t &);
void *_ZnamRKSt9nothrow_t(size_t, const std::nothrow_t &);
void *_ZnwmSt11align_val_t(size_t, std::align_val_t);
void *_ZnamSt11align_val_t(size_t, std::align_val_t);
void *_ZnwmSt11align_val_tRKSt9nothrow_t(size_t, std::align_val_t, const std::nothrow_t &);
void *_ZnamSt11align_val_tRKSt9nothrow_t(size_t, std::align_val_t, const std::nothrow_t &);
void _ZdlPv(void *);
void _ZdaPv(void *);
void _ZdlPvm(void *, size_t);
void _ZdaPvm(void *, size_t);
void _ZdlPvRKSt9nothrow_t(void *, const std::nothrow_t &);
void _ZdaPvRKSt9nothrow_t(void *, const std::nothrow_t &);
void _ZdlPvSt11align_val_t(void *, std::align_val_t);
void _ZdaPvSt11align_val_t(void *, std::align_val_t);
void _ZdlPvmSt11align_val_t(void *, size_t, std::align_val_t);
void _ZdaPvmSt11align_val_t(void *, size_t, std::align_val_t);
void _ZdlPvSt11align_val_tRKSt9nothrow_t(void *, std::align_val_t, const std::nothrow_t &);
void _ZdaPvSt11align_val_tRKSt9nothrow_t(void *, std::align_val_t, const std::nothrow_t &);
}

static void *hook_new(size_t size) NEW_EXCEPT {
    return iso_cpp_new(size);
}

static void *hook_new_nothrow(size_t size, const std::nothrow_t &) noexcept {
    return iso_alloc(size);
}

static void *hook_new_aligned(size_t size, std::align_val_t val) NEW_EXCEPT {
    return iso_cpp_new_aligned(size, val);
}

static void *hook_new_aligned_nothrow(size_t size, std::align_val_t val, const std::nothrow_t &) noexcept {
    return _iso_alloc_aligned(size, static_cast<size_t>(val));
}

static void hook_delete(void *p) noexcept {
    iso_cpp_delete(p);
}

static void hook_delete_sized(void *p, size_t size) noexcept {
    iso_cpp_delete_sized(p, size);
}

static void hook_delete_nothrow(void *p, const std::nothrow_t &) noexcept {
    iso_cpp_delete(p);
}

static void hook_delete_aligned(void *p, std::align_val_t) noexcept {
    iso_cpp_delete(p);
}

static void hook_delete_sized_aligned(void *p, size_t size, std::align_val_t val) noexcept {
    iso_cpp_delete_sized_aligned(p, size, val);
}

static void hook_delete_aligned_nothrow(void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    iso_cpp_delete(p);
}

typedef void (*iso_interpose_fn_t)(void);

struct iso_interpose_t {
    iso_interpose_fn_t replacement;
    iso_interpose_fn_t replacee;
};

#define ISO_INTERPOSE(hook, orig) \
    { reinterpret_cast<iso_interpose_fn_t>(hook), reinterpret_cast<iso_interpose_fn_t>(orig) }

__attribute__((used)) static const iso_interpose_t iso_cpp_interposers[] __attribute__((section("__DATA,__interpose"))) = {
    ISO_INTERPOSE(hook_new, _Znwm),
    ISO_INTERPOSE(hook_new, _Znam),
    ISO_INTERPOSE(hook_new_nothrow, _ZnwmRKSt9nothrow_t),
    ISO_INTERPOSE(hook_new_nothrow, _ZnamRKSt9nothrow_t),
    ISO_INTERPOSE(hook_new_aligned, _ZnwmSt11align_val_t),
    ISO_INTERPOSE(hook_new_aligned, _ZnamSt11align_val_t),
    ISO_INTERPOSE(hook_new_aligned_nothrow, _ZnwmSt11align_val_tRKSt9nothrow_t),
    ISO_INTERPOSE(hook_new_aligned_nothrow, _ZnamSt11align_val_tRKSt9nothrow_t),
    ISO_INTERPOSE(hook_delete, _ZdlPv),
    ISO_INTERPOSE(hook_delete, _ZdaPv),
    ISO_INTERPOSE(hook_delete_sized, _ZdlPvm),
    ISO_INTERPOSE(hook_delete_sized, _ZdaPvm),
    ISO_INTERPOSE(hook_delete_nothrow, _ZdlPvRKSt9nothrow_t),
    ISO_INTERPOSE(hook_delete_nothrow, _ZdaPvRKSt9nothrow_t),
    ISO_INTERPOSE(hook_delete_aligned, _ZdlPvSt11align_val_t),
    ISO_INTERPOSE(hook_delete_aligned, _ZdaPvSt11align_val_t),
    ISO_INTERPOSE(hook_delete_sized_aligned, _ZdlPvmSt11align_val_t),
    ISO_INTERPOSE(hook_delete_sized_aligned, _ZdaPvmSt11align_val_t),
    ISO_INTERPOSE(hook_delete_aligned_nothrow, _ZdlPvSt11align_val_tRKSt9nothrow_t),
    ISO_INTERPOSE(hook_delete_aligned_nothrow, _ZdaPvSt11align_val_tRKSt9nothrow_t),
};

#else // !__APPLE__

// These hooks override the basic new/delete
// operators to use the iso_alloc API

EXTERNAL_API FLATTEN void *operator new(size_t size) NEW_EXCEPT {
    return iso_cpp_new(size);
}

EXTERNAL_API FLATTEN void operator delete(void *p) noexcept {
    iso_cpp_delete(p);
}

EXTERNAL_API FLATTEN void *operator new[](size_t size) NEW_EXCEPT {
    return iso_cpp_new(size);
}

EXTERNAL_API FLATTEN void operator delete[](void *p) noexcept {
    iso_cpp_delete(p);
}

EXTERNAL_API FLATTEN void *operator new(size_t size, const std::nothrow_t &) noexcept {
    return iso_alloc(size);
}

EXTERNAL_API FLATTEN void *operator new[](size_t size, const std::nothrow_t &) noexcept {
    return iso_alloc(size);
}

EXTERNAL_API FLATTEN void operator delete(void *ptr, size_t size) noexcept {
    iso_cpp_delete_sized(ptr, size);
}

EXTERNAL_API FLATTEN void operator delete[](void *ptr, size_t size) noexcept {
    iso_cpp_delete_sized(ptr, size);
}

EXTERNAL_API FLATTEN void operator delete(void *ptr, const std::nothrow_t &) noexcept {
    iso_cpp_delete(ptr);
}

EXTERNAL_API FLATTEN void operator delete[](void *ptr, const std::nothrow_t &) noexcept {
    iso_cpp_delete(ptr);
}

EXTERNAL_API FLATTEN void *operator new(size_t size, std::align_val_t val) NEW_EXCEPT {
    return iso_cpp_new_aligned(size, val);
}

EXTERNAL_API FLATTEN void *operator new[](size_t size, std::align_val_t val) NEW_EXCEPT {
    return iso_cpp_new_aligned(size, val);
}

EXTERNAL_API FLATTEN void operator delete(void *p, std::align_val_t) noexcept {
    iso_cpp_delete(p);
}

EXTERNAL_API FLATTEN void operator delete[](void *p, std::align_val_t) noexcept {
    iso_cpp_delete(p);
}

EXTERNAL_API FLATTEN void operator delete(void *p, size_t size, std::align_val_t val) noexcept {
    iso_cpp_delete_sized_aligned(p, size, val);
}

EXTERNAL_API FLATTEN void operator delete[](void *p, size_t size, std::align_val_t val) noexcept {
    iso_cpp_delete_sized_aligned(p, size, val);
}

// The nothrow overloads take a const reference. The previous
// non const declarations mangled differently and never replaced
// the standard library's versions
EXTERNAL_API FLATTEN void *operator new(size_t size, std::align_val_t val, const std::nothrow_t &) noexcept {
    return _iso_alloc_aligned(size, static_cast<size_t>(val));
}

EXTERNAL_API FLATTEN void *operator new[](size_t size, std::align_val_t val, const std::nothrow_t &) noexcept {
    return _iso_alloc_aligned(size, static_cast<size_t>(val));
}

EXTERNAL_API FLATTEN void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    iso_cpp_delete(p);
}

EXTERNAL_API FLATTEN void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    iso_cpp_delete(p);
}

#endif // __APPLE__
#endif // MALLOC_HOOK
#endif // CPP_SUPPORT
