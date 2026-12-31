// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// network_hold_test <mode> <fixtures> <tmpdir>: a network error holds the
// entry (patch_network_hold.py). The playlist is n.flac from slow_http.py
// on $HTTP_PORT (run.sh), cut at 2/3 with the outage option: every request
// after the cut gets no reply until the test asks for /up. Then short.flac,
// local. network-hold yes, the seekable cache, prefetch-playlist and
// gapless-audio on, FFmpeg's reconnect off (the cut ends the reading at
// once, the open of the next request fails at once).
//   hold      n.flac stops at the cut: network-held turns yes, notified;
//             no END_FILE, playlist-pos 0, short.flac neither loaded nor
//             prefetched (prefetch-state idle), the pause untouched, and
//             the decoder never at its end: eof-reached no, the player
//             waiting for the cache (paused-for-cache yes). After /up
//             demuxer-read-retry reads on from the end of the cache with no
//             seek of the player: network-held no, one playback-restart up
//             to the END_FILE of n.flac, which plays to its end (eof,
//             mak_read_error 0) with no decoder error, and short.flac
//             follows.
//   retry     demuxer-read-retry while the cache still plays: refused (an
//             error) before the read error, then after /up it reads again
//             from the end of the cache with no seek of the player (one
//             playback-restart up to its END_FILE) and no hold: n.flac
//             plays to its end, and the decoder gets no packet cut short
//             by the outage (no error).
//   loop      n.flac alone with loop-file inf: held at the cut, not looped
//             (time-pos stays past the cut, no playback-restart).
//   open      a port nothing listens on, then short.flac: END_FILE error
//             with mak_open_cause 1, then idle with the playlist kept
//             (playlist-count 2, playlist-pos -1), short.flac not loaded.
//             playlist-play-index 1 plays it.
//   prev      short.flac, a port nothing listens on, short.flac again,
//             paused on the last: playlist-prev weak to the one that fails to
//             open holds it as open does (END_FILE error with
//             mak_open_cause 1, idle, playlist-pos -1), and does not go on
//             back to the first short.flac, as upstream's playlist-prev
//             does past a file that fails.
//   prevblocked, prevserver  prev, with a 403 and a 500 of slow_http.py in
//             place of the port: held with mak_open_cause 3 and 4.
//   joined    n.wav from a server of 400 KB/s that cuts at 800001 the
//             range of a seek (cutfrom), not a response from the start, and
//             drops the resume from there alone (drop): a seek ahead to 4 s
//             reads a second range up to the cut, held there; a seek back
//             to 0 plays the first range on into the second, the two are
//             joined, and the read error of the second does not end the
//             file: it plays to its end (eof, no read error, past 5.5 s).
//             WAV, whose seek computes its byte: the search of the FLAC
//             demuxer of FFmpeg 6.1 reads past the cut and spends it. 4 s is
//             far enough for a request of its own (http.c reads on to a near
//             one), and the cut over a second from the end, where a read
//             error is an end.
//   unresolved  resolve://1, whose on_load hook sets network-unresolved (a
//             source resolver whose server does not answer), then short.flac:
//             held as open does, with mak_open_cause 1, not the content that a
//             URL with no protocol is. The entry played again with a hook that
//             sets nothing is the content again: END_FILE with mak_open_cause
//             2, and short.flac loads.
//   content   a 404 (s404 of slow_http.py), then short.flac: the content
//             moves on, short.flac loads.
//   seekfail  n.wav at 300 KB/s from a server that drops every request
//             past its start (seekfail of slow_http.py), sought from 2 s
//             back to 0 while the first response goes on, with no packet
//             kept behind: the seek of the WAV demuxer to its data fails,
//             and the stream must not read on from where the old
//             connection stands. The file waits at its start (network-held
//             yes, no END_FILE, time-pos never past 0.5 s); after /up a
//             seek to 0 plays it from its start to its end (eof, no read
//             error, past 5.5 s).
//   seekmp4   na.m4a from the same server at 100 KB/s, sought to 57 s, far
//             past what was read, while the first response goes on: the MP4
//             demuxer seeks inside its read, and answers a seek that failed
//             as broken data (mov.c, "partial file"), which V5 of read_error
//             took for the content: END_FILE, and short.flac loaded. Held
//             (demuxer-read-cause network), and held again after another seek
//             with the server still away; after /up a seek plays it to its
//             end (eof, no read error, past 59 s).
//   live      n.aac, ADTS from a server that never tells the size
//             (nolength of slow_http.py): mpv knows no duration, and the
//             one it raises with each packet read must not make the cut
//             look like the end. Held at the cut as hold (no END_FILE,
//             eof-reached no), then after /up demuxer-read-retry plays it
//             to its end (eof, no read error, past 3.5 s).
//   adopt     short.flac, then n.flac prefetched with network-hold no,
//             which reads to the cut and fails there; once the prefetch
//             opened, network-hold yes and /up: the prefetch, which
//             opened with the old flag, is not used, and n.flac opens
//             again and plays to its end (eof, no read error, past 3.5 s).
//   gapless   n.m4a cut inside a packet, held; two demuxer-read-retry
//             while the server is still away fail (held again), then /up
//             and a third reads on: the samples ao_pcm wrote are those of
//             a clean play of the local file, no packet lost at the cut.
//   gone      n.flac cut at 311000, and every request after the cut
//             answered 404 (refuse=404 of slow_http.py): held at the cut
//             (demuxer-read-cause network), then demuxer-read-retry gets
//             the 404: the server no longer has what it was serving. Held
//             again, demuxer-read-cause gone; demuxer-read-skip is refused,
//             a file has no segments; after /up a retry plays it to its end.
//   gone400   the same with 400, an expired signed URL for some servers.
//   refused   the same with 416, which says nothing of the kind: the content,
//             which no hold helps: END_FILE eof with mak_read_error 1,
//             short.flac loads.
//   blocked   the same with 403 (a signed URL that expired): held again
//             after the retry, demuxer-read-cause blocked; after /up a
//             retry plays it to its end.
//   busy      the same with 503 and Retry-After: 9: held again,
//             demuxer-read-cause server, demuxer-retry-after 9 (0 with an
//             FFmpeg without patch_ffmpeg_http_read_errors.py V4, as the
//             FFmpeg of the system this runs on); after /up a retry
//             plays it to its end.
//   off       hold with network-hold no: as upstream, END_FILE eof with
//             mak_read_error 1, and short.flac loads. The node form of the
//             event (a script, JSON IPC) has the read_error, the duration
//             and the position of the struct.
//   unhold    held at the cut as hold, then network-hold no while the
//             server is still away (the kit's NetworkRecovery.off during a
//             wait): the wait ends at once as without the hold, END_FILE
//             eof with mak_read_error 1 before the cut, network-held no,
//             and short.flac loads.
//   slowretry the server accepts the requests after the cut and does not
//             answer (hang of slow_http.py): demuxer-read-retry is taken
//             once and reads yes while the attempt waits its 5 s
//             (network-timeout); another one is refused meanwhile (V1 took
//             it, and each queued one more wait of 5 s after the last, so
//             the file was never held again). Then held again, reads no;
//             after /up a retry plays it to its end.
//   analysis  hold with waveform and loudness on: two retries and a
//             seek back in the cache with the server away leave both unfinished, not failed (V1 told the
//             analysis of a seek, and it opened the file on its own and
//             failed with the server away); after /up the retry finishes
//             the file, and both are ready.
//   demuxerr, demuxerrhttp  n.flac, local and from a server with nothing
//             wrong, whose demuxer fails with EPERM and EIO from the 20th
//             packet on (av_read_frame below): the content, whatever the
//             code, so the file ends with mak_read_error 1 and short.flac
//             follows, never held (V1 took it for the network, or for a
//             login refused, and held a damaged local file for good).
//   segments  hls.m3u8, whose demuxer reads its segments by itself: with
//             network-hold it opens with the option mak_network_hold on
//             (patch_ffmpeg_segment_skips.py V3), network-hold no turns it
//             off at the next read, a seek included, and yes on again. An error
//             of its reads is held at the first one. The
//             FFmpeg of the host has no such option: the calls below stand
//             in for it.
// Upstream (DISABLED_PATCHES=network_hold) has no network-hold property:
// every mode fails on it.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <dlfcn.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include "playback_test.h"

