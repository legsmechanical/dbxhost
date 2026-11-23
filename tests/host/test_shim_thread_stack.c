/* The default thread stack is lowered in the host process, and only there. */
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include "shim_thread.h"

#ifdef __linux__
static void *noop(void *a) { return a; }

/* glibc may report the block with or without its guard page(s) */
static int about(size_t got, size_t want)
{
    return got + 65536 >= want && got <= want + 65536;
}

static size_t created_stack(const pthread_attr_t *want)
{
    pthread_t t;
    pthread_attr_t got;
    size_t sz = 0;
    assert(pthread_create(&t, want, noop, NULL) == 0);
    /* the attributes of a live thread: join only after reading them */
    assert(pthread_getattr_np(t, &got) == 0);
    assert(pthread_attr_getstacksize(&got, &sz) == 0);
    pthread_attr_destroy(&got);
    pthread_join(t, NULL);
    return sz;
}
#endif

int main(void)
{
    assert(!shim_cap_default_thread_stack(NULL));
    assert(!shim_cap_default_thread_stack("schwung-testd"));
#ifdef __linux__
    {
        /* Read the default rather than start a thread: glibc would cache that
         * larger stack and hand it to the next thread, whatever the default. */
        pthread_attr_t dflt;
        size_t before = 0;
        assert(pthread_getattr_default_np(&dflt) == 0);
        assert(pthread_attr_getstacksize(&dflt, &before) == 0);
        pthread_attr_destroy(&dflt);
        assert(!about(before, SHIM_THREAD_STACK_BYTES));     /* the refusals above changed nothing */

        assert(shim_cap_default_thread_stack(SHIM_HOST_PROCESS));
        {
            size_t now = created_stack(NULL);
            printf("  default %zu -> %zu bytes\n", before, now);
            assert(about(now, SHIM_THREAD_STACK_BYTES));
        }

        pthread_attr_t own;
        pthread_attr_init(&own);
        pthread_attr_setstacksize(&own, 4 * 1024 * 1024);
        assert(about(created_stack(&own), 4 * 1024 * 1024));  /* a thread's own size stands */
        pthread_attr_destroy(&own);
    }
    printf("PASS: default thread stack\n");
#else
    printf("SKIP: default thread stack needs glibc; run scripts/test-linux.sh\n");
#endif
    return 0;
}
