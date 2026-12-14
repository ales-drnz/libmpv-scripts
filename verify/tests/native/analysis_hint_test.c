// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_hint_test <mode> <fixtures> <tmpdir>: the waveform of an HTTP
// stream that cannot seek and tells no length (a transcode, mpv_audio_kit
// #29), decoded from mpv's cache with the length the per-file option
// waveform-duration-hint gives. hint.opus (Ogg Opus, 30 s of pink noise,
// about 330 KB) comes from slow_http.py at 60000 bytes a second as a
// chunked response, without Content-Length or byte ranges (run.sh): mpv
// knows neither its length nor how to seek it. Waveform and loudness on,
// paused.
//   exact  hint 30 s: "decoding" while the cache fills, then "ready" with
//          every bin filled, the loudness ready, one GET (r19 grows the
//          waveform from playback, "rolling", and never decodes it).
//   short  hint 20 s: the pass ends at 20 s of audio, before the stream
//          has reached the cache: ready on the 20 s axis, every bin filled.
//   long   hint 45 s: the pass ends at the end of the stream: ready on the
//          45 s axis, the bins up to 30 s filled and the rest left out
//          (trimmed as for a duration that overshoots), no hole between.
//   none   no hint: as before, the waveform rolls from playback and the
//          loudness scan is unavailable, after the whole stream is cached.
//   full   hint 30 s, with a cache of 100 KiB: the cache fills before the
//          end of the stream and cuts the pass. No second request (it
//          would start a second transcode): the waveform grows from
//          playback on the 30 s axis, the loudness scan is unavailable.
//   nocache  hint 30 s, cache off: no cache to feed from, the same.
//   cut    hint 30 s, the response cut inside a chunk at 165000 bytes
//          (about 14 s, run.sh): the pass ends on a read error, which is
//          no end of the stream. Not ready, no loudness of half the
//          stream: grown from playback on the 30 s axis, the loudness
//          scan unavailable, one GET, and eof-cached never yes.
//   forced  hint 30 s with force-seekable: a stream that only seeks on
//          request is decoded from the cache as in exact, with one GET.
//   forcednone  no hint, with force-seekable: rolls as in none, one GET.
//   huge   hint 1e300 s, past the longest axis (MAK_WAVEFORM_FED_MAX_SECS):
//          the option refuses it, as in none.
//   range  b.flac (30 s) with byte ranges at 600000 bytes a second and a
//          hint of 10 s: a seekable file does not read the hint, ready on
//          mpv's own 30 s.
//   known  b.flac without byte ranges, with Content-Length (cannot seek,
//          mpv knows its 30 s), hint 10 s: mpv's duration wins, ready on
//          30 s with the loudness of the whole file, one GET.
//   estimate  est.mp3 (30 s) the same way, hint 30 s: lavf estimates its
//          length from the bitrate (13 s), which is no length mpv knows.
//          The hint wins: ready on 30 s, filled to its end, one GET
//          (r21 took the 13 s and cut the waveform there).
//
// The FFmpeg of run.sh (the system one) decides the end of a chunked body
// alone: FFmpeg 9 ends a whole one with an error and one cut inside a
// chunk as a plain end, the reverse of the FFmpeg libmpv-scripts ships
// (patch_ffmpeg_http_read_errors.py). On hint.opus, avio_read_partial
// below stands in for the shipped one in both senses: the end of a body
// that brought the whole file is AVERROR_EOF, any other end AVERROR(EIO).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <sys/stat.h>
#include <libavutil/error.h>
#include "analysis_test.h"

// The size of the file served chunked, 0 off (see above).
static int64_t chunked_size;

int avio_read_partial(void *s, unsigned char *buf, int size)
{
    static int (*real)(void *, unsigned char *, int);
    static void *player;
    static int64_t got;
    if (!real)
        real = (int (*)(void *, unsigned char *, int))dlsym(RTLD_NEXT, "avio_read_partial");
    int r = real(s, buf, size);
    // The player's stream only, the first context to read.
    if (!chunked_size || (player && s != player))
        return r;
    player = s;
    if (r > 0) {
        got += r;
    } else if (r != AVERROR_EXIT) {
        int whole = got >= chunked_size;
        printf("     stand-in: the body ends after %lld of %lld bytes (%d): %s\n",
               (long long)got, (long long)chunked_size, r, whole ? "AVERROR_EOF" : "EIO");
        r = whole ? AVERROR_EOF : AVERROR(EIO);
    }
    return r;
}

