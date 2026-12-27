// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// two_cores_test <mode> <fixtures> <tmpdir>: two mpv cores in one process,
// each with its own tap, flags, waveform and loudness (r35). On r34 all of it
// was one state of the process: every mode fails there.
//   tap     a plays +0.25 and b -0.25, both read pcm-tap-frame: a window
//           holds the samples of its own core only
//   filter  the same through audio-tap-frames of a filter with one label in
//           both cores; b turning its taps off leaves the ones of a
//   flags   what a turns on is off in b
//   scan    a quiet file in a and a loud one in b, scanned together: each
//           core reads the loudness and the peak of its own file
//   stop    b loads and stops ten files while a scans a long one: the scan
//           of a ends ready
//   close   a is destroyed while it scans a long file: the scan of b ends
//           ready, and nothing of a is read after it is gone
#include <math.h>
#include "analysis_test.h"

static mpv_handle *a, *b;

static void path_of(char *out, size_t size, const char *dir, const char *name)
{
    snprintf(out, size, "%s/%s", dir, name);
}

static void drain(void)
{
    while (mpv_wait_event(a, 0)->event_id != MPV_EVENT_NONE)
        ;
    while (mpv_wait_event(b, 0)->event_id != MPV_EVENT_NONE)
        ;
}

static void load(mpv_handle *h, const char *path)
{
    mt_cmd(h, "loadfile", path, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded",
             strrchr(path, '/') + 1);
}

// Samples of a byte array with the sign of want and with the other one.
struct count { long own, other, windows; };

static void count_samples(mpv_node *s, float want, struct count *c)
{
    if (!s || s->format != MPV_FORMAT_BYTE_ARRAY || !s->u.ba->size)
        return;
    c->windows++;
    const float *f = s->u.ba->data;
    for (size_t i = 0; i < s->u.ba->size / sizeof(float); i++) {
        c->own += f[i] * want > 0.01f;
        c->other += f[i] * want < -0.01f;
    }
}

static void read_tap(mpv_handle *h, float want, struct count *c)
{
    mpv_node n;
    if (mpv_get_property(h, "pcm-tap-frame", MPV_FORMAT_NODE, &n) < 0)
        return;
    count_samples(an_field(&n, "samples"), want, c);
    mpv_free_node_contents(&n);
}

static void read_filter(mpv_handle *h, float want, struct count *c)
{
    mpv_node n;
    if (mpv_get_property(h, "audio-tap-frames", MPV_FORMAT_NODE, &n) < 0)
        return;
    count_samples(an_field(an_field(an_field(&n, "eq"), "post"), "samples"),
                  want, c);
    mpv_free_node_contents(&n);
}

// Reads both cores until each gave 30 windows.
static void read_both(void (*read)(mpv_handle *, float, struct count *))
{
    struct count ca = {0}, cb = {0};
    mt_wait_until(15, ca.windows >= 30 && cb.windows >= 30, {
        drain();
        read(a, 0.25f, &ca);
        read(b, -0.25f, &cb);
        mt_sleep_ms(20);
    });
    mt_check(ca.own > 0 && ca.other == 0, "a reads its own samples (%ld own, "
             "%ld of b, %ld windows)", ca.own, ca.other, ca.windows);
    mt_check(cb.own > 0 && cb.other == 0, "b reads its own samples (%ld own, "
             "%ld of a, %ld windows)", cb.own, cb.other, cb.windows);
}

static void play_constants(const char *fx)
{
    char pa[1024], pb[1024];
    path_of(pa, sizeof pa, fx, "../playback/dc20.flac");
    path_of(pb, sizeof pb, fx, "../playback/dcm20.flac");
    load(a, pa);
    load(b, pb);
}

