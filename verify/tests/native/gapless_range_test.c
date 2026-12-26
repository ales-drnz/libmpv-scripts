// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// gapless_range_test <mode> <fixtures> <tmpdir>: the audio filters keep
// their state across a gapless change between entries cut with `end` and
// `start` (patch_gapless_range.py). g_full.flac, 4 s of pink noise, is played
// as three entries of a playlist, 0 to X, X to Y and Y to its end, through
// ao=pcm: the output must be the output of the file played whole, sample for
// sample. Without the patch the end of an entry frees its filters, and the
// samples they hold back are lost at the `start` of the next one.
//   none       no filter (control)
//   lowpass, equalizer, alimiter, afir, two (lowpass then alimiter)
//   superequalizer  a second of look-ahead: the entries that follow must
//              not be over at the time of the samples of the one before
//   skipped    superequalizer, the file whole, then its first half second:
//              that entry is heard, not over at once
//   ahead      dynaudnorm, which looks seconds ahead, in real time on a long
//              file: the next
//              entry does not start before the end of the first is played
//   past       dynaudnorm: it reads past the `end` of an entry, up to the end
//              of the file, and the next entry does not play that audio
//   prefetch   lowpass with prefetch-playlist
//   fail       an entry that does not open between the first two
//   short      a first entry of 50 ms, over before the output is open
//   block      the same in a file whose frames are longer than that entry, so
//              the filters start again: no silence and no other sound there
//   last       the last entry has an `end`: the filters give out what they
//              hold up to it, and nothing past it
//   round      lowpass, whose times are not whole samples: 24 entries with an
//              `end`, none short of a sample
//   endset, endback  `end` of the first entry moved forward and back after
//              the entry loaded
//   endclear   `end` of the first entry removed after it loaded
//   speed      at speed 1.5, as long as the file played whole
//   abloop     an A-B loop inside the first entry, three times, then on: as
//              long as the same playlist without filters
//   loopfile   each entry twice (loop-file=1): the same
//   keepopen   keep-open=always: parked at `end`, then on
//   seek       a seek in the second entry before its first sample: it plays
//              from there to its end
//   timepos    the position never goes back nor below `start`
//   fadeout, fadein, enable, rate   filters that read the time, or change it
//              (afade, a filter with `enable`, asetrate), over two whole files
//              then one with an `end`: each one sounds as when played alone
//   added      a filter that reads the time, put in while the second of two
//              such entries plays: it reads the time of that entry
//   fadecut    afade over entries that all have an `end`
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

#define RATE 48000
#define TOTAL 192000
#define X 72137  // first cut, 1.503 s
#define Y 131003 // second cut, 2.729 s
// The cuts moved while the output is paused, which holds 1.4 s of ao=pcm.
#define E0 144000
#define E1 168000
#define ROUNDS 24

static double at(long sample) { return (double)sample / RATE; }

static mpv_handle *create(const char *af, const char *out)
{
    mpv_handle *h = pb_create();
    if (out) {
        mpv_set_option_string(h, "ao", "pcm");
        mpv_set_option_string(h, "ao-pcm-file", out);
        mpv_set_option_string(h, "ao-pcm-waveheader", "no");
        mpv_set_option_string(h, "audio-format", "float");
    }
    mpv_set_option_string(h, "gapless-audio", "weak");
    mpv_set_option_string(h, "idle", "yes");
    if (af)
        mpv_set_option_string(h, "af", af);
    return h;
}

// loadfile with the range from..to in samples (0 and TOTAL: not cut).
static void load(mpv_handle *h, const char *file, int first, long from, long to)
{
    char opts[128];
    int n = 0;
    opts[0] = 0;
    if (from > 0)
        n = snprintf(opts, sizeof opts, "start=%.9f", at(from));
    if (to < TOTAL)
        snprintf(opts + n, sizeof opts - n, "%send=%.9f", n ? "," : "", at(to));
    const char *args[] = {"loadfile", file, first ? "replace" : "append-play",
                          "-1", opts, NULL};
    int r = mpv_command(h, args);
    if (r < 0)
        mt_check(0, "loadfile %s: %s", opts, mpv_error_string(r));
}

static void loop_options(mpv_handle *h, const char *mode)
{
    if (!strcmp(mode, "loopfile"))
        mpv_set_option_string(h, "loop-file", "1");
    if (!strcmp(mode, "abloop")) {
        mpv_set_option_string(h, "ab-loop-a", "0.5");
        mpv_set_option_string(h, "ab-loop-b", "1.0");
        mpv_set_option_string(h, "ab-loop-count", "3");
    }
}

