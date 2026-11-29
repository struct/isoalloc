/* thread_churn.c - Many threads allocating across every size
 * class, which creates zones concurrently. This caught the
 * root lock being a no-op on macOS
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "preload_test.h"
#include <pthread.h>
#include <time.h>

#define THREADS 8

static volatile int stop;

static void *churn(void *arg) {
    unsigned s = (unsigned) (size_t) arg * 7919u + 1u;
    void *p[128];
    size_t n[128];

    while(stop == 0) {
        for(int i = 0; i < 128; i++) {
            s = s * 1103515245u + 12345u;
            size_t limit = (i % 16 == 0) ? 200000 : 2048;
            n[i] = 16 + (s >> 8) % limit;
            p[i] = malloc(n[i]);

            if(p[i] == NULL) {
                FAIL("malloc(%zu) returned NULL", n[i]);
            }

            memset(p[i], (int) (i + 1), n[i]);
        }

        for(int i = 0; i < 128; i++) {
            if(((unsigned char *) p[i])[n[i] - 1] != (unsigned char) (i + 1)) {
                FAIL("chunk %p of size %zu was overwritten", p[i], n[i]);
            }

            free(p[i]);
        }
    }

    return NULL;
}

int main(int argc, char **argv) {
    int seconds = (argc > 1) ? atoi(argv[1]) : 2;
    pthread_t t[THREADS];
    preload_resolve();

    for(long i = 0; i < THREADS; i++) {
        pthread_create(&t[i], NULL, churn, (void *) i);
    }

    struct timespec ts = {seconds, 0};
    nanosleep(&ts, NULL);
    stop = 1;

    for(int i = 0; i < THREADS; i++) {
        pthread_join(t[i], NULL);
    }

    printf("thread_churn ok\n");
    return 0;
}
