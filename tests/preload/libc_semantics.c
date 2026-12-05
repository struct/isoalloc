/* libc_semantics.c - Zero sizes and large alignments
 * Copyright 2026 - chris.rohlf@gmail.com
 *
 * Programs treat a NULL return from an allocation function as
 * out of memory unless the standard says otherwise. gnulib's
 * xrealloc, used by grep and sed, exits with "memory exhausted"
 * when realloc(NULL, 0) returns NULL. The sizes and pointers
 * are volatile so the compiler can not fold the calls */
#include "preload_test.h"
#include <errno.h>
#include <string.h>

int main(void) {
    preload_resolve();

    volatile size_t zero = 0;
    void *volatile null = NULL;

    /* Zero size requests succeed and can be freed */
    void *p = malloc(zero);

    if(p == NULL) {
        FAIL("malloc(0) returned NULL");
    }

    free(p);

    p = calloc(zero, 8);

    if(p == NULL) {
        FAIL("calloc(0, 8) returned NULL");
    }

    free(p);

    p = calloc(8, zero);

    if(p == NULL) {
        FAIL("calloc(8, 0) returned NULL");
    }

    free(p);

    /* realloc(NULL, size) is malloc(size), zero included */
    p = realloc(null, zero);

    if(p == NULL) {
        FAIL("realloc(NULL, 0) returned NULL");
    }

    /* It has to be the same kind of pointer malloc(0) returns.
     * Either every zero sized request shares one page, or each
     * one gets a chunk of its own */
    void *m1 = malloc(zero);
    void *m2 = malloc(zero);

    if(m1 == NULL || m2 == NULL) {
        FAIL("malloc(0) returned NULL");
    }

    if(m1 == m2 && p != m1) {
        FAIL("realloc(NULL, 0) does not return the malloc(0) page");
    }

    if(m1 != m2 && (p == m1 || p == m2)) {
        FAIL("realloc(NULL, 0) returned a chunk malloc(0) handed out");
    }

    if(iso_chunksz_fn(p) != iso_chunksz_fn(m1)) {
        FAIL("realloc(NULL, 0) and malloc(0) differ in chunk size");
    }

    free(m1);
    free(m2);
    free(p);

    p = realloc(null, 100);
    expect_owned(p, 100, "realloc(NULL, 100)");
    memset(p, 0x41, 100);

    /* realloc(p, 0) frees p. It may return NULL or a pointer
     * that can be passed to free */
    p = realloc(p, zero);
    free(p);

    /* A zero size allocation can grow into a real one */
    p = malloc(zero);
    p = realloc(p, 100);
    expect_owned(p, 100, "realloc(malloc(0), 100)");
    memset(p, 0x42, 100);
    p = realloc(p, 70000);
    expect_owned(p, 70000, "realloc(p, 70000)");

    for(int i = 0; i < 100; i++) {
        if(((unsigned char *) p)[i] != 0x42) {
            FAIL("realloc lost the contents at offset %d", i);
        }
    }

    free(p);

#if __linux__ || __FreeBSD__
    p = reallocarray(null, zero, 8);

    if(p == NULL) {
        FAIL("reallocarray(NULL, 0, 8) returned NULL");
    }

    free(p);

    p = reallocarray(null, 4, 8);
    expect_owned(p, 32, "reallocarray(NULL, 4, 8)");
    p = reallocarray(p, 100, 8);
    expect_owned(p, 800, "reallocarray(p, 100, 8)");

    /* An overflowing product fails and leaves p alone */
    volatile size_t huge = ((size_t) 1 << 62);

    if(reallocarray(p, huge, 8) != NULL) {
        FAIL("reallocarray did not fail on overflow");
    }

    memset(p, 0x43, 800);
    free(p);
#endif

    /* Every power of two alignment up to 4 MB is honored for
     * small sizes, big sizes and a zero size */
    for(size_t a = sizeof(void *); a <= ((size_t) 1 << 22); a <<= 1) {
        const size_t sizes[] = {0, 1, 100, a, a + 1, 70000, 300000};

        for(size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            void *m = NULL;

            if(posix_memalign(&m, a, sizes[i]) != 0 || m == NULL) {
                FAIL("posix_memalign(%zu, %zu) failed", a, sizes[i]);
            }

            expect_aligned(m, a, "posix_memalign");

            if(sizes[i] != 0) {
                expect_owned(m, sizes[i], "posix_memalign");
                memset(m, 0x44, sizes[i]);
            }

            free(m);
        }

        void *m = aligned_alloc(a, a * 2);
        expect_owned(m, a * 2, "aligned_alloc");
        expect_aligned(m, a, "aligned_alloc");
        memset(m, 0x45, a * 2);

        /* An aligned chunk survives realloc like any other */
        m = realloc(m, a * 2 + 100);
        expect_owned(m, a * 2 + 100, "realloc of an aligned chunk");

        if(((unsigned char *) m)[a * 2 - 1] != 0x45) {
            FAIL("realloc of an aligned chunk lost the contents");
        }

        free(m);
    }

    void *m = NULL;

    if(posix_memalign(&m, 3, 10) != EINVAL) {
        FAIL("posix_memalign accepted an alignment of 3");
    }

    printf("libc_semantics ok\n");
    return 0;
}
