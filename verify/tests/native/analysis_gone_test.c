// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_gone_test <mode> <fixtures> <tmpdir>: the analysis of a source
// that stops in the middle, in a player that is paused and so never held
// (network-held stays no): nobody will read on. hls.m3u8 (5 segments, 4 s)
// or d.mpd from slow_http.py on $HTTP_PORT (run.sh), network-hold yes. Each
// mode but file ends with "dash" for the DASH one, some with "adts" or "mp3"
// for HLS of raw audio.
//   gone      the third segment refused for good: a reader, a measure and its
//             growth give what is before it and end with "not_kept", the
//             loudness is "unavailable", the waveform is not ready, and every
//             segment before it is asked for once. All the same after a skip,
//             which reads on past it, and after a seek to the start; what was
//             read before is there again, no sample twice.
//   late      the analysis is turned on once the reading waits there.
//   back      refused four times, then there: after the retry the reader and
//             the loudness still end where they did.
//   blocked   refused once with a 403 while it plays: the reader ends there,
//             as the retry can give another encode. The scan waits for the
//             retry, and is that of the whole.
//   paused    the same in the paused player: the scan ends too, and the retry
//             gives no whole one.
//   off       network-hold no, which skips the segment at once: no loudness of
//             the others, and no waveform that claims to be whole. That
//             segment is 1 s, no longer than a jump of the timestamps may be.
//   gap       the list says that the third segment, of 1 s, is not there
//             (gap.m3u8): the same as gone, and nothing stops.
//   first     the first segment refused, which the open skips: a reader opens
//             and has nothing of it, rather than the second as the start, and
//             there is no loudness of the others.
//   file      n.flac cut, then 410 to every resume: the reader gives what is
//             before the cut, then "failed", and the loudness ends.
//   file403, file503, filedown
//             the same with another refusal, or no answer
//   filepause n.flac cut while it plays, and a server that is back since:
//             the reader waits, as the player can try again. Paused, it goes
//             on to the end in the file, and the loudness is that of the whole.
//   fileplay  cut while paused: a retry and play go on where the download
//             stopped, and a new reader has every sample once
//   oncepause the same from a server that cannot seek: one request in all,
//             and "failed" once paused, with no loudness
//   next, oncenext
//             the entry that comes next, prefetched while the first plays,
//             stops: nobody tries that one again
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
    mt_check(is("demuxer-read-cause", cause) && (is("pause", "no") || is("network-held", "no")),
             "the reading stopped (%s), and a paused player is not held", cause);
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

// Reads on from the samples [at] until the status is another than "ok" for
// good: "pending" for [secs] is one.
static int64_t read_until_still(int64_t id, int64_t at, double secs, char *status)
{
    double t0 = mt_now();
    strcpy(status, "ok");
    while (mt_now() - t0 < mt_ceil(20)) {
        struct reply r = t_read(h, id, at, 20000);
        free(r.data);
        at += r.count;
        snprintf(status, 32, "%s", r.status);
        if (r.end || (strcmp(status, "ok") && strcmp(status, "pending")))
            break;
        if (r.count)
            t0 = mt_now();
        else if (mt_now() - t0 > secs)
            break;
        usleep(20000);
    }
    return at;
}

// filepause, oncepause and fileplay: the download of a file stopped.
static void stopped_file(const char *mode, const char *dir)
{
    int once = !strncmp(mode, "once", 4), play = !strcmp(mode, "fileplay");
    char status[32], path[1100];
    struct reply o = t_open(h, "yes");
    mt_check(!strcmp(o.status, "ok"), "a reader opens (%s)", o.status);
    wait_cause("network");
    if (!play) {
        int64_t n = read_until_still(o.id, 0, 1, status);
        struct an_loud l;
        an_loud_read(h, &l);
        mt_check(n > 0 && !strcmp(status, "pending") && (once || !strcmp(l.state, "scanning")),
                 "while it plays the reader waits (%lld, %s), and the scan (%s)",
                 (long long)n, status, l.state);
        if (!once)
            up();
        mpv_set_property_string(h, "pause", "yes");
        int64_t all = read_until_still(o.id, n, 3, status);
        if (once) {
            mt_check(all == n && !strcmp(status, "failed"), "paused, it is told (%lld, %s)",
                     (long long)all, status);
            check_scan("unavailable", 0);
            mt_check(logged("GET /n.flac") == 1, "one request (%d)", logged("GET /n.flac"));
        } else {
            mt_check(all == 4 * 44100 && !strcmp(status, "ok"),
                     "paused, it goes on in the file (%lld, %s)", (long long)all, status);
            check_scan("ready", 1);
        }
        return;
    }
    int64_t n = read_until_still(o.id, 0, 3, status);
    mt_check(n > 0 && n < 4 * 44100 && !strcmp(status, "failed"),
             "paused, the reader ends (%lld, %s)", (long long)n, status);
    up();
    mpv_set_property_string(h, "pause", "no");
    mt_check(mpv_set_property_string(h, "demuxer-read-retry", "yes") >= 0, "a retry");
    double end = -1;
    mt_wait_until(20, mt_double(h, "demuxer-cache-time", &end) >= 0 && end > 3.8,
                  an_pump(h, 0.05, 0));
    mpv_set_property_string(h, "pause", "yes");
    // The samples of the same file, read from the disk.
    snprintf(path, sizeof path, "%s/n.flac", dir);
    mpv_handle *other = player(path), *mine = h;
    int64_t want, got;
    h = other;
    float *ref = read_all(t_open(h, "yes").id, &want, status);
    h = mine;
    int asked = logged("GET /n.flac");
    float *all = read_all(t_open(h, "yes").id, &got, status);
    mt_check(want == 4 * 44100 && got == want && !memcmp(all, ref, want * 2 * sizeof *all),
             "every sample once (%lld of %lld, %s)", (long long)got, (long long)want, status);
    mt_check(logged("GET /n.flac") == asked, "from what the player has");
    free(ref);
    free(all);
    mpv_terminate_destroy(other);
}

