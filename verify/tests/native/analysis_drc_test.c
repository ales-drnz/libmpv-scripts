// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_drc_test <mode> <fixtures> <tmpdir>: AC-3 with a dynamic range
// control gain of -12 dB in every frame (ac3_drc.py). mpv plays it without
// that gain (ad-lavc-ac3drc is 0), and the analysis measures what mpv
// plays: the peak and the loudness of drc.mka are those of plain.mka, the
// same frames without the gain. r34 opened its decoder with libavcodec's
// default, which applies the gain, and read both 12 dB lower.
//   file    the re-open of a local file
//   http    drc.mka over HTTP (served by run.sh): the cache feed
//   option  ad-lavc-ac3drc=1: mpv applies the gain, and so does the analysis
#include <math.h>
#include "analysis_test.h"

static double analyze(mpv_handle *h, const char *url, struct an_loud *l)
{
    struct an_wave w;
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);
    an_wait_final(h, 1, 1, 40, &w, l);
    mt_check(!strcmp(w.state, "ready") && !strcmp(l->state, "ready"),
             "both ready (%s, %s)", w.state, l->state);
    float peak = 0;
    for (int i = 0; w.max && i < w.bins; i++)
        peak = fmaxf(peak, fmaxf(fabsf(w.min[i]), fabsf(w.max[i])));
    an_wave_free(&w);
    return 20 * log10(peak + 1e-9);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s file|http|option <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1];
    char plain[1024], url[1024];
    snprintf(plain, sizeof plain, "%s/plain.mka", argv[2]);
    if (!strcmp(mode, "http"))
        snprintf(url, sizeof url, "http://127.0.0.1:%s/drc.mka",
                 getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    else
        snprintf(url, sizeof url, "%s/drc.mka", argv[2]);
    double gain = 0;
    mpv_handle *h = an_create();
    if (!strcmp(mode, "option")) {
        mpv_set_option_string(h, "ad-lavc-ac3drc", "1");
        gain = -12.04;
    }
    mpv_initialize(h);
    an_flag(h, "waveform-enabled", 1);
    an_flag(h, "loudness-scan-enabled", 1);
    mpv_set_property_string(h, "pause", "yes");
    struct an_loud rl, l;
    double ref = analyze(h, plain, &rl), peak = analyze(h, url, &l);
    mt_check(fabs(peak - ref - gain) < 0.2, "the peak is %.1f dB from that "
             "without the gain, %.1f expected", peak - ref, gain);
    mt_check(fabs(l.integrated - rl.integrated - gain) < 0.2, "the loudness "
             "is %.1f LU from that without the gain, %.1f expected",
             l.integrated - rl.integrated, gain);
    mpv_terminate_destroy(h);
    return mt_result();
}