static void mode_filter(const char *fx)
{
    mpv_set_property_string(a, "af", "@eq:lavfi=[anull]");
    mpv_set_property_string(b, "af", "@eq:lavfi=[anull]");
    mpv_set_property_string(a, "analyzer-taps", "eq");
    mt_check(mt_str_is(b, "analyzer-taps", ""), "b taps nothing yet");
    mpv_set_property_string(b, "analyzer-taps", "eq");
    play_constants(fx);
    read_both(read_filter);
    mpv_set_property_string(b, "analyzer-taps", "");
    mt_check(mt_str_is(a, "analyzer-taps", "eq"),
             "a keeps its taps when b turns its own off");
}

static void mode_flags(void)
{
    an_flag(a, "waveform-enabled", 1);
    an_flag(a, "loudness-scan-enabled", 1);
    mt_check(mt_str_is(a, "waveform-enabled", "yes") &&
             mt_str_is(a, "loudness-scan-enabled", "yes"), "on in a");
    mt_check(mt_str_is(b, "waveform-enabled", "no") &&
             mt_str_is(b, "loudness-scan-enabled", "no"), "off in b");
}

static void scan_on(mpv_handle *h)
{
    mpv_set_property_string(h, "pause", "yes");
    an_flag(h, "waveform-enabled", 1);
    an_flag(h, "loudness-scan-enabled", 1);
}

static float peak_of(const struct an_wave *w)
{
    float peak = 0;
    for (int i = 0; w->max && i < w->bins; i++)
        peak = fmaxf(peak, fmaxf(fabsf(w->min[i]), fabsf(w->max[i])));
    return peak;
}

// The scan of h ends ready, with the loudness of its file.
static void expect_scan(mpv_handle *h, const char *who, double lufs,
                        float low, float high)
{
    struct an_wave w;
    struct an_loud l;
    an_wait_final(h, 1, 1, 30, &w, &l);
    mt_check(!strcmp(w.state, "ready") && !strcmp(l.state, "ready"),
             "%s: both ready (%s, %s)", who, w.state, l.state);
    mt_check(fabs(l.integrated - lufs) < 1.5, "%s: %.2f LUFS, about %.1f",
             who, l.integrated, lufs);
    mt_check(peak_of(&w) > low && peak_of(&w) < high,
             "%s: a peak of %.4f, from %.3f to %.3f", who, peak_of(&w), low, high);
    an_wave_free(&w);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s tap|filter|flags|scan|stop|close <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1], *fx = argv[2];
    char quiet[1024], loud[1024], longer[1024];
    path_of(quiet, sizeof quiet, fx, "a.flac");
    path_of(loud, sizeof loud, fx, "b.flac");
    path_of(longer, sizeof longer, fx, "long.flac");
    a = an_create();
    b = an_create();
    if (mpv_initialize(a) < 0 || mpv_initialize(b) < 0)
        return 2;

    if (!strcmp(mode, "tap")) {
        play_constants(fx);
        read_both(read_tap);
    } else if (!strcmp(mode, "filter")) {
        mode_filter(fx);
    } else if (!strcmp(mode, "flags")) {
        mode_flags();
    } else if (!strcmp(mode, "scan")) {
        scan_on(a);
        scan_on(b);
        load(a, quiet);
        load(b, loud);
        // a.flac peaks at 1/8 less 30 dB, 0.004.
        expect_scan(a, "a", -51.8, 0.002f, 0.01f);
        expect_scan(b, "b", -20.6, 0.05f, 1.01f);
    } else if (!strcmp(mode, "stop")) {
        scan_on(a);
        scan_on(b);
        load(a, longer);
        for (int i = 0; i < 10; i++) {
            load(b, loud);
            mt_cmd(b, "stop", NULL, NULL, NULL);
            an_wait_event(b, MPV_EVENT_END_FILE, 5);
        }
        expect_scan(a, "a", -21.8, 0.1f, 0.15f);
    } else if (!strcmp(mode, "close")) {
        scan_on(a);
        scan_on(b);
        load(a, longer);
        load(b, loud);
        mpv_terminate_destroy(a);
        a = NULL;
        expect_scan(b, "b", -20.6, 0.05f, 1.01f);
    } else {
        return 2;
    }
    if (a)
        mpv_terminate_destroy(a);
    mpv_terminate_destroy(b);
    return mt_result();
}