// The entry after the one that plays stops while it is opened ahead.
static void stopped_next(const char *dir, const char *url)
{
    char path[1100], status[32];
    snprintf(path, sizeof path, "%s/long.flac", dir);
    mt_cmd(h, "loadfile", path, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "the first one loaded");
    mt_cmd(h, "loadfile", url, "append", NULL);
    mt_wait_until(20, is("prefetch-state", "ready"), an_pump(h, 0.02, 0));
    mt_check(is("prefetch-state", "ready"), "the next one is open");
    int64_t entry = 0;
    mpv_get_property(h, "playlist/1/id", MPV_FORMAT_INT64, &entry);
    struct reply o = {0};
    mt_wait_until(20, (o = t_open_entry(h, entry, ""), !strcmp(o.status, "ok")), usleep(20000));
    mt_check(!strcmp(o.status, "ok"), "a reader of the next one opens (%s)", o.status);
    int64_t n = read_until_still(o.id, 0, 3, status);
    int64_t pos = -1;
    mpv_get_property(h, "playlist-playing-pos", MPV_FORMAT_INT64, &pos);
    mt_check(n > 0 && n < 4 * 44100 && !strcmp(status, "failed") && pos == 0,
             "it ends, while the first plays (%lld, %s, %lld)", (long long)n, status,
             (long long)pos);
}

int main(int argc, char **argv)
{
    const char *port = getenv("HTTP_PORT");
    if (argc < 4 || !port)
        return 2;
    char mode[32], url[128], status[32];
    snprintf(mode, sizeof mode, "%s", argv[1]);
    const struct mt_list *list = mt_list(mode);
    char before[2][48];   // the requests for the two segments before the refused one
    for (int n = 0; n < 2; n++) {
        strcpy(before[n], "GET /");
        snprintf(before[n] + 5, sizeof before[n] - 5, list->segment, list->from + n);
    }
#define M(name) (!strcmp(mode, name))
    int next = strstr(mode, "next") != NULL;
    int file = next || !strncmp(mode, "file", 4) || M("oncepause");
    int refused = M("file") || M("file403") || M("file503") || M("filedown");
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port,
             file ? "n.flac" : !M("gap") ? list->list
             : *list->suffix ? "gapadts.m3u8" : "gap.m3u8");

    log_path = argv[3];
    h = an_create();
    mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
    mpv_initialize(h);
    mpv_set_property_string(h, "network-hold", M("off") ? "no" : "yes");
    int plays = next || M("blocked") || M("filepause") || M("oncepause");
    mpv_set_property_string(h, "pause", plays ? "no" : "yes");
    if (next) {
        mpv_set_property_string(h, "prefetch-playlist", "yes");
        mpv_set_property_string(h, "cache", "yes");
        stopped_next(argv[2], url);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    an_flag(h, "waveform-enabled", !M("late"));
    an_flag(h, "loudness-scan-enabled", !M("late"));
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);

    if (M("off")) {
        check_scan("unavailable", 0);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    if (M("first")) {
        struct reply o = t_open(h, "yes");
        struct reply r = t_read(h, o.id, 0, 20000);
        mt_check(!r.count && !r.end && !strcmp(o.id ? r.status : o.status, "not_kept"),
                 "nothing of a track without its start (%lld, %s, %s)", (long long)r.count,
                 o.status, r.status);
        free(r.data);
        check_scan("unavailable", 0);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    if (file && !refused) {
        stopped_file(mode, argv[2]);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    struct reply o = t_open(h, "yes");
    mt_check(!strcmp(o.status, "ok") && o.channels == 2, "a reader opens (%s)", o.status);
    if (refused)
        wait_cause("network");
    if (refused && !M("filedown")) {
        mt_check(mpv_set_property_string(h, "demuxer-read-retry", "yes") >= 0, "a retry");
        wait_cause(M("file") ? "gone" : M("file403") ? "blocked" : "server");
    }
    int64_t n;
    float *ref = read_all(o.id, &n, status);
    double secs = n / 44100.0;
    if (refused) {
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

    if (M("gap")) {
        check_scan("unavailable", 0);
        check_same(o.id, ref, n, "after it");
        check_same(t_open(h, "yes").id, ref, n, "a new reader");
        free(ref);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    wait_cause(M("blocked") || M("paused") ? "blocked" : "gone");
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
        mt_check(logged(before[0]) == 1 && logged(before[1]) == 1,
                 "each segment before it asked for once");
        mt_check(mpv_set_property_string(h, "demuxer-read-skip", "yes") >= 0, "a skip");
    } else if (!M("late")) {
        mt_check(mpv_set_property_string(h, "demuxer-read-retry", "yes") >= 0, "a retry");
        // An attempt is under way: a pause ends nothing.
        mpv_set_property_string(h, "pause", "yes");
    }
    if (!M("late")) {
        double end = -1;
        mt_wait_until(20, mt_double(h, "demuxer-cache-time", &end) >= 0 && end > 3.7,
                      an_pump(h, 0.05, 0));
        mt_check(end > 3.7, "the download goes on to the end (%.3f)", end);
        check_same(o.id, ref, n, "after it");
        if (M("gone"))
            check_same(t_open(h, "yes").id, ref, n, "a reader opened after the skip");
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
