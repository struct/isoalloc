/* preload_test.h - Shared helpers for the preload tests
 * Copyright 2023 - chris.rohlf@gmail.com
 *
 * These programs never link against IsoAlloc or include its
 * headers. They are built like any program a user might run
 * with LD_PRELOAD or DYLD_INSERT_LIBRARIES and reach the
 * library only through the libc names and dlsym */
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static size_t (*iso_chunksz_fn)(void *);
static uint64_t (*iso_mem_usage_fn)(void);

#define FAIL(...)                                           \
    do {                                                    \
        fprintf(stderr, "FAIL %s:%d ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__);                       \
        fprintf(stderr, "\n");                              \
        exit(1);                                            \
    } while(0)

/* Resolves the IsoAlloc API from whatever loaded it. Fails
 * when the library is not in the process at all */
static inline void preload_resolve(void) {
    iso_chunksz_fn = (size_t(*)(void *)) dlsym(RTLD_DEFAULT, "iso_chunksz");
    iso_mem_usage_fn = (uint64_t(*)(void)) dlsym(RTLD_DEFAULT, "iso_alloc_mem_usage");

    if(iso_chunksz_fn == NULL) {
        FAIL("iso_chunksz not found, libisoalloc is not loaded in this process");
    }
}

/* A chunk IsoAlloc handed out has a non zero chunk size that
 * is at least the request. In a strict build iso_chunksz
 * aborts on a pointer from another allocator, in a lenient
 * build it returns 0. Either way a foreign pointer fails */
static inline size_t expect_owned(void *p, size_t at_least, const char *what) {
    if(p == NULL) {
        FAIL("%s returned NULL", what);
    }

    size_t sz = iso_chunksz_fn(p);

    if(sz == 0 || sz < at_least) {
        FAIL("%s returned %p which IsoAlloc does not own (chunk size %zu, wanted >= %zu)", what, p, sz, at_least);
    }

    return sz;
}

static inline void expect_aligned(void *p, size_t alignment, const char *what) {
    if(((uintptr_t) p & (alignment - 1)) != 0) {
        FAIL("%s returned %p which is not %zu byte aligned", what, p, alignment);
    }
}

#ifdef __cplusplus
}
#endif
