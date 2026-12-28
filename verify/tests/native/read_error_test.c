// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// read_error_test <mode> <fixtures> <tmpdir>: how the reading of a file
// ended (patch_read_error.py). The demuxer-read-error and
// demuxer-skipped-segments properties, and the mak_read_error,
// mak_skipped_segments, mak_duration and mak_position fields of END_FILE,
// read through a copy of the patched layout once the property is found,
// as a client of a libmpv that may lack the patch does. Upstream ends
// every one of these files with reason eof and error 0. The files come from slow_http.py on $HTTP_PORT
// (run.sh), which cuts n.flac (4 s, with Range support) where CASES says.
// FFmpeg's reconnect (mpv sets reconnect=1, reconnect_delay_max=7) then
// tries for about 11 s before it reports EIO.
//   cutlist   n.flac cut at half, the resume gets no reply; then
//             short.flac: END_FILE of n has reason eof, error 0 and
//             mak_read_error 1; short.flac reads no and ends with 0
//   cutpark   n.flac cut at half, then the server is gone; alone with
//             keep-open: the player parks without END_FILE,
//             demuxer-read-error reads yes when eof-reached turns yes and
//             is notified; stop then sends END_FILE (stop) with
//             mak_read_error 1
//   norange   a server without Range support closes at half (FFmpeg does
//             not reconnect): END_FILE eof with mak_read_error 1
//   whole     n.flac to its end, then short.flac parked with keep-open:
//             mak_read_error 0 for both, demuxer-read-error no at the park
//   vbr       vbr.mp3, a VBR MP3 without Xing header whose duration is an
//             estimate (about 6 s for 4), to its end: no read error, and
//             the park position is short of the duration
//   resume    n.flac cut once at half, the resume served: FFmpeg's
//             reconnect repairs the drop, the whole file plays, no error
//   seekback  n.flac cut at 2/3 as in cutlist, with keep-open and the
//             cache off; at the park a seek back past the read buffers:
//             the read resumes (demuxer-read-error no) and reaches the
//             real end, since only the resume at the cut gets no reply. No
//             error at the second park: the error avio kept from the cut
//             must not come back at the real end.
//   retry     n.flac cut at 2/3, then the server answers nothing until the
//             test asks it for /up (slow_http.py outage); keep-open and the
//             seekable cache. At the park a seek to 2.9 s, 25 KB past the
//             cut, while the server is still down: the read is tried again
//             and fails, the player parks again soon with
//             demuxer-read-error yes. Then /up
//             and the same seek: the read resumes there, reaches the real
//             end, and demuxer-read-error is no at the second park. A cache
//             range that ends on a read error is no end of the file: a seek
//             past it is no seek into the cache.
//   retryback the same with a seek back to 0.5 s, into the cache: the
//             cache plays up to the cut, then the demuxer tries the read
//             again from the end of the cached range; refused, the player
//             parks at the cut again, and after /up it plays to the end.
//   retrynocache, retrybacknocache  retry and retryback with
//             demuxer-seekable-cache=no and the whole file in the stream
//             buffer (stream-buffer-size 1 MiB, as a small file is): every
//             seek goes to the demuxer and lands in the stream buffer, and
//             the stream must open the connection again where the cut left
//             it once the reading gets there. FFmpeg's reconnect is off
//             (reconnect=0): the seek opens the connection all the same.
//   retrymp3  retry with n.mp3 cut at 2/3: FFmpeg seeks a CBR MP3 by
//             offset, and the seek to 2.9 s, 3 KB past the cut, is short
//             enough to stay in the avio of the demuxer, which must not
//             stop on the end it kept from the cut.
//   retrymka, retrybackmka, retrywebm, retrybackwebm, retrycues,
//   retrybackcues  retry and retryback with n.mka (FLAC in Matroska),
//             n.webm (Opus in WebM) and nf.webm (the same with its Cues
//             before the cluster), cut at 2/3: mpv's own Matroska
//             demuxer, not lavf. The 46 KB of the WebM files stay in the
//             stream buffer, so the seek moves no connection: the seek of
//             the demuxer must still try the read again.
//   hls       hls.m3u8 (n.flac in 1 s segments) whose seg2.ts answers 404,
//             then short.flac: END_FILE of the stream has
//             mak_skipped_segments 1 and mak_read_error 0 (a skipped
//             segment is no read error), short.flac reads 0. The system
//             FFmpeg of run.sh has no skipped_segments option
//             (patch_ffmpeg_segment_skips.py, checked on a patched FFmpeg
//             by network_test.sh): av_opt_get_int below stands in for it on
//             an HLS demuxer, with the 1 segment the server dropped. Where
//             the option exists the real count is read.
//   times     short.flac, n.flac, a missing file, short.flac, with
//             ao-null-untimed: each entry opens and ends in a burst of
//             events, before a client gets any property change of it.
//             END_FILE carries the entry's own duration and position at
//             its close (mak_duration, mak_position): 1 s and 4 s, at the
//             end less what the output still holds (gapless closes the file
//             once the decoder is done: up to audio-buffer, which the
//             untimed output drains only as fast as its thread runs); -1
//             for both for the missing file, which never opened.
//             Then n.flac paused at start=1.5 and stopped: reason stop,
//             duration 4, position 1.5.
// At each park on a read error with the seekable cache, eof-cached of
// demuxer-cache-state reads no (the cached range ends on the error, not at
// the end of the file), and yes at the real end.
// A reply with an error status to the resume (503, 403) ends the retries
// early in upstream http.c whatever mpv does:
// patch_ffmpeg_http_read_errors.py, checked by network_test.sh. No mode
// here reads a chunked stream: the FFmpeg of run.sh decides those ends
// alone (9.0 before 9.0.3 ends even a whole one with EIO).
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include "playback_test.h"

