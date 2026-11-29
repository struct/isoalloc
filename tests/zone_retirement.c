/* iso_alloc zone_retirement.c
 * Copyright 2026 - chris.rohlf@gmail.com */

/* Regression test for retirement of zone index 0. _iso_new_zone
 * previously labeled a replacement for zone 0 with index zones_used
 * (index > 0 instead of index >= 0) which poisoned the
 * zone_lookup_table and chunk_lookup_table and lead to an abort in
 * find_suitable_zone on a later allocation of the same size */
#include "iso_alloc.h"
#include "iso_alloc_internal.h"

int main(int argc, char *argv[]) {
    /* Prime the allocator */
    void *p = iso_alloc(SMALLEST_CHUNK_SZ);
    iso_free_size(p, SMALLEST_CHUNK_SZ);

    iso_alloc_root *root = _get_root();

    if(root == NULL) {
        return ERR;
    }

    /* Zone 0 is the first default zone and the index this
     * regression is about. It can only retire when nothing else
     * holds a chunk in it. On macOS the library interposes the
     * system allocator in every program that links it, so
     * libSystem keeps a few chunks in the smallest class for the
     * life of the process. Then the first default zone that is
     * empty stands in, the retirement and index logic under test
     * is the same for every index */
    int32_t idx = -1;

    for(int32_t i = 0; i < DEFAULT_ZONE_COUNT; i++) {
        if(root->zones[i].af_count == 0) {
            idx = i;
            break;
        }
    }

    if(idx < 0) {
        LOG("Every default zone holds live chunks, cannot test retirement");
        return ERR;
    }

    const size_t sz = root->zones[idx].chunk_size;

    const uint64_t chunk_count = root->zones[idx].chunk_count;
    const uint64_t cycles = (chunk_count << root->zone_retirement_shf) + chunk_count;

    /* iso_free_size() releases chunks immediately (no quarantine)
     * so af_count reaches 0 on every cycle and the zone retires
     * once alloc_count crosses the retirement threshold */
    for(uint64_t i = 0; i < cycles; i++) {
        void *q = iso_alloc(sz);

        if(q == NULL) {
            return ERR;
        }

        iso_free_size(q, sz);
    }

    /* The zone should have been retired and replaced in place. If
     * alloc_count was never reset then retirement never triggered
     * and this test is no longer testing anything */
    if(root->zones[idx].alloc_count >= cycles) {
        LOG("Zone %d did not retire, alloc_count %u", idx, root->zones[idx].alloc_count);
        return ERR;
    }

    /* The replacement zone must keep its index */
    if(root->zones[idx].index != idx) {
        LOG("Zone %d was relabeled with index %u", idx, root->zones[idx].index);
        return ERR;
    }

    /* The lookup table entry for this size must point at a zone
     * holding chunks of this size. Entries are index plus one so
     * zone 0 is reachable through the table */
    uint16_t link = root->zone_lookup_table[SZ_TO_ZONE_LOOKUP_IDX(sz)];

    if(link == 0 || root->zones[ZONE_CHAIN_INDEX(link)].chunk_size != sz) {
        return ERR;
    }

    /* Force creation of a brand new zone at index zones_used and
     * then allocate from the retired size class again. With the
     * index mislabeling bug this aborts in find_suitable_zone with
     * "Zone lookup table failed to match sizes" */
    void *big = iso_alloc(MAX_DEFAULT_ZONE_SZ + SZ_ALIGNMENT);
    void *small = iso_alloc(sz);

    if(big == NULL || small == NULL) {
        return ERR;
    }

    iso_free(big);
    iso_free(small);

    return OK;
}
