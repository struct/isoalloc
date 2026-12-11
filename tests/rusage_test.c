/* iso_alloc rusage_test.c
 * Copyright 2026 - chris.rohlf@gmail.com */

/* Measures what a set of fixed workloads cost the process in
 * page faults, peak resident memory and CPU time, and compares
 * that with the numbers the previous run left in a text file.
 * A change to the allocator that makes a workload fault more,
 * hold more memory or burn more CPU shows up as a regression
 * here and fails the test.
 *
 * Every workload runs in a process of its own, this program
 * executing itself, and the parent collects that process'
 * resource usage from wait4(). Peak RSS is a high water mark
 * for a whole process, so a shared process could not tell the
 * workloads apart, and this way the cost of loading and
 * initializing the library is part of every number. Each
 * workload runs several times and the lowest value of each
 * metric is kept, which filters out most scheduling noise.
 *
 * The stats file holds the numbers to beat. A number in it only
 * changes when a run improves on it by more than the tolerance,
 * so it follows every real improvement but a run that is a
 * little worse, and within tolerance, cannot move it: a slow
 * creep over many changes still adds up to a failure. When
 * something regressed the file is left alone and the test fails
 * until the regression is fixed or accepted with
 * ISO_RUSAGE_UPDATE=1, which records the whole run as it is.
 * The numbers belong to one machine, OS and build
 * configuration. A file from a different platform is ignored
 * and replaced.
 *
 * Environment:
 *   ISO_RUSAGE_FILE    stats file, default rusage_stats.txt
 *   ISO_RUSAGE_UPDATE  1 records this run even if it regressed
 *   ISO_RUSAGE_RUNS    runs per workload, default 15 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>

#include "iso_alloc.h"

/* The allocator is randomized: zone placement, canary positions
 * and free list order differ on every run, and with transparent
 * huge pages that moves faults and resident memory around in
 * 2 MB steps. The floor over enough runs is stable where a
 * single run, or the floor of a few, is not */
#define DEFAULT_RUNS 15
#define MAX_RUNS 1000
#define DEFAULT_STATS_FILE "rusage_stats.txt"
#define STATS_VERSION 1

/* What getrusage() reports that an allocator can move */
enum {
    M_MINFLT, /* Page faults served without I/O */
    M_MAJFLT, /* Page faults that needed I/O */
    M_MAXRSS, /* Peak resident set size in KB */
    M_CPU,    /* User plus system CPU time in microseconds */
    M_COUNT
};

typedef struct {
    const char *name;
    const char *unit;
    /* A value is a regression when it exceeds the previous
     * one by more than both of these. The absolute slack keeps
     * small numbers from failing on a handful of faults */
    double tolerance_pct;
    long tolerance_abs;
    /* Reported but never fails the test */
    bool informational;
} metric_t;

static const metric_t metrics[M_COUNT] = {
    /* Zone placement and free list order are random, on macOS
     * that moves this by close to 5% between identical runs */
    {"minflt", "faults", 6.0, 16, false},
    /* Major faults depend on what the page cache holds */
    {"majflt", "faults", 0.0, 0, true},
    /* With transparent huge pages resident memory moves in
     * steps of 2 MB, and which side of a step a run lands on
     * varies by a couple of them even as a minimum */
    {"maxrss", "KB", 10.0, 4608, false},
    /* CPU time is the noisiest of them even as a minimum */
    {"cpu", "usec", 30.0, 5000, false},
};

typedef struct {
    long v[M_COUNT];
} stats_t;

/* A deterministic stream so every run does the same work */
static uint64_t rng_state;

