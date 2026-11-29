/* malloc_hook.c - Provides low level hooks for malloc/free
 * Copyright 2023 - chris.rohlf@gmail.com */

/* This file must be included from iso_alloc_interfaces.c so that
 * alias targets (iso_alloc, iso_free, etc.) are defined in the same
 * translation unit. When compiled directly the guard
 * below produces an empty translation unit with no effect. */
// clang-format off
#if !defined(ISO_IN_INTERFACES_C)
#error "malloc_hook.c must be included from iso_alloc_interfaces.c (so aliases can work)"
#endif

#include "iso_alloc_hook.h"

/* The MALLOC_HOOK configuration allows us to hook the usual
 * malloc interfaces and redirect them to the iso_alloc API.
 * This may not be desired, especially if you intend to call
 * iso_alloc interfaces directly. These hook points are
 * useful because they allow us to use iso_alloc even in
 * existing and closed source programs that call malloc/free
 */
#if MALLOC_HOOK

static int hook_posix_memalign(void **r, size_t alignment, size_t size) {
    if(r == NULL) {
        return EINVAL;
    }

    /* POSIX requires a power of 2 that is a multiple of sizeof(void *) */
    if(alignment == 0 || (alignment % sizeof(void *)) != 0 || is_pow2(alignment) == false) {
        *r = NULL;
        return EINVAL;
    }

    *r = _iso_alloc_aligned(size, alignment);

    if(*r != NULL) {
        return 0;
    } else {
        return ENOMEM;
    }
}

static void *hook_memalign(size_t alignment, size_t size) {
    if(alignment == 0 || is_pow2(alignment) == false) {
        errno = EINVAL;
        return NULL;
    }

    return _iso_alloc_aligned(size, alignment);
}

/* Page aligned allocation. The page size is only known once
 * the root exists, and valloc may be the first call */
static void *hook_valloc(size_t size) {
    if(UNLIKELY(g_page_size == 0)) {
        _iso_alloc_initialize();
    }

    return _iso_alloc_aligned(size, g_page_size);
}

#if __APPLE__
/* On macOS the hooks work through dyld interposing and a
 * registered malloc zone instead of symbol definitions.
 *
 * A dylib that merely defines malloc is never called: every
 * image is linked with a two level namespace and binds malloc
 * to libsystem_malloc by name, and DYLD_FORCE_FLAT_NAMESPACE no
 * longer changes that. The __interpose table below asks dyld
 * to rebind every image's references to the libSystem symbols
 * to our replacements, whether the dylib was inserted with
 * DYLD_INSERT_LIBRARIES or linked at build time. References
 * made from this dylib are exempt, which is how the
 * replacements reach the real libSystem functions.
 *
 * libSystem allocates before our constructor runs and parts of
 * it, CoreFoundation among them, allocate from zones directly,
 * so pointers from the system allocator reach free, realloc
 * and malloc_size. A pointer libSystem recognizes is handed
 * back to the zone that owns it. A pointer no allocator owns
 * follows ABORT_ON_UNOWNED_PTR as always.
 *
 * The zone makes the reverse direction work. libSystem finds
 * the owner of a pointer by asking every registered zone, so
 * malloc_size, malloc_zone_from_ptr, malloc_zone_free and the
 * typed allocation entry points all recognize our chunks. It is
 * made zone 0 so malloc_default_zone() allocates from us too,
 * and libSystem drives the fork handlers through it. */
#include <malloc/malloc.h>
#include <mach/mach.h>
#include <Availability.h>

/* The size of the chunk a request of this size gets, which is
 * what malloc_good_size and friends are meant to report */
static size_t hook_good_size(size_t size) {
    if(size < SMALLEST_CHUNK_SZ) {
        size = SMALLEST_CHUNK_SZ;
    } else if((size % SZ_ALIGNMENT) != 0) {
        size = ALIGN_SZ_UP(size);
    }

    if(size > SMALL_SIZE_MAX) {
        if(UNLIKELY(g_page_size == 0)) {
            _iso_alloc_initialize();
        }

        return ROUND_UP_PAGE(size);
    }

    return size_class(size);
}

/* A pointer from another allocator. NULL when no zone owns it */
static INLINE malloc_zone_t *foreign_zone(const void *p) {
    return malloc_zone_from_ptr(p);
}

