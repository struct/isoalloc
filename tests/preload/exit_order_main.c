/* exit_order_main.c - Runs the destructor of exit_order_lib
 * after the allocator's own destructor
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "preload_test.h"

void exit_order_touch(void);

int main(void) {
    preload_resolve();
    exit_order_touch();
    void *p = malloc(1 << 20);
    expect_owned(p, 1 << 20, "malloc(1 MB)");
    /* Deliberately leaked so a big zone is in use at exit */
    return 0;
}
