// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// gapless_tail_test <mode> <fixtures> <tmpdir>: an output underrun in the
// gapless tail (patch_gapless_tail.py). ao-null-speed=5 drains the null
// device five times faster than real time, so buffer.c's thread, which
// wakes every quarter of the device buffer, finds it empty each time: an
// underrun on every pass, made deterministic. While the file plays mpv
// recovers it; once gapless set STATUS_EOF it did not, and keep-open
// parked with the tail queued: time-pos 1.789 for an end of 2.
//   park       start=1,end=2 of sine60, keep-open: parks at 2 (red on r20)
//   gyes       the same with gapless-audio=yes (red on r20)
//   last       two entries (end=1; start=3,end=4): the second parks at 4
//              (red on r20)
//   idle       the same two entries without keep-open: the tail is drained
//              before the output closes (sanity: green on r20 as well,
//              ao_null drains whatever it still plays)
//   nogapless  gapless-audio=no parks at 2 (control, green on r20)
//   realtime   ao-null-speed=1 parks at 2 (control, green on r20)
//   pull       a pull output (ao=sdl on SDL's dummy driver, which takes
//              a buffer every period in real time) parks at 2. buffer.c
//              stops a pull output once its callback read the last sample,
//              while the device still holds about two periods: keep-open
//              parked then, with time-pos 0.17 s short of the end, and the
//              pause flushed that tail (red on r21)
//   tap        audio-tap-frames in the tail, in real time: each slice ends
//              where the output plays, not at the end of the track (red on
//              r31, where a spectrum of a stage jumped 0.4 s ahead)
//   start      two entries in real time, the second with start=: the end of
//              the first is heard, so the two last 2 s (patch_entry_tail.py;
//              red on r32: 1.7 s, the seek emptied the output)
//   failed     the second entry is a missing file: the first still lasts 1 s
//              (red on r32: 0.7 s)
//   failedstop, failedpause, failedload, failedquit  the entries of failed,
//              and as the second one failed a stop, a pause, a new file or
//              the end of the player: each answers at once and cuts the end
//              of the first (the commands waited for it, 0.23 s, when idle
//              drained it)
//   startpos   the same two entries: the position of the second never reads
//              under its start, not even while the end of the first plays
//              (2.7 before the entry held it at its start)
//   paused     a seek in pause to 0.5 s from the end, which the output holds
//              whole: the file does not end before the resume, and that 0.5 s
//              is heard (red on r37: it ended in pause, and the output closed)
//   pausednext the same with another entry after it: the player stays in the
//              first (red on r37: it went to the second in pause)
//   skip       playlist-next in the first entry of start leaves it at once
//              (control)
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

// Pumps until eof-reached and pause are both yes (the keep-open park) or
// idle-active is yes, for up to 10 s (a ceiling, mt_ceil). Returns 1 at the
// park, 2 at idle.
static int wait_end(mpv_handle *h, struct pb_ev *ev)
{
    double t0 = mt_now();
    while (mt_now() - t0 < mt_ceil(10)) {
        pb_pump(h, 5, ev);
        char *e = mt_str(h, "eof-reached"), *p = mt_str(h, "pause"),
             *i = mt_str(h, "idle-active");
        int park = e && p && !strcmp(e, "yes") && !strcmp(p, "yes");
        int idle = i && !strcmp(i, "yes");
        mpv_free(e);
        mpv_free(p);
        mpv_free(i);
        if (park)
            return 1;
        if (idle)
            return 2;
    }
    return 0;
}

// The end of the slice of audio-tap-frames, before the stage t, in seconds;
// -1 without one.
static double tap_end(mpv_handle *h)
{
    mpv_node root;
    double end = -1;
    if (mpv_get_property(h, "audio-tap-frames", MPV_FORMAT_NODE, &root) < 0)
        return end;
    mpv_node *n = &root;
    const char *path[] = {"t", "pre", "pts_ns"};
    for (int i = 0; i < 3 && n; i++) {
        mpv_node *next = NULL;
        for (int k = 0; n->format == MPV_FORMAT_NODE_MAP && k < n->u.list->num; k++) {
            if (!strcmp(n->u.list->keys[k], path[i]))
                next = &n->u.list->values[k];
        }
        n = next;
    }
    if (n && n->format == MPV_FORMAT_INT64)
        end = n->u.int64 / 1e9;
    mpv_free_node_contents(&root);
    return end;
}