INTERNAL_HIDDEN void _iso_alloc_darwin_free(void *p) {
    size_t size;

    if(LIKELY(_iso_alloc_chunk_lookup(p, &size) == true)) {
        iso_free(p);
        return;
    }

    malloc_zone_t *zone = foreign_zone(p);

    if(zone != NULL) {
        malloc_zone_free(zone, p);
        return;
    }

#if ABORT_ON_UNOWNED_PTR
    LOG_AND_ABORT("free() of 0x%p which no allocator owns", p);
#endif
}

INTERNAL_HIDDEN void _iso_alloc_darwin_free_size(void *p, size_t size) {
    size_t chunk_size;

    if(LIKELY(_iso_alloc_chunk_lookup(p, &chunk_size) == true)) {
        iso_free_size(p, size);
        return;
    }

    malloc_zone_t *zone = foreign_zone(p);

    if(zone != NULL) {
        malloc_zone_free(zone, p);
        return;
    }

#if ABORT_ON_UNOWNED_PTR
    LOG_AND_ABORT("sized free of 0x%p which no allocator owns", p);
#endif
}

/* A foreign chunk is migrated into this allocator, which is
 * the only way to know its size and release it correctly */
INTERNAL_HIDDEN void *_iso_alloc_darwin_realloc(void *p, size_t size) {
    size_t chunk_size;

    if(LIKELY(_iso_alloc_chunk_lookup(p, &chunk_size) == true)) {
        return iso_realloc(p, size);
    }

    malloc_zone_t *zone = foreign_zone(p);

    if(zone == NULL) {
#if ABORT_ON_UNOWNED_PTR
        LOG_AND_ABORT("realloc() of 0x%p which no allocator owns", p);
#else
        errno = EINVAL;
        return NULL;
#endif
    }

    if(size == 0) {
        malloc_zone_free(zone, p);
        return NULL;
    }

    const size_t old_size = zone->size(zone, p);
    void *r = iso_alloc(size);

    if(r == NULL) {
        return NULL;
    }

    memcpy(r, p, (old_size < size) ? old_size : size);
    malloc_zone_free(zone, p);
    return r;
}

static void *hook_malloc(size_t size) {
    return iso_alloc(size);
}

static void *hook_calloc(size_t nmemb, size_t size) {
    return iso_calloc(nmemb, size);
}

static void hook_free(void *p) {
    _iso_alloc_darwin_free(p);
}

static void *hook_realloc(void *p, size_t size) {
    return _iso_alloc_darwin_realloc(p, size);
}

static void *hook_reallocf(void *p, size_t size) {
    void *r = _iso_alloc_darwin_realloc(p, size);

    if(r == NULL && size != 0) {
        _iso_alloc_darwin_free(p);
    }

    return r;
}

static size_t hook_malloc_size(const void *p) {
    size_t size;

    if(LIKELY(_iso_alloc_chunk_lookup((void *) p, &size) == true)) {
        return size;
    }

    malloc_zone_t *zone = foreign_zone(p);

    if(zone != NULL) {
        return zone->size(zone, p);
    }

    return 0;
}

#if defined(__MAC_14_0) && __MAC_OS_X_VERSION_MIN_REQUIRED >= __MAC_14_0
/* Typed memory operations. Code built with them, which includes
 * the system frameworks, calls these instead of malloc. The
 * type id is a hint for the system allocator's own isolation
 * scheme; our size classes already isolate by size */
#define ISO_TYPED_HOOKS 1

static void *hook_type_malloc(size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return iso_alloc(size);
}

static void *hook_type_calloc(size_t nmemb, size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return iso_calloc(nmemb, size);
}

static void hook_type_free(void *p, malloc_type_id_t type_id) {
    (void) type_id;
    _iso_alloc_darwin_free(p);
}

static void *hook_type_realloc(void *p, size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return _iso_alloc_darwin_realloc(p, size);
}

static void *hook_type_valloc(size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return hook_valloc(size);
}

static void *hook_type_aligned_alloc(size_t alignment, size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return hook_memalign(alignment, size);
}

static int hook_type_posix_memalign(void **r, size_t alignment, size_t size, malloc_type_id_t type_id) {
    (void) type_id;
    return hook_posix_memalign(r, alignment, size);
}
#endif

/* The malloc zone. libSystem consults size() on every zone to
 * find the owner of a pointer so it has to be fast for a
 * negative answer, which the zone map probe is */
