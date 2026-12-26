// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// af_switch_test <mode> <fixtures> <tmpdir>: a filter with a look-ahead taken
// out of the chain while a file plays gives out the samples it holds, so the
// sound goes on without a jump. g_full.flac, 4 s of pink noise, plays through
// ao=pcm. The limiter never limits it (limit=1), so the output is the source,
// late by the look-ahead when the filter does not make up for it.
//   control    the limiter stays
//   off        the limiter is taken out: it holds 239 samples, and gives them
//              with patch_ffmpeg_alimiter_drain.py (not in a system FFmpeg)
//   offlatency the same with latency=1, which plays them on time
//   onlatency  a limiter with latency=1 put in: nothing is added or lost
//   change     a limiter with latency=1 replaced by one with another release
//   format     a filter that changes the sample format goes in before a
//              limiter with latency=1 that stays
//   preset     a limiter with latency=1 and the gain after it, both replaced at
//              once: what the limiter holds goes through the new gain
//   apad, aecho  taken out: what they play at an EOF stays out of the track
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

#define HELD 239 // attack=5 ms at 48 kHz, less one

static float *slurp(const char *path, long *frames)
{
    FILE *f = fopen(path, "rb");
    *frames = 0;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    float *d = malloc(bytes ? bytes : 1);
    long got = fread(d, 1, bytes, f);
    fclose(f);
    *frames = got / (long)(2 * sizeof(float));
    return d;
}

// Plays the file with af, changed to then (if any) once 1.4 s are in the
// output, which is paused so that the change always comes at the same point.
static float *play(const char *file, const char *out, const char *af,
                   const char *then, long *frames)
{
    struct pb_ev ev = {0};
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "pcm");
    mpv_set_option_string(h, "ao-pcm-file", out);
    mpv_set_option_string(h, "ao-pcm-waveheader", "no");
    mpv_set_option_string(h, "audio-format", "float");
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "pause", "yes");
    mpv_set_option_string(h, "af", af);
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    mt_wait_until(10, ev.loaded >= 1, pb_pump(h, 5, &ev));
    double t0 = mt_now();
    while (mt_now() - t0 < 0.7)
        pb_pump(h, 5, &ev);
    if (then)
        mt_check(mpv_set_property_string(h, "af", then) >= 0, "af set to '%s'", then);
    mpv_set_property_string(h, "pause", "no");
    mt_wait_until(20, ev.end_files >= 1, pb_pump(h, 5, &ev));
    mt_check(ev.end_files >= 1, "played to the end");
    mpv_terminate_destroy(h);
    return slurp(out, frames);
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1];
#define IS(m) (!strcmp(mode, m))
#define LIMITER "lavfi-alimiter=limit=1:level=0:attack=5"
    char full[4096], out[4096], ref[4096];
    snprintf(full, sizeof full, "%s/g_full.flac", argv[2]);
    snprintf(out, sizeof out, "%s/switched.raw", argv[3]);
    snprintf(ref, sizeof ref, "%s/source.raw", argv[3]);
    const char *af = LIMITER, *then = "";
    long late = HELD;
    if (IS("control")) {
        then = NULL;
    } else if (IS("offlatency")) {
        af = LIMITER ":latency=1";
        late = 0;
    } else if (IS("onlatency")) {
        af = "";
        then = LIMITER ":latency=1";
        late = 0;
    } else if (IS("change")) {
        af = LIMITER ":latency=1";
        then = LIMITER ":latency=1:release=80";
        late = 0;
    } else if (IS("format")) {
        af = LIMITER ":latency=1";
        then = "lavfi-aformat=sample_fmts=s32," LIMITER ":latency=1";
        late = 0;
    } else if (IS("preset")) {
        af = LIMITER ":latency=1,lavfi=[volume=0.1]";
        then = LIMITER ":latency=1:release=80,lavfi=[volume=0.11]";
        late = 0;
    } else if (IS("apad") || IS("aecho")) {
        af = IS("apad") ? "lavfi-apad" : "lavfi-aecho=1:1:900:0.00001";
        late = 0;
    }
    long nr, ng;
    float *r = play(full, ref, "", NULL, &nr), *g = play(full, out, af, then, &ng);
    // A limiter that stays to the end without latency=1 keeps its last samples.
    long want = IS("control") ? nr : nr + late;
    if (IS("preset")) {
        long loud = 0;
        for (long i = 0; i < ng && i < nr; i++)
            loud += fabs(g[2 * i]) > 0.111 * fabs(r[2 * i]) + 1e-4;
        mt_check(!loud, "never louder than the gain: %ld samples are", loud);
        for (long i = 0; i < 2 * nr; i++)
            r[i] = i / 2 < ng ? g[i] : r[i];
    }
    mt_check(ng == want, "%ld samples heard, want %ld", ng, want);
    long bad = 0, first = -1;
    for (long i = 0; i + late < ng && i < nr; i++) {
        if (fabs((double)g[2 * (i + late)] - r[2 * i]) > 1e-4) {
            if (first < 0)
                first = i;
            bad++;
        }
    }
    mt_check(bad == 0, "the output is the source, %ld samples late: %ld off, the "
             "first at %ld", late, bad, first);
    free(g);
    free(r);
    return mt_result();
}