// mpv_event_end_file with the fields of patch_read_error.py.
struct mak_end_file {
    mpv_end_file_reason reason;
    int error;
    int64_t playlist_entry_id;
    int64_t playlist_insert_id;
    int playlist_insert_num_entries;
    int mak_read_error;
    int64_t mak_skipped_segments;
    double mak_duration;
    double mak_position;
    int mak_open_cause;
    int mak_open_error;
};

// The skipped_segments of an HLS demuxer, when its FFmpeg has none (hls
// mode); -1 stands in for nothing.
static int64_t stand_in = -1;

// Whether obj, an AVFormatContext, has an HLS demuxer: one of its child
// objects has FFmpeg's "hls demuxer" class. By class name, which every
// FFmpeg has, not by one of its options, which the FFmpeg 6.1 of the CI
// runner did not find (Build 40213197005).
static int is_hls(void *obj)
{
    // Through dlsym, like av_opt_get_int: the test links libmpv only.
    static void *(*child_next)(void *, void *);
    if (!child_next)
        child_next = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "av_opt_child_next");
    if (!child_next)
        return 0;
    for (void *c = NULL; (c = child_next(obj, c));) {
        const AVClass *cls = *(const AVClass **)c;
        if (cls && cls->class_name && strstr(cls->class_name, "hls"))
            return 1;
    }
    return 0;
}

int av_opt_get_int(void *obj, const char *name, int search_flags, int64_t *out_val)
{
    static int (*real)(void *, const char *, int, int64_t *);
    static int told;
    if (!real)
        real = (int (*)(void *, const char *, int, int64_t *))dlsym(RTLD_NEXT, "av_opt_get_int");
    int r = real(obj, name, search_flags, out_val);
    // FFmpeg 7 and later answer a missing option with
    // AVERROR_OPTION_NOT_FOUND, earlier ones (the 6.1 of the CI runner)
    // with -1: any error stands in.
    if (r < 0 && stand_in >= 0 && !strcmp(name, "skipped_segments"))
    {
        int hls = is_hls(obj);
        if (!told++)
            printf("stand-in for skipped_segments: %s\n",
                   hls ? "an HLS demuxer" : "no HLS demuxer");
        if (hls) {
            *out_val = stand_in;
            return 0;
        }
    }
    return r;
}