static size_t zone_size(malloc_zone_t *zone, const void *p) {
    (void) zone;
    size_t size;

    if(_iso_alloc_chunk_lookup((void *) p, &size) == false) {
        return 0;
    }

    return size;
}

static void *zone_malloc(malloc_zone_t *zone, size_t size) {
    (void) zone;
    return iso_alloc(size);
}

static void *zone_calloc(malloc_zone_t *zone, size_t nmemb, size_t size) {
    (void) zone;
    return iso_calloc(nmemb, size);
}

static void *zone_valloc(malloc_zone_t *zone, size_t size) {
    (void) zone;
    return hook_valloc(size);
}

static void zone_free(malloc_zone_t *zone, void *p) {
    (void) zone;
    _iso_alloc_darwin_free(p);
}

static void *zone_realloc(malloc_zone_t *zone, void *p, size_t size) {
    (void) zone;
    return _iso_alloc_darwin_realloc(p, size);
}

static void zone_destroy(malloc_zone_t *zone) {
    /* The zone lives as long as the process */
    (void) zone;
}

static unsigned zone_batch_malloc(malloc_zone_t *zone, size_t size, void **results, unsigned count) {
    (void) zone;
    unsigned i;

    for(i = 0; i < count; i++) {
        results[i] = iso_alloc(size);

        if(results[i] == NULL) {
            break;
        }
    }

    return i;
}

static void zone_batch_free(malloc_zone_t *zone, void **to_be_freed, unsigned count) {
    (void) zone;

    for(unsigned i = 0; i < count; i++) {
        _iso_alloc_darwin_free(to_be_freed[i]);
        to_be_freed[i] = NULL;
    }
}

static void *zone_memalign(malloc_zone_t *zone, size_t alignment, size_t size) {
    (void) zone;
    return hook_memalign(alignment, size);
}

static void zone_free_definite_size(malloc_zone_t *zone, void *p, size_t size) {
    /* The caller's idea of the size is not trusted over our own
     * lookup, which the unsized free performs anyway */
    (void) zone;
    (void) size;
    _iso_alloc_darwin_free(p);
}

static size_t zone_pressure_relief(malloc_zone_t *zone, size_t goal) {
    (void) zone;
    (void) goal;
    return 0;
}

static boolean_t zone_claimed_address(malloc_zone_t *zone, void *p) {
    (void) zone;
    size_t size;
    return _iso_alloc_chunk_lookup(p, &size);
}

static kern_return_t intro_enumerator(task_t task, void *context, unsigned type_mask, vm_address_t zone_address,
                                      memory_reader_t reader, vm_range_recorder_t recorder) {
    (void) task;
    (void) context;
    (void) type_mask;
    (void) zone_address;
    (void) reader;
    (void) recorder;
    return KERN_SUCCESS;
}

static size_t intro_good_size(malloc_zone_t *zone, size_t size) {
    (void) zone;
    return hook_good_size(size);
}

static boolean_t intro_check(malloc_zone_t *zone) {
    (void) zone;
    return 1;
}

static void intro_print(malloc_zone_t *zone, boolean_t verbose) {
    (void) zone;
    (void) verbose;
}

static void intro_log(malloc_zone_t *zone, void *address) {
    (void) zone;
    (void) address;
}

/* libSystem calls these from its own fork handlers, which is
 * how the allocator state is quiesced across fork() on macOS.
 * reinit_lock runs in the child before anything else in
 * libSystem allocates and must not be NULL at version >= 9 */
static void intro_force_lock(malloc_zone_t *zone) {
    (void) zone;
#if THREAD_SUPPORT
    _iso_alloc_fork_prepare();
#endif
}

static void intro_force_unlock(malloc_zone_t *zone) {
    (void) zone;
#if THREAD_SUPPORT
    _iso_alloc_fork_parent();
#endif
}

static void intro_reinit_lock(malloc_zone_t *zone) {
    (void) zone;
#if THREAD_SUPPORT
    _iso_alloc_fork_child();
#endif
}

static void intro_statistics(malloc_zone_t *zone, malloc_statistics_t *stats) {
    (void) zone;
    stats->blocks_in_use = 0;
    stats->size_in_use = 0;
    stats->max_size_in_use = 0;
    stats->size_allocated = 0;
}

static boolean_t intro_zone_locked(malloc_zone_t *zone) {
    (void) zone;
    return 0;
}