// Waits until the core is idle after ends files.
static int finish(mpv_handle *h, struct pb_ev *ev, int ends)
{
    double t0 = mt_now();
    while (mt_now() - t0 < mt_ceil(30)) {
        pb_pump(h, 5, ev);
        char *v = mt_str(h, "idle-active");
        int idle = v && !strcmp(v, "yes") && ev->end_files >= ends;
        mpv_free(v);
        if (idle)
            return 1;
    }
    return 0;
}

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

// Compares n frames of g with r.
static void same(const float *g, const float *r, long n, double tol, const char *what)
{
    double worst = 0;
    long worst_at = -1, bad = 0;
    for (long i = 0; i < 2 * n; i++) {
        double d = fabs((double)g[i] - r[i]);
        bad += d > tol;
        if (d > worst) {
            worst = d;
            worst_at = i / 2;
        }
    }
    mt_check(worst <= tol, "%s: worst difference %.6f at frame %ld, %ld samples off "
             "(the cuts are at %d and %d)", what, worst, worst_at, bad, X, Y);
}

// Entries through a filter that reads the time: each one is as loud, every
// quarter of a second, as the same entry played alone.
static int timed(const char *mode, const char *full, const char *out)
{
    int cut = !strcmp(mode, "fadecut");
    const char *af = !strcmp(mode, "fadein") ? "lavfi-afade=t=in:d=1"
                   : !strcmp(mode, "enable") ? "lavfi=[volume=0:enable='lt(t,1)']"
                   : !strcmp(mode, "rate") ? "lavfi=[asetrate=38400]"
                   : cut ? "lavfi-afade=t=out:st=1:d=0.5"
                   : "lavfi-afade=t=out:st=1.5:d=0.5";
    long to[3] = {cut ? 96000 : TOTAL, cut ? 96000 : TOTAL, 96000};
    float *all = NULL;
    long total = 0, at_frame = 0;
    for (int run = 0; run < 4; run++) { // the playlist, then each one alone
        struct pb_ev ev = {0};
        mpv_handle *h = create(af, out);
        mt_check(mpv_initialize(h) >= 0, "initialized");
        for (int i = 0; i < 3; i++) {
            if (!run || run == i + 1)
                load(h, full, run ? 1 : i == 0, 0, to[i]);
        }
        mt_check(finish(h, &ev, run ? 1 : 3), "played to the end");
        mpv_terminate_destroy(h);
        long n, bad = 0, first = -1;
        float *g = slurp(out, &n);
        if (!run) {
            all = g;
            total = n;
            continue;
        }
        for (long i = 0; i + 12000 <= n; i += 12000) {
            double a = 0, b = 0;
            for (long k = 2 * i; k < 2 * (i + 12000); k++) {
                b += (double)g[k] * g[k];
                if (k + 2 * at_frame < 2 * total)
                    a += (double)all[k + 2 * at_frame] * all[k + 2 * at_frame];
            }
            a = sqrt(a / 24000);
            b = sqrt(b / 24000);
            if (fabs(a - b) > 0.05 * b + 0.0005) {
                bad++;
                if (first < 0)
                    first = i;
            }
        }
        mt_check(n > 0 && !bad, "entry %d sounds as alone: %ld quarters of a second "
                 "differ, the first at %.2f s", run, bad, at(first));
        at_frame += n;
        free(g);
    }
    mt_check(labs(total - at_frame) <= 3, "%ld samples in all, want %ld", total, at_frame);
    free(all);
    return mt_result();
}