struct st {
    int patched;
    int starts, loaded, ends;
    int end_reason[8], end_error[8];
    struct mak_end_file end[8];
    int64_t end_skipped_seen[8]; // demuxer-skipped-segments notified before it
    int read_error;     // last notified demuxer-read-error, -1 unavailable
    int64_t skipped;    // last notified demuxer-skipped-segments
    int eof;            // last notified eof-reached
    int restarts;       // playback-restart events
    int yes_seen;       // demuxer-read-error notified yes since START_FILE
    int no_after_yes;   // ... then no again, within the same file
};

static void pump(mpv_handle *h, int ms, struct st *s)
{
    double until = mt_now() + ms / 1000.0;
    for (;;) {
        double left = until - mt_now();
        mpv_event *e = mpv_wait_event(h, left > 0 ? left : 0);
        if (e->event_id == MPV_EVENT_NONE) {
            if (left <= 0)
                return;
            continue;
        }
        if (e->event_id == MPV_EVENT_START_FILE) {
            s->starts++;
            s->yes_seen = s->no_after_yes = 0;
        }
        if (e->event_id == MPV_EVENT_FILE_LOADED)
            s->loaded++;
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART)
            s->restarts++;
        if (e->event_id == MPV_EVENT_END_FILE && s->ends < 8) {
            mpv_event_end_file *ef = e->data;
            s->end_reason[s->ends] = ef->reason;
            s->end_error[s->ends] = ef->error;
            s->end_skipped_seen[s->ends] = s->skipped;
            if (s->patched)
                s->end[s->ends] = *(struct mak_end_file *)e->data;
            printf("END_FILE %d: reason %d, error %d", s->ends, ef->reason, ef->error);
            if (s->patched)
                printf(", mak_read_error %d, mak_skipped_segments %lld, mak_duration %.3f, "
                       "mak_position %.3f", s->end[s->ends].mak_read_error,
                       (long long)s->end[s->ends].mak_skipped_segments,
                       s->end[s->ends].mak_duration, s->end[s->ends].mak_position);
            printf("\n");
            s->ends++;
        }
        if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            mpv_event_property *p = e->data;
            int have = p->format != MPV_FORMAT_NONE;
            if (!strcmp(p->name, "demuxer-read-error")) {
                int v = have ? *(int *)p->data : -1;
                if (v == 1)
                    s->yes_seen = 1;
                if (v == 0 && s->yes_seen)
                    s->no_after_yes = 1;
                s->read_error = v;
            } else if (!strcmp(p->name, "demuxer-skipped-segments")) {
                s->skipped = have ? *(int64_t *)p->data : -1;
            } else if (!strcmp(p->name, "eof-reached")) {
                s->eof = have ? *(int *)p->data : -1;
            }
        }
    }
}

// Pumps until cond() or the ceiling of ms (the time rule of mpv_test.h);
// returns cond().
static int wait_for(mpv_handle *h, struct st *s, int ms, int (*cond)(struct st *))
{
    mt_wait_until(ms / 1000.0, cond(s), pump(h, 20, s));
    return cond(s);
}

static int one_loaded(struct st *s) { return s->loaded >= 1; }
static int four_ends(struct st *s) { return s->ends >= 4; }
static int five_ends(struct st *s) { return s->ends >= 5; }
static int one_end(struct st *s) { return s->ends >= 1; }
static int two_ends(struct st *s) { return s->ends >= 2; }
static int two_loaded(struct st *s) { return s->loaded >= 2; }
static int yes_notified(struct st *s) { return s->yes_seen; }
static int no_notified(struct st *s) { return s->no_after_yes; }

