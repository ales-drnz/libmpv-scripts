// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// keep_open_park_test <mode> <fixtures> <tmpdir>: the park of keep-open
// apart from a pause of the client in the gapless tail
// (patch_keep_open_park.py). start=1,end=2 of sine60 with keep-open, in
// real time on the null output, whose queue and device hold the tail
// once eof-reached is yes.
//   pause    pause in the tail: the pause returns at once (r22: it drained
//            the output first, about the length of the tail), the position
//            stays short of the end, keep-open-parked stays no; a resume
//            plays the tail, then keep-open parks at 2 with it yes
//   park     playing to the end parks with keep-open-parked yes, and a
//            seek back leaves it no
//   nopause  keep-open-pause=no: no park, keep-open-parked stays no
//   stop     a stop at the park leaves it: idle, keep-open-parked is no
//   unload   keep-open=no: a pause in an on_unload hook, the file ended
//            with the tail still playing, plays the tail before the
//            output closes (r22: it paused at once, and the idle core
//            closed the paused output with the tail in it)
//   afterend the same in an on_after_end_file hook
//   seekend  seeks while parked: to 10 ms before the end it is no park
//            until a resume plays them; to the end itself, paused with
//            nothing to play, keep-open-parked is yes again (r22 before:
//            a seek in pause never parked again), also after a pause in the
//            middle, whose device delay the seek dropped
//   position the park is at the end from its first moment: the untimed
//            output takes the last samples while the core is between its
//            position and the park, and the park read the position before
//            them until the next pass of the core (r30: some of 2000)
#include "playback_test.h"

// Pumps until [name] reads [want], for up to [secs] (a ceiling, mt_ceil).
// Returns whether it did.
static int wait_str(mpv_handle *h, const char *name, const char *want,
                    double secs, struct pb_ev *ev)
{
    // Quiet until the last read, which prints a mismatch.
    double t0 = mt_now();
    while (mt_now() - t0 < mt_ceil(secs)) {
        char *v = mt_str(h, name);
        int ok = v && !strcmp(v, want);
        mpv_free(v);
        if (ok)
            return 1;
        pb_pump(h, 2, ev);
    }
    return mt_str_is(h, name, want);
}

// Seeks to [to] and waits until playback restarts there. Returns whether it
// did: from then on, a park is a new one. Its "no" in between cannot be
// polled for: the core parks again as soon as it finds nothing to play.
static int seek_restarts(mpv_handle *h, const char *to, struct pb_ev *ev)
{
    pb_pump(h, 0, ev);
    mt_cmd(h, "seek", to, "absolute", NULL);
    double t0 = mt_now();
    int sought = 0;
    while (mt_now() - t0 < mt_ceil(2)) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id == MPV_EVENT_SEEK)
            sought = 1;
        if (sought && e->event_id == MPV_EVENT_PLAYBACK_RESTART)
            return 1;
    }
    return 0;
}

// keep-open=no, the file ends with the tail playing and [hook] runs: a
// pause there, then the core goes idle. The tail plays before the output
// closes: idle comes no sooner than the tail took to play.
static void ended_pause(mpv_handle *h, const char *hook, double end)
{
    mpv_hook_add(h, 1, hook, 0);
    // pos and when the core last moved it: time-pos moves once a pass of
    // the core, which valgrind makes slow, while the output plays on.
    double pos = -1, moved = 0, t0 = mt_now();
    uint64_t id = 0;
    while (!id && mt_now() - t0 < mt_ceil(10)) {
        double now = -1;
        if (mt_double(h, "time-pos", &now) >= 0 && now != pos) {
            pos = now;
            moved = mt_now();
        }
        mpv_event *e = mpv_wait_event(h, 0.002);
        if (e->event_id == MPV_EVENT_HOOK)
            id = ((mpv_event_hook *)e->data)->id;
    }
    mt_check(id != 0, "the %s hook ran", hook);
    double hooked = mt_now();
    // The tail the output still had to play at the hook: past pos, it
    // played on for the time since the core last moved it.
    double tail = end - pos - (hooked - moved);
    mt_check(tail > 0.1, "the tail plays when the file ends (%.3f s)", tail);
    mpv_set_property_string(h, "pause", "yes");
    mpv_hook_continue(h, id);
    struct pb_ev ev = {.end_reason = -1};
    mt_check(wait_str(h, "idle-active", "yes", 5, &ev), "idle at the end");
    double took = mt_now() - hooked;
    mt_check(took > tail - 0.1,
             "the tail played before the output closed (%.3f s, tail %.3f s)",
             took, tail);
}

