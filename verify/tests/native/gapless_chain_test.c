// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// gapless_chain_test <mode> <fixtures> <tmpdir>: the audio filters keep
// their state across a gapless file change (patch_gapless_chain.py).
// g_full.flac is pink noise; g_a.flac and g_b.flac are the same noise
// split at sample 96000. Played gapless as two files through ao=pcm, the
// output must be the output of g_full.flac played alone, sample for sample.
// Upstream mpv makes a new filter chain for every file: the filters start
// again with no history at the change, a step in the signal (a click).
//   none       no filter (control, green on r28)
//   lowpass    lavfi-lowpass, a biquad (red on r28: 0.04 off at the change)
//   equalizer  lavfi-equalizer (red on r28)
//   alimiter   lavfi-alimiter, 5 ms of look-ahead it holds back (red on
//              r28: 1.0 off)
//   afir       a lavfi graph that convolves with g_ir.wav through amovie,
//              with the options of FFmpeg 6.1 too (CI links Ubuntu's)
//              (red on r28)
//   two        lowpass then alimiter, two stateful filters (red on r28)
//   fail       g_a.flac, a file that does not open, g_b.flac: the chain
//              waits through the failed entry (red on r28)
//   prefetch   lowpass with prefetch-playlist (red on r28)
//   dynaudnorm lavfi-dynaudnorm, seconds of look-ahead: same length, and
//              off by less than 1e-4 (its last frame differs with the frame
//              sizes; control, green on r28)
//   last       g_a.flac alone with alimiter: the last file still gets its
//              look-ahead out, 96000 frames (control, green on r28)
//   rate       g_a.flac then n_st44.flac (44.1 kHz) with lowpass: the kept
//              chain meets a format change and plays to the end
//   stop       stop as g_a.flac ends, with the chain kept: nothing leaks
//   timepos    dynaudnorm in real time on ao=null: time-pos of g_b.flac
//              starts at 0 and never goes back by more than 50 ms
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

// Plays files (NULL-terminated) with af through ao=pcm into out, gapless,
// with the option pairs of opts (NULL-terminated), and waits for idle.
// stop_at_end sends stop at the first end-file. Returns 1 when it reached
// idle in time.
static int play(const char *const *files, const char *af, const char *out,
                const char *const *opts, int stop_at_end)
{
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "pcm");
    mpv_set_option_string(h, "ao-pcm-file", out);
    mpv_set_option_string(h, "ao-pcm-waveheader", "no");
    mpv_set_option_string(h, "audio-format", "float");
    mpv_set_option_string(h, "gapless-audio", "weak");
    mpv_set_option_string(h, "idle", "yes");
    for (int n = 0; opts && opts[n]; n += 2)
        mpv_set_option_string(h, opts[n], opts[n + 1]);
    if (af)
        mpv_set_option_string(h, "af", af);
    if (mpv_initialize(h) < 0) {
        mpv_terminate_destroy(h);
        return 0;
    }
    for (int n = 0; files[n]; n++)
        mt_cmd(h, "loadfile", files[n], n ? "append-play" : "replace", NULL);
    struct pb_ev ev = {0};
    int idle = 0, stopped = 0;
    double t0 = mt_now();
    while (!idle && mt_now() - t0 < mt_ceil(30)) {
        pb_pump(h, 5, &ev);
        if (stop_at_end && !stopped && ev.end_files >= 1) {
            mt_cmd(h, "stop", NULL, NULL, NULL);
            stopped = 1;
        }
        idle = mt_str_is(h, "idle-active", "yes") && ev.end_files >= 1;
    }
    mpv_terminate_destroy(h);
    return idle;
}

// Plays g_a.flac then g_b.flac with af on ao=null in real time and checks
// time-pos while g_b.flac plays.
static void timepos(const char *a, const char *b, const char *af)
{
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "gapless-audio", "weak");
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "af", af);
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", a, "replace", NULL);
    mt_cmd(h, "loadfile", b, "append-play", NULL);
    struct pb_ev ev = {0};
    double t0 = mt_now(), last = -1, worst_back = 0, first = -1;
    int samples = 0;
    while (mt_now() - t0 < mt_ceil(10)) {
        pb_pump(h, 10, &ev);
        int64_t pos = -1;
        if (mt_int(h, "playlist-pos", &pos) < 0 || pos != 1)
            continue;
        if (mt_str_is(h, "idle-active", "yes"))
            break;
        double tp;
        if (mt_double(h, "time-pos", &tp) < 0)
            continue;
        if (first < 0)
            first = tp;
        if (last >= 0 && last - tp > worst_back)
            worst_back = last - tp;
        last = tp;
        samples++;
        if (tp > 1.5)
            break;
    }
    mpv_terminate_destroy(h);
    mt_check(samples > 10, "time-pos read %d times in g_b.flac", samples);
    mt_check(first >= 0 && first < 0.3, "g_b.flac starts at %.3f", first);
    mt_check(worst_back <= 0.05, "time-pos went back by %.3f s at most",
             worst_back);
}

