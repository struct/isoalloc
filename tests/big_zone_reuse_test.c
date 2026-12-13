/* iso_alloc big_zone_reuse_test.c
 * Copyright 2026 - chris.rohlf@gmail.com */

/* A freed big zone goes on a free list and keeps its pages
 * resident so the next allocation of that size does not fault
 * them all back in. This checks the three things that design
 * depends on: which free zone gets reused is not predictable,
 * the memory the free list holds resident is accounted for and
 * capped, and the idle purge returns it to the OS */
#include "iso_alloc.h"
#include "iso_alloc_internal.h"

#define BIG_SIZE (256 * 1024)
#define COUNT 16

#if MASK_PTRS
#define BIG_ZONE_LINK_MASK(root) ((uintptr_t) (root)->big_zone_next_mask)
#else
#define BIG_ZONE_LINK_MASK(root) ((uintptr_t) 0)
#endif

#define FAIL(...)         \
    do {                  \
        LOG(__VA_ARGS__); \
        exit(1);          \
    } while(0)

/* Walks the free list. Returns the bytes still resident and
 * checks every entry against the list count */
static uint64_t free_list_resident_bytes(iso_alloc_root *root, int32_t *entries) {
    uint64_t bytes = 0;
    int32_t n = 0;
    iso_alloc_big_zone_t *big = root->big_zone_free;

    while(big != NULL) {
        /* The list links are masked with a secret in the root.
         * The library's own macro reads the root through a
         * symbol a test cannot see */
        big = (iso_alloc_big_zone_t *) (BIG_ZONE_LINK_MASK(root) ^ (uintptr_t) big);

        if(big->free != true) {
            FAIL("A big zone on the free list is not marked free");
        }

        if(big->resident != BIG_ZONE_RELEASED) {
            bytes += big->size;
        }

        n++;
        big = big->next;
    }

    *entries = n;
    return bytes;
}

static void expect_accounting(iso_alloc_root *root, uint64_t want_bytes, const char *when) {
    int32_t entries = 0;
    const uint64_t walked = free_list_resident_bytes(root, &entries);

    if(entries != root->big_zone_free_count) {
        FAIL("%s: free list holds %d zones but the count is %d", when, entries, root->big_zone_free_count);
    }

    if(walked != root->big_zone_resident_bytes) {
        FAIL("%s: free list holds %lu resident bytes but the root says %lu", when, walked, root->big_zone_resident_bytes);
    }

    if(walked != want_bytes) {
        FAIL("%s: %lu bytes resident, expected %lu", when, walked, want_bytes);
    }
}

int main(int argc, char *argv[]) {
    void *p[COUNT];
    void *q[COUNT];

    for(int i = 0; i < COUNT; i++) {
        p[i] = iso_alloc(BIG_SIZE);

        if(p[i] == NULL) {
            return ERR;
        }

        memset(p[i], 0x41, BIG_SIZE);
    }

    iso_alloc_root *root = _get_root();

    if(root == NULL) {
        return ERR;
    }

    expect_accounting(root, root->big_zone_resident_bytes, "before any free");
    const uint64_t resident_before = root->big_zone_resident_bytes;

    for(int i = 0; i < COUNT; i++) {
        iso_free(p[i]);
    }

    /* Frees sit in the thread quarantine until it is flushed */
    iso_flush_caches();

#if ZONE_PURGE_DELAY_MS > 0
    /* Every one of them fits under the cap and stays resident */
    expect_accounting(root, resident_before + ((uint64_t) COUNT * BIG_SIZE), "after freeing");
#else
    expect_accounting(root, 0, "after freeing with the purge disabled");
#endif

    /* Reuse. Every allocation must come from the free list, and
     * the order must not be the order a last in first out list
     * gives, which is the reverse of the order they were freed.
     * A uniform choice matches that order once in 16 factorial */
    bool lifo = true;

    for(int i = 0; i < COUNT; i++) {
        q[i] = iso_alloc(BIG_SIZE);

        if(q[i] == NULL) {
            return ERR;
        }

        bool reused = false;

        for(int j = 0; j < COUNT; j++) {
            if(q[i] == p[j]) {
                reused = true;
                break;
            }
        }

        if(reused == false) {
            FAIL("Allocation %d at %p did not reuse a freed big zone", i, q[i]);
        }

        for(int j = 0; j < i; j++) {
            if(q[i] == q[j]) {
                FAIL("Big zone %p was handed out twice", q[i]);
            }
        }

        if(q[i] != p[COUNT - 1 - i]) {
            lifo = false;
        }
    }

    if(lifo == true) {
        FAIL("Big zones were reused in last in first out order");
    }

    expect_accounting(root, resident_before, "after reusing");

    /* A reused zone is not fresh memory, calloc has to clear it */
    iso_free(q[0]);
    iso_flush_caches();
    uint8_t *z = (uint8_t *) iso_calloc(1, BIG_SIZE);

    if(z == NULL) {
        return ERR;
    }

    for(size_t i = 0; i < BIG_SIZE; i++) {
        if(z[i] != 0) {
            FAIL("calloc returned a reused big zone with %x at offset %zu", z[i], i);
        }
    }

    q[0] = z;

    for(int i = 0; i < COUNT; i++) {
        iso_free(q[i]);
    }

    iso_flush_caches();

#if ZONE_PURGE_DELAY_MS > 0
    expect_accounting(root, resident_before + ((uint64_t) COUNT * BIG_SIZE), "after freeing again");

    /* A zone bigger than the cap never stays resident */
    void *huge = iso_alloc((size_t) BIG_ZONE_RESIDENT_MAX + BIG_SIZE);

    if(huge == NULL) {
        return ERR;
    }

    iso_free(huge);
    iso_flush_caches();
    expect_accounting(root, resident_before + ((uint64_t) COUNT * BIG_SIZE), "after freeing a zone above the cap");

    /* The first pass marks them idle, the second releases them */
    _iso_alloc_purge_now();
    expect_accounting(root, resident_before + ((uint64_t) COUNT * BIG_SIZE), "after one purge pass");
    _iso_alloc_purge_now();
    expect_accounting(root, 0, "after two purge passes");
#endif

    /* A released zone is still reusable */
    void *again = iso_alloc(BIG_SIZE);

    if(again == NULL) {
        return ERR;
    }

    memset(again, 0x42, BIG_SIZE);
    iso_free(again);
    iso_flush_caches();

    iso_verify_zones();
    return OK;
}
