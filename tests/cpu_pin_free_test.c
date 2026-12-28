/* iso_alloc cpu_pin_free_test.c
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "iso_alloc.h"
#include "iso_alloc_internal.h"

#if CPU_PIN && defined(__linux__)
#include <sys/wait.h>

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

typedef enum {
    FREE_PLAIN,
    FREE_SIZED,
    FREE_PERMANENT,
    FREE_FROM_ZONE,
    FREE_REALLOC,
    FREE_BIG,
    FREE_KINDS
} free_kind_t;

static const char *free_names[] = {"iso_free", "iso_free_size", "iso_free_permanently",
                                   "iso_free_from_zone", "iso_realloc", "iso_free of a big zone"};

/* Allocates on the first core and frees on the second one */
static void free_on_another_core(const cpu_set_t *allowed, free_kind_t kind) {
    iso_alloc_zone_handle *zone = NULL;
    void *p = NULL;

    if(run_on_nth_cpu(allowed, 0) == false) {
        _exit(2);
    }

    if(kind == FREE_FROM_ZONE) {
        zone = iso_alloc_new_zone(ZONE_64);
        p = iso_alloc_from_zone(zone);
    } else if(kind == FREE_BIG) {
        p = iso_alloc(SMALL_SIZE_MAX * 2);
    } else {
        p = iso_alloc(ZONE_64);
    }

    if(p == NULL || run_on_nth_cpu(allowed, 1) == false) {
        _exit(2);
    }

    switch(kind) {
    case FREE_PLAIN:
    case FREE_BIG:
        iso_free(p);
        break;
    case FREE_SIZED:
        iso_free_size(p, ZONE_64);
        break;
    case FREE_PERMANENT:
        iso_free_permanently(p);
        break;
    case FREE_FROM_ZONE:
        iso_free_from_zone(p, zone);
        break;
    case FREE_REALLOC:
        p = iso_realloc(p, ZONE_256);
        break;
    default:
        break;
    }
}

/* Runs one kind of free in a child. Returns true if the
 * child was aborted, false if it ran to the end */
static bool free_aborts(const cpu_set_t *allowed, free_kind_t kind) {
    pid_t pid = fork();

    if(pid == ERR) {
        LOG_AND_ABORT("Failed to fork");
    }

    if(pid == 0) {
        /* The abort message of the child is expected, keep
         * it out of the test output */
        close(STDOUT_FILENO);
        close(STDERR_FILENO);
        free_on_another_core(allowed, kind);
        _exit(0);
    }

    int status = 0;

    if(waitpid(pid, &status, 0) != pid) {
        LOG_AND_ABORT("Failed to wait for the child");
    }

    if(WIFEXITED(status) && WEXITSTATUS(status) == 2) {
        LOG_AND_ABORT("The child could not set up the %s case", free_names[kind]);
    }

    return WIFSIGNALED(status);
}
#endif

/* With CPU_PIN a chunk can be freed from any core. With
 * CPU_PIN_STRICT_FREE as well it can only be freed on the
 * core its zone is pinned to. Big zones are never pinned */
int main(int argc, char *argv[]) {
#if CPU_PIN && defined(__linux__)
    cpu_set_t allowed;

    if(sched_getaffinity(0, sizeof(allowed), &allowed) != 0 || CPU_COUNT(&allowed) < 2) {
        return 0;
    }

    for(int kind = 0; kind < FREE_KINDS; kind++) {
        const bool aborted = free_aborts(&allowed, kind);
        const bool expected = (CPU_PIN_STRICT_FREE && kind != FREE_BIG);

        if(aborted != expected) {
            LOG_AND_ABORT("%s on another CPU core %s", free_names[kind], aborted ? "aborted but should be allowed" : "was allowed but should abort");
        }
    }

    /* A free on the core that owns the zone is always fine. The
     * thread is held on one core so the scheduler cannot move
     * it between the allocation and the free */
    if(run_on_nth_cpu(&allowed, 0) == false) {
        LOG_AND_ABORT("Failed to hold this thread on one CPU core");
    }

    void *p = iso_alloc(ZONE_64);
    iso_free(p);
    p = iso_alloc(ZONE_64);
    iso_free_size(p, ZONE_64);
    p = iso_alloc(ZONE_64);
    p = iso_realloc(p, ZONE_256);
    iso_free_permanently(p);

    iso_alloc_zone_handle *zone = iso_alloc_new_zone(ZONE_64);
    p = iso_alloc_from_zone(zone);
    iso_free_from_zone(p, zone);
    iso_alloc_destroy_zone(zone);
#endif

    return 0;
}
