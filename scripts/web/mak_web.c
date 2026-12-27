/* Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
 * All rights reserved.
 * Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
 *
 * mak_web.c: the C side of the web module (scripts/build_libmpv_web.sh).
 *
 * - One thread per lavfi graph. av_cpu_count() reads hardwareConcurrency,
 *   and every lavfi filter of mpv's af chain is a graph of its own with a
 *   slice pool that size: 16 workers per filter on a desktop, each one a Web
 *   Worker. The decoders already run on one thread (ad_lavc).
 * - The wakeup bridge. mpv calls the wakeup callback from any of its threads
 *   with its wakeup lock held; the bridge posts one task to the main thread,
 *   which calls Module.onMpvWakeup(handle) to drain mpv_wait_event(h, 0).
 *   A flag per handle keeps at most one task queued; it is cleared before
 *   the JS side drains, so a wakeup during the drain queues the next one.
 * - The layout of the client API structs on wasm32, for the JS decoder.
 * - The calls that wait for the core, on a thread of their own.
 * - The version of what a client of the module relies on, MAK_WEB_ABI.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>

#include <emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <libavutil/cpu.h>
#include <mpv/client.h>

/* Bumped when a client of the module has to change with it: an export
 * removed or changed, the layout table below, the wakeup bridge, the API of
 * Module.makWebAudio or the makblob:// scheme. build_libmpv_web.sh writes
 * it into build_web.json, and the manifest lists it. */
#define MAK_WEB_ABI 4

__attribute__((constructor)) static void mak_web_one_cpu(void)
{
    av_cpu_force_count(1);
}

struct mak_web_wakeup {
    mpv_handle *handle;
    atomic_int queued;
    int detached;
};

EM_JS(void, mak_web_js_wakeup, (mpv_handle *handle), {
    const f = Module['onMpvWakeup'];
    if (f) f(handle);
});

/* Main thread. */
static void mak_web_wakeup_main(void *arg)
{
    struct mak_web_wakeup *w = arg;
    atomic_store(&w->queued, 0);
    if (w->detached) {
        free(w);
        return;
    }
    mak_web_js_wakeup(w->handle);
}

/* Any mpv thread, wakeup lock held: never blocks. */
static void mak_web_wakeup_cb(void *arg)
{
    struct mak_web_wakeup *w = arg;
    if (atomic_exchange(&w->queued, 1))
        return;
    if (!emscripten_proxy_async(emscripten_proxy_get_system_queue(),
                                emscripten_main_runtime_thread_id(),
                                mak_web_wakeup_main, w))
        atomic_store(&w->queued, 0);
}

/* Main thread. Returns the bridge to pass to mak_web_wakeup_detach. */
EMSCRIPTEN_KEEPALIVE struct mak_web_wakeup *mak_web_wakeup_attach(mpv_handle *h)
{
    struct mak_web_wakeup *w = calloc(1, sizeof(*w));
    if (!w)
        return NULL;
    w->handle = h;
    mpv_set_wakeup_callback(h, mak_web_wakeup_cb, w);
    return w;
}

/* Main thread, before mpv_terminate_destroy. Once mpv_set_wakeup_callback
 * returns no callback runs; a task already queued frees the bridge. */
EMSCRIPTEN_KEEPALIVE void mak_web_wakeup_detach(struct mak_web_wakeup *w)
{
    if (!w)
        return;
    mpv_set_wakeup_callback(w->handle, NULL, NULL);
    if (atomic_load(&w->queued))
        w->detached = 1;
    else
        free(w);
}

/* The calls that wait for other threads of a core. A thread made while no
 * worker of the pool is free starts only once the main thread runs its event
 * loop, so one of these calls made there would wait for good, with the page.
 * Each runs on a thread of its own, and Module.onMakWebCall(handle, result)
 * says on the main thread that it ended. */
enum mak_web_call_kind {
    MAK_WEB_STARTED = 0,        /* the thread of the core runs: call it after
                                 * mpv_create, before any option */
    MAK_WEB_INITIALIZE = 1,     /* mpv_initialize; the result is its */
    MAK_WEB_DESTROY = 2,        /* mpv_destroy of [reads], when it has one,
                                 * then mpv_terminate_destroy */
};

struct mak_web_call {
    int kind, result;
    mpv_handle *handle, *reads;
};

EM_JS(void, mak_web_js_call, (mpv_handle *handle, int result), {
    const f = Module['onMakWebCall'];
    if (f) f(handle, result);
});

/* Main thread. */
static void mak_web_call_main(void *arg)
{
    struct mak_web_call c = *(struct mak_web_call *)arg;
    free(arg);
    mak_web_js_call(c.handle, c.result);
}

