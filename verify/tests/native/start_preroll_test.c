// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// start_preroll_test <mode> <fixtures> <tmpdir>: a file played from `start`
// gives the samples it gives there when played whole, from the first one
// (patch_start_preroll.py). Played through ao=pcm at several starts, some of
// them in the first half second.
//   mp3, low   MP3 at 128 and at 8 kbit/s: 60 and 330 ms wrong without it
//   adts, opus AAC in ADTS and Opus
//   m4a        AAC in MP4, which has the 4 s of its source, no frame
//              less (it takes FFmpeg 9 to see one go, the kit has that test)
//   flac       lossless (control)
//   cue        a track of a .cue whose file before has another rate: the
//              output opens at the rate of the track
//   echo       an echo does not repeat what comes before `start`
// g_adts.aac has no noise substitution: its decoder makes that noise from all
// the packets before, so no seek gives the samples of the file played whole.
//   seek       mp3, the start being an exact seek sent while the file opens
//   playing, playing-echo
//              the same seek once the file plays, paused: nothing was written
//   cached     a seek into what is cached stays there, also when the 0.5 s
//              before it are not
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

static const char *filters = "";

enum { START, LOADING, PLAYING }; // when the seek is sent

static float *play(const char *file, const char *out, double start, int seek, long *frames)
{
    struct pb_ev ev = {0};
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "pcm");
    mpv_set_option_string(h, "ao-pcm-file", out);
    mpv_set_option_string(h, "ao-pcm-waveheader", "no");
    mpv_set_option_string(h, "audio-format", "float");
    mpv_set_option_string(h, "audio-channels", "mono");
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "af", filters);
    mt_check(mpv_initialize(h) >= 0, "initialized");
    char v[64] = "", at[64];
    snprintf(at, sizeof at, "%.6f", start);
    if (start > 0 && seek == START)
        snprintf(v, sizeof v, "start=%s", at);
    if (seek == LOADING)
        mpv_hook_add(h, 0, "on_load", 0);
    if (seek == PLAYING)
        mpv_set_property_string(h, "pause", "yes");
    int restarts = 0;
    const char *args[] = {"loadfile", file, "replace", "-1", v, NULL};
    mt_check(mpv_command(h, args) >= 0, "loadfile %s", v);
    double t0 = mt_now();
    while (ev.end_files < 1 && mt_now() - t0 < mt_ceil(20)) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id == MPV_EVENT_HOOK) {
            mt_cmd(h, "seek", at, "absolute+exact", NULL);
            mpv_hook_continue(h, ((mpv_event_hook *)e->data)->id);
        }
        ev.end_files += e->event_id == MPV_EVENT_END_FILE;
        if (seek == PLAYING && e->event_id == MPV_EVENT_PLAYBACK_RESTART && ++restarts <= 2) {
            if (restarts == 1)
                mt_cmd(h, "seek", at, "absolute+exact", NULL);
            else
                mpv_set_property_string(h, "pause", "no");
        }
    }
    mt_check(ev.end_files == 1, "played to the end");
    mpv_terminate_destroy(h);
    FILE *f = fopen(out, "rb");
    float *d = malloc(1 << 20 << 2);
    *frames = f ? fread(d, sizeof(float), 1 << 20, f) : 0;
    if (f)
        fclose(f);
    return d;
}

// The last sample of g, played from sample `from` of the whole file, that is
// not the one there, give or take the rounding of the start; 0 for none.
static long wrong_to(const float *whole, long nw, const float *g, long n, long from)
{
    long wrong = n + 1;
    for (long a = from - 1; a <= from + 1; a++) {
        long last = 0;
        for (long i = 0; i < n && a + i < nw; i++) {
            if (fabs((double)whole[a + i] - g[i]) > 1e-4)
                last = i + 1;
        }
        if (last < wrong)
            wrong = last;
    }
    return wrong;
}

static int cue(const char *fixtures)
{
    char file[4096];
    snprintf(file, sizeof file, "%s/rates.cue", fixtures);
    mpv_handle *h = mpv_create();
    mpv_set_option_string(h, "vid", "no");
    mpv_set_option_string(h, "ao", "null");
    mpv_set_option_string(h, "start", "#2");
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    // The rate of the output each time it is read, the first one included.
    int64_t rate = 0;
    int other = 0, right = 0;
    double t0 = mt_now();
    while (mt_now() - t0 < (right ? 1 : mt_ceil(15)) && right < 100) {
        mpv_wait_event(h, 0.002);
        if (mt_int(h, "audio-out-params/samplerate", &rate) < 0 || !rate)
            continue;
        other += rate != 96000;
        right += rate == 96000;
    }
    mt_check(right && !other, "the output opens at 96000 Hz (read %d times, "
             "another rate %d)", right, other);
    mpv_terminate_destroy(h);
    return mt_result();
}