// eof-reached now: 1, 0, or -1 when unavailable.
static int eof_now(mpv_handle *h)
{
    int f = 0;
    return mpv_get_property(h, "eof-reached", MPV_FORMAT_FLAG, &f) >= 0 ? f : -1;
}

// Pumps until eof-reached reads want for the file of START_FILE number
// starts, or the ceiling of ms. Read, not notified: a notification of the
// file before can come after the next START_FILE.
static int wait_eof(mpv_handle *h, struct st *s, int starts, int want, int ms)
{
    mt_wait_until(ms / 1000.0, s->starts == starts && eof_now(h) == want, pump(h, 20, s));
    return s->starts == starts && eof_now(h) == want;
}

// keep-open-parked now: 1 once the output played out at the park.
static int parked_now(mpv_handle *h)
{
    int f = 0;
    return mpv_get_property(h, "keep-open-parked", MPV_FORMAT_FLAG, &f) >= 0 && f;
}

// time-pos at a park, once the output played the audio it held when
// eof-reached turned yes (a few hundred ms): keep-open parked.
static double park_pos(mpv_handle *h, struct st *s)
{
    double pos = -1;
    mt_wait_until(5, parked_now(h), pump(h, 20, s));
    mt_double(h, "time-pos", &pos);
    return pos;
}

// demuxer-read-error now: 1, 0, or -1 when unavailable.
static int read_error_now(mpv_handle *h)
{
    int f = 0;
    return mpv_get_property(h, "demuxer-read-error", MPV_FORMAT_FLAG, &f) >= 0 ? f : -1;
}

// eof-cached of demuxer-cache-state now: 1, 0, or -1 when unavailable.
static int eof_cached_now(mpv_handle *h)
{
    mpv_node n;
    int f = -1;
    if (mpv_get_property(h, "demuxer-cache-state", MPV_FORMAT_NODE, &n) < 0)
        return -1;
    mpv_node *v = pb_field(&n, "eof-cached");
    if (v && v->format == MPV_FORMAT_FLAG)
        f = v->u.flag;
    mpv_free_node_contents(&n);
    return f;
}

static int64_t skipped_now(mpv_handle *h)
{
    int64_t n = -1;
    mpv_get_property(h, "demuxer-skipped-segments", MPV_FORMAT_INT64, &n);
    return n;
}

// GET path from the server on port, the outage switch of slow_http.py;
// returns whether the server answered.
static int http_get(const char *port, const char *path)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(port))};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    char buf[256];
    int ok = fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    if (ok) {
        int n = snprintf(buf, sizeof buf, "GET %s HTTP/1.0\r\n\r\n", path);
        ok = write(fd, buf, n) == n && read(fd, buf, sizeof buf - 1) > 0;
    }
    if (fd >= 0)
        close(fd);
    return ok;
}

// Seeks to pos and plays: pumps until eof-reached reads no (up to ms, a
// seek that fails at once may skip it) and returns whether it did.
static int seek_play(mpv_handle *h, struct st *s, const char *pos, int ms)
{
    mt_cmd(h, "seek", pos, "absolute", NULL);
    mpv_set_property_string(h, "pause", "no");
    return wait_eof(h, s, 1, 0, ms);
}

static void check_end(struct st *s, int i, int reason, int read_error, int64_t skipped,
                      const char *what)
{
    mt_check(s->ends > i, "%s: END_FILE %d arrived", what, i);
    if (s->ends <= i)
        return;
    mt_check(s->end_reason[i] == reason && s->end_error[i] == 0,
             "%s: reason %d, error 0 (%d, %d)", what, reason, s->end_reason[i], s->end_error[i]);
    if (!s->patched)
        return;
    mt_check(s->end[i].mak_read_error == read_error, "%s: mak_read_error %d (%d)", what,
             read_error, s->end[i].mak_read_error);
    mt_check(s->end[i].mak_skipped_segments == skipped, "%s: mak_skipped_segments %lld (%lld)",
             what, (long long)skipped, (long long)s->end[i].mak_skipped_segments);
}