// These stand before the ones of FFmpeg for libmpv too.
static int read_fail;     // the code av_read_frame() fails with, 0 none
static int reads, fail_after = 20, fails; // after so many reads; the failed ones
static int have_hold;     // the demuxer has skipped_segments, mak_network_hold
static int open_hold = -1; // mak_network_hold of the options of an open, -1 none
static int set_hold = -1; // the last mak_network_hold set after it, -1 none

int av_read_frame(AVFormatContext *s, AVPacket *pkt)
{
    static int (*next)(AVFormatContext *, AVPacket *);
    if (!next)
        next = (void *)dlsym(RTLD_NEXT, "av_read_frame");
    if (read_fail && ++reads > fail_after) {
        fails++;
        return read_fail;
    }
    return next(s, pkt);
}

int avformat_open_input(AVFormatContext **s, const char *url, const AVInputFormat *fmt,
                        AVDictionary **options)
{
    static int (*next)(AVFormatContext **, const char *, const AVInputFormat *, AVDictionary **);
    static AVDictionaryEntry *(*get)(const AVDictionary *, const char *,
                                     const AVDictionaryEntry *, int);
    if (!next) {
        next = (void *)dlsym(RTLD_NEXT, "avformat_open_input");
        get = (void *)dlsym(RTLD_NEXT, "av_dict_get");
    }
    AVDictionaryEntry *e = options ? get(*options, "mak_network_hold", NULL, 0) : NULL;
    if (e)
        open_hold = atoi(e->value);
    return next(s, url, fmt, options);
}

int av_opt_get_int(void *obj, const char *name, int flags, int64_t *out)
{
    static int (*next)(void *, const char *, int, int64_t *);
    if (!next)
        next = (void *)dlsym(RTLD_NEXT, "av_opt_get_int");
    if (have_hold && !strcmp(name, "skipped_segments")) {
        *out = 0;
        return 0;
    }
    return next(obj, name, flags, out);
}

int av_opt_set_int(void *obj, const char *name, int64_t val, int flags)
{
    static int (*next)(void *, const char *, int64_t, int);
    if (!next)
        next = (void *)dlsym(RTLD_NEXT, "av_opt_set_int");
    if (have_hold && !strcmp(name, "mak_network_hold")) {
        set_hold = val;
        return 0;
    }
    return next(obj, name, val, flags);
}

// mpv_event_end_file with the fields of patch_read_error.py V4.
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

struct st {
    int loaded, ends, restarts;
    int restarts_at_end; // playback-restarts before the first END_FILE
    int decode_errors;   // error messages of the audio decoder
    struct mak_end_file end[4];
    int held;      // last notified network-held, -1 none
    int held_seen; // notified yes once
    int joined;    // cached ranges joined, from the log
    // The first END_FILE in its node form.
    int node_read_error;
    double node_duration, node_position;
    char cause[16]; // last notified demuxer-read-cause, "" none
    char cause_at_held[16]; // the one notified before the last held yes
};