static boolean_t intro_enable_discharge_checking(malloc_zone_t *zone) {
    (void) zone;
    return 0;
}

static void intro_disable_discharge_checking(malloc_zone_t *zone) {
    (void) zone;
}

static void intro_discharge(malloc_zone_t *zone, void *memory) {
    (void) zone;
    (void) memory;
}

static malloc_introspection_t iso_zone_introspect = {
    .enumerator = intro_enumerator,
    .good_size = intro_good_size,
    .check = intro_check,
    .print = intro_print,
    .log = intro_log,
    .force_lock = intro_force_lock,
    .force_unlock = intro_force_unlock,
    .statistics = intro_statistics,
    .zone_locked = intro_zone_locked,
    .enable_discharge_checking = intro_enable_discharge_checking,
    .disable_discharge_checking = intro_disable_discharge_checking,
    .discharge = intro_discharge,
    .enumerate_discharged_pointers = NULL,
    .reinit_lock = intro_reinit_lock,
};

/* Version 10 is the newest layout whose members are all
 * optional or provided here. Newer versions add typed and
 * flagged entry points that libSystem routes to malloc and
 * memalign when the zone is older */
static malloc_zone_t iso_malloc_zone = {
    .reserved1 = NULL,
    .reserved2 = NULL,
    .size = zone_size,
    .malloc = zone_malloc,
    .calloc = zone_calloc,
    .valloc = zone_valloc,
    .free = zone_free,
    .realloc = zone_realloc,
    .destroy = zone_destroy,
    .zone_name = "isoalloc",
    .batch_malloc = zone_batch_malloc,
    .batch_free = zone_batch_free,
    .introspect = &iso_zone_introspect,
    .version = 10,
    .memalign = zone_memalign,
    .free_definite_size = zone_free_definite_size,
    .pressure_relief = zone_pressure_relief,
    .claimed_address = zone_claimed_address,
};

/* Registers the zone and makes it zone 0, the one
 * malloc_default_zone() forwards to. Runs once after the root
 * exists and outside the root lock, see post_root_init.
 *
 * malloc_zone_unregister moves the last registered zone into
 * the freed slot, so registering ours and then unregistering
 * and re-registering the old zone 0 swaps the two. The old
 * default keeps serving the pointers it already handed out.
 * The purgeable zone is created first so it is built on the
 * system zone, and re-registered so it stays behind us */
INTERNAL_HIDDEN void _iso_alloc_darwin_zone_init(void) {
    malloc_zone_t *purgeable = malloc_default_purgeable_zone();
    malloc_zone_t **zones = NULL;
    unsigned count = 0;
    malloc_zone_t *system_zone = NULL;

    if(malloc_get_all_zones(0, NULL, (vm_address_t **) &zones, &count) == KERN_SUCCESS && count > 0) {
        system_zone = zones[0];
    }

    malloc_zone_register(&iso_malloc_zone);

    if(system_zone != NULL && system_zone != &iso_malloc_zone) {
        malloc_zone_unregister(system_zone);
        malloc_zone_register(system_zone);
    }

    if(purgeable != NULL && purgeable != system_zone) {
        malloc_zone_unregister(purgeable);
        malloc_zone_register(purgeable);
    }
}

/* libSystem has no memalign, so this one is a plain export
 * for programs that link the library and call it */
EXTERNAL_API void *memalign(size_t alignment, size_t size) {
    return hook_memalign(alignment, size);
}

/* The interpose table dyld reads at load time. Function
 * pointers are stored as a generic function type so the
 * entries are valid in pedantic C; dyld only wants addresses */
typedef void (*iso_interpose_fn_t)(void);

typedef struct {
    iso_interpose_fn_t replacement;
    iso_interpose_fn_t replacee;
} iso_interpose_t;

#define ISO_INTERPOSE(hook, orig) { (iso_interpose_fn_t) hook, (iso_interpose_fn_t) orig }

