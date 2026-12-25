// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// start_preroll_test <mode> <fixtures> <tmpdir>: a file played from `start`
// gives the samples it gives there when played whole, from the first one
// (patch_start_preroll.py). Played through ao=pcm at several starts, some of
// them in the first half second.
//   mp3, low   MP3 at 128 and at 8 kbit/s: 60 and 330 ms wrong without it
//   adts, opus AAC in ADTS and Opus
//   flac       lossless (control)
//   seek       mp3, the start being an exact seek sent while the file opens
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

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
    mt_check(mpv_initialize(h) >= 0, "initialized");
    char v[64] = "", at[64];
    snprintf(at, sizeof at, "%.6f", start);
    if (start > 0 && !seek)
        snprintf(v, sizeof v, "start=%s", at);
    if (seek)
        mpv_hook_add(h, 0, "on_load", 0);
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

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1];
#define IS(m) (!strcmp(mode, m))
    char file[4096], out[4096];
    snprintf(file, sizeof file, "%s/%s", argv[2],
             IS("low") ? "g_low.mp3" : IS("adts") ? "g_adts.aac" :
             IS("opus") ? "g_opus.opus" : IS("flac") ? "g_full.flac" : "g_128.mp3");
    snprintf(out, sizeof out, "%s/start.raw", argv[3]);
    int rate = IS("low") ? 8000 : 48000;
    long nw, n;
    float *whole = play(file, out, 0, 0, &nw);
    const double starts[] = {0.02, 0.1, 0.3, 0.45, 0.7, 1.0, 1.5, 2.5};
    for (int s = 0; s < 8; s++) {
        float *g = play(file, out, starts[s], IS("seek"), &n);
        // The first sample is the one at start, give or take the rounding.
        long wrong = n + 1;
        for (int lag = -1; lag <= 1; lag++) {
            long a = lrint(starts[s] * rate) + lag, last = 0;
            for (long i = 0; i < n && a + i < nw; i++) {
                if (fabs((double)whole[a + i] - g[i]) > 1e-4)
                    last = i + 1;
            }
            if (last < wrong)
                wrong = last;
        }
        mt_check(n > rate && labs(n - (nw - lrint(starts[s] * rate))) <= 2,
                 "start %.2f: %ld samples of %ld", starts[s], n, nw);
        mt_check(wrong == 0, "start %.2f: right from the first sample (%.1f ms wrong)",
                 starts[s], wrong * 1000.0 / rate);
        free(g);
    }
    free(whole);
    return mt_result();
}