// Plays the file of the command [a] to its park again and again for [secs], and reads
// time-pos as soon as the core is parked. Returns how many parks were short
// of [end], out of [*parks].
static int short_parks(mpv_handle *h, const char **a, double end, double secs,
                       int *parks)
{
    int wrong = 0;
    double t0 = mt_now();
    mpv_observe_property(h, 1, "keep-open-parked", MPV_FORMAT_FLAG);
    while (mt_now() - t0 < secs) {
        // Out of the park first: an unpause there parks again, and its pause
        // would hold the next file.
        mt_cmd(h, "stop", NULL, NULL, NULL);
        mpv_set_property_string(h, "pause", "no");
        mpv_command(h, a);
        int loaded = 0;
        for (double t1 = mt_now(); mt_now() - t1 < mt_ceil(5);) {
            mpv_event *e = mpv_wait_event(h, 0.1);
            if (e->event_id == MPV_EVENT_START_FILE)
                loaded = 1;
            int parked = 0;
            mpv_get_property(h, "keep-open-parked", MPV_FORMAT_FLAG, &parked);
            if (!loaded || !parked)
                continue;
            double pos = -1;
            mt_double(h, "time-pos", &pos);
            ++*parks;
            if (pos < end - 0.005 && ++wrong <= 3)
                printf("parked at %.6f of %.0f\n", pos, end);
            break;
        }
    }
    return wrong;
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *fx = argv[2];
    int m_pause = !strcmp(mode, "pause"), m_park = !strcmp(mode, "park"),
        m_nopause = !strcmp(mode, "nopause"), m_stop = !strcmp(mode, "stop"),
        m_unload = !strcmp(mode, "unload"), m_afterend = !strcmp(mode, "afterend"),
        m_seekend = !strcmp(mode, "seekend"),
        m_position = !strcmp(mode, "position");
    if (!(m_pause || m_park || m_nopause || m_stop || m_unload || m_afterend ||
          m_seekend || m_position)) {
        printf("unknown mode %s\n", mode);
        return 2;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/sine60.flac", fx);

    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "keep-open", m_unload || m_afterend ? "no" : "yes");
    mpv_set_option_string(h, "idle", "yes");
    if (m_nopause)
        mpv_set_option_string(h, "keep-open-pause", "no");
    if (m_position)
        mpv_set_option_string(h, "ao-null-untimed", "yes");
    if (mpv_initialize(h) < 0)
        return 2;
    struct pb_ev ev = {.end_reason = -1};
    mt_check(mt_str_is(h, "keep-open-parked", "no"),
             "keep-open-parked is a property, no before a file");
    const char *a[] = {"loadfile", path, "replace", "-1", "start=1,end=2", NULL};
    const double end = 2;
    if (m_position) {
        // Whole: the frames of a start and end cut differ.
        snprintf(path, sizeof path, "%s/sine1.flac", fx);
        a[4] = NULL;
        int parks = 0, wrong = short_parks(h, a, 1, 20, &parks);
        mt_check(parks > 100 && !wrong, "every park is at the end "
                 "(%d of %d short of it)", wrong, parks);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    mpv_command(h, a);

    if (m_unload || m_afterend) {
        ended_pause(h, m_unload ? "on_unload" : "on_after_end_file", end);
    } else if (m_pause) {
        mt_check(wait_str(h, "eof-reached", "yes", 10, &ev),
                 "eof-reached with the tail still playing");
        mt_check(mt_str_is(h, "pause", "no"), "not paused yet in the tail");
        double t0 = mt_now();
        mpv_set_property_string(h, "pause", "yes");
        double took = mt_now() - t0;
        // r22 drained the tail first, about 0.35 s here. Under valgrind the
        // call itself took 0.005 s unloaded: 0.15 s still fails a drain.
        double at_once = mt_bound(0.05, 0.15);
        mt_check(took < at_once, "the pause in the tail returns at once "
                 "(%.3f s, under %.2f s)", took, at_once);
        // The next pass of the core settles time-pos on the delay the
        // output froze at the pause (a few ms), then it stays: wait until
        // it reads the same across 100 ms.
        double pos = -1, prev = -2;
        mt_double(h, "time-pos", &pos);
        mt_wait_until(1, pos == prev, (prev = pos, pb_pump(h, 100, &ev),
                                       mt_double(h, "time-pos", &pos)));
        mt_check(pos < end - 0.02, "paused short of the end (%.3f of %.0f)",
                 pos, end);
        pb_pump(h, 400, &ev);
        double still = -1;
        mt_double(h, "time-pos", &still);
        mt_check(still == pos, "the position stays while paused (%.3f, %.3f)",
                 pos, still);
        mt_check(mt_str_is(h, "keep-open-parked", "no"),
                 "a pause in the tail is no park");
        mpv_set_property_string(h, "pause", "no");
        mt_check(wait_str(h, "keep-open-parked", "yes", 5, &ev),
                 "the resume plays the tail, then keep-open parks");
        mt_check(mt_str_is(h, "pause", "yes"), "paused by the park");
        mt_double(h, "time-pos", &pos);
        mt_check(pos > end - 0.005, "parked at the end (%.6f)", pos);
    } else if (m_seekend) {
        mt_check(wait_str(h, "keep-open-parked", "yes", 10, &ev),
                 "playing to the end parks");
        // 10 ms before the end: they wait for the resume, no park.
        mt_cmd(h, "seek", "1.99", "absolute", NULL);
        mt_check(wait_str(h, "keep-open-parked", "no", 2, &ev),
                 "the seek leaves the park");
        pb_pump(h, 500, &ev);
        mt_check(mt_str_is(h, "keep-open-parked", "no") &&
                 mt_str_is(h, "pause", "yes"),
                 "paused with 10 ms left is no park");
        mpv_set_property_string(h, "pause", "no");
        mt_check(wait_str(h, "keep-open-parked", "yes", 3, &ev),
                 "the resume plays them, then keep-open parks");
        // To the end itself: nothing left, a park again while paused.
        mt_check(seek_restarts(h, "2", &ev), "the seek to the end is made");
        mt_check(wait_str(h, "keep-open-parked", "yes", 3, &ev),
                 "landed on the end, paused, it parks again");
        mt_check(mt_str_is(h, "pause", "yes"), "still paused");
        // A pause in the middle, with the device holding audio, then a seek
        // to the end: the seek dropped what the device held, a park again.
        mt_cmd(h, "seek", "1", "absolute", NULL);
        mpv_set_property_string(h, "pause", "no");
        double at = -1;
        mt_wait_until(3, mt_double(h, "time-pos", &at) >= 0 && at >= 1.2 &&
                         at < 1.9, pb_pump(h, 10, &ev));
        mt_check(at >= 1.2 && at < 1.9, "playing in the middle (%.3f)", at);
        mpv_set_property_string(h, "pause", "yes");
        pb_pump(h, 100, &ev);
        mt_check(mt_str_is(h, "keep-open-parked", "no"), "paused in the middle");
        mt_cmd(h, "seek", "2", "absolute", NULL);
        mt_check(wait_str(h, "keep-open-parked", "yes", 3, &ev),
                 "paused in the middle, then a seek to the end, a park");
    } else if (m_stop) {
        mt_check(wait_str(h, "keep-open-parked", "yes", 10, &ev),
                 "playing to the end parks");
        mt_cmd(h, "stop", NULL, NULL, NULL);
        mt_check(wait_str(h, "idle-active", "yes", 5, &ev), "idle after stop");
        // idle-active is yes once the stop is asked (stop_play), before
        // terminate_playback() closes the file; its end-file comes after.
        mt_wait_until(5, ev.end_files, pb_pump(h, 5, &ev));
        mt_check(ev.end_files >= 1, "the file closed (%d)", ev.end_files);
        mt_check(mt_str_is(h, "keep-open-parked", "no"),
                 "a stop at the park leaves it");
    } else if (m_park) {
        mt_check(wait_str(h, "keep-open-parked", "yes", 10, &ev),
                 "playing to the end parks");
        mt_check(mt_str_is(h, "pause", "yes") &&
                 mt_str_is(h, "eof-reached", "yes"),
                 "the park is paused at eof");
        mt_cmd(h, "seek", "1", "absolute", NULL);
        mt_check(wait_str(h, "keep-open-parked", "no", 2, &ev),
                 "a seek back leaves the park");
    } else {
        mt_check(wait_str(h, "eof-reached", "yes", 10, &ev), "eof reached");
        pb_pump(h, 1000, &ev);
        mt_check(mt_str_is(h, "pause", "no"), "no pause without keep-open-pause");
        mt_check(mt_str_is(h, "keep-open-parked", "no"),
                 "no park without keep-open-pause");
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