// Reads the tap from the EOF of the decoder to the park: the slices walk to
// the end with the output, about 0.3 s, and do not start there. No property
// says where the output is by then: audio-pts is unavailable after the EOF,
// and time-pos is the one of the last pass of the playloop.
static void check_tap(mpv_handle *h, struct pb_ev *ev, double end)
{
    mt_wait_until(10, mt_str_is(h, "eof-reached", "yes"), pb_pump(h, 5, ev));
    double first = -1, last = -1, t0 = mt_now();
    int steps = 0, back = 0;
    while (mt_str_is(h, "pause", "no") && mt_now() - t0 < mt_ceil(5)) {
        double slice = tap_end(h);
        if (first < 0)
            first = slice;
        steps += slice > last && last >= 0;
        back += slice < last;
        last = slice;
        pb_pump(h, 10, ev);
    }
    mt_check(!back, "no slice goes back (%d)", back);
    if (mt_real_time("the slices of the tail")) {
        mt_check(first > 0 && first < end - 0.1,
                 "the first slice of the tail ends at %.3f, before %.0f", first, end);
        mt_check(steps >= 5, "the slices walk to the end (%d steps, to %.3f)",
                 steps, last);
    }
}

static int output_open(mpv_handle *h)
{
    char *ao = mt_str(h, "current-ao");
    mpv_free(ao);
    return ao != NULL;
}

// What the client asks while the end of the first entry plays, after the
// second did not open. Leaves the player gone in the mode quit.
static void check_command(mpv_handle *h, struct pb_ev *ev, const char *what, const char *path)
{
    mt_wait_until(10, ev->end_files >= 2, pb_pump(h, 0, ev));
    int real = mt_real_time("the answer");
    double t0 = mt_now();
    if (!strcmp(what, "stop"))
        mt_cmd(h, "stop", NULL, NULL, NULL);
    else if (!strcmp(what, "pause"))
        mpv_set_property_string(h, "pause", "yes");
    else if (!strcmp(what, "load"))
        mt_cmd(h, "loadfile", path, NULL, NULL);
    else
        mpv_terminate_destroy(h);
    double took = mt_now() - t0;
    if (real)
        mt_check(took < 0.1, "%s answers in %.3f s", what, took);
    if (!strcmp(what, "quit"))
        return;
    if (!strcmp(what, "load")) {
        mt_wait_until(5, ev->loaded >= 2, pb_pump(h, 1, ev));
        took = mt_now() - t0;
        if (real)
            mt_check(took < 0.15, "the new file is loaded in %.3f s", took);
        mt_wait_until(5, mt_str_is(h, "core-idle", "no"), pb_pump(h, 1, ev));
        mt_check(mt_str_is(h, "core-idle", "no"), "and plays");
    } else {
        mt_wait_until(5, !output_open(h), pb_pump(h, 1, ev));
        took = mt_now() - t0;
        if (real)
            mt_check(took < 0.1, "the output closes in %.3f s", took);
    }
    mpv_terminate_destroy(h);
}

// The time from the start of the first entry to idle, in real time: never
// under the time of the music, unless some of it was dropped.
static void check_time(mpv_handle *h, struct pb_ev *ev, double want, int skip)
{
    mt_wait_until(10, mt_str_is(h, "core-idle", "no"), pb_pump(h, 1, ev));
    double t0 = mt_now();
    if (skip) {
        pb_pump(h, 300, ev);
        mt_cmd(h, "playlist-next", NULL, NULL, NULL);
    }
    mt_check(wait_end(h, ev) == 2, "the playlist ended in idle");
    // The output closes once it played what it holds.
    if (!skip)
        mt_wait_until(5, !output_open(h), pb_pump(h, 1, ev));
    double took = mt_now() - t0;
    if (!skip)
        mt_check(took > want - 0.05, "%.3f s for %.3f s of music", took, want);
    else if (mt_real_time("the skip"))
        mt_check(took < want + 0.25, "%.3f s, %.3f after the skip at 0.3", took, want);
}

