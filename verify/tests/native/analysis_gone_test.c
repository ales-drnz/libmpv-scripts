// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_gone_test <mode> <fixtures> <tmpdir>: the analysis of a source
// that stops in the middle, in a player that is paused and so never held
// (network-held stays no): nobody may ever read on. hls.m3u8 (5 segments, 4 s)
// or d.mpd from slow_http.py on $HTTP_PORT (run.sh), network-hold yes. Each
// mode but file ends with "dash" for the DASH one.
//   gone      the third segment refused for good: a reader, a measure and its
//             growth give what is before it and end with "not_kept", the
//             loudness is "unavailable", the waveform is not ready, and every
//             segment before it is asked for once. All the same after a skip,
//             which reads on past it, and after a seek to the start; what was
//             read before is there again, no sample twice.
//   late      the analysis is turned on once the reading waits there.
//   back      refused four times, then there: after the retry the reader and
//             the loudness still end where they did.
//   blocked   refused once with a 403: the reader ends there, as the retry
//             can give another encode. The scan waits for the retry, and is
//             that of the whole.
//   off       network-hold no, which skips the segment at once: no loudness of
//             the others, and no waveform that claims to be whole. That
//             segment is 1 s, no longer than a jump of the timestamps may be.
//   file      n.flac cut, then 410 to every resume: the reader gives what is
//             before the cut, then "failed", and the loudness ends.
#include "track_test.h"

static mpv_handle *h;

static int is(const char *name, const char *value)
{
    char *v = mt_str(h, name);
    int same = v && !strcmp(v, value);
    mpv_free(v);
    return same;
}

static void wait_cause(const char *cause)
{
    mt_wait_until(20, is("demuxer-read-cause", cause), an_pump(h, 0.02, 0));
    mt_check(is("demuxer-read-cause", cause) && is("network-held", "no"),
             "the reading stopped (%s), and the player is not held", cause);
}

// Reads from the start to where it ends: the samples, and the status there.
static float *read_all(int64_t id, int64_t *got, char *status)
{
    int64_t at = 0, room = 400000;
    float *all = malloc(room * 2 * sizeof *all);
    double t0 = mt_now();
    strcpy(status, "ok");
    while (at + 20000 <= room && mt_now() - t0 < mt_ceil(12)) {
        struct reply r = t_read(h, id, at, 20000);
        if (r.count)
            memcpy(all + at * 2, r.data, r.count * 2 * sizeof *all);
        at += r.count;
        snprintf(status, 32, "%s", r.status);
        free(r.data);
        if (r.end || (strcmp(r.status, "ok") && strcmp(r.status, "pending")))
            break;
        if (!strcmp(r.status, "pending"))
            usleep(20000);
    }
    *got = at;
    return all;
}

static void check_scan(const char *loudness, int ready)
{
    struct an_wave w = {0};
    struct an_loud l = {0};
    mt_wait_until(15, (an_loud_read(h, &l), !strcmp(l.state, loudness)), an_pump(h, 0.05, 0));
    an_wave_read(h, &w);
    mt_check(!strcmp(l.state, loudness), "the loudness is %s (%s)", loudness, l.state);
    mt_check(ready ? !strcmp(w.state, "ready") :
             strcmp(w.state, "ready") && strcmp(w.state, "decoding"),
             "the waveform is %s (%s)", ready ? "ready" : "not that of the whole", w.state);
    an_wave_free(&w);
}

// The reader [id] gives [n] samples, those of [ref], and then [status].
static void check_same(int64_t id, const float *ref, int64_t n, const char *when)
{
    char status[32];
    int64_t got;
    float *all = read_all(id, &got, status);
    mt_check(got == n && !strcmp(status, "not_kept") && !memcmp(all, ref, n * 2 * sizeof *all),
             "%s: the same %lld samples, then not_kept (%lld, %s)", when, (long long)n,
             (long long)got, status);
    free(all);
}