static float *load(const char *path, long *frames)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        *frames = 0;
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    float *d = malloc(bytes ? bytes : 1);
    long got = fread(d, 1, bytes, f);
    fclose(f);
    *frames = got / (long)(2 * sizeof(float));
    return d;
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *fx = argv[2], *tmp = argv[3];
    char a[4096], b[4096], full[4096], ir[4096], graph[8192];
    snprintf(a, sizeof a, "%s/g_a.flac", fx);
    snprintf(b, sizeof b, "%s/g_b.flac", fx);
    snprintf(full, sizeof full, "%s/g_full.flac", fx);
    snprintf(ir, sizeof ir, "%s/g_ir.wav", fx);

    char missing[4096], b44[4096];
    snprintf(missing, sizeof missing, "%s/no_such_file.flac", fx);
    snprintf(b44, sizeof b44, "%s/n_st44.flac", fx);
    const char *af = NULL, *const *opts = NULL;
    static const char *const prefetch[] = {"prefetch-playlist", "yes", NULL};
    int last = 0, fail = 0, rate = 0, stop = 0;
    double tol = 1e-5;
    if (!strcmp(mode, "none")) {
        af = NULL;
    } else if (!strcmp(mode, "lowpass")) {
        af = "lavfi-lowpass=f=300";
    } else if (!strcmp(mode, "equalizer")) {
        af = "lavfi-equalizer=f=200:t=q:w=1:g=6";
    } else if (!strcmp(mode, "alimiter")) {
        af = "lavfi-alimiter=limit=0.1";
    } else if (!strcmp(mode, "dynaudnorm")) {
        af = "lavfi-dynaudnorm";
        tol = 1e-4;
    } else if (!strcmp(mode, "fail")) {
        af = "lavfi-lowpass=f=300";
        fail = 1;
    } else if (!strcmp(mode, "prefetch")) {
        af = "lavfi-lowpass=f=300";
        opts = prefetch;
    } else if (!strcmp(mode, "rate")) {
        af = "lavfi-lowpass=f=300";
        rate = 1;
    } else if (!strcmp(mode, "stop")) {
        af = "lavfi-alimiter=limit=0.1";
        stop = 1;
    } else if (!strcmp(mode, "timepos")) {
        timepos(a, b, "lavfi-dynaudnorm");
        return mt_result();
    } else if (!strcmp(mode, "afir")) {
        char g[4096];
        int len = snprintf(g, sizeof g,
            "amovie=filename=%s[ir];[in][ir]afir[out]", ir);
        snprintf(graph, sizeof graph, "lavfi=graph=%%%d%%%s", len, g);
        af = graph;
    } else if (!strcmp(mode, "two")) {
        af = "lavfi-lowpass=f=300,lavfi-alimiter=limit=0.1";
    } else if (!strcmp(mode, "last")) {
        af = "lavfi-alimiter=limit=0.1";
        last = 1;
    } else {
        printf("unknown mode %s\n", mode);
        return 2;
    }

    char out_gap[4096], out_ref[4096];
    snprintf(out_gap, sizeof out_gap, "%s/gap.raw", tmp);
    snprintf(out_ref, sizeof out_ref, "%s/ref.raw", tmp);

    long nref, ngap;
    if (last) {
        const char *one[] = {a, NULL};
        mt_check(play(one, af, out_gap, NULL, 0), "g_a.flac played to the end");
        float *g = load(out_gap, &ngap);
        mt_check(ngap == 96000, "the last file keeps its tail: %ld frames, "
                 "want 96000", ngap);
        free(g);
        return mt_result();
    }

    if (rate || stop) {
        const char *files[] = {a, rate ? b44 : b, NULL};
        mt_check(play(files, af, out_gap, NULL, stop),
                 rate ? "g_a.flac then n_st44.flac played" : "stopped at the change");
        return mt_result();
    }

    const char *two[] = {a, b, NULL}, *three[] = {a, missing, b, NULL},
               *one[] = {full, NULL};
    mt_check(play(fail ? three : two, af, out_gap, opts, 0),
             "g_a.flac and g_b.flac played");
    mt_check(play(one, af, out_ref, opts, 0), "g_full.flac played");
    float *g = load(out_gap, &ngap), *r = load(out_ref, &nref);
    mt_check(g && r, "both outputs written");
    mt_check(ngap == nref && nref == 192000,
             "same length: %ld gapless, %ld alone, want 192000", ngap, nref);
    long n = ngap < nref ? ngap : nref, worst_at = -1;
    double worst = 0;
    for (long i = 0; i < 2 * n; i++) {
        double d = fabs((double)g[i] - r[i]);
        if (d > worst) {
            worst = d;
            worst_at = i / 2;
        }
    }
    mt_check(worst < tol, "gapless output equals the single file: worst "
             "difference %.6f at frame %ld (the change is at 96000)",
             worst, worst_at);
    free(g);
    free(r);
    return mt_result();
}