int main(int argc, char **argv)
{
    static const char *modes[] = {"cutlist", "cutpark", "norange", "whole", "vbr", "resume",
                                  "seekback", "hls", "retry", "retryback", "retrynocache",
                                  "retrybacknocache", "retrymp3", "retrymka", "retrybackmka",
                                  "retrywebm", "retrybackwebm", "retrycues", "retrybackcues",
                                  "times", NULL};
    const char *mode = argc > 1 ? argv[1] : "";
    int known = 0;
    for (int n = 0; modes[n]; n++)
        known |= !strcmp(mode, modes[n]);
    if (argc < 4 || !known) {
        fprintf(stderr, "usage: %s cutlist|cutpark|norange|whole|vbr|resume|seekback|hls|retry"
                "|retryback|retrynocache|retrybacknocache|retrymp3|retrymka|retrybackmka"
                "|retrywebm|retrybackwebm|retrycues|retrybackcues|times <fixtures> <tmpdir>\n",
                argv[0]);
        return 2;
    }
    int m_cutlist = !strcmp(mode, "cutlist"), m_cutpark = !strcmp(mode, "cutpark"),
        m_norange = !strcmp(mode, "norange"), m_whole = !strcmp(mode, "whole"),
        m_vbr = !strcmp(mode, "vbr"), m_resume = !strcmp(mode, "resume"),
        m_seekback = !strcmp(mode, "seekback"), m_hls = !strcmp(mode, "hls"),
        m_times = !strcmp(mode, "times");
    // The retry modes: the seek after the park goes back or past the cut,
    // with or without the seekable cache.
    int m_retry = !strncmp(mode, "retry", 5);
    int retry_back = m_retry && strstr(mode, "back") != NULL;
    int retry_nocache = m_retry && strstr(mode, "nocache") != NULL;
    int retry_mp3 = !strcmp(mode, "retrymp3");
    const char *retry_file = !m_retry ? NULL : retry_mp3 ? "n.mp3"
                           : strstr(mode, "mka") ? "n.mka" : strstr(mode, "webm") ? "n.webm"
                           : strstr(mode, "cues") ? "nf.webm" : NULL;
    const char *port = getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0";
    char url[256], local[1024];
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port,
             m_vbr ? "vbr.mp3" : m_hls ? "hls.m3u8" : retry_file ? retry_file : "n.flac");
    snprintf(local, sizeof local, "%s/short.flac", argv[2]);
    int playlist = m_cutlist || m_whole || m_hls;
    int park = m_cutpark || m_whole || m_vbr || m_resume || m_seekback || m_retry;
    if (m_hls)
        stand_in = 1;

    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "keep-open", park ? "yes" : "no");
    if (m_seekback)
        mpv_set_option_string(h, "cache", "no");
    if (m_retry) {
        mpv_set_option_string(h, "cache", "yes");
        mpv_set_option_string(h, "demuxer-seekable-cache", retry_nocache ? "no" : "yes");
        // The whole file in the stream buffer, as a small file is: the
        // seeks of the nocache modes land in it. And FFmpeg's reconnect
        // off, as a client may set it: the cut ends the reading at once.
        if (retry_nocache) {
            mpv_set_option_string(h, "stream-buffer-size", "1MiB");
            mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
        }
    }
    if (m_times)
        mpv_set_option_string(h, "ao-null-untimed", "yes");
    mpv_initialize(h);

    struct st s = {.read_error = -1, .skipped = -1, .eof = -1};
    int f = 0;
    int r = mpv_get_property(h, "demuxer-read-error", MPV_FORMAT_FLAG, &f);
    s.patched = r != MPV_ERROR_PROPERTY_NOT_FOUND;
    mt_check(s.patched, "the libmpv has demuxer-read-error (%s)", mpv_error_string(r));
    mt_check(r == MPV_ERROR_PROPERTY_UNAVAILABLE || !s.patched,
             "demuxer-read-error unavailable without a file (%s)", mpv_error_string(r));
    int64_t fields = 0;
    r = mpv_get_property(h, "mak-end-file-fields", MPV_FORMAT_INT64, &fields);
    mt_check(r >= 0 && fields == 7, "mak-end-file-fields 7 without a file (%s, %lld)",
             mpv_error_string(r), (long long)fields);
    mpv_observe_property(h, 1, "demuxer-read-error", MPV_FORMAT_FLAG);
    mpv_observe_property(h, 2, "demuxer-skipped-segments", MPV_FORMAT_INT64);
    mpv_observe_property(h, 3, "eof-reached", MPV_FORMAT_FLAG);

    if (m_times) {
        char n4[1024], missing[1024];
        snprintf(n4, sizeof n4, "%s/n.flac", argv[2]);
        snprintf(missing, sizeof missing, "%s/missing.flac", argv[2]);
        mt_cmd(h, "loadfile", local, NULL, NULL);
        mt_cmd(h, "loadfile", n4, "append", NULL);
        mt_cmd(h, "loadfile", missing, "append", NULL);
        mt_cmd(h, "loadfile", local, "append", NULL);
        mt_check(wait_for(h, &s, 20000, four_ends), "four END_FILE (%d)", s.ends);
        static const struct { int reason; double dur; } want[] = {
            {MPV_END_FILE_REASON_EOF, 1}, {MPV_END_FILE_REASON_EOF, 4},
            {MPV_END_FILE_REASON_ERROR, -1}, {MPV_END_FILE_REASON_EOF, 1},
        };
        double abuf = 0.2;
        mt_double(h, "audio-buffer", &abuf);
        for (int i = 0; i < 4 && i < s.ends && s.patched; i++) {
            struct mak_end_file *e = &s.end[i];
            mt_check(e->reason == want[i].reason, "END_FILE %d: reason %d (%d)", i,
                     want[i].reason, e->reason);
            if (want[i].dur < 0) {
                mt_check(e->mak_duration == -1 && e->mak_position == -1,
                         "END_FILE %d: duration and position -1 for a file that never "
                         "opened (%.3f, %.3f)", i, e->mak_duration, e->mak_position);
                continue;
            }
            mt_check(fabs(e->mak_duration - want[i].dur) < 0.02, "END_FILE %d: duration %.0f s "
                     "(%.3f)", i, want[i].dur, e->mak_duration);
            mt_check(e->mak_position > want[i].dur - abuf - 0.05 &&
                     e->mak_position < want[i].dur + 0.05,
                     "END_FILE %d: position at the end less the output buffer, %.0f s "
                     "less %.2f (%.3f)", i, want[i].dur, abuf, e->mak_position);
        }
        const char *paused[] = {"loadfile", n4, "replace", "-1", "start=1.5,pause=yes", NULL};
        int loaded = s.loaded;
        mpv_command(h, paused);
        mt_wait_until(5, s.loaded > loaded, pump(h, 20, &s));
        mt_check(s.loaded > loaded, "n.flac loaded paused");
        pump(h, 300, &s);
        mt_cmd(h, "stop", NULL, NULL, NULL);
        mt_check(wait_for(h, &s, 5000, five_ends), "END_FILE of the stop");
        if (s.ends >= 5 && s.patched) {
            struct mak_end_file *e = &s.end[4];
            mt_check(e->reason == MPV_END_FILE_REASON_STOP, "stop: reason stop (%d)", e->reason);
            mt_check(fabs(e->mak_duration - 4) < 0.02, "stop: duration 4 s (%.3f)",
                     e->mak_duration);
            mt_check(fabs(e->mak_position - 1.5) < 0.05, "stop: position 1.5 s (%.3f)",
                     e->mak_position);
        }
        mpv_terminate_destroy(h);
        return mt_result();
    }

    mt_cmd(h, "loadfile", url, NULL, NULL);
    if (playlist)
        mt_cmd(h, "loadfile", local, "append", NULL);

    if (m_cutlist || m_hls) {
        // The cut starves the playback: the demuxer and the output reach the
        // end together, and END_FILE (queued) can come before the change of
        // demuxer-read-error. The field is what a playlist client reads.
        wait_for(h, &s, 30000, one_end);
        if (m_hls)
            mt_check(s.end_skipped_seen[0] == 1,
                     "demuxer-skipped-segments notified 1 while the stream played (%lld)",
                     (long long)s.end_skipped_seen[0]);
        check_end(&s, 0, MPV_END_FILE_REASON_EOF, m_cutlist, m_hls ? 1 : 0, "the stream");
        mt_check(wait_for(h, &s, 5000, two_loaded), "short.flac loaded");
        mt_check(read_error_now(h) == 0, "short.flac: demuxer-read-error no (%d)",
                 read_error_now(h));
        mt_check(skipped_now(h) == 0, "short.flac: demuxer-skipped-segments 0 (%lld)",
                 (long long)skipped_now(h));
        wait_for(h, &s, 10000, two_ends);
        check_end(&s, 1, MPV_END_FILE_REASON_EOF, 0, 0, "short.flac");
    }

    if (m_norange) {
        wait_for(h, &s, 30000, one_end);
        check_end(&s, 0, MPV_END_FILE_REASON_EOF, 1, 0, "n.flac");
    }

    if (park) {
        if (m_whole) {
            wait_for(h, &s, 30000, one_end);
            check_end(&s, 0, MPV_END_FILE_REASON_EOF, 0, 0, "n.flac");
        }
        double dur = -1, pos = -1;
        if (m_vbr) {
            mt_check(wait_for(h, &s, 5000, one_loaded), "vbr.mp3 loaded");
            mpv_get_property(h, "duration", MPV_FORMAT_DOUBLE, &dur);
        }
        int last = m_whole ? 2 : 1;
        mt_check(wait_eof(h, &s, last, 1, 30000), "parked at the end (eof-reached)");
        int now = read_error_now(h);
        mt_check(s.ends == last - 1, "no END_FILE at the park (%d)", s.ends);
        pos = park_pos(h, &s);
        printf("park: time-pos %.2f, demuxer-read-error %d\n", pos, now);
        // The seekable cache holds the file up to the cut: no end of it.
        int seekable_cache = m_cutpark || (m_retry && !retry_nocache);
        if (seekable_cache)
            mt_check(eof_cached_now(h) == 0, "eof-cached no at the park on the read error (%d)",
                     eof_cached_now(h));
        if (m_cutpark || m_seekback || m_retry) {
            mt_check(now == 1, "demuxer-read-error yes at the park (%d)", now);
            // The notification can come after the property reads yes.
            wait_for(h, &s, 2000, yes_notified);
            mt_check(s.yes_seen, "demuxer-read-error notified yes");
            if (m_cutpark)
                mt_check(pos > 1.5 && pos < 2.6, "the park is at the cut, 2 s (%.2f)", pos);
            else
                mt_check(pos > 2.0 && pos < 3.2, "the park is at the cut, 2.7 s (%.2f)", pos);
        } else {
            mt_check(now == 0, "demuxer-read-error no at the park (%d)", now);
            // A window for a late notification of yes.
            pump(h, 700, &s);
            mt_check(!s.yes_seen, "demuxer-read-error never notified yes");
        }
        if (m_resume)
            mt_check(pos > 3.8, "the whole file played (%.2f)", pos);
        if (m_whole)
            mt_check(pos > 0.8, "the whole of short.flac played (%.2f)", pos);
        if (m_vbr) {
            printf("vbr: duration %.2f, park at %.2f\n", dur, pos);
            mt_check(dur > 5.0, "the duration is an estimate over the 4 s of the file (%.2f)", dur);
            mt_check(pos > 3.8 && pos < dur - 1, "the park is at the end, short of the duration (%.2f)",
                     pos);
        }
        if (m_seekback) {
            // keep-open paused at the end.
            mt_cmd(h, "seek", "0.5", "absolute", NULL);
            mpv_set_property_string(h, "pause", "no");
            mt_check(wait_eof(h, &s, 1, 0, 5000), "playing again after the seek");
            mt_check(wait_eof(h, &s, 1, 1, 30000), "parked again at the real end");
            now = read_error_now(h);
            pos = park_pos(h, &s);
            printf("second park: time-pos %.2f, demuxer-read-error %d\n", pos, now);
            wait_for(h, &s, 2000, no_notified);
            mt_check(s.no_after_yes, "demuxer-read-error back to no once the read resumed");
            mt_check(now == 0, "demuxer-read-error no at the real end (%d)", now);
            mt_check(pos > 3.8, "the second park is at the real end (%.2f)", pos);
        }
        if (m_retry) {
            const char *to = retry_back ? "0.5" : "2.9";
            // The server is still down: the read is tried again and fails.
            // A seek that fails at once may leave eof-reached yes
            // throughout: the restart of the playback after it ends the
            // wait then.
            int restarts = s.restarts;
            mt_cmd(h, "seek", to, "absolute", NULL);
            mpv_set_property_string(h, "pause", "no");
            mt_wait_until(3, eof_now(h) == 0 || s.restarts > restarts, pump(h, 20, &s));
            mt_check(wait_eof(h, &s, 1, 1, 30000), "parked again with the server down");
            now = read_error_now(h);
            pos = park_pos(h, &s);
            printf("park with the server down: time-pos %.2f, demuxer-read-error %d\n", pos, now);
            mt_check(now == 1, "demuxer-read-error yes while the server is down (%d)", now);
            // Before the server is back: yes and no in one go are no change.
            mt_wait_until(2, s.read_error == 1, pump(h, 20, &s));
            mt_check(s.read_error == 1, "demuxer-read-error notified yes while the server is down");
            if (seekable_cache)
                mt_check(eof_cached_now(h) == 0, "eof-cached no with the server down (%d)",
                         eof_cached_now(h));
            if (retry_back && !retry_nocache)
                mt_check(pos > 2.0 && pos < 3.2, "the cache played up to the cut, 2.7 s (%.2f)", pos);
            mt_check(http_get(port, "/up"), "the server is back (/up)");
            s.no_after_yes = 0;
            s.yes_seen = now == 1;
            mt_check(seek_play(h, &s, to, 5000), "playing again after the seek");
            mt_check(wait_eof(h, &s, 1, 1, 30000), "parked again at the real end");
            now = read_error_now(h);
            pos = park_pos(h, &s);
            printf("second park: time-pos %.2f, demuxer-read-error %d\n", pos, now);
            wait_for(h, &s, 2000, no_notified);
            mt_check(s.no_after_yes, "demuxer-read-error back to no once the read resumed");
            mt_check(now == 0, "demuxer-read-error no at the real end (%d)", now);
            mt_check(pos > 3.8, "the second park is at the real end (%.2f)", pos);
            if (seekable_cache)
                mt_check(eof_cached_now(h) == 1, "eof-cached yes at the real end (%d)",
                         eof_cached_now(h));
        }
        int before = s.ends;
        mt_cmd(h, "stop", NULL, NULL, NULL);
        mt_wait_until(5, s.ends > before, pump(h, 20, &s));
        check_end(&s, before, MPV_END_FILE_REASON_STOP, m_cutpark, 0, "stop after the park");
    }

    mpv_terminate_destroy(h);
    return mt_result();
}