// In real time. The filter mutes from 2 s on: no entry gets there.
static int added(const char *full)
{
    struct pb_ev ev = {0};
    mpv_handle *h = create("lavfi-lowpass=f=18000", NULL);
    mpv_set_option_string(h, "ao", "null");
    mt_check(mpv_initialize(h) >= 0, "initialized");
    load(h, full, 1, 0, 96000);
    load(h, full, 0, 0, 96000);
    double pos = -1;
    int second = 0;
    mt_wait_until(20, second && pos > 0.4, {
        pb_pump(h, 5, &ev);
        char *v = mt_str(h, "playlist-pos");
        second = v && !strcmp(v, "1");
        mpv_free(v);
        v = mt_str(h, "time-pos");
        pos = second && v ? atof(v) : -1;
        mpv_free(v);
    });
    mt_cmd(h, "af", "add", "@m:lavfi=[volume=0:enable='gte(t,2)',"
           "astats=metadata=1:reset=1]", NULL);
    double until = mt_now() + 0.6;
    while (mt_now() < until)
        pb_pump(h, 5, &ev);
    char *rms = mt_str(h, "af-metadata/m/by-key/lavfi.astats.Overall.RMS_level");
    char *v = mt_str(h, "time-pos");
    double now = v ? atof(v) : -1;
    mt_check(rms && atof(rms) > -60 && strcmp(rms, "-inf"),
             "the filter does not mute (%s dB)", rms ? rms : "none");
    mt_check(now > pos && now < 2, "the position goes on (%.2f, %.2f)", pos, now);
    mpv_free(rms);
    mpv_free(v);
    mpv_terminate_destroy(h);
    return mt_result();
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *fx = argv[2], *tmp = argv[3];
#define IS(m) (!strcmp(mode, m))
    char full[4096], ir[4096], missing[4096], out[4096], ref[4096], graph[8192];
    snprintf(full, sizeof full, "%s/%s.flac", fx, strcmp(mode, "block") ? "g_full" : "g_block");
    snprintf(ir, sizeof ir, "%s/g_ir.wav", fx);
    snprintf(missing, sizeof missing, "%s/no_such_file.flac", fx);
    snprintf(out, sizeof out, "%s/cut.raw", tmp);
    snprintf(ref, sizeof ref, "%s/whole.raw", tmp);

    if (IS("fadeout") || IS("fadein") || IS("enable") || IS("rate") || IS("fadecut"))
        return timed(mode, full, out);
    if (IS("added"))
        return added(full);

    const char *af = "lavfi-alimiter=limit=0.1";
    if (IS("none")) {
        af = NULL;
    } else if (IS("lowpass") || IS("round") || IS("prefetch") || IS("fail")) {
        af = "lavfi-lowpass=f=300";
    } else if (IS("equalizer")) {
        af = "lavfi-equalizer=f=200:t=q:w=1:g=6";
    } else if (IS("superequalizer") || IS("timepos") || IS("skipped")) {
        af = "lavfi-superequalizer=1b=2";
    } else if (IS("ahead")) {
        af = "lavfi-dynaudnorm=f=100:g=31";
    } else if (IS("past")) {
        af = "lavfi-dynaudnorm";
    } else if (IS("two")) {
        af = "lavfi-lowpass=f=300,lavfi-alimiter=limit=0.1";
    } else if (IS("afir")) {
        char g[4096];
        int len = snprintf(g, sizeof g, "amovie=filename=%s[ir];[in][ir]afir[out]", ir);
        snprintf(graph, sizeof graph, "lavfi=graph=%%%d%%%s", len, g);
        af = graph;
    }
    struct pb_ev ev = {0};

    if (IS("timepos")) {
        mpv_handle *h = create(af, NULL);
        mt_check(mpv_initialize(h) >= 0, "initialized");
        load(h, full, 1, 0, X);
        load(h, full, 0, Y, TOTAL);
        double last = -1, back = 0, first = -1, t0 = mt_now();
        while (mt_now() - t0 < mt_ceil(10)) {
            pb_pump(h, 5, &ev);
            int64_t pos = -1;
            double tp;
            if (mt_int(h, "playlist-pos", &pos) < 0 || pos != 1 ||
                mt_double(h, "time-pos", &tp) < 0)
                continue;
            if (first < 0)
                first = tp;
            if (last >= 0 && last - tp > back)
                back = last - tp;
            last = tp;
            if (tp > at(Y) + 0.5)
                break;
        }
        mt_check(first >= at(Y) - 0.001 && first < at(Y) + 0.1,
                 "the entry with a start begins at %.3f, want %.3f", first, at(Y));
        mt_check(back <= 0.03, "the position went back by %.3f s at most", back);
        mt_check(last > at(Y) + 0.5, "and went on to %.3f", last);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    if (IS("ahead")) {
        mpv_handle *h = create(af, NULL);
        mt_check(mpv_initialize(h) >= 0, "initialized");
        char sine[4096];
        snprintf(sine, sizeof sine, "%s/sine60.flac", fx);
        load(h, sine, 1, 0, E1);
        load(h, sine, 0, E1, TOTAL);
        mt_wait_until(10, ev.loaded >= 1, pb_pump(h, 5, &ev));
        double t0 = mt_now();
        mt_wait_until(15, ev.end_files >= 1, pb_pump(h, 5, &ev));
        double took = mt_now() - t0;
        mt_check(took > at(E1) - 0.6, "the first entry of %.1f s lasted %.2f s",
                 at(E1), took);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    mpv_handle *h = create(af, out);
    if (IS("prefetch"))
        mpv_set_option_string(h, "prefetch-playlist", "yes");
    loop_options(h, mode);
    if (IS("speed"))
        mpv_set_option_string(h, "speed", "1.5");
    if (IS("keepopen"))
        mpv_set_option_string(h, "keep-open", "always");
    mt_check(mpv_initialize(h) >= 0, "initialized");

    // What should be heard, in samples of the whole file.
    long to = TOTAL, extra = 0;
    int loops = IS("abloop") || IS("loopfile");
    int ends = 3;
    if (IS("endset") || IS("endback") || IS("endclear") || IS("seek"))
        mpv_set_property_string(h, "pause", "yes");
    if (IS("short") || IS("block")) {
        load(h, full, 1, 0, 2400);
        load(h, full, 0, 2400, Y);
        load(h, full, 0, Y, TOTAL);
    } else if (IS("skipped")) {
        load(h, full, 1, 0, TOTAL);
        load(h, full, 0, 0, RATE / 2);
        extra = RATE / 2;
        ends = 2;
    } else if (IS("round")) {
        // The first one is the reference, the others the extra.
        for (int i = 0; i < ROUNDS; i++) {
            load(h, full, i == 0, 0, 12000 + 137 * i);
            extra += i ? 12000 + 137 * i : 0;
        }
        to = 12000;
        ends = ROUNDS;
    } else if (IS("last")) {
        load(h, full, 1, 0, X);
        load(h, full, 0, X, Y);
        to = Y;
        ends = 2;
    } else if (IS("endset") || IS("endback") || IS("endclear")) {
        load(h, full, 1, 0, IS("endback") ? E1 : E0);
        load(h, full, 0, IS("endset") ? E1 : IS("endback") ? E0 : 0, TOTAL);
        ends = 2;
    } else {
        load(h, full, 1, 0, X);
        if (IS("fail")) {
            load(h, missing, 0, 0, TOTAL);
            ends++;
        }
        load(h, full, 0, X, Y);
        load(h, full, 0, Y, TOTAL);
    }
    if (IS("endset") || IS("endback") || IS("endclear") || IS("seek")) {
        while (!ev.loaded)
            pb_pump(h, 5, &ev);
        char v[64];
        snprintf(v, sizeof v, "%.9f", at(IS("endset") ? E1 : E0));
        if (IS("endset") || IS("endback"))
            mt_check(mpv_set_property_string(h, "end", v) >= 0, "end set to %s", v);
        if (IS("endclear")) {
            mpv_set_property_string(h, "end", "none");
            extra = TOTAL;
        }
        mpv_set_property_string(h, "pause", "no");
    }
    if (IS("keepopen")) {
        int parks = 0;
        double t0 = mt_now();
        while (parks < 3 && mt_now() - t0 < mt_ceil(20)) {
            pb_pump(h, 5, &ev);
            char *v = mt_str(h, "eof-reached"), *p = mt_str(h, "pause");
            if (v && p && !strcmp(v, "yes") && !strcmp(p, "yes")) {
                parks++;
                if (parks < 3) {
                    mt_cmd(h, "playlist-next", NULL, NULL, NULL);
                    mpv_set_property_string(h, "pause", "no");
                    int want = ev.loaded + 1;
                    mt_wait_until(5, ev.loaded >= want, pb_pump(h, 5, &ev));
                }
            }
            mpv_free(v);
            mpv_free(p);
        }
        mt_check(parks == 3, "every entry parks at its end (%d)", parks);
        mpv_terminate_destroy(h);
        long n;
        float *g = slurp(out, &n);
        printf("     %ld frames\n", n);
        mt_check(labs(n - TOTAL) <= 1200, "the three entries were heard: %ld frames", n);
        free(g);
        return mt_result();
    }
    if (IS("seek")) {
        mt_wait_until(10, ev.end_files >= 1 && ev.loaded >= 2, pb_pump(h, 1, &ev));
        mt_cmd(h, "seek", "3.5", "absolute+exact", NULL);
        mt_check(finish(h, &ev, 3), "played to the end");
        mpv_terminate_destroy(h);
        return mt_result();
    }
    mt_check(finish(h, &ev, ends), "the entries played to the end");
    mpv_terminate_destroy(h);

    ev = (struct pb_ev){0};
    h = create(loops ? NULL : af, ref);
    loop_options(h, mode);
    if (IS("speed"))
        mpv_set_option_string(h, "speed", "1.5");
    mpv_initialize(h);
    load(h, full, 1, 0, loops ? X : to);
    if (loops) {
        load(h, full, 0, X, Y);
        load(h, full, 0, Y, TOTAL);
    }
    mt_check(finish(h, &ev, loops ? 3 : 1), "the reference played");
    mpv_terminate_destroy(h);

    long ng, nr;
    float *g = slurp(out, &ng), *r = slurp(ref, &nr);
    if (IS("speed")) {
        mt_check(labs(ng - nr) <= 2, "same length at speed 1.5: %ld, whole %ld", ng, nr);
    } else {
        if (IS("round"))
            nr = to;
        mt_check(ng == nr + extra, "same length: %ld in entries, want %ld", ng, nr + extra);
        if (!extra && !loops && !IS("past"))
            same(g, r, ng < nr ? ng : nr, 1e-5, "the entries play as the whole file");
    }
    free(g);
    free(r);
    return mt_result();
}