static int echo(const char *fixtures, const char *tmp, int seek)
{
    char file[4096], out[4096];
    snprintf(file, sizeof file, "%s/loud_silent.flac", fixtures);
    snprintf(out, sizeof out, "%s/echo.raw", tmp);
    long n;
    const char *no = filters;
    filters = "lavfi=[aecho=0.8:0.9:300:0.5]";
    float *g = play(file, out, 2.1, seek, &n), peak = 0;
    filters = no;
    for (long i = 0; i < n; i++)
        peak = fmaxf(peak, fabsf(g[i]));
    mt_check(n > 40000 && peak < 1e-4,
             "silence from 2.1, 0.1 s after a loud part: %ld samples up to %.4f", n, peak);
    free(g);
    return mt_result();
}

// How many times the demuxer has read the file from another place.
static int64_t file_seeks(mpv_handle *h)
{
    mpv_node state = {0};
    int64_t count = -1;
    if (mpv_get_property(h, "demuxer-cache-state", MPV_FORMAT_NODE, &state) < 0)
        return count;
    mpv_node *n = pb_field(&state, "debug-low-level-seeks");
    if (n && n->format == MPV_FORMAT_INT64)
        count = n->u.int64;
    mpv_free_node_contents(&state);
    return count;
}

static int cached(const char *fixtures)
{
    char file[4096];
    snprintf(file, sizeof file, "%s/g_128.mp3", fixtures);
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "null");
    mpv_set_option_string(h, "pause", "yes");
    mpv_set_option_string(h, "cache", "yes");
    mpv_set_option_string(h, "start", "1.5");
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    pb_restarted(h);
    // What is cached starts at 1.0: 0.5 s before the start.
    const char *to[] = {"2.2", "1.2"};
    int64_t before = file_seeks(h);
    mt_check(before >= 0, "the count of seeks");
    for (int i = 0; i < 2; i++) {
        mt_cmd(h, "seek", to[i], "absolute+exact", NULL);
        pb_restarted(h);
        int64_t after = file_seeks(h);
        mt_check(after == before, "a seek to %s stays in the cache (%d seeks of the file)", to[i],
                 (int)(after - before));
    }
    mpv_terminate_destroy(h);
    return mt_result();
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1];
#define IS(m) (!strcmp(mode, m))
    if (IS("cue"))
        return cue(argv[2]);
    if (IS("echo") || IS("playing-echo"))
        return echo(argv[2], argv[3], IS("echo") ? START : PLAYING);
    if (IS("cached"))
        return cached(argv[2]);
    int seek = IS("seek") ? LOADING : !strncmp(mode, "playing", 7) ? PLAYING : START;
    char file[4096], out[4096];
    snprintf(file, sizeof file, "%s/%s", argv[2],
             IS("low") ? "g_low.mp3" : IS("adts") ? "g_adts.aac" :
             IS("m4a") ? "g_aac.m4a" :
             IS("opus") ? "g_opus.opus" : IS("flac") ? "g_full.flac" : "g_128.mp3");
    snprintf(out, sizeof out, "%s/start.raw", argv[3]);
    int rate = IS("low") ? 8000 : 48000;
    long nw, n;
    float *whole = play(file, out, 0, 0, &nw);
    if (IS("m4a"))
        mt_check(nw >= 4 * rate && nw < 4 * rate + 1024, "as long as its source, but for "
                 "the end of the last frame (%ld samples)", nw);
    const double starts[] = {0.02, 0.1, 0.3, 0.45, 0.7, 1.0, 1.5, 2.5};
    // Played whole, an MP3 of 8 kHz may begin up to 0.1 s before the time 0 of
    // its header (LAME 3.100, 529 samples). One shift for every start.
    long shift = 0;
    if (IS("low")) {
        float *g = play(file, out, starts[0], 0, &n);
        while (shift < rate / 10 &&
               wrong_to(whole, nw, g, n, lrint(starts[0] * rate) + shift))
            shift++;
        shift += shift > 0; // wrong_to() takes one sample less too
        printf("     the file begins %ld samples before its time 0\n", shift);
        mt_check(shift < rate / 10, "a start agrees with the whole file");
        free(g);
    }
    for (int s = 0; s < 8; s++) {
        float *g = play(file, out, starts[s], seek, &n);
        long from = lrint(starts[s] * rate) + shift;
        long wrong = wrong_to(whole, nw, g, n, from);
        mt_check(n > rate && labs(n - (nw - from)) <= 2,
                 "start %.2f: %ld samples of %ld", starts[s], n, nw);
        mt_check(wrong == 0, "start %.2f: right from the first sample (%.1f ms wrong)",
                 starts[s], wrong * 1000.0 / rate);
        free(g);
    }
    free(whole);
    return mt_result();
}