static uint64_t rng(void) {
    rng_state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void touch(void *p, size_t size) {
    volatile uint8_t *b = (volatile uint8_t *) p;
    b[0] = 1;
    b[size - 1] = 1;
}

#define CHECK(p)                                                              \
    do {                                                                      \
        if((p) == NULL) {                                                     \
            fprintf(stderr, "%s:%d allocation failed\n", __FILE__, __LINE__); \
            exit(1);                                                          \
        }                                                                     \
    } while(0)

/* The cost of loading the library and the first allocation */
static void wl_startup(void) {
    void *p = iso_alloc(100);
    CHECK(p);
    touch(p, 100);
    iso_free(p);
}

/* One chunk of every size up to the largest small size. Makes
 * the allocator create a zone for every class it has none for */
static void wl_size_classes(void) {
    void *ptrs[512];
    size_t n = 0;

    for(size_t sz = 16; sz <= 65536 && n < 512; sz += (sz < 256) ? 16 : (sz / 8)) {
        ptrs[n] = iso_alloc(sz);
        CHECK(ptrs[n]);
        touch(ptrs[n], sz);
        n++;
    }

    for(size_t i = 0; i < n; i++) {
        iso_free(ptrs[i]);
    }
}

/* A steady mix of small allocations and frees over a window of
 * live chunks, the shape of most programs */
static void wl_small_churn(void) {
    enum { WINDOW = 8192,
           ITERATIONS = 2000000 };
    static void *ptrs[WINDOW];

    for(size_t i = 0; i < ITERATIONS; i++) {
        const uint64_t r = rng();
        const size_t slot = (r % WINDOW);
        const size_t sz = 16 + ((r >> 20) % 1009);

        if(ptrs[slot] != NULL) {
            iso_free(ptrs[slot]);
        }

        ptrs[slot] = iso_alloc(sz);
        CHECK(ptrs[slot]);
        touch(ptrs[slot], sz);
    }

    for(size_t i = 0; i < WINDOW; i++) {
        iso_free(ptrs[i]);
    }
}

/* Enough chunks of one small size to fill several zones, none
 * of them written to. What is left is the allocators own cost:
 * bitmaps, zone meta data and canaries */
static void wl_small_untouched(void) {
    enum { COUNT = 600000 };
    void **ptrs = (void **) iso_alloc(COUNT * sizeof(void *));
    CHECK(ptrs);

    for(size_t i = 0; i < COUNT; i++) {
        ptrs[i] = iso_alloc(32);
        CHECK(ptrs[i]);
    }

    for(size_t i = 0; i < COUNT; i++) {
        iso_free(ptrs[i]);
    }

    iso_free(ptrs);
}

/* calloc of chunks that are never written. Zeroing memory the
 * kernel already zeroed would fault in every page of them */
static void wl_calloc_untouched(void) {
    enum { COUNT = 4096 };
    static void *ptrs[COUNT];

    for(size_t i = 0; i < COUNT; i++) {
        ptrs[i] = iso_calloc(1, 4096);
        CHECK(ptrs[i]);
    }

    for(size_t i = 0; i < COUNT; i++) {
        iso_free(ptrs[i]);
    }

    for(size_t i = 0; i < 16; i++) {
        ptrs[i] = iso_calloc(1, 4 * 1024 * 1024);
        CHECK(ptrs[i]);
    }

    for(size_t i = 0; i < 16; i++) {
        iso_free(ptrs[i]);
    }
}

/* Private zones are created and destroyed directly, which is
 * the cost of a zone with nothing else in the way */
static void wl_zone_lifecycle(void) {
    enum { ZONES = 48 };
    iso_alloc_zone_handle *zones[ZONES];

    for(size_t round = 0; round < 4; round++) {
        for(size_t i = 0; i < ZONES; i++) {
            zones[i] = iso_alloc_new_zone(32 << (i % 8));
            CHECK(zones[i]);
            void *p = iso_alloc_from_zone(zones[i]);
            CHECK(p);
            touch(p, 32);
        }

        for(size_t i = 0; i < ZONES; i++) {
            iso_alloc_destroy_zone(zones[i]);
        }
    }
}

/* Allocations above the small size limit, written to and
 * freed, over and over */
static void wl_big(void) {
    enum { LIVE = 8,
           ROUNDS = 200 };
    void *ptrs[LIVE];

    for(size_t round = 0; round < ROUNDS; round++) {
        for(size_t i = 0; i < LIVE; i++) {
            const size_t sz = (size_t) (128 * 1024) << (i % 4);
            ptrs[i] = iso_alloc(sz);
            CHECK(ptrs[i]);
            memset(ptrs[i], 0x41, sz);
        }

        for(size_t i = 0; i < LIVE; i++) {
            iso_free(ptrs[i]);
        }
    }
}

/* A buffer that doubles from a few bytes to a megabyte */
static void wl_realloc_growth(void) {
    for(size_t round = 0; round < 200; round++) {
        size_t sz = 16;
        uint8_t *p = (uint8_t *) iso_alloc(sz);
        CHECK(p);
        memset(p, 0x42, sz);

        while(sz < (1024 * 1024)) {
            const size_t next = (sz * 2);
            p = (uint8_t *) iso_realloc(p, next);
            CHECK(p);
            memset(p + sz, 0x42, next - sz);
            sz = next;
        }

        iso_free(p);
    }
}

typedef struct {
    const char *name;
    void (*run)(void);
} workload_t;

static const workload_t workloads[] = {
    {"startup", wl_startup},
    {"size_classes", wl_size_classes},
    {"small_churn", wl_small_churn},
    {"small_untouched", wl_small_untouched},
    {"calloc_untouched", wl_calloc_untouched},
    {"zone_lifecycle", wl_zone_lifecycle},
    {"big", wl_big},
    {"realloc_growth", wl_realloc_growth},
};

#define WORKLOAD_COUNT (sizeof(workloads) / sizeof(workloads[0]))

/* Runs one workload in a new process and returns its usage */
static bool run_child(const char *self, const char *name, stats_t *out) {
    pid_t pid = fork();

    if(pid < 0) {
        perror("fork");
        return false;
    }

    if(pid == 0) {
        char *const args[] = {(char *) self, (char *) "--workload", (char *) name, NULL};
        execv(self, args);
        perror("execv");
        _exit(127);
    }

    int status = 0;
    struct rusage ru;

    while(wait4(pid, &status, 0, &ru) < 0) {
        if(errno != EINTR) {
            perror("wait4");
            return false;
        }
    }

    if(!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "Workload %s did not exit cleanly (status 0x%x)\n", name, status);
        return false;
    }

    out->v[M_MINFLT] = ru.ru_minflt;
    out->v[M_MAJFLT] = ru.ru_majflt;
#if __APPLE__
    /* Bytes on macOS, kilobytes everywhere else */
    out->v[M_MAXRSS] = (ru.ru_maxrss / 1024);
#else
    out->v[M_MAXRSS] = ru.ru_maxrss;
#endif
    out->v[M_CPU] = ((long) ru.ru_utime.tv_sec * 1000000L) + ru.ru_utime.tv_usec +
                    ((long) ru.ru_stime.tv_sec * 1000000L) + ru.ru_stime.tv_usec;
    return true;
}