static void *mak_web_call_thread(void *arg)
{
    struct mak_web_call *c = arg;
    if (c->kind == MAK_WEB_STARTED) {
        /* No such option: it takes the lock the thread of the core gives. */
        mpv_set_option_string(c->handle, "", "");
    } else if (c->kind == MAK_WEB_INITIALIZE) {
        c->result = mpv_initialize(c->handle);
    } else {
        if (c->reads)
            mpv_destroy(c->reads);
        mpv_terminate_destroy(c->handle);
    }
    emscripten_proxy_async(emscripten_proxy_get_system_queue(),
                           emscripten_main_runtime_thread_id(),
                           mak_web_call_main, c);
    return NULL;
}

/* Main thread. One call at a time for each handle, which nothing else uses
 * meanwhile. Returns 0, or -1 when no thread could be made. */
EMSCRIPTEN_KEEPALIVE int mak_web_call(int kind, mpv_handle *handle,
                                      mpv_handle *reads)
{
    struct mak_web_call *c = calloc(1, sizeof(*c));
    if (!c)
        return -1;
    c->kind = kind;
    c->handle = handle;
    c->reads = reads;
    pthread_t thread;
    if (pthread_create(&thread, NULL, mak_web_call_thread, c)) {
        free(c);
        return -1;
    }
    pthread_detach(thread);
    return 0;
}

/* MAK_WEB_ABI: a client checks it before any other call. */
EMSCRIPTEN_KEEPALIVE int mak_web_abi_version(void)
{
    return MAK_WEB_ABI;
}

/* The seven fields patch_read_error.py adds at the end of mpv_event_end_file
 * (four up to ABI 2).
 * build_libmpv_web.sh defines MAK_WEB_READ_ERROR when the archive has the
 * patch; without it the table gives 0 for each, where no field can sit. */
#ifdef MAK_WEB_READ_ERROR
#define MAK_WEB_END_FILE_READ_ERROR offsetof(mpv_event_end_file, mak_read_error)
#define MAK_WEB_END_FILE_SKIPPED offsetof(mpv_event_end_file, mak_skipped_segments)
#define MAK_WEB_END_FILE_DURATION offsetof(mpv_event_end_file, mak_duration)
#define MAK_WEB_END_FILE_POSITION offsetof(mpv_event_end_file, mak_position)
#define MAK_WEB_END_FILE_OPEN_CAUSE offsetof(mpv_event_end_file, mak_open_cause)
#define MAK_WEB_END_FILE_OPEN_ERROR offsetof(mpv_event_end_file, mak_open_error)
#define MAK_WEB_END_FILE_OPEN_RETRY offsetof(mpv_event_end_file, mak_open_retry_after)
#else
#define MAK_WEB_END_FILE_READ_ERROR 0
#define MAK_WEB_END_FILE_SKIPPED 0
#define MAK_WEB_END_FILE_DURATION 0
#define MAK_WEB_END_FILE_POSITION 0
#define MAK_WEB_END_FILE_OPEN_CAUSE 0
#define MAK_WEB_END_FILE_OPEN_ERROR 0
#define MAK_WEB_END_FILE_OPEN_RETRY 0
#endif

/* sizeof and offsetof of the structs the JS side reads, in this order. The
 * glue compares them with its own table at start. */
EMSCRIPTEN_KEEPALIVE const int *mak_web_layout(void)
{
    static const int t[] = {
        sizeof(mpv_node), offsetof(mpv_node, format),
        sizeof(mpv_node_list), offsetof(mpv_node_list, values),
        offsetof(mpv_node_list, keys),
        sizeof(mpv_byte_array), offsetof(mpv_byte_array, size),
        sizeof(mpv_event), offsetof(mpv_event, error),
        offsetof(mpv_event, reply_userdata), offsetof(mpv_event, data),
        sizeof(mpv_event_property), offsetof(mpv_event_property, format),
        offsetof(mpv_event_property, data),
        sizeof(mpv_event_log_message), offsetof(mpv_event_log_message, text),
        offsetof(mpv_event_log_message, log_level),
        sizeof(mpv_event_end_file), offsetof(mpv_event_end_file, error),
        offsetof(mpv_event_end_file, playlist_entry_id),
        offsetof(mpv_event_end_file, playlist_insert_id),
        offsetof(mpv_event_end_file, playlist_insert_num_entries),
        MAK_WEB_END_FILE_READ_ERROR, MAK_WEB_END_FILE_SKIPPED,
        MAK_WEB_END_FILE_DURATION, MAK_WEB_END_FILE_POSITION,
        MAK_WEB_END_FILE_OPEN_CAUSE, MAK_WEB_END_FILE_OPEN_ERROR,
        MAK_WEB_END_FILE_OPEN_RETRY,
        sizeof(mpv_event_hook), offsetof(mpv_event_hook, id),
        -1,
    };
    return t;
}
