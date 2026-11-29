/* exit_order_lib.c - A library the test program depends on.
 * On Linux its destructor runs after the preloaded allocator's
 * destructor, so the allocator must leave memory mapped
 * Copyright 2023 - chris.rohlf@gmail.com */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BIG (1 << 20)

static char *small;
static char *big;

__attribute__((constructor)) static void exit_order_ctor(void) {
    small = malloc(100);
    big = malloc(BIG);
    memset(small, 1, 100);
    memset(big, 1, BIG);
}

__attribute__((destructor)) static void exit_order_dtor(void) {
    /* Touch, free and allocate again, which a destructor of
     * any library is entitled to do */
    if(small[99] != 1 || big[0] != 1 || big[BIG - 1] != 1) {
        fprintf(stderr, "FAIL exit_order: memory changed under a live allocation\n");
        _exit(1);
    }

    big[0] = 2;
    free(big);
    free(small);
    char *x = malloc(BIG);

    if(x == NULL) {
        fprintf(stderr, "FAIL exit_order: malloc failed in a destructor\n");
        _exit(1);
    }

    memset(x, 3, BIG);
    free(x);
    fprintf(stderr, "exit_order ok\n");
}

void exit_order_touch(void) {
    small[0] = 5;
    big[100] = 5;
}