/* Identifies what the numbers in a stats file belong to */
static void platform_key(char *buf, size_t len) {
    struct utsname u;

    if(uname(&u) != 0) {
        snprintf(buf, len, "unknown");
        return;
    }

    snprintf(buf, len, "%s %s page=%ld", u.sysname, u.machine, sysconf(_SC_PAGESIZE));
}

/* Reads the previous run. Returns false when there is no file,
 * or it is for another platform or format */
static bool read_stats(const char *path, const char *platform, stats_t *prev, bool *have) {
    FILE *f = fopen(path, "r");

    if(f == NULL) {
        return false;
    }

    char line[512];
    bool platform_ok = false;
    bool version_ok = false;

    while(fgets(line, sizeof(line), f) != NULL) {
        line[strcspn(line, "\n")] = '\0';

        if(strncmp(line, "# platform: ", 12) == 0) {
            platform_ok = (strcmp(line + 12, platform) == 0);
            continue;
        }

        if(strncmp(line, "# version: ", 11) == 0) {
            version_ok = (atoi(line + 11) == STATS_VERSION);
            continue;
        }

        if(line[0] == '#' || line[0] == '\0') {
            continue;
        }

        char name[64];
        stats_t s;

        if(sscanf(line, "%63s %ld %ld %ld %ld", name, &s.v[M_MINFLT], &s.v[M_MAJFLT], &s.v[M_MAXRSS], &s.v[M_CPU]) != (1 + M_COUNT)) {
            continue;
        }

        for(size_t i = 0; i < WORKLOAD_COUNT; i++) {
            if(strcmp(name, workloads[i].name) == 0) {
                prev[i] = s;
                have[i] = true;
            }
        }
    }

    fclose(f);

    if(platform_ok == false || version_ok == false) {
        memset(have, 0, sizeof(bool) * WORKLOAD_COUNT);
        return false;
    }

    return true;
}

static bool write_stats(const char *path, const char *platform, const stats_t *now, int runs) {
    FILE *f = fopen(path, "w");

    if(f == NULL) {
        perror(path);
        return false;
    }

    fprintf(f, "# IsoAlloc rusage_test numbers to beat, lowest of %d runs per workload\n", runs);
    fprintf(f, "# version: %d\n", STATS_VERSION);
    fprintf(f, "# platform: %s\n", platform);
    fprintf(f, "# workload minflt majflt maxrss_kb cpu_usec\n");

    for(size_t i = 0; i < WORKLOAD_COUNT; i++) {
        fprintf(f, "%s %ld %ld %ld %ld\n", workloads[i].name, now[i].v[M_MINFLT], now[i].v[M_MAJFLT], now[i].v[M_MAXRSS], now[i].v[M_CPU]);
    }

    return (fclose(f) == 0);
}

