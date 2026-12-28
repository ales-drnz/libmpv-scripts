// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// prefetch_start_test <mode> <fixtures> <tmpdir>: an entry with its own start
// or end opens ahead, and plays from its start. a2.flac (2 s) has no options
// of its own; b.flac follows from slow_http.py on $HTTP_PORT, at about three
// times the playback speed. In seek, both and noseek a waits, paused, for what
// the change needs to be in the cache of the prefetch.
//   seek     b has a start of 40 s, and the server has ranges: the prefetch
//            reads from there, and the change makes no seek of its own.
//   both     as seek, with the same start on both entries.
//   end      b has an end of 1 s: it opens ahead and stops there.
//   noseek   no ranges, as a transcode, and a start of 3 s: the cache holds
//            it at the change. On r35 b plays from zero.
//   late     no ranges and a start of 15 s, which the cache does not hold
//            yet at the change: b waits for it.
//   far      no ranges and a start of 58 s, too far to wait for: b plays from
//            zero, as with no prefetch, after the longest wait.
//   leave    far, and a stop during the wait: it does not hold the stop.
#include "playback_test.h"

static int low_level_seeks(mpv_handle *h)
{
    mpv_node n;
    if (mpv_get_property(h, "demuxer-cache-state", MPV_FORMAT_NODE, &n) < 0)
        return -1;
    mpv_node *v = pb_field(&n, "debug-low-level-seeks");
    int seeks = v ? (int)v->u.int64 : -1;
    mpv_free_node_contents(&n);
    return seeks;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s seek|both|end|noseek|late|far|leave <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1];
#define MODE(m) (!strcmp(mode, m))
    double start = MODE("seek") ? 40 : MODE("both") ? 0.6 : MODE("noseek") ? 3 :
                   MODE("late") ? 15 : MODE("end") ? 0 : 58;
    int far = MODE("far") || MODE("leave");
    char a[1024], b[1024], opt[64];
    snprintf(a, sizeof a, "%s/a2.flac", argv[2]);
    snprintf(b, sizeof b, "http://127.0.0.1:%s/b.flac",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    snprintf(opt, sizeof opt, MODE("end") ? "end=1" : "start=%f", start);

    mpv_handle *h = mt_create();
    mpv_set_option_string(h, "cache", "yes");
    mpv_initialize(h);
    mpv_hook_add(h, 0, "on_preloaded", 0);
    const char *l1[] = {"loadfile", a, "replace", "-1", MODE("both") ? opt : NULL, NULL};
    const char *l2[] = {"loadfile", b, "append", "-1", opt, NULL};
    int held = MODE("seek") || MODE("both") || MODE("noseek");
    mpv_set_property_string(h, "pause", held ? "yes" : "no");
    mpv_command(h, l1);
    mpv_command(h, l2);

    int ahead = -1; // the seeks of b before the player makes one
    int loaded = 0, ended = 0, restarted = 0, idle = 0;
    double t_loaded = 0, t0 = mt_now(), pos = -1, last = 0;
    while (mt_now() - t0 < mt_ceil(40)) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id == MPV_EVENT_HOOK) {
            if (loaded == 1)
                ahead = low_level_seeks(h);
            mpv_hook_continue(h, ((mpv_event_hook *)e->data)->id);
        }
        if (e->event_id == MPV_EVENT_FILE_LOADED && ++loaded == 2) {
            t_loaded = mt_now();
            mt_check(mt_str_is(h, "prefetch-state", "used"), "b opened ahead");
        }
        double cached = 0;
        if (held && loaded == 1 &&
            mt_double(h, "prefetch-cache-duration", &cached) >= 0 &&
            cached > (MODE("noseek") ? start : 0.5)) {
            held = 0;
            mpv_set_property_string(h, "pause", "no");
        }
        if (loaded == 2 && MODE("leave") && !ended && mt_now() - t_loaded > 1) {
            ended = 1;
            t_loaded = mt_now();
            mt_cmd(h, "stop", NULL, NULL, NULL);
        }
        if (e->event_id == MPV_EVENT_IDLE && loaded == 2) {
            idle = 1;
            break;
        }
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && loaded == 2 && !restarted) {
            restarted = 1;
            mt_double(h, "time-pos", &pos);
            printf("     b starts at %.3f, %.2f s after it loaded\n", pos, mt_now() - t_loaded);
            if (!MODE("end"))
                break;
        }
        if (restarted) {
            double p;
            if (mt_double(h, "time-pos", &p) >= 0)
                last = p;
        }
    }
    double wait = mt_now() - t_loaded;
    if (MODE("leave")) {
        mt_check(idle && wait < mt_bound(1, 5), "the stop ends the wait (%.2f s)", wait);
    } else if (MODE("end")) {
        mt_check(idle && last <= 1.05, "b stops at its end (last position %.3f)", last);
    } else {
        double want = far ? 0 : start;
        mt_check(restarted && pos >= want - 0.05 && pos < want + 0.3,
                 "b plays from %.1f s (%.3f)", want, pos);
        if (MODE("seek") || MODE("both"))
            mt_check(ahead == 1 && low_level_seeks(h) == 1,
                     "one seek of the demuxer, the prefetch's (%d, then %d)", ahead,
                     low_level_seeks(h));
        if (far)
            mt_check(wait > 8 && wait < mt_bound(13, 40), "after the longest wait (%.1f s)", wait);
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