__attribute__((used)) static const iso_interpose_t iso_interposers[] __attribute__((section("__DATA,__interpose"))) = {
    ISO_INTERPOSE(hook_malloc, malloc),
    ISO_INTERPOSE(hook_calloc, calloc),
    ISO_INTERPOSE(hook_realloc, realloc),
    ISO_INTERPOSE(hook_reallocf, reallocf),
    ISO_INTERPOSE(hook_free, free),
    ISO_INTERPOSE(hook_posix_memalign, posix_memalign),
    ISO_INTERPOSE(hook_memalign, aligned_alloc),
    ISO_INTERPOSE(hook_valloc, valloc),
    ISO_INTERPOSE(hook_malloc_size, malloc_size),
    ISO_INTERPOSE(hook_good_size, malloc_good_size),
#if ISO_TYPED_HOOKS
    ISO_INTERPOSE(hook_type_malloc, malloc_type_malloc),
    ISO_INTERPOSE(hook_type_calloc, malloc_type_calloc),
    ISO_INTERPOSE(hook_type_free, malloc_type_free),
    ISO_INTERPOSE(hook_type_realloc, malloc_type_realloc),
    ISO_INTERPOSE(hook_type_valloc, malloc_type_valloc),
    ISO_INTERPOSE(hook_type_aligned_alloc, malloc_type_aligned_alloc),
    ISO_INTERPOSE(hook_type_posix_memalign, malloc_type_posix_memalign),
#endif
};

#else /* !__APPLE__ */

/* malloc/free/calloc/realloc and their __libc_ variants are
 * direct linker aliases for the iso_ equivalents on GCC >= 9
 * and Clang >= 10 (see iso_alloc_hook.h). This propagates all
 * function attributes (malloc, alloc_size, nothrow, etc.) from
 * the iso_ symbol to the exported symbol via copy(fun), and
 * eliminates the wrapper call entirely.
 *
 * Functions with differing signatures or custom logic (posix_memalign,
 * aligned_alloc, memalign, valloc, malloc_usable_size) remain
 * as wrapper functions. */

EXTERNAL_API void *__libc_malloc(size_t s) ISO_FORWARD1(iso_alloc, s)
EXTERNAL_API void *malloc(size_t s) ISO_FORWARD1(iso_alloc, s)

EXTERNAL_API void __libc_free(void *p) ISO_FORWARD0(iso_free, p)
EXTERNAL_API void free(void *p) ISO_FORWARD0(iso_free, p)

EXTERNAL_API void *__libc_calloc(size_t n, size_t s) ISO_FORWARD2(iso_calloc, n, s)
EXTERNAL_API void *calloc(size_t n, size_t s) ISO_FORWARD2(iso_calloc, n, s)

EXTERNAL_API void *__libc_realloc(void *p, size_t s) ISO_FORWARD2(iso_realloc, p, s)
EXTERNAL_API void *realloc(void *p, size_t s) ISO_FORWARD2(iso_realloc, p, s)

EXTERNAL_API void *__libc_reallocarray(void *p, size_t n, size_t s) ISO_FORWARD3(iso_reallocarray, p, n, s)
EXTERNAL_API void *reallocarray(void *p, size_t n, size_t s) ISO_FORWARD3(iso_reallocarray, p, n, s)

EXTERNAL_API int __posix_memalign(void **r, size_t alignment, size_t s) {
    return hook_posix_memalign(r, alignment, s);
}

EXTERNAL_API int posix_memalign(void **r, size_t alignment, size_t s) {
    return hook_posix_memalign(r, alignment, s);
}

EXTERNAL_API void *memalign(size_t alignment, size_t s) {
    return hook_memalign(alignment, s);
}

EXTERNAL_API void *__libc_memalign(size_t alignment, size_t s) {
    return hook_memalign(alignment, s);
}

EXTERNAL_API void *aligned_alloc(size_t alignment, size_t s) {
    return hook_memalign(alignment, s);
}

/* Without these a program gets the libc versions and the
 * chunks they return reach free() as pointers we do not own */
EXTERNAL_API void *valloc(size_t s) {
    return hook_valloc(s);
}

#if __linux__
EXTERNAL_API void *pvalloc(size_t s) {
    if(UNLIKELY(g_page_size == 0)) {
        _iso_alloc_initialize();
    }

    return _iso_alloc_aligned(ROUND_UP_PAGE(s), g_page_size);
}
#endif

#if __ANDROID__ || __FreeBSD__
EXTERNAL_API size_t malloc_usable_size(const void *ptr) {
    return iso_chunksz((void *) ptr);
}
#else
/* On Linux (non-Android) malloc_usable_size takes void* matching iso_chunksz */
EXTERNAL_API size_t malloc_usable_size(void *ptr) ISO_FORWARD1(iso_chunksz, ptr)
#endif

#endif /* __APPLE__ */
#endif /* MALLOC_HOOK */
// clang-format on