// Whether the end of the stream has reached the demuxer cache.
static int eof_cached(mpv_handle *h)
{
    mpv_node n;
    if (mpv_get_property(h, "demuxer-cache-state", MPV_FORMAT_NODE, &n) < 0)
        return 0;
    mpv_node *f = an_field(&n, "eof-cached");
    int eof = f && f->format == MPV_FORMAT_FLAG && f->u.flag;
    mpv_free_node_contents(&n);
    return eof;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s exact|short|long|none|full|nocache|cut|forced|forcednone"
                "|huge|range|known|estimate <fixtures> <tmpdir>\n",
                argv[0]);
        return 2;
    }
    const char *mode = argv[1];
    int range = !strcmp(mode, "range"), known = !strcmp(mode, "known");
    int est = !strcmp(mode, "estimate");
    int cut = !strcmp(mode, "cut"), huge = !strcmp(mode, "huge");
    int forced = !strncmp(mode, "forced", 6);
    int grown = !strcmp(mode, "full") || !strcmp(mode, "nocache") || cut;
    const char *hint = !strcmp(mode, "exact") || grown || !strcmp(mode, "forced") || est ? "30"
                     : !strcmp(mode, "short") ? "20" : !strcmp(mode, "long") ? "45"
                     : range || known ? "10" : huge ? "1e300" : NULL;
    // The modes that roll from playback: no hint, or one the option refuses.
    int rolls = !hint || huge;
    char url[256], opt[64], path[1100];
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0",
             range || known ? "b.flac" : est ? "est.mp3" : "hint.opus");
    snprintf(opt, sizeof opt, "waveform-duration-hint=%s", hint ? hint : "");
    snprintf(path, sizeof path, "%s/hint.opus", argv[2]);
    struct stat st;
    if (!range && !known && !est && stat(path, &st) == 0)
        chunked_size = st.st_size;
    mpv_handle *h = an_create();
    // The modes that end on a cut pass keep mpv's verbose log next to the
    // server's: it shows how the pass ended when one of them fails.
    if (grown) {
        snprintf(path, sizeof path, "%s.mpv.log", argv[3]);
        mpv_set_option_string(h, "log-file", path);
    }
    if (!strcmp(mode, "full"))
        mpv_set_option_string(h, "demuxer-max-bytes", "100KiB");
    if (!strcmp(mode, "nocache"))
        mpv_set_option_string(h, "cache", "no");
    if (forced)
        mpv_set_option_string(h, "force-seekable", "yes");
    mpv_initialize(h);
    an_flag(h, "waveform-enabled", 1);
    an_flag(h, "loudness-scan-enabled", 1);
    mpv_set_property_string(h, "pause", "yes");
    const char *load[] = {"loadfile", url, "replace", "-1", hint ? opt : NULL, NULL};
    mpv_command(h, load);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "file loaded");

    struct an_wave w = {0};
    struct an_loud l = {0};
    int partials = 0, other = 0, eof_at_ready = -1;
    char other_state[32] = "";
    // A ceiling (mpv_test.h, rule 1). The 1.5 s after the end of a pass
    // that does not turn ready are a window (rule 2): no second request
    // and no other state comes in it.
    double t0 = mt_now(), max = mt_ceil(30), t_eof = 0, t_rolled = 0, t_grown = 0;
    while (mt_now() - t0 < max) {
        mpv_wait_event(h, 0.05);
        an_wave_free(&w);
        an_wave_read(h, &w);
        an_loud_read(h, &l);
        int eof = eof_cached(h);
        if (eof && !t_eof)
            t_eof = mt_now();
        if (eof_at_ready < 0 && !strcmp(w.state, "ready"))
            eof_at_ready = eof;
        if (an_final_wave(w.state) && an_final_loud(l.state))
            break;
        // Without a hint nothing ends: give up a while after the whole
        // stream is cached and the loudness scan is final.
        if (rolls && t_eof && an_final_loud(l.state) && !t_rolled)
            t_rolled = mt_now();
        if (rolls && t_rolled && mt_now() - t_rolled > 1.5)
            break;
        // Nor once it grows from playback: give up a while after.
        if (!strcmp(w.state, "progressive") && an_final_loud(l.state) && !t_grown)
            t_grown = mt_now();
        if (grown && t_grown && mt_now() - t_grown > 1.5)
            break;
        if (an_final_wave(w.state))
            continue;
        if (strcmp(w.state, "decoding")) {
            if (!other++)
                snprintf(other_state, sizeof other_state, "%s", w.state);
            continue;
        }
        partials += w.bins && w.coverage > 0 && w.coverage < w.total_bins;
    }
    printf("     after %.2f s (end cached at %.2f s): waveform %s, %d of %d bins "
           "filled, %lld total, %.2f s; %d partial snapshots, %d in another state "
           "(%s); loudness %s (%.2f LUFS)\n", mt_now() - t0, t_eof ? t_eof - t0 : -1,
           w.state, w.filled, w.bins, (long long)w.total_bins, w.duration_us / 1e6,
           partials, other, other ? other_state : "none", l.state, l.integrated);

    // The server's log: one line per GET. Each download starts at byte 0.
    char line[256];
    snprintf(path, sizeof path, "%s.http.log", argv[3]);
    FILE *f = fopen(path, "r");
    int gets = 0;
    while (f && fgets(line, sizeof line, f)) {
        printf("     server: %s", line);
        gets += strstr(line, " chunked") || strstr(line, "range=0-");
    }
    if (f)
        fclose(f);

    if (grown) {
        mt_check(!strcmp(w.state, "progressive") && w.duration_us == 30000000,
                 "the waveform grows from playback on the 30 s axis (%s, %.3f s)",
                 w.state, w.duration_us / 1e6);
        mt_check(!strcmp(l.state, "unavailable"), "the loudness scan is unavailable (%s)",
                 l.state);
        mt_check(gets == 1, "no second request (%d GETs from the start)", gets);
        if (cut) {
            int rerr = -1;
            mpv_get_property(h, "demuxer-read-error", MPV_FORMAT_FLAG, &rerr);
            mt_check(rerr == 1, "the cut is a read error (%d)", rerr);
            mt_check(!t_eof, "eof-cached never yes for the cut stream");
        }
    } else if (rolls) {
        mt_check(t_eof > 0, "the whole stream reached the cache");
        mt_check(!strcmp(w.state, "rolling"), "the waveform rolls from playback (%s)",
                 w.state);
        mt_check(!strcmp(l.state, "unavailable"), "the loudness scan is unavailable (%s)",
                 l.state);
        mt_check(gets == 1, "no second request (%d GETs from the start)", gets);
    } else {
        int64_t want_us = range || known ? 30000000 : (int64_t)atoi(hint) * 1000000;
        mt_check(!strcmp(w.state, "ready"), "the waveform is ready (%s)", w.state);
        mt_check(!other, "it reads decoding until it is ready (%d read %s)", other,
                 other ? other_state : "otherwise");
        mt_check(w.duration_us == want_us, "its axis is %.0f s (%.3f s)", want_us / 1e6,
                 w.duration_us / 1e6);
        mt_check(w.bins > 0 && w.filled == w.bins, "no hole: %d of %d bins filled",
                 w.filled, w.bins);
        // est.mp3: the gating keeps its loud noise only (about -3.4 LUFS).
        mt_check(!strcmp(l.state, "ready") && l.integrated > (est ? -10 : -30) &&
                 l.integrated < (est ? 0 : -10),
                 "the loudness is ready (%s, %.2f LUFS)", l.state, l.integrated);
        mt_check(gets == 1, "no second download (%d GETs from the start)", gets);
        if (!strcmp(mode, "exact") || forced || range || known || est)
            mt_check(w.bins >= w.total_bins - 2, "the axis is filled to its end "
                     "(%d of %lld bins)", w.bins, (long long)w.total_bins);
        if (!strcmp(mode, "exact"))
            mt_check(partials >= 3, "partial envelopes while the cache fills (%d)",
                     partials);
        if (!strcmp(mode, "short")) {
            mt_check(w.bins == w.total_bins, "every bin of the axis (%d of %lld)",
                     w.bins, (long long)w.total_bins);
            // The scan against the download of the cache: under valgrind
            // the stream is cached before the scan ends.
            if (mt_real_time("ready before the end of the stream was cached"))
                mt_check(eof_at_ready == 0, "ready before the end of the stream "
                         "was cached (%d)", eof_at_ready);
        }
        if (!strcmp(mode, "long"))
            // 30 s of a 45 s axis of 2000 bins.
            mt_check(w.total_bins == 2000 && w.bins >= 1300 && w.bins <= 1340,
                     "the bins past the end of the stream are left out "
                     "(%d of %lld)", w.bins, (long long)w.total_bins);
    }
    an_wave_free(&w);
    mpv_terminate_destroy(h);
    return mt_result();
}
