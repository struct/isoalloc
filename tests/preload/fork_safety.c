/* fork_safety.c - A child forked while other threads allocate
 * must be able to allocate itself
 * Copyright 2023 - chris.rohlf@gmail.com */

#include "preload_test.h"
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#define THREADS 6
#define CHILD_WAIT_MS 5000

static volatile int stop;

static void *churn(void *arg) {
    size_t base = 16 + ((size_t) arg * 48);
    void *p[64];

    while(stop == 0) {
        for(int i = 0; i < 64; i++) {
            p[i] = malloc(base + (i % 8) * 16);
        }

        for(int i = 0; i < 64; i++) {
            free(p[i]);
        }
    }

    return NULL;
}

int main(int argc, char **argv) {
    int iterations = (argc > 1) ? atoi(argv[1]) : 100;
    pthread_t t[THREADS];
    preload_resolve();

    for(long i = 0; i < THREADS; i++) {
        pthread_create(&t[i], NULL, churn, (void *) i);
    }

    int hung = 0;
    int bad = 0;

    for(int i = 0; i < iterations; i++) {
        pid_t pid = fork();

        if(pid == 0) {
            /* Every size class the parents threads were using,
             * plus one that needs a new zone and a big one */
            for(int j = 0; j < 2000; j++) {
                void *p = malloc(16 + (j % 400));

                if(p == NULL) {
                    _exit(2);
                }

                free(p);
            }

            void *n = malloc(7000);
            void *big = malloc(1 << 20);

            if(n == NULL || big == NULL) {
                _exit(3);
            }

            free(n);
            free(big);
            _exit(0);
        }

        if(pid < 0) {
            FAIL("fork failed");
        }

        int status = 0;
        int waited = 0;

        for(;;) {
            pid_t r = waitpid(pid, &status, WNOHANG);

            if(r == pid) {
                break;
            }

            usleep(1000);

            if(++waited > CHILD_WAIT_MS) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                hung++;
                break;
            }
        }

        if(waited <= CHILD_WAIT_MS && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
            bad++;
        }
    }

    stop = 1;

    for(int i = 0; i < THREADS; i++) {
        pthread_join(t[i], NULL);
    }

    if(hung != 0 || bad != 0) {
        FAIL("%d children hung and %d crashed out of %d forks", hung, bad, iterations);
    }

    printf("fork_safety ok, %d children\n", iterations);
    return 0;
}
