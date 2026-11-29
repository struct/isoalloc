/* interpose_check.c - Every libc allocation entry point must
 * reach IsoAlloc when the library is preloaded
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "preload_test.h"
#include <errno.h>
#include <unistd.h>

#ifdef __APPLE__
#include <malloc/malloc.h>
#include <Availability.h>
#else
#include <malloc.h>
#endif

int main(void) {
    preload_resolve();

    /* A 300 byte request lands in the 320 byte size class. The
     * exact value proves the chunk came from IsoAlloc rather
     * than a system allocator that happens to round similarly */
    char *p = malloc(300);
    size_t sz = expect_owned(p, 300, "malloc(300)");

    if(sz != 320) {
        FAIL("malloc(300) chunk size is %zu, expected the 320 byte class", sz);
    }

    memset(p, 'a', 300);

#ifdef __APPLE__
    if(malloc_size(p) != sz) {
        FAIL("malloc_size(%p) = %zu but iso_chunksz says %zu", (void *) p, malloc_size(p), sz);
    }

    if(malloc_good_size(300) < 300 || malloc_good_size(300) != sz) {
        FAIL("malloc_good_size(300) = %zu, expected %zu", malloc_good_size(300), sz);
    }

    /* The program's own binding, not just the pointer */
    Dl_info info;

    if(dladdr((void *) &malloc, &info) == 0 || info.dli_fname == NULL || strstr(info.dli_fname, "isoalloc") == NULL) {
        FAIL("malloc is bound to %s, interposing did not take effect", info.dli_fname ? info.dli_fname : "?");
    }

    if(dladdr((void *) &free, &info) == 0 || info.dli_fname == NULL || strstr(info.dli_fname, "isoalloc") == NULL) {
        FAIL("free is bound to %s, interposing did not take effect", info.dli_fname ? info.dli_fname : "?");
    }
#else
    if(malloc_usable_size(p) != sz) {
        FAIL("malloc_usable_size(%p) = %zu but iso_chunksz says %zu", (void *) p, malloc_usable_size(p), sz);
    }
#endif

    /* realloc keeps contents and stays in IsoAlloc */
    p = realloc(p, 5000);
    expect_owned(p, 5000, "realloc(p, 5000)");

    for(int i = 0; i < 300; i++) {
        if(p[i] != 'a') {
            FAIL("realloc lost the contents at offset %d", i);
        }
    }

    free(p);

    char *q = realloc(NULL, 64);
    expect_owned(q, 64, "realloc(NULL, 64)");
    free(q);

    /* calloc is zeroed, including a chunk that was used before */
    for(int round = 0; round < 2; round++) {
        uint8_t *c = calloc(10, 30);
        expect_owned(c, 300, "calloc(10, 30)");

        for(int i = 0; i < 300; i++) {
            if(c[i] != 0) {
                FAIL("calloc returned non zero memory at offset %d", i);
            }
        }

        memset(c, 0xff, 300);
        free(c);
    }

    /* Zero sized requests must not be NULL, programs treat
     * that as out of memory. This was broken whenever the
     * root was created before the constructor ran */
    void *z = malloc(0);

    if(z == NULL) {
        FAIL("malloc(0) returned NULL");
    }

    free(z);
    z = calloc(0, 16);

    if(z == NULL) {
        FAIL("calloc(0, 16) returned NULL");
    }

    free(z);
    free(NULL);

    /* Aligned allocations */
    void *a = NULL;
    int r = posix_memalign(&a, 4096, 100);

    if(r != 0) {
        FAIL("posix_memalign returned %d", r);
    }

    expect_owned(a, 100, "posix_memalign(4096, 100)");
    expect_aligned(a, 4096, "posix_memalign(4096, 100)");
    free(a);

    if(posix_memalign(&a, 3, 100) != EINVAL) {
        FAIL("posix_memalign accepted a bad alignment");
    }

    a = aligned_alloc(256, 512);
    expect_owned(a, 512, "aligned_alloc(256, 512)");
    expect_aligned(a, 256, "aligned_alloc(256, 512)");
    free(a);

    long page = sysconf(_SC_PAGESIZE);
    a = valloc(100);
    expect_owned(a, 100, "valloc(100)");
    expect_aligned(a, (size_t) page, "valloc(100)");
    free(a);

#if defined(__GLIBC__)
    a = pvalloc(100);
    expect_owned(a, (size_t) page, "pvalloc(100)");
    expect_aligned(a, (size_t) page, "pvalloc(100)");
    free(a);

    a = memalign(1024, 100);
    expect_owned(a, 100, "memalign(1024, 100)");
    expect_aligned(a, 1024, "memalign(1024, 100)");
    free(a);