static int unresolved; // the on_load hook sets network-unresolved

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
        if (e->event_id == MPV_EVENT_FILE_LOADED)
            s->loaded++;
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART)
            s->restarts++;
        if (e->event_id == MPV_EVENT_END_FILE && s->ends < 4) {
            struct mak_end_file *ef = e->data;
            s->end[s->ends] = *ef;
            if (s->ends == 0) {
                s->restarts_at_end = s->restarts;
                mpv_node node;
                if (mpv_event_to_node(&node, e) >= 0) {
                    mpv_node *r = pb_field(&node, "read_error"),
                             *d = pb_field(&node, "duration"),
                             *p = pb_field(&node, "position");
                    s->node_read_error = r && r->format == MPV_FORMAT_FLAG ? r->u.flag : -1;
                    s->node_duration = d && d->format == MPV_FORMAT_DOUBLE ? d->u.double_ : -1;
                    s->node_position = p && p->format == MPV_FORMAT_DOUBLE ? p->u.double_ : -1;
                    mpv_free_node_contents(&node);
                }
            }
            printf("END_FILE %d: reason %d, error %d, mak_read_error %d, mak_open_cause %d, "
                   "mak_position %.3f\n", s->ends, ef->reason, ef->error, ef->mak_read_error,
                   ef->mak_open_cause, ef->mak_position);
            s->ends++;
        }
        if (e->event_id == MPV_EVENT_HOOK) {
            if (unresolved) {
                int r = mpv_set_property_string(h, "network-unresolved", "yes");
                mt_check(r >= 0, "network-unresolved can be set (%s)", mpv_error_string(r));
            }
            mpv_hook_continue(h, ((mpv_event_hook *)e->data)->id);
        }
        if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
            mpv_event_log_message *m = e->data;
            s->joined += strstr(m->text, "ranges joined!") != NULL;
            if (m->log_level <= MPV_LOG_LEVEL_ERROR &&
                (!strcmp(m->prefix, "ffmpeg/audio") || !strcmp(m->prefix, "ad")))
                s->decode_errors++;
        }
        if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            mpv_event_property *p = e->data;
            if (!strcmp(p->name, "demuxer-read-cause"))
                snprintf(s->cause, sizeof s->cause, "%s",
                         p->format == MPV_FORMAT_STRING ? *(char **)p->data : "");
            if (!strcmp(p->name, "network-held")) {
                s->held = p->format == MPV_FORMAT_FLAG ? *(int *)p->data : -1;
                s->held_seen |= s->held == 1;
                if (s->held == 1)
                    memcpy(s->cause_at_held, s->cause, sizeof s->cause);
            }
        }
    }
}

static int flag_now(mpv_handle *h, const char *name)
{
    int f = 0;
    return mpv_get_property(h, name, MPV_FORMAT_FLAG, &f) >= 0 ? f : -1;
}

static int64_t int_now(mpv_handle *h, const char *name)
{
    int64_t v = -2;
    mpv_get_property(h, name, MPV_FORMAT_INT64, &v);
    return v;
}

// Whether the state of prop (waveform-data, loudness-scan-data) is want.
static int state_is(mpv_handle *h, const char *prop, const char *want)
{
    mpv_node n;
    if (mpv_get_property(h, prop, MPV_FORMAT_NODE, &n) < 0)
        return 0;
    mpv_node *f = pb_field(&n, "state");
    int is = f && f->format == MPV_FORMAT_STRING && !strcmp(f->u.string, want);
    mpv_free_node_contents(&n);
    return is;
}

// GET path from the server on port; returns whether it answered.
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

// A port of 127.0.0.1 nothing listens on: bound, then closed.
// Plays url alone to its end through ao_pcm into out (no network-hold).
static void play_pcm(const char *url, const char *out)
{
    mpv_handle *c = pb_create();
    mpv_set_option_string(c, "ao", "pcm");
    mpv_set_option_string(c, "ao-pcm-file", out);
    mpv_initialize(c);
    mt_cmd(c, "loadfile", url, NULL, NULL);
    struct st cs = {.held = -1};
    mt_wait_until(20, cs.ends >= 1, pump(c, 20, &cs));
    mpv_terminate_destroy(c);
}

// Whether the two files have the same bytes; their sizes in *a and *b.
static int same_bytes(const char *pa, const char *pb, long *a, long *b)
{
    FILE *fa = fopen(pa, "rb"), *fb = fopen(pb, "rb");
    int same = fa && fb;
    *a = *b = -1;
    if (same) {
        fseek(fa, 0, SEEK_END); fseek(fb, 0, SEEK_END);
        *a = ftell(fa); *b = ftell(fb);
        rewind(fa); rewind(fb);
        same = *a == *b;
        for (int x, y; same && (x = fgetc(fa)) != EOF;) {
            y = fgetc(fb);
            same = x == y;
        }
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

static int closed_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    socklen_t len = sizeof a;
    int port = 0;
    if (fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof a) == 0 &&
        getsockname(fd, (struct sockaddr *)&a, &len) == 0)
        port = ntohs(a.sin_port);
    if (fd >= 0)
        close(fd);
    return port;
}

