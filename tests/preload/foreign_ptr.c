/* foreign_ptr.c - Pointers from the system allocator must
 * survive free, realloc and malloc_size through the hooks
 * Copyright 2023 - chris.rohlf@gmail.com
 *
 * On macOS libSystem allocates before the constructor runs and
 * frameworks allocate from their own zones, so these pointers
 * reach the interposed functions in every real program */

#include "preload_test.h"

#ifdef __APPLE__
#include <malloc/malloc.h>

/* The system zone that was zone 0 before IsoAlloc took over */
static malloc_zone_t *system_zone(void) {
    vm_address_t *zones = NULL;
    unsigned count = 0;

    if(malloc_get_all_zones(0, NULL, &zones, &count) != KERN_SUCCESS) {
        FAIL("malloc_get_all_zones failed");
    }

    for(unsigned i = 0; i < count; i++) {
        malloc_zone_t *z = (malloc_zone_t *) zones[i];

        if(z->zone_name != NULL && strcmp(z->zone_name, "DefaultMallocZone") == 0) {
            return z;
        }
    }

    FAIL("no system zone found among %u zones", count);
}

int main(void) {
    preload_resolve();
    malloc_zone_t *sys = system_zone();
    const char *text = "hello from the system allocator";

    /* realloc of a foreign pointer keeps its contents and
     * migrates it into IsoAlloc */
    char *f = malloc_zone_malloc(sys, 64);

    if(f == NULL) {
        FAIL("system zone malloc failed");
    }

    strcpy(f, text);

    if(malloc_size(f) < 64) {
        FAIL("malloc_size of a foreign pointer is %zu", malloc_size(f));
    }

    char *r = realloc(f, 4096);
    expect_owned(r, 4096, "realloc(foreign, 4096)");

    if(strcmp(r, text) != 0) {
        FAIL("realloc of a foreign pointer lost the contents: '%s'", r);
    }

    free(r);

    /* realloc to zero frees it */
    f = malloc_zone_malloc(sys, 64);

    if(realloc(f, 0) != NULL) {
        FAIL("realloc(foreign, 0) did not return NULL");
    }

    /* free of a foreign pointer returns it to its zone */
    for(int i = 0; i < 1000; i++) {
        f = malloc_zone_malloc(sys, 100 + i);
        memset(f, 1, 100 + i);
        free(f);
    }

    f = malloc_zone_calloc(sys, 16, 16);
    free(f);
    f = malloc_zone_valloc(sys, 100);
    free(f);

    /* reallocf of a foreign pointer */
    f = malloc_zone_malloc(sys, 32);
    strcpy(f, "reallocf");
    r = reallocf(f, 1000);
    expect_owned(r, 1000, "reallocf(foreign, 1000)");

    if(strcmp(r, "reallocf") != 0) {
        FAIL("reallocf lost the contents");
    }

    free(r);

    /* Our chunks through the zone API of the system zone's
     * pointer are not valid, but through the default zone and
     * malloc_zone_from_ptr they are */
    char *p = malloc(100);
    malloc_zone_t *owner = malloc_zone_from_ptr(p);

    if(owner == NULL) {
        FAIL("malloc_zone_from_ptr did not find our chunk");
    }

    if(malloc_zone_from_ptr(malloc_zone_malloc(sys, 8)) != sys) {
        FAIL("malloc_zone_from_ptr does not find the system zone's chunk");
    }

    malloc_zone_free(owner, p);

    /* A mix of both allocators in one data structure */
    char *mixed[64];

    for(int i = 0; i < 64; i++) {
        mixed[i] = (i & 1) ? malloc(50) : malloc_zone_malloc(sys, 50);
        memset(mixed[i], i, 50);
    }

    for(int i = 0; i < 64; i++) {
        mixed[i] = realloc(mixed[i], 500);

        if(mixed[i][49] != (char) i) {
            FAIL("mixed realloc lost contents at %d", i);
        }
    }

    for(int i = 0; i < 64; i++) {
        free(mixed[i]);
    }

    printf("foreign_ptr ok\n");
    return 0;
}
#else
int main(void) {
    printf("foreign_ptr skipped, only meaningful on macOS\n");
    return 0;
}
#endif