int main(int argc, char **argv)
{
    const char *port = getenv("HTTP_PORT");
    if (argc < 4 || !port)
        return 2;
    char mode[32], url[128], status[32];
    snprintf(mode, sizeof mode, "%s", argv[1]);
    char *suffix = strstr(mode, "dash");
    int dash = suffix != NULL;
    if (dash)
        *suffix = 0;
#define M(name) (!strcmp(mode, name))
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port,
             M("file") ? "n.flac" : dash ? "d.mpd" : "hls.m3u8");

    log_path = argv[3];
    h = an_create();
    mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
    mpv_initialize(h);
    mpv_set_property_string(h, "network-hold", M("off") ? "no" : "yes");
    mpv_set_property_string(h, "pause", "yes");
    an_flag(h, "waveform-enabled", !M("late"));
    an_flag(h, "loudness-scan-enabled", !M("late"));
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);

    if (M("off")) {
        check_scan("unavailable", 0);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    struct reply o = t_open(h, "yes");
    mt_check(!strcmp(o.status, "ok") && o.channels == 2, "a reader opens (%s)", o.status);
    if (M("file")) {
        wait_cause("network");
        mt_check(mpv_set_property_string(h, "demuxer-read-retry", "yes") >= 0, "a retry");
        wait_cause("gone");
    }
    int64_t n;
    float *ref = read_all(o.id, &n, status);
    double secs = n / 44100.0;
    if (M("file")) {
        mt_check(n > 0 && secs < 4 && !strcmp(status, "failed"),
                 "%.3f s, then failed (%s)", secs, status);
        struct an_loud l = {0};
        mt_wait_until(15, (an_loud_read(h, &l), an_final_loud(l.state)), an_pump(h, 0.05, 0));
        mt_check(strcmp(l.state, "ready") && an_final_loud(l.state),
                 "the loudness ends, with none (%s)", l.state);
        free(ref);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    mt_check(fabs(secs - 2) < 0.1 && !strcmp(status, "not_kept"),
             "the two segments before it, then not_kept (%.3f s, %s)", secs, status);
    struct reply g = t_growth(h, o.id);
    mt_check(!g.growing && g.samples <= n, "it does not grow (%d, %lld)", g.growing,
             (long long)g.samples);
    int calls;   // on a reader of its own, as a measure takes it over
    struct reply m = t_measure(h, t_open(h, "yes").id, &calls);
    mt_check(!strcmp(m.status, "not_kept") && !m.end && m.samples == n,
             "a measure of what is there (%s, %lld)", m.status, (long long)m.samples);

    wait_cause(M("blocked") ? "blocked" : "gone");
    if (M("blocked")) {
        struct an_loud l;
        an_loud_read(h, &l);
        mt_check(!strcmp(l.state, "scanning"), "the scan waits (%s)", l.state);
    } else {
        if (M("late")) {
            an_flag(h, "waveform-enabled", 1);
            an_flag(h, "loudness-scan-enabled", 1);
        }
        check_scan("unavailable", 0);
    }

    if (M("gone")) {
        mt_check(logged(dash ? "GET /chunk1.m4s" : "GET /seg0.ts") == 1 &&
                 logged(dash ? "GET /chunk2.m4s" : "GET /seg1.ts") == 1,
                 "each segment before it asked for once");
        mt_check(mpv_set_property_string(h, "demuxer-read-skip", "yes") >= 0, "a skip");
    } else if (!M("late")) {
        mt_check(mpv_set_property_string(h, "demuxer-read-retry", "yes") >= 0, "a retry");
    }
    if (!M("late")) {
        double end = -1;
        mt_wait_until(20, mt_double(h, "demuxer-cache-time", &end) >= 0 && end > 3.7,
                      an_pump(h, 0.05, 0));
        mt_check(end > 3.7, "the download goes on to the end (%.3f)", end);
        check_same(o.id, ref, n, "after it");
        M("blocked") ? check_scan("ready", 1) : check_scan("unavailable", 0);
    }
    mt_cmd(h, "seek", "0", "absolute+exact", NULL);
    an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 15);
    check_same(o.id, ref, n, "after a seek");
    struct reply again = t_open(h, "yes");
    mt_check(!strcmp(again.status, "ok"), "another reader opens (%s)", again.status);
    check_same(again.id, ref, n, "a new reader");
    free(ref);
    mpv_terminate_destroy(h);
    return mt_result();
}