// A seek in pause to 1.5 of an entry that ends at 2. [next]: a second of
// another entry after it. ao_pcm takes all it gets at once: what it wrote is
// what was heard.
static void check_paused(mpv_handle *h, struct pb_ev *ev, const char *out, int next)
{
    pb_restarted(h);
    mt_cmd(h, "seek", "1.5", "absolute+exact", NULL);
    pb_restarted(h);
    pb_pump(h, 500, ev);
    int64_t entry = -1;
    mt_int(h, "playlist-pos", &entry);
    mt_check(!ev->end_files && entry == 0, "it does not end in pause (%d ended, entry %lld)",
             ev->end_files, (long long)entry);
    mpv_set_property_string(h, "pause", "no");
    mt_check(wait_end(h, ev) == 2, "the playlist ended in idle");
    mpv_terminate_destroy(h);
    FILE *f = fopen(out, "rb");
    long bytes = f && !fseek(f, 0, SEEK_END) ? ftell(f) : 0;
    if (f)
        fclose(f);
    double heard = bytes / (48000.0 * sizeof(float));
    mt_check(fabs(heard - (next ? 1.5 : 0.5)) < 0.001, "%.3f s heard", heard);
}

// The lowest time-pos read while the second entry plays.
static void check_start(mpv_handle *h, struct pb_ev *ev, double start)
{
    double low = 1e9, pos;
    int reads = 0;
    int64_t entry = -1;
    mt_wait_until(10, (mt_int(h, "playlist-pos", &entry), entry == 1), pb_pump(h, 1, ev));
    double t0 = mt_now();
    while (mt_now() - t0 < 0.8) {
        if (mt_double(h, "time-pos", &pos) >= 0) {
            low = pos < low ? pos : low;
            reads++;
        }
        pb_pump(h, 2, ev);
    }
    mt_check(reads > 20, "time-pos read %d times", reads);
    mt_check(low >= start - 0.001, "the lowest position is %.3f, start %.0f", low, start);
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *fx = argv[2];
    int m_park = !strcmp(mode, "park"), m_gyes = !strcmp(mode, "gyes"),
        m_last = !strcmp(mode, "last"), m_idle = !strcmp(mode, "idle"),
        m_nogap = !strcmp(mode, "nogapless"), m_rt = !strcmp(mode, "realtime"),
        m_pull = !strcmp(mode, "pull"), m_tap = !strcmp(mode, "tap"),
        m_start = !strcmp(mode, "start"), m_failed = !strncmp(mode, "failed", 6),
        m_skip = !strcmp(mode, "skip"), m_pos = !strcmp(mode, "startpos"),
        m_paused = !strncmp(mode, "paused", 6), m_next = !strcmp(mode, "pausednext"),
        m_time = m_start || m_failed || m_skip || m_pos;
    if (!(m_time || m_paused || m_tap || m_park || m_gyes || m_last || m_idle || m_nogap || m_rt || m_pull)) {
        printf("unknown mode %s\n", mode);
        return 2;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/sine60.flac", fx);

    if (m_pull)
        setenv("SDL_AUDIODRIVER", "dummy", 1);
    mpv_handle *h = pb_create();
    if (m_pull)
        mpv_set_option_string(h, "ao", "sdl");
    mpv_set_option_string(h, "keep-open", m_idle || m_time || m_paused ? "no" : "yes");
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "ao-null-speed", m_rt || m_pull || m_tap || m_time ? "1" : "5");
    if (m_gyes)
        mpv_set_option_string(h, "gapless-audio", "yes");
    if (m_nogap)
        mpv_set_option_string(h, "gapless-audio", "no");
    char out[4096];
    snprintf(out, sizeof out, "%s/heard.raw", argv[3]);
    if (m_paused) {
        mpv_set_option_string(h, "ao", "pcm");
        mpv_set_option_string(h, "ao-pcm-file", out);
        mpv_set_option_string(h, "ao-pcm-waveheader", "no");
        mpv_set_option_string(h, "audio-format", "float");
        mpv_set_option_string(h, "audio-channels", "mono");
        mpv_set_option_string(h, "audio-samplerate", "48000");
        mpv_set_option_string(h, "pause", "yes");
    }
    if (m_tap)
        mpv_set_option_string(h, "af", "@t:lavfi=[volume=1]");
    if (mpv_initialize(h) < 0)
        return 2;
    if (m_tap)
        mpv_set_property_string(h, "analyzer-taps", "t");
    mpv_request_log_messages(h, "v");
    struct pb_ev ev = {.end_reason = -1,
                       .needle = {"draining left over audio", NULL}};

    if (m_paused) {
        const char *a[] = {"loadfile", path, "replace", "-1", "end=2", NULL};
        const char *b[] = {"loadfile", path, "append", "-1", "start=3,end=4", NULL};
        mpv_command(h, a);
        if (m_next)
            mpv_command(h, b);
        check_paused(h, &ev, out, m_next);
        return mt_result();
    }

    if (m_time) {
        const char *a[] = {"loadfile", path, "replace", "-1", "end=1", NULL};
        const char *b[] = {"loadfile", m_failed ? "/mak-missing.flac" : path, "append", "-1",
                           "start=3,end=4", NULL};
        mpv_command(h, a);
        mpv_command(h, b);
        if (m_failed && mode[6]) {
            check_command(h, &ev, mode + 6, path);
            return mt_result();
        }
        if (m_pos)
            check_start(h, &ev, 3);
        else
            check_time(h, &ev, m_failed ? 1 : m_skip ? 1.3 : 2, m_skip);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    double end = 2;
    if (m_last || m_idle) {
        const char *a[] = {"loadfile", path, "replace", "-1", "end=1", NULL};
        const char *b[] = {"loadfile", path, "append", "-1", "start=3,end=4", NULL};
        mpv_command(h, a);
        mpv_command(h, b);
        end = 4;
    } else {
        const char *a[] = {"loadfile", path, "replace", "-1", "start=1,end=2", NULL};
        mpv_command(h, a);
    }

    if (m_tap)
        check_tap(h, &ev, end);
    int got = wait_end(h, &ev);
    if (m_pull) {
        char *ao = mt_str(h, "current-ao");
        mt_check(ao && !strcmp(ao, "sdl"), "the output is sdl (%s)",
                 ao ? ao : "none");
        mpv_free(ao);
    }
    if (m_idle) {
        mt_check(got == 2, "the playlist ended in idle (%d)", got);
        // idle-active was read with a get, the log messages come as events:
        // those of the drain, sent before mpv went idle, may still wait in
        // the queue.
        mt_wait_until(0.3, ev.hits[0] >= 1, pb_pump(h, 20, &ev));
        mt_check(ev.hits[0] >= 1,
                 "the tail was drained before the output closed (%d)",
                 ev.hits[0]);
    } else {
        mt_check(got == 1, "parked by keep-open (%d)", got);
        double pos = -1;
        mt_double(h, "time-pos", &pos);
        mt_check(pos > end - 0.005, "time-pos at the park %.6f, end %.0f",
                 pos, end);
        // Nothing moves it while parked.
        pb_pump(h, 300, &ev);
        double again = -1;
        mt_double(h, "time-pos", &again);
        mt_check(again == pos, "time-pos stays %.6f (%.6f)", pos, again);
        if (m_last) {
            int64_t ppos = -1;
            mt_int(h, "playlist-pos", &ppos);
            mt_check(ppos == 1, "the second entry parked (%lld)",
                     (long long)ppos);
        }
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
