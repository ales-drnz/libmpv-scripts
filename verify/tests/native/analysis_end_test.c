// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_end_test <mode> <fixtures> <tmpdir>: the end of the audio is in
// the waveform and in the loudness, whatever the decoder holds back and
// whatever length the file declares. Waveform and loudness on, paused.
//   drainwma, drainopus  a decoder that gives its last samples only when it
//              is told the stream is over: loudend.wma (46 ms, with sound
//              in them) and silk.opus (24 samples). The local scan and the
//              pass from the cache of the same file over HTTP, which always
//              told it, fill the same bins with the same values.
//   under, underhttp  under.mp3, 30 s of VBR MP3 without a Xing header, a
//              sine at half scale in its last 3 s: lavf estimates 13 s.
//   underflac, underflachttp  under.flac, 1 s of sine at -40 dBFS then 2 s
//              at -20, in a FLAC that declares 1 s: FFmpeg seeks it by
//              sample, so a local scan starts four workers.
// The files that declare too little: ready, the axis is the audio's length
// within 0.1 s, every bin filled, the quiet part and the loud one where they
// are, and the loudness is the loud part's (-20.3 LUFS for the FLAC). The
// ones over HTTP are read once.
#include <math.h>
#include "analysis_test.h"

static void scan(const char *file, struct an_wave *w, struct an_loud *l)
{
    mpv_handle *h = an_create();
    mpv_initialize(h);
    an_flag(h, "waveform-enabled", 1);
    an_flag(h, "loudness-scan-enabled", 1);
    mpv_set_property_string(h, "pause", "yes");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "file loaded");
    an_wait_final(h, 1, 1, 30, w, l);
    mt_check(!strcmp(w->state, "ready") && !strcmp(l->state, "ready"),
             "both ready (%s, %s)", w->state, l->state);
    mpv_terminate_destroy(h);
}

static int drain(const char *name, const char *local, const char *url)
{
    struct an_wave a, b;
    struct an_loud la, lb;
    scan(local, &a, &la);
    scan(url, &b, &lb);
    int off = 0;
    for (int i = 0; i < a.bins && i < b.bins; i++)
        off += a.fill[i] != b.fill[i] || a.min[i] != b.min[i] || a.max[i] != b.max[i];
    printf("     %s: %d bins filled of the file, %d of the same over HTTP, %d "
           "differ; axis %.3f s\n", name, a.filled, b.filled, off, a.duration_us / 1e6);
    mt_check(b.bins > 0 && a.filled == b.filled && a.bins == b.bins,
             "the scan of the file reaches the same end (%d, %d bins)", a.filled, b.filled);
    mt_check(off == 0, "with the same values (%d differ)", off);
    an_wave_free(&a);
    an_wave_free(&b);
    return mt_result();
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <mode> <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    char mode[32];
    snprintf(mode, sizeof mode, "%s", argv[1]);
    size_t len = strlen(mode);
    int http = len > 4 && !strcmp(mode + len - 4, "http");
    if (http)
        mode[len - 4] = 0;
    int flac = !strcmp(mode, "underflac");
    const char *name = !strcmp(mode, "drainwma") ? "loudend.wma"
                     : !strcmp(mode, "drainopus") ? "silk.opus"
                     : flac ? "under.flac"
                     : !strcmp(mode, "under") ? "under.mp3" : NULL;
    if (!name) {
        fprintf(stderr, "unknown mode %s\n", argv[1]);
        return 2;
    }
    char local[1024], url[1024];
    snprintf(local, sizeof local, "%s/%s", argv[2], name);
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0", name);
    if (!strncmp(mode, "drain", 5))
        return drain(name, local, url);

    // Where the audio ends, and where its loud part starts.
    double end = flac ? 3.0 : 30.0, loud = flac ? 1.0 : 27.0;
    struct an_wave w;
    struct an_loud l;
    scan(http ? url : local, &w, &l);
    double bin = w.total_bins > 0 ? w.duration_us / 1e6 / w.total_bins : 0;
    double last = 0, first_loud = -1;
    for (int i = 0; i < w.bins && w.max; i++) {
        double t = i * bin;
        if (w.fill[i])
            last = t + bin;
        if (first_loud < 0 && w.fill[i] && w.max[i] > 0.08f)
            first_loud = t;
    }
    printf("     axis %.3f s, %d bins of %lld, %d filled, the last ends at %.3f s; "
           "loud from %.3f s\n", w.duration_us / 1e6, w.bins,
           (long long)w.total_bins, w.filled, last, first_loud);
    mt_check(fabs(last - end) <= 0.1,
             "the filled bins reach the end of the audio, %.3f s (%.3f)", end, last);
    mt_check(fabs(first_loud - loud) <= 0.1, "the loud part starts at %.2f s (%.3f)",
             loud, first_loud);
    mt_check(fabs(w.duration_us / 1e6 - end) <= 0.1,
             "the axis is the length of the audio (%.3f s)", w.duration_us / 1e6);
    mt_check(w.bins >= 1000 && w.bins <= 2000 && w.filled == w.bins,
             "1000 to 2000 bins, all filled (%d, %d)", w.bins, w.filled);
    // FFmpeg's ebur128 on the same audio: the 400 ms blocks across the step
    // count too.
    double want = flac ? -20.3 : l.integrated;
    mt_check(l.integrated > -21 && fabs(l.integrated - want) <= 0.1,
             "the loudness is the loud part's (%.2f)", l.integrated);
    if (http) {
        char path[1100], line[256];
        snprintf(path, sizeof path, "%s.http.log", argv[3]);
        FILE *f = fopen(path, "r");
        int gets = 0;
        while (f && fgets(line, sizeof line, f)) {
            printf("     server: %s", line);
            gets += !strncmp(line, "GET", 3);
        }
        if (f)
            fclose(f);
        // The player's open alone: the start, and the tail for the tags.
        mt_check(gets <= 3, "no second download (%d GETs)", gets);
    }
    an_wave_free(&w);
    return mt_result();
}
