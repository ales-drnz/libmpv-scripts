// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// prefetch_queue_test <mode> <fixtures> <tmpdir>: a.flac plays with b.flac
// opened ahead, and the playlist changes. The prefetch follows it, where it
// kept b open and opened the new entry only once a ended.
//   insert   c goes before b: c is ready while a plays, and b is closed
//   remove   a, b, c without b: c is ready and b is closed
//   last     a, b without b: prefetch-state idle and b closed
//   back     c goes before b and out again: b is ready again
//   failed   the next entry does not open, then b goes before it: b is ready
//   opening  the next entry is still opening, from slow_http.py (run.sh): c
//            goes before it and is ready within a second
//   keep     b is next, and the playlist changes after it: b stays open
//   held     playlist-next with b ready and its on_load held for 0.5 s: the
//            transition still takes the prefetch
//   reopen   a new open of b, ready, with its on_load held for 0.5 s: it takes
//            the prefetch, though it is another entry
//   reopening  a new open of the next entry, still opening from slow_http.py:
//            it loads (the prefetch it waited for was dropped, and it hung)
#include "mpv_test.h"

struct pq {
    mpv_handle *h;
    int loaded, prefetches;
    double hold, held_at; // seconds to hold the on_load hooks for
    uint64_t held;
};

static void pq_pump(struct pq *p)
{
    mpv_event *e = mpv_wait_event(p->h, 0.02);
    if (e->event_id == MPV_EVENT_FILE_LOADED)
        p->loaded++;
    if (e->event_id == MPV_EVENT_HOOK) {
        p->held = ((mpv_event_hook *)e->data)->id;
        p->held_at = mt_now();
    }
    if (e->event_id == MPV_EVENT_LOG_MESSAGE &&
        strstr(((mpv_event_log_message *)e->data)->text, "Prefetching: "))
        p->prefetches++;
    if (p->held && mt_now() - p->held_at >= p->hold) {
        mpv_hook_continue(p->h, p->held);
        p->held = 0;
    }
}

#define PQ_WAIT(p, secs, cond) mt_wait_until(secs, cond, pq_pump(p))

static int pq_is(struct pq *p, const char *want)
{
    char *v = mt_str(p->h, "prefetch-state");
    int ok = v && !strcmp(v, want);
    mpv_free(v);
    return ok;
}

static void check_state(struct pq *p, const char *want, const char *open, const char *closed)
{
    PQ_WAIT(p, 5, pq_is(p, want) && (!open || mt_fd_open(open)) &&
                  (!closed || !mt_fd_open(closed)));
    int64_t pos = -1;
    mt_int(p->h, "playlist-pos", &pos);
    mt_check(pq_is(p, want) && pos == 0, "prefetch-state %s while a plays", want);
    if (open)
        mt_check(mt_fd_open(open) > 0, "open: %s", strrchr(open, '/') + 1);
    if (closed)
        mt_check(mt_fd_open(closed) == 0, "closed: %s", strrchr(closed, '/') + 1);
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: prefetch_queue_test insert|remove|last|back|failed|opening|"
                "keep|held|reopen|reopening <fixtures> <tmpdir>\n");
        return 2;
    }
    const char *mode = argv[1];
    char a[1024], b[1024], c[1024], first[1024];
    snprintf(a, sizeof a, "%s/a.flac", argv[2]);
    snprintf(b, sizeof b, "%s/b.flac", argv[2]);
    snprintf(c, sizeof c, "%s/c.flac", argv[2]);
    int failed = !strcmp(mode, "failed"), reopening = !strcmp(mode, "reopening");
    int opening = reopening || !strcmp(mode, "opening");
    int reopen = !strcmp(mode, "reopen"), held = reopen || !strcmp(mode, "held");
    if (failed)
        snprintf(first, sizeof first, "%s/missing.flac", argv[3]);
    else if (opening)
        snprintf(first, sizeof first, "http://127.0.0.1:%s/b.flac",
                 getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    else
        snprintf(first, sizeof first, "%s", b);

    struct pq p = {.h = mt_create()};
    mpv_initialize(p.h);
    mpv_request_log_messages(p.h, "v");
    if (held)
        mpv_hook_add(p.h, 0, "on_load", 0);
    mt_cmd(p.h, "loadfile", a, NULL, NULL);
    mt_cmd(p.h, "loadfile", first, "append", NULL);
    if (!strcmp(mode, "remove"))
        mt_cmd(p.h, "loadfile", c, "append", NULL);
    const char *before = failed ? "failed" : opening ? "loading" : "ready";
    PQ_WAIT(&p, 20, p.loaded && pq_is(&p, before));
    mt_check(p.loaded && pq_is(&p, before), "the next entry is %s", before);

    if (!strcmp(mode, "insert")) {
        mt_cmd(p.h, "loadfile", c, "insert-next", NULL);
        check_state(&p, "ready", c, b);
    } else if (!strcmp(mode, "remove")) {
        mt_cmd(p.h, "playlist-remove", "1", NULL, NULL);
        check_state(&p, "ready", c, b);
    } else if (!strcmp(mode, "last")) {
        mt_cmd(p.h, "playlist-remove", "1", NULL, NULL);
        check_state(&p, "idle", NULL, b);
    } else if (!strcmp(mode, "back")) {
        mt_cmd(p.h, "loadfile", c, "insert-next", NULL);
        PQ_WAIT(&p, 5, mt_fd_open(c));
        mt_cmd(p.h, "playlist-remove", "1", NULL, NULL);
        check_state(&p, "ready", b, c);
    } else if (failed) {
        mt_cmd(p.h, "loadfile", b, "insert-next", NULL);
        check_state(&p, "ready", b, NULL);
    } else if (reopening) {
        mt_cmd(p.h, "loadfile", first, "replace", NULL);
        PQ_WAIT(&p, 20, p.loaded == 2);
        mt_check(p.loaded == 2 && mt_str_is(p.h, "prefetch-state", "used"),
                 "the next entry, opened by hand, plays from its prefetch");
    } else if (opening) {
        double t = mt_now();
        mt_cmd(p.h, "loadfile", c, "insert-next", NULL);
        check_state(&p, "ready", c, NULL);
        double took = mt_now() - t, most = mt_bound(1.0, 4.0);
        mt_check(took < most, "ready %.2f s after the change, within %.0f", took, most);
    } else if (!strcmp(mode, "keep")) {
        mt_cmd(p.h, "loadfile", c, "append", NULL);
        double t = mt_now();
        while (mt_now() - t < 0.7)
            pq_pump(&p);
        check_state(&p, "ready", b, c);
        mt_check(p.prefetches == 1, "one prefetch (%d)", p.prefetches);
    } else if (held) {
        p.hold = 0.5;
        if (reopen)
            mt_cmd(p.h, "loadfile", b, "replace", NULL);
        else
            mt_cmd(p.h, "playlist-next", NULL, NULL, NULL);
        PQ_WAIT(&p, 10, p.loaded == 2);
        mt_check(p.loaded == 2 && mt_str_is(p.h, "prefetch-state", "used"),
                 "b plays from its prefetch");
        mt_check(p.prefetches == 1, "one prefetch (%d)", p.prefetches);
    }
    mpv_terminate_destroy(p.h);
    return mt_result();
}