#endif

    /* libc functions that allocate internally */
    char *s = strdup("a string that is long enough to not be in the smallest class");
    expect_owned(s, strlen(s) + 1, "strdup");
    free(s);
    s = strndup("abcdef", 3);
    expect_owned(s, 4, "strndup");

    if(strcmp(s, "abc") != 0) {
        FAIL("strndup returned '%s'", s);
    }

    free(s);

    /* A big allocation */
    char *big = malloc(1 << 20);
    expect_owned(big, 1 << 20, "malloc(1 MB)");
    memset(big, 1, 1 << 20);
    big = realloc(big, 1 << 21);
    expect_owned(big, 1 << 21, "realloc(1 MB -> 2 MB)");

    if(big[0] != 1 || big[(1 << 20) - 1] != 1) {
        FAIL("realloc of a big allocation lost the contents");
    }

    free(big);

#ifdef __APPLE__
    /* The zone must be zone 0, so that libSystem routes
     * malloc_default_zone() and the typed allocation entry
     * points to IsoAlloc, and must know our pointers */
    vm_address_t *zones = NULL;
    unsigned count = 0;

    if(malloc_get_all_zones(0, NULL, &zones, &count) != KERN_SUCCESS || count == 0) {
        FAIL("malloc_get_all_zones failed");
    }

    malloc_zone_t *zone0 = (malloc_zone_t *) zones[0];

    if(zone0->zone_name == NULL || strcmp(zone0->zone_name, "isoalloc") != 0) {
        FAIL("zone 0 is '%s', expected isoalloc", zone0->zone_name ? zone0->zone_name : "(null)");
    }

    char *zp = malloc_zone_malloc(malloc_default_zone(), 100);
    expect_owned(zp, 100, "malloc_zone_malloc(malloc_default_zone(), 100)");
    memset(zp, 'z', 100);

    if(malloc_zone_from_ptr(zp) == NULL) {
        FAIL("malloc_zone_from_ptr does not recognize an IsoAlloc chunk");
    }

    zp = malloc_zone_realloc(malloc_default_zone(), zp, 1000);
    expect_owned(zp, 1000, "malloc_zone_realloc");

    if(zp[0] != 'z' || zp[99] != 'z') {
        FAIL("malloc_zone_realloc lost the contents");
    }

    malloc_zone_free(malloc_zone_from_ptr(zp), zp);

    zp = malloc(32);
    expect_owned(zp, 32, "malloc(32)");
    /* This used to abort inside libSystem because no zone
     * claimed the pointer */
    malloc_zone_free(malloc_default_zone(), zp);

    zp = malloc_zone_calloc(malloc_default_zone(), 4, 100);
    expect_owned(zp, 400, "malloc_zone_calloc");
    free(zp);

    zp = malloc_zone_valloc(malloc_default_zone(), 100);
    expect_owned(zp, 100, "malloc_zone_valloc");
    expect_aligned(zp, (size_t) page, "malloc_zone_valloc");
    free(zp);

    zp = malloc_zone_memalign(malloc_default_zone(), 512, 100);
    expect_owned(zp, 100, "malloc_zone_memalign");
    expect_aligned(zp, 512, "malloc_zone_memalign");
    free(zp);

    if(malloc_zone_from_ptr(malloc) != NULL) {
        FAIL("malloc_zone_from_ptr claimed a code address");
    }

    zp = reallocf(malloc(10), 200);
    expect_owned(zp, 200, "reallocf");
    free(zp);

#if defined(__MAC_14_0) && __MAC_OS_X_VERSION_MIN_REQUIRED >= __MAC_14_0
    /* Typed memory operations, used by code built with them */
    zp = malloc_type_malloc(300, 0x1234);
    expect_owned(zp, 300, "malloc_type_malloc");
    zp = malloc_type_realloc(zp, 600, 0x1234);
    expect_owned(zp, 600, "malloc_type_realloc");
    malloc_type_free(zp, 0x1234);
    zp = malloc_type_calloc(3, 100, 0x1234);
    expect_owned(zp, 300, "malloc_type_calloc");
    free(zp);
    zp = malloc_type_zone_malloc(malloc_default_zone(), 300, 0x1234);
    expect_owned(zp, 300, "malloc_type_zone_malloc");
    free(zp);
#endif
#endif

    if(iso_mem_usage_fn != NULL) {
        (void) iso_mem_usage_fn();
    }

    printf("interpose_check ok\n");
    return 0;
}