int main(int argc, char **argv)
{
    static const char *modes[] = {"hold", "retry", "loop", "open", "prev", "content", "off",
                                  "seekfail", "seekmp4", "live", "adopt", "gapless", "gone", "gone400", "refused", "blocked",
                                  "busy", "unhold", "prevblocked", "prevserver",
                                  "joined", "slowretry", "analysis", "demuxerr",
                                  "demuxerrhttp", "segments", "unresolved", NULL};
    const char *mode = argc > 1 ? argv[1] : "";
    int known = 0;
    for (int n = 0; modes[n]; n++)
        known |= !strcmp(mode, modes[n]);
    if (argc < 4 || !known) {
        fprintf(stderr, "usage: %s hold|retry|loop|open|prev|content|off|seekfail|seekmp4|live|adopt|"
                "gapless|gone|gone400|refused|blocked|busy|unhold|prevblocked|prevserver|joined|"
                "slowretry|analysis|demuxerr|demuxerrhttp|segments|unresolved "
                "<fixtures> <tmpdir>\n",
                argv[0]);
        return 2;
    }
    int m_hold = !strcmp(mode, "hold"), m_retry = !strcmp(mode, "retry"),
        m_loop = !strcmp(mode, "loop"), m_open = !strcmp(mode, "open"),
        m_content = !strcmp(mode, "content"), m_off = !strcmp(mode, "off"),
        m_prev = !strncmp(mode, "prev", 4), m_seekfail = !strcmp(mode, "seekfail"),
        m_live = !strcmp(mode, "live"), m_adopt = !strcmp(mode, "adopt"),
        m_gapless = !strcmp(mode, "gapless"), m_gone = !strncmp(mode, "gone", 4),
        m_refused = !strcmp(mode, "refused"),
        m_blocked = !strcmp(mode, "blocked"), m_busy = !strcmp(mode, "busy"),
        m_unhold = !strcmp(mode, "unhold"), m_joined = !strcmp(mode, "joined"),
        m_slow = !strcmp(mode, "slowretry"), m_analysis = !strcmp(mode, "analysis"),
        m_demuxerr = !strncmp(mode, "demuxerr", 8), m_segments = !strcmp(mode, "segments"),
        m_unresolved = !strcmp(mode, "unresolved"), m_seekmp4 = !strcmp(mode, "seekmp4");
    // The cause of the file that prev holds, and what the server answers it.
    int prev_cause = !strcmp(mode, "prevblocked") ? 3 : !strcmp(mode, "prevserver") ? 4 : 1;
    const char *port = getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0";
    char url[1024], local[1024];
    if (m_prev && prev_cause != 1)
        snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port,
                 prev_cause == 3 ? "s403.flac" : "s500.flac");
    else if (m_unresolved)
        snprintf(url, sizeof url, "resolve://1");
    else if (m_open || m_prev)
        snprintf(url, sizeof url, "http://127.0.0.1:%d/n.flac", closed_port());
    else if (!strcmp(mode, "demuxerr") || m_segments)
        snprintf(url, sizeof url, "%s/%s", argv[2], m_segments ? "hls.m3u8" : "n.flac");
    else
        snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port,
                 m_content ? "s404.flac" : m_seekfail || m_joined ? "n.wav" : m_live ? "n.aac"
                 : m_gapless ? "n.m4a" : m_seekmp4 ? "na.m4a" : "n.flac");
    snprintf(local, sizeof local, "%s/short.flac", argv[2]);

    char clean[1100], cut[1100];
    snprintf(clean, sizeof clean, "%s/clean.wav", argv[3]);
    snprintf(cut, sizeof cut, "%s/cut.wav", argv[3]);
    if (m_gapless) {
        char file[1100];
        snprintf(file, sizeof file, "%s/n.m4a", argv[2]);
        play_pcm(file, clean);
    }

    mpv_handle *h = pb_create();
    if (m_gapless) {
        mpv_set_option_string(h, "ao", "pcm");
        mpv_set_option_string(h, "ao-pcm-file", cut);
    }
    mpv_set_option_string(h, "cache", "yes");
    mpv_set_option_string(h, "demuxer-seekable-cache", "yes");
    mpv_set_option_string(h, "prefetch-playlist", "yes");
    mpv_set_option_string(h, "gapless-audio", "yes");
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
    mpv_set_option_string(h, "network-timeout", "5");
    if (m_loop)
        mpv_set_option_string(h, "loop-file", "inf");
    if (m_seekfail)
        mpv_set_option_string(h, "demuxer-max-back-bytes", "0");
    if (m_prev) // short.flac would end before the playlist-prev
        mpv_set_option_string(h, "pause", "yes");
    mpv_initialize(h);

    int r = mpv_set_property_string(h, "network-hold", m_off || m_adopt ? "no" : "yes");
    mt_check(r >= 0, "network-hold can be set (%s)", mpv_error_string(r));
    if (r < 0) {
        mpv_terminate_destroy(h);
        return mt_result();
    }
    mt_check(flag_now(h, "network-held") == 0, "network-held no without a file (%d)",
             flag_now(h, "network-held"));
    mpv_observe_property(h, 2, "demuxer-read-cause", MPV_FORMAT_STRING);
    mpv_observe_property(h, 1, "network-held", MPV_FORMAT_FLAG);
    mpv_request_log_messages(h, m_joined ? "v" : "error");

    if (m_analysis) {
        mpv_set_property_string(h, "waveform-enabled", "yes");
        mpv_set_property_string(h, "loudness-scan-enabled", "yes");
    }
    if (m_segments) {
        have_hold = 1;
        mpv_set_property_string(h, "cache-secs", "1");
    }

    struct st s = {.held = -1};
    if (m_unresolved) {
        mpv_hook_add(h, 0, "on_load", 0);
        unresolved = 1;
        mt_cmd(h, "loadfile", url, NULL, NULL);
        mt_cmd(h, "loadfile", local, "append", NULL);
        mt_wait_until(5, s.ends >= 1, pump(h, 20, &s));
        pump(h, 500, &s);
        mt_check(s.ends == 1 && s.end[0].reason == MPV_END_FILE_REASON_ERROR &&
                 s.end[0].mak_open_cause == 1, "END_FILE error with mak_open_cause 1 (%d)",
                 s.end[0].mak_open_cause);
        mt_check(s.loaded == 0, "short.flac not loaded (%d)", s.loaded);
        mt_check(flag_now(h, "idle-active") == 1, "idle");
        mt_check(int_now(h, "playlist-count") == 2, "the playlist kept (%lld)",
                 (long long)int_now(h, "playlist-count"));
        unresolved = 0;
        s = (struct st){.held = -1};
        mt_cmd(h, "playlist-play-index", "0", NULL, NULL);
        mt_wait_until(5, s.loaded >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].mak_open_cause == 2,
                 "the next load has the flag off: mak_open_cause 2 (%d)", s.end[0].mak_open_cause);
        mt_check(s.loaded == 1, "short.flac loads (%d)", s.loaded);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    if (m_demuxerr) {
        for (int n = 0; n < 2; n++) {
            s = (struct st){.held = -1};
            reads = 0;
            read_fail = n ? AVERROR(EIO) : AVERROR(EPERM);
            mt_cmd(h, "loadfile", url, NULL, NULL);
            mt_wait_until(5, s.held_seen || s.ends >= 1, pump(h, 20, &s));
            read_fail = 0;
            mt_check(!s.held_seen, "never held (%s)", n ? "EIO" : "EPERM");
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 1, "it ends: eof, mak_read_error 1");
            if (s.held_seen)
                mt_cmd(h, "stop", NULL, NULL, NULL);
            pump(h, 300, &s);
        }
        mpv_terminate_destroy(h);
        return mt_result();
    }
    if (m_segments) {
        mt_cmd(h, "loadfile", url, NULL, NULL);
        mt_wait_until(10, s.restarts >= 1, pump(h, 20, &s));
        mt_check(open_hold == 1, "opened with mak_network_hold 1 (%d)", open_hold);
        mpv_set_property_string(h, "network-hold", "no");
        mt_wait_until(5, set_hold == 0, pump(h, 20, &s));
        mt_check(set_hold == 0, "network-hold no: set to 0 at the next read (%d)", set_hold);
        mpv_set_property_string(h, "network-hold", "yes");
        mt_cmd(h, "seek", "0", "absolute", NULL);
        mt_wait_until(5, set_hold == 1, pump(h, 20, &s));
        mt_check(set_hold == 1, "network-hold yes: set to 1 again (%d)", set_hold);
        fail_after = 0;
        read_fail = AVERROR(ETIMEDOUT);
        mt_wait_until(10, s.held == 1 || s.ends, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "a segment that does not come: held");
        mt_check(fails == 1, "at its first error, not the eleventh (%d)", fails);
        read_fail = 0;
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "demuxer-read-retry accepted (%s)", mpv_error_string(r));
        mt_wait_until(10, s.ends, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].mak_read_error == 0 && s.end[0].mak_position > 3.4,
                 "hls.m3u8 to its end (%.3f)", s.ends ? s.end[0].mak_position : -1);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    if (m_prev) {
        mt_cmd(h, "loadfile", local, NULL, NULL);
        mt_cmd(h, "loadfile", url, "append", NULL);
        mt_cmd(h, "loadfile", local, "append", NULL);
        mt_cmd(h, "playlist-play-index", "2", NULL, NULL);
        mt_wait_until(10, s.loaded >= 1, pump(h, 20, &s));
        mt_check(s.loaded == 1 && int_now(h, "playlist-pos") == 2, "on the last (%d, %lld)",
                 s.loaded, (long long)int_now(h, "playlist-pos"));
        int before = s.ends;
        mt_cmd(h, "playlist-prev", "weak", NULL, NULL);
        mt_wait_until(10, s.ends >= before + 2, pump(h, 20, &s));
        pump(h, 2000, &s);
        int failed = 0;
        for (int n = 0; n < s.ends; n++)
            failed |= s.end[n].reason == MPV_END_FILE_REASON_ERROR &&
                      s.end[n].mak_open_cause == prev_cause;
        mt_check(failed, "END_FILE error with mak_open_cause %d", prev_cause);
        mt_check(s.loaded == 1, "not on back to the first (%d loaded)", s.loaded);
        mt_check(int_now(h, "playlist-pos") == -1, "no current entry (%lld)",
                 (long long)int_now(h, "playlist-pos"));
        mt_check(flag_now(h, "idle-active") == 1, "idle");
    } else if (m_gapless) {
        mt_cmd(h, "loadfile", url, NULL, NULL);
    } else if (m_adopt) {
        mt_cmd(h, "loadfile", local, NULL, NULL);
        mt_cmd(h, "loadfile", url, "append", NULL);
    } else {
        mt_cmd(h, "loadfile", url, NULL, NULL);
        if (!m_loop)
            mt_cmd(h, "loadfile", local, "append", NULL);
    }

    if (m_adopt) {
        mt_wait_until(10, mt_str_is(h, "prefetch-state", "ready"), pump(h, 20, &s));
        mt_check(mt_str_is(h, "prefetch-state", "ready"), "n.flac prefetched");
        mt_check(s.ends == 0, "short.flac still plays (%d)", s.ends);
        mt_check(mpv_set_property_string(h, "network-hold", "yes") >= 0, "network-hold yes");
        mt_check(http_get(port, "/up"), "the server is back");
        mt_wait_until(20, s.ends >= 2, pump(h, 20, &s));
        mt_check(s.ends >= 2 && s.end[1].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[1].mak_read_error == 0 && s.end[1].mak_position > 3.5,
                 "n.flac opened again, to its end: eof, no read error, past 3.5 s (%.3f)",
                 s.ends >= 2 ? s.end[1].mak_position : -1);
    }

    if (m_hold || m_loop) {
        mt_wait_until(20, s.held_seen, pump(h, 20, &s));
        mt_check(s.held_seen, "network-held notified yes");
        pump(h, 1500, &s);
        double pos = -1;
        mt_double(h, "time-pos", &pos);
        mt_check(s.ends == 0, "no END_FILE while held (%d)", s.ends);
        mt_check(s.loaded == 1, "only n.flac loaded (%d)", s.loaded);
        mt_check(int_now(h, "playlist-pos") == 0, "playlist-pos 0 (%lld)",
                 (long long)int_now(h, "playlist-pos"));
        mt_check(flag_now(h, "pause") == 0, "the pause untouched (%d)", flag_now(h, "pause"));
        mt_check(pos > 2.4 && pos < 3.0, "waits at the cut, 2.4 to 3 s (%.3f)", pos);
        if (m_loop) {
            mt_check(s.restarts == 1, "no loop seek: one playback-restart (%d)", s.restarts);
        } else {
            mt_check(mt_str_is(h, "prefetch-state", "idle"), "the next entry not prefetched");
            // The decoder keeps its state: no end reached, the player
            // waits for the cache as on a slow network.
            mt_check(flag_now(h, "eof-reached") == 0, "eof-reached no while held (%d)",
                     flag_now(h, "eof-reached"));
            mt_check(flag_now(h, "paused-for-cache") == 1, "paused-for-cache yes while held (%d)",
                     flag_now(h, "paused-for-cache"));
            mt_check(http_get(port, "/up"), "the server is back");
            r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
            mt_check(r >= 0, "demuxer-read-retry accepted while held (%s)",
                     mpv_error_string(r));
            mt_wait_until(5, s.held == 0, pump(h, 20, &s));
            mt_check(s.held == 0, "network-held no after the retry");
            mt_wait_until(15, s.ends >= 1 && s.loaded >= 2, pump(h, 20, &s));
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 0,
                     "n.flac to its end: eof, no read error");
            mt_check(s.ends >= 1 && s.end[0].mak_skipped_segments == 0,
                     "no segment lost (%lld)", s.ends ? (long long)s.end[0].mak_skipped_segments : -1);
            mt_check(s.ends >= 1 && s.end[0].mak_position > 3.5,
                     "n.flac ends past 3.5 s (%.3f)", s.ends ? s.end[0].mak_position : -1);
            mt_check(s.loaded >= 2, "short.flac follows (%d)", s.loaded);
            mt_check(s.decode_errors == 0, "no decoder error at the cut (%d)", s.decode_errors);
            mt_check(s.restarts_at_end == 1, "no seek of the player: one playback-restart (%d)",
                     s.restarts_at_end);
        }
    }

    if (m_gone || m_refused || m_blocked || m_busy) {
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "n.flac held at the cut");
        mt_check(mt_str_is(h, "demuxer-read-cause", "network"),
                 "demuxer-read-cause network for the cut");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "demuxer-read-retry accepted (%s)", mpv_error_string(r));
        pump(h, 500, &s);
        if (m_refused) {
            mt_wait_until(10, s.ends >= 1 && s.loaded >= 2, pump(h, 20, &s));
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 1 && s.end[0].mak_position < 3.0,
                     "the file refused ends at the cut: eof, mak_read_error 1 (%.3f)",
                     s.ends ? s.end[0].mak_position : -1);
            mt_check(s.loaded >= 2, "short.flac follows (%d)", s.loaded);
        } else {
            mt_wait_until(10, flag_now(h, "network-held") == 1, pump(h, 20, &s));
            mt_check(flag_now(h, "network-held") == 1 && s.ends == 0, "held again (%d)",
                     s.ends);
            const char *cause = m_gone ? "gone" : m_blocked ? "blocked" : "server";
            char *got = mpv_get_property_string(h, "demuxer-read-cause");
            mt_check(got && !strcmp(got, cause), "demuxer-read-cause %s (%s)", cause,
                     got ? got : "unavailable");
            mt_check(!strcmp(s.cause, cause), "demuxer-read-cause notified %s (%s)", cause,
                     s.cause);
            // A client that decides at network-held (the kit) has the cause
            // by then: it is notified before, not with the next cache update.
            mt_check(!strcmp(s.cause_at_held, cause),
                     "demuxer-read-cause %s notified before network-held (%s)", cause,
                     s.cause_at_held);
            mpv_free(got);
            if (m_gone)
                mt_check(mpv_set_property_string(h, "demuxer-read-skip", "yes") < 0,
                         "demuxer-read-skip refused for a file");
            double after = -1;
            mt_double(h, "demuxer-retry-after", &after);
            if (m_busy)
                mt_check(after == 9 || after == 0,
                         "demuxer-retry-after 9, or 0 with an FFmpeg without V4 (%g)", after);
            else
                mt_check(after == 0, "demuxer-retry-after 0 (%g)", after);
            mt_check(http_get(port, "/up"), "the server is back");
            r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
            mt_check(r >= 0, "the last retry accepted (%s)", mpv_error_string(r));
            mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 0 && s.end[0].mak_position > 3.5,
                     "n.flac to its end: eof, no read error, past 3.5 s");
        }
    }

    if (m_slow) {
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "n.flac held at the cut");
        mt_check(flag_now(h, "demuxer-read-retry") == 0, "demuxer-read-retry reads no");
        double t0 = mt_now();
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "demuxer-read-retry accepted (%s)", mpv_error_string(r));
        for (int n = 0; n < 3; n++) {
            pump(h, 700, &s);
            mt_check(flag_now(h, "demuxer-read-retry") == 1, "reads yes while it waits (%d)",
                     flag_now(h, "demuxer-read-retry"));
            r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
            mt_check(r < 0, "another one refused meanwhile (%s)", mpv_error_string(r));
        }
        mt_wait_until(25, flag_now(h, "network-held") == 1, pump(h, 20, &s));
        double took = mt_now() - t0;
        mt_check(flag_now(h, "network-held") == 1, "held again");
        mt_check(took > 4 && took < 13, "after the one attempt (%.1f s)", took);
        mt_check(flag_now(h, "demuxer-read-retry") == 0, "reads no again");
        mt_check(http_get(port, "/up"), "the server is back");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "the last retry accepted (%s)", mpv_error_string(r));
        mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0 && s.end[0].mak_position > 3.5,
                 "n.flac to its end: eof, no read error, past 3.5 s");
    }

    if (m_analysis) {
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "n.flac held at the cut");
        for (int n = 0; n < 3; n++) {
            // The last attempt is the one of a seek back in the cache.
            if (n == 2)
                mt_cmd(h, "seek", "1", "absolute", NULL);
            else
                mpv_set_property_string(h, "demuxer-read-retry", "yes");
            pump(h, 700, &s);
            mt_wait_until(5, flag_now(h, "network-held") == 1, pump(h, 20, &s));
            mt_check(!state_is(h, "waveform-data", "failed"), "retry %d: the waveform not failed",
                     n + 1);
            mt_check(!state_is(h, "loudness-scan-data", "failed"),
                     "retry %d: the loudness not failed", n + 1);
        }
        mt_check(http_get(port, "/up"), "the server is back");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "the last retry accepted (%s)", mpv_error_string(r));
        mt_wait_until(5, s.ends || (state_is(h, "waveform-data", "ready") &&
                                    state_is(h, "loudness-scan-data", "ready")), pump(h, 20, &s));
        mt_check(state_is(h, "waveform-data", "ready"), "the waveform ready");
        mt_check(state_is(h, "loudness-scan-data", "ready"), "the loudness ready");
    }

    if (m_retry) {
        mt_wait_until(10, s.loaded >= 1, pump(h, 20, &s));
        // The read error comes at once (reconnect off), the cache holds the
        // first 2.6 s.
        mt_wait_until(5, flag_now(h, "demuxer-read-error") == 1, pump(h, 20, &s));
        mt_check(flag_now(h, "demuxer-read-error") == 1, "the read error, with the cache playing");
        mt_check(http_get(port, "/up"), "the server is back");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "demuxer-read-retry accepted (%s)", mpv_error_string(r));
        mt_wait_until(5, flag_now(h, "demuxer-read-error") == 0, pump(h, 20, &s));
        mt_check(flag_now(h, "demuxer-read-error") == 0, "reads again");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r < 0, "demuxer-read-retry refused with no read error (%s)",
                 mpv_error_string(r));
        mt_wait_until(15, s.ends >= 1, pump(h, 20, &s));
        mt_check(!s.held_seen, "never held");
        mt_check(s.restarts_at_end == 1, "no seek of the player: one playback-restart (%d)",
                 s.restarts_at_end);
        mt_check(s.decode_errors == 0, "no decoder error at the seam (%d)", s.decode_errors);
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0 && s.end[0].mak_position > 3.5,
                 "n.flac to its end: eof, no read error, past 3.5 s");
    }

    if (m_gapless) {
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "n.m4a held at the cut");
        for (int n = 0; n < 2 && s.held == 1; n++) {
            r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
            mt_check(r >= 0, "retry %d accepted while the server is away (%s)", n + 1,
                     mpv_error_string(r));
            pump(h, 300, &s);
            mt_wait_until(5, s.held == 1, pump(h, 20, &s));
            mt_check(s.held == 1 && s.ends == 0, "retry %d failed: held again", n + 1);
        }
        mt_check(http_get(port, "/up"), "the server is back");
        r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
        mt_check(r >= 0, "the last retry accepted (%s)", mpv_error_string(r));
        mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0, "n.m4a to its end: eof, no read error");
        mpv_terminate_destroy(h);
        h = NULL;
        long a, b;
        int same = same_bytes(clean, cut, &a, &b);
        mt_check(same, "the samples of a clean play, none lost (clean %ld bytes, cut %ld)", a, b);
    }

    if (m_live) {
        mt_wait_until(20, s.held_seen || s.ends, pump(h, 20, &s));
        mt_check(s.held_seen, "network-held notified yes");
        mt_check(s.ends == 0, "no END_FILE at the cut (%d, at %.3f)", s.ends,
                 s.ends ? s.end[0].mak_position : -1);
        mt_check(flag_now(h, "eof-reached") == 0, "eof-reached no while held (%d)",
                 flag_now(h, "eof-reached"));
        if (s.held_seen && !s.ends) {
            mt_check(http_get(port, "/up"), "the server is back");
            r = mpv_set_property_string(h, "demuxer-read-retry", "yes");
            mt_check(r >= 0, "demuxer-read-retry accepted while held (%s)",
                     mpv_error_string(r));
            mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 0 && s.end[0].mak_position > 3.5,
                     "n.aac to its end: eof, no read error, past 3.5 s (%.3f)",
                     s.ends ? s.end[0].mak_position : -1);
            mt_check(s.decode_errors == 0, "no decoder error at the cut (%d)", s.decode_errors);
        }
    }

    if (m_seekfail) {
        double max_pos = 0, at = 0;
        mt_wait_until(10, mt_double(h, "time-pos", &at) >= 0 && at > 2, pump(h, 20, &s));
        mt_check(at > 2 && !s.ends, "plays past 2 s (%.3f)", at);
        mt_cmd(h, "seek", "0", "absolute", NULL);
        mt_wait_until(5, s.held_seen || (mt_double(h, "time-pos", &at) >= 0 && at < 1),
                      pump(h, 20, &s));
        for (double until = mt_now() + 10; mt_now() < until && !s.held_seen && !s.ends;) {
            pump(h, 20, &s);
            double pos = -1;
            if (mt_double(h, "time-pos", &pos) >= 0 && pos > max_pos)
                max_pos = pos;
        }
        mt_check(s.held_seen, "network-held notified yes");
        mt_check(s.ends == 0, "no END_FILE while held (%d)", s.ends);
        mt_check(max_pos < 0.5, "nothing played from the wrong byte (time-pos %.3f)", max_pos);
        mt_check(http_get(port, "/up"), "the server is back");
        mt_cmd(h, "seek", "0", "absolute", NULL);
        mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0 && s.end[0].mak_position > 5.5,
                 "n.wav to its end: eof, no read error, past 5.5 s (%.3f)",
                 s.ends ? s.end[0].mak_position : -1);
    }

    if (m_seekmp4) {
        mt_wait_until(10, s.restarts >= 1, pump(h, 20, &s));
        pump(h, 200, &s);
        double cached = 0;
        mpv_get_property(h, "demuxer-cache-time", MPV_FORMAT_DOUBLE, &cached);
        mt_check(cached < 30, "57 s is far from what was read (%.3f)", cached);
        mt_cmd(h, "seek", "57", "absolute", NULL);
        mt_wait_until(10, s.held == 1 || s.ends, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "held at the seek (held %d, %d END_FILE)",
                 s.held, s.ends);
        char *cause = mpv_get_property_string(h, "demuxer-read-cause");
        mt_check(cause && !strcmp(cause, "network"), "the cause is the network (%s)",
                 cause ? cause : "-");
        mpv_free(cause);
        mt_cmd(h, "seek", "55", "absolute", NULL);
        pump(h, 1500, &s);
        mt_check(flag_now(h, "network-held") == 1 && s.ends == 0,
                 "held again after another seek (%d END_FILE)", s.ends);
        mt_check(http_get(port, "/up"), "the server is back");
        mt_cmd(h, "seek", "57", "absolute", NULL);
        mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0 && s.end[0].mak_position > 59,
                 "na.m4a to its end: eof, no read error, past 59 s (%.3f)",
                 s.ends ? s.end[0].mak_position : -1);
        mt_check(s.decode_errors == 0, "no decoder error (%d)", s.decode_errors);
    }

    if (m_open) {
        mt_wait_until(10, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_ERROR &&
                 s.end[0].mak_open_cause == 1, "END_FILE error with mak_open_cause 1");
        pump(h, 2000, &s);
        mt_check(s.loaded == 0, "short.flac not loaded (%d)", s.loaded);
        mt_check(int_now(h, "playlist-count") == 2, "the playlist kept (%lld)",
                 (long long)int_now(h, "playlist-count"));
        mt_check(int_now(h, "playlist-pos") == -1, "no current entry (%lld)",
                 (long long)int_now(h, "playlist-pos"));
        mt_check(flag_now(h, "idle-active") == 1, "idle");
        mt_cmd(h, "playlist-play-index", "1", NULL, NULL);
        mt_wait_until(5, s.loaded >= 1, pump(h, 20, &s));
        mt_check(s.loaded >= 1, "playlist-play-index 1 plays short.flac");
    }

    if (m_joined) {
        mt_wait_until(10, s.restarts >= 1, pump(h, 20, &s));
        pump(h, 300, &s);
        mt_cmd(h, "seek", "4", "absolute", NULL);
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "held at the cut, after the seek ahead");
        mt_cmd(h, "seek", "0", "absolute", NULL);
        mt_wait_until(5, s.held == 0, pump(h, 20, &s));
        mt_check(s.held == 0, "the seek back ends the hold");
        mt_wait_until(20, s.ends >= 1, pump(h, 20, &s));
        mt_check(s.joined >= 1, "the two ranges were joined (%d)", s.joined);
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 0 && s.end[0].mak_position > 5.5,
                 "n.wav to its end: eof, no read error, past 5.5 s (%.3f)",
                 s.ends ? s.end[0].mak_position : -1);
        mt_check(s.restarts_at_end == 3, "no seek but the two of the user (%d)",
                 s.restarts_at_end);
        mt_check(s.decode_errors == 0, "no decoder error at the join (%d)", s.decode_errors);
    }

    if (m_unhold) {
        mt_wait_until(20, s.held == 1, pump(h, 20, &s));
        mt_check(s.held == 1 && s.ends == 0, "n.flac held at the cut");
        pump(h, 500, &s);
        double t0 = mt_now();
        r = mpv_set_property_string(h, "network-hold", "no");
        mt_check(r >= 0, "network-hold no while held (%s)", mpv_error_string(r));
        mt_wait_until(10, s.ends >= 1 && s.loaded >= 2, pump(h, 20, &s));
        double took = mt_now() - t0;
        mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                 s.end[0].mak_read_error == 1 && s.end[0].mak_position < 3.0,
                 "the wait ends at the cut: eof, mak_read_error 1 (%.3f)",
                 s.ends ? s.end[0].mak_position : -1);
        mt_check(took < 2.0, "at once, with no read to wake it (%.2f s)", took);
        mt_check(s.held == 0, "network-held no (%d)", s.held);
        mt_check(s.loaded >= 2, "short.flac follows (%d)", s.loaded);
    }

    if (m_content || m_off) {
        mt_wait_until(30, s.loaded >= (m_off ? 2 : 1), pump(h, 20, &s));
        mt_check(s.loaded >= (m_off ? 2 : 1), "short.flac loads after it (%d)", s.loaded);
        if (m_content)
            mt_check(s.ends >= 1 && s.end[0].mak_open_cause == 2, "the content, cause 2");
        if (m_off)
            mt_check(s.ends >= 1 && s.end[0].reason == MPV_END_FILE_REASON_EOF &&
                     s.end[0].mak_read_error == 1, "n.flac: eof with mak_read_error 1");
        if (m_off && s.ends >= 1) {
            mt_check(s.node_read_error == 1, "the node form: read_error (%d)", s.node_read_error);
            mt_check(s.node_position == s.end[0].mak_position && s.node_position > 2,
                     "the node form: position %.3f (%.3f)", s.end[0].mak_position, s.node_position);
            mt_check(s.node_duration == s.end[0].mak_duration && s.node_duration > 3.9,
                     "the node form: duration %.3f (%.3f)", s.end[0].mak_duration, s.node_duration);
        }
        mt_check(!s.held_seen, "never held");
    }

    if (h)
        mpv_terminate_destroy(h);
    return mt_result();
}
