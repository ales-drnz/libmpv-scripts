// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// loudness_lock_test: white-box test of audio/mak_loudness.c (F75), which
// run.sh builds from the patched tree with the stubs below. A coordinator
// thread marks the loudness failed exactly while the core gives the result
// up: it turns the loudness off (off), or cancels the analysis and marks it
// failed itself, then takes a late result (cancel). The test lock holds the
// thread only before it takes the mutex, until the core is done: with the
// flag or the cancel checked outside the lock, the late state lands on top
// of the core's. The two threads hand over through flags, not sleeps; each
// wait has a ceiling scaled as mpv_test.h's rule 1 says.
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "osdep/threads.h"

static _Thread_local int an_slow_lock;
static atomic_int an_held, an_go;

// Waits until *flag is set, up to 5 s times MAK_TIME_SCALE; 1 if it was.
static int an_until(atomic_int *flag)
{
    const char *s = getenv("MAK_TIME_SCALE");
    double scale = s && atof(s) > 1 ? atof(s) : 1;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (!atomic_load(flag)) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        if (t.tv_sec - t0.tv_sec + (t.tv_nsec - t0.tv_nsec) / 1e9 > 5 * scale)
            return 0;
        usleep(1000);
    }
    return 1;
}

static int an_lock(pthread_mutex_t *m)
{
    if (an_slow_lock) {
        atomic_store(&an_held, 1);
        an_until(&an_go);
    }
    return pthread_mutex_lock(m);
}

#undef mp_mutex_lock
#define mp_mutex_lock(m) an_lock(m)

#include "audio/mak_loudness.c"
#include "audio/mak_loudness_meter.c"

// What the loudness takes from the waveform and the analysis, stubbed.
atomic_bool mak_analysis_exiting;
static struct mak_core core;
static struct mak_analysis one;
struct mak_analysis *mak_analysis_current(struct mak_core *c)
{
    (void)c;
    return &one;
}
double mak_waveform_decode_fraction(struct mak_analysis *an)
{
    (void)an;
    return 0;
}

static void *late(void *p)
{
    an_slow_lock = 1;
    if (p)
        mak_loudness_mark_unavailable(&one);
    else
        mak_loudness_mark_failed(&one);
    return NULL;
}

int main(void)
{
    int fails = 0;
    mp_mutex_init(&one.loud_lock);
    for (int round = 0; round < 6; round++) {
        bool cancel = round % 2;
        atomic_store(&one.cancelled, false);
        atomic_store(&an_held, 0);
        atomic_store(&an_go, 0);
        mak_loudness_set_enabled(&core, true);
        mak_loudness_mark_scanning(&one);
        pthread_t t;
        pthread_create(&t, NULL, late, cancel ? &one : NULL);
        int held = an_until(&an_held);  // the thread is in its lock
        if (cancel) {
            atomic_store(&one.cancelled, true);
            mak_loudness_cancelled(&one);
        } else {
            mak_loudness_set_enabled(&core, false);
        }
        atomic_store(&an_go, 1);        // the thread takes the mutex
        pthread_join(t, NULL);
        const char *what = cancel ? "cancel" : "off";
        if (!held) {
            printf("FAIL %s: the thread never reached its lock\n", what);
            fails++;
            continue;
        }
        bool kept = one.loud.state == (cancel ? MAK_LOUD_FAILED : MAK_LOUD_IDLE);
        printf("%s %s: the core's state %s\n", kept ? "ok  " : "FAIL", what,
               kept ? "stays" : "lost to the late one");
        fails += !kept;
    }
    printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
    return fails ? 1 : 0;
}
