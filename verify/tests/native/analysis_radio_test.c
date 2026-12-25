// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// analysis_radio_test <mode> <fixtures> <tmpdir>: the waveform turned on
// while a stream of unknown length plays. mpv grows the duration of such a
// stream as packets come in, so by then it reads a few seconds, which is no
// length. hint.opus (30 s) comes from slow_http.py at 60000 bytes a second,
// chunked: no Content-Length, no byte ranges (run.sh).
//   late      the flag goes on after 1.5 s of playback: the waveform rolls
//             ("rolling"), as when it is on from the start, and 2 s later its
//             window has grown past where the duration was.
//   latehint  the same with waveform-duration-hint=30: the axis is the
//             hint's 30 s, not the few seconds the duration reads.
//   cached    the same stream, all in the cache by then (run.sh sends it at
//             2 MB/s): its length is known, so the waveform has the whole of
//             it for its axis, as on r32.
//   lateloud  as late, with the loudness flag: the scan is unavailable, and
//             the waveform turned on after it rolls.
#include <math.h>
#include "analysis_test.h"

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s late|latehint|lateloud|cached <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    int cached = !strcmp(argv[1], "cached");
    int hint = !strcmp(argv[1], "latehint"), loud = !strcmp(argv[1], "lateloud");
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%s/hint.opus",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    mpv_handle *h = an_create();
    mpv_initialize(h);
    if (hint)
        mpv_set_property_string(h, "waveform-duration-hint", "30");
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "file loaded");
    double pos = 0, dur = 0;
    mt_wait_until(20, (mt_double(h, "time-pos", &pos), pos >= 1.5), 20);
    mt_double(h, "duration", &dur);
    printf("     position %.2f s, duration %.2f s\n", pos, dur);
    if (cached)
        mt_check(pos >= 1.5 && fabs(dur - 30) < 0.1, "playing, all in the cache (%.2f)", dur);
    else
        mt_check(pos >= 1.5 && dur > 0 && dur < 25, "playing, the duration grows (%.2f)", dur);
    struct an_wave w;
    struct an_loud l;
    if (loud) {
        an_flag(h, "loudness-scan-enabled", 1);
        an_loud_read(h, &l);
        mt_check(!strcmp(l.state, "unavailable"), "no scan of a live stream (%s)", l.state);
    }
    an_flag(h, "waveform-enabled", 1);
    if (hint) {
        an_wait_final(h, 1, 0, 20, &w, &l);
        double axis = w.duration_us / 1e6;
        mt_check(fabs(axis - 30) <= 0.1, "the axis is the hint's (%.2f s, %s)", axis, w.state);
    } else if (cached) {
        mt_sleep_ms(300);
        an_wave_read(h, &w);
        double axis = w.duration_us / 1e6;
        mt_check(!strcmp(w.state, "progressive") && fabs(axis - 30) <= 0.1,
                 "the axis is the stream's length (%.2f s, %s)", axis, w.state);
    } else {
        double far = 0;
        mt_wait_until(15, (mt_double(h, "time-pos", &far), far >= dur + 1), 20);
        an_wave_read(h, &w);
        printf("     at %.2f s: %s, %d bins, %d filled, %.2f s\n", far, w.state,
               w.bins, w.filled, w.duration_us / 1e6);
        mt_check(!strcmp(w.state, "rolling"), "the waveform rolls (%s)", w.state);
        mt_check(w.filled > 0 && w.max && w.max[w.bins - 1] > 0.01f,
                 "the newest bin holds sound");
    }
    an_wave_free(&w);
    mpv_terminate_destroy(h);
    return mt_result();
}
