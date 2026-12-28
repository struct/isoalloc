/* iso_alloc pool_test.c
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "iso_alloc.h"
#include "iso_alloc_internal.h"

static const uint32_t allocation_sizes[] = {ZONE_16, ZONE_32, ZONE_64, ZONE_128,
                                            ZONE_256, ZONE_512, ZONE_1024,
                                            ZONE_2048, ZONE_4096, ZONE_8192};

static const uint32_t array_sizes[] = {16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192};

int allocate(size_t array_size, size_t allocation_size) {
    iso_alloc_zone_handle *zone = iso_alloc_new_zone(allocation_size);
    size_t total_chunks = iso_zone_chunk_count(zone);

    /* We can treat private zones like pools of chunks
     * that don't need to be freed. Instead we can just
     * destroy the whole zone when we are done. We get
     * the benefits of pools with all of the security
     * properties of an IsoAlloc zone */
    for(int i = 0; i < total_chunks; i++) {
        void *p = iso_alloc_from_zone(zone);

        if(p == NULL) {
            LOG_AND_ABORT("Failed to allocate %ld bytes after %d total allocations from zone with %d total chunks",
                          allocation_size, i, total_chunks);
        }
    }

    iso_alloc_destroy_zone(zone);

    return OK;
}

#if CPU_PIN && defined(__linux__)
/* Moves the calling thread to the nth CPU it is allowed
 * to run on. Returns false if there is no such CPU */
static bool run_on_nth_cpu(const cpu_set_t *allowed, int n) {
    for(int cpu = 0; cpu < CPU_SETSIZE; cpu++) {
        if(CPU_ISSET(cpu, allowed) && n-- == 0) {
            cpu_set_t one;
            CPU_ZERO(&one);
            CPU_SET(cpu, &one);
            return sched_setaffinity(0, sizeof(one), &one) == 0;
        }
    }

    return false;
}

/* CPU_PIN restricts a zone to the core that created it, and
 * that includes private zones. A private zone has to refuse a
 * thread that is on another core and serve it again once it is
 * back. Returns with the thread held on one core, which the
 * rest of this test needs: the scheduler moving it between
 * allocations would make a zone with room return NULL */
static void pinned_private_zone(void) {
    cpu_set_t allowed;

    if(sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
        LOG_AND_ABORT("Failed to read the CPU affinity of this thread");
    }

    if(run_on_nth_cpu(&allowed, 0) == false) {
        LOG_AND_ABORT("Failed to hold this thread on one CPU core");
    }

    if(CPU_COUNT(&allowed) < 2) {
        return;
    }

    iso_alloc_zone_handle *zone = iso_alloc_new_zone(ZONE_64);

    if(zone == NULL) {
        LOG_AND_ABORT("Failed to create a private zone");
    }

    if(iso_alloc_from_zone(zone) == NULL) {
        LOG_AND_ABORT("A private zone refused an allocation on the CPU core that created it");
    }

    if(run_on_nth_cpu(&allowed, 1) == false) {
        LOG_AND_ABORT("Failed to move this thread to another CPU core");
    }

    if(iso_alloc_from_zone(zone) != NULL) {
        LOG_AND_ABORT("A private zone allocated on a CPU core other than the one that created it");
    }

    /* Internal zones are pinned too, but the allocator finds
     * or creates one for this core so this never fails */
    void *q = iso_alloc(ZONE_64);

    if(q == NULL) {
        LOG_AND_ABORT("Failed to allocate from an internal zone after moving to another CPU core");
    }

    iso_free(q);

    if(run_on_nth_cpu(&allowed, 0) == false) {
        LOG_AND_ABORT("Failed to move this thread back to its first CPU core");
    }

    if(iso_alloc_from_zone(zone) == NULL) {
        LOG_AND_ABORT("A private zone refused an allocation after its thread returned to the CPU core that created it");
    }

    iso_alloc_destroy_zone(zone);
}
#endif

int main(int argc, char *argv[]) {
#if CPU_PIN && defined(__linux__)
    pinned_private_zone();
#endif

    for(int i = 0; i < sizeof(array_sizes) / sizeof(uint32_t); i++) {
        for(int z = 0; z < sizeof(allocation_sizes) / sizeof(uint32_t); z++) {
            allocate(array_sizes[i], allocation_sizes[z]);
        }
    }

    for(int i = 0; i < sizeof(array_sizes) / sizeof(uint32_t); i++) {
        allocate(array_sizes[i], 0);
    }

    return 0;
}