int main(int argc, char *argv[]) {
    if(argc == 3 && strcmp(argv[1], "--workload") == 0) {
        for(size_t i = 0; i < WORKLOAD_COUNT; i++) {
            if(strcmp(argv[2], workloads[i].name) == 0) {
                rng_state = 0x1505;
                workloads[i].run();
                return 0;
            }
        }

        fprintf(stderr, "Unknown workload %s\n", argv[2]);
        return 1;
    }

    const char *path = getenv("ISO_RUSAGE_FILE");
    const char *update_env = getenv("ISO_RUSAGE_UPDATE");
    const bool force_update = (update_env != NULL && strcmp(update_env, "1") == 0);

    if(path == NULL || path[0] == '\0') {
        path = DEFAULT_STATS_FILE;
    }

    int runs = DEFAULT_RUNS;
    const char *runs_env = getenv("ISO_RUSAGE_RUNS");

    if(runs_env != NULL && atoi(runs_env) > 0 && atoi(runs_env) <= MAX_RUNS) {
        runs = atoi(runs_env);
    }

    char platform[256];
    platform_key(platform, sizeof(platform));

    stats_t now[WORKLOAD_COUNT];
    stats_t prev[WORKLOAD_COUNT];
    bool have[WORKLOAD_COUNT];
    memset(prev, 0, sizeof(prev));
    memset(have, 0, sizeof(have));

    for(size_t i = 0; i < WORKLOAD_COUNT; i++) {
        for(int r = 0; r < runs; r++) {
            stats_t s;

            if(run_child(argv[0], workloads[i].name, &s) == false) {
                return 2;
            }

            for(int m = 0; m < M_COUNT; m++) {
                if(r == 0 || s.v[m] < now[i].v[m]) {
                    now[i].v[m] = s.v[m];
                }
            }
        }
    }

    const bool have_file = read_stats(path, platform, prev, have);

    printf("Platform: %s\n", platform);

    if(have_file == true) {
        printf("Comparing with %s\n\n", path);
    } else {
        printf("No usable stats in %s, this run becomes the baseline\n\n", path);
    }

    printf("%-18s %-7s %12s %12s %9s\n", "workload", "metric", "previous", "current", "change");

    int regressions = 0;
    int improvements = 0;
    /* What goes in the file when this run is not forced into it */
    stats_t keep[WORKLOAD_COUNT];

    for(size_t i = 0; i < WORKLOAD_COUNT; i++) {
        for(int m = 0; m < M_COUNT; m++) {
            const long cur = now[i].v[m];

            keep[i].v[m] = cur;

            if(have[i] == false) {
                printf("%-18s %-7s %12s %12ld %9s\n", workloads[i].name, metrics[m].name, "-", cur, "new");
                continue;
            }

            const long old = prev[i].v[m];
            const long diff = (cur - old);
            const double pct = (old != 0) ? ((double) diff * 100.0 / (double) old) : 0.0;
            const long slack_pct = (long) ((double) old * metrics[m].tolerance_pct / 100.0);
            const long slack = (slack_pct > metrics[m].tolerance_abs) ? slack_pct : metrics[m].tolerance_abs;
            const char *verdict = "";

            if(metrics[m].informational == false) {
                if(diff > slack) {
                    verdict = "  REGRESSION";
                    regressions++;
                } else if(-diff > slack) {
                    verdict = "  improved";
                    improvements++;
                } else {
                    keep[i].v[m] = old;
                }
            }

            printf("%-18s %-7s %12ld %12ld %+8.1f%%%s\n", workloads[i].name, metrics[m].name, old, cur, pct, verdict);
        }
    }

    printf("\n%d regressions, %d improvements\n", regressions, improvements);

    if(regressions != 0 && force_update == false) {
        printf("%s was left unchanged. Set ISO_RUSAGE_UPDATE=1 to accept these numbers\n", path);
        return 1;
    }

    if(write_stats(path, platform, (force_update == true) ? now : keep, runs) == false) {
        return 2;
    }

    printf("Updated %s\n", path);
    return 0;
}
