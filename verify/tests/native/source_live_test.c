// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// source_live_test <mode> <fixtures> <tmpdir>: the property source-live, yes
// for what has no end known when it opens. The files come from slow_http.py
// on $HTTP_PORT (run.sh says how). r34 has no such property.
//   none     no file: unavailable
//   file     a local file: no
//   length   over HTTP, with a size and no ranges: no
//   radio    sent chunked, never a size: yes, and still yes 2 s later, when
//            mpv shows a duration that grows
//   hinted   the same with waveform-duration-hint: no, a transcode whose
//            length the client knows
//   vod      an HLS playlist with its end: no
//   air      an HLS playlist on the air: yes
//   event    an HLS EVENT playlist still on the air: yes, and a reader that
//            did not ask for a live stream still gets it from its start.
//            With waveform-duration-hint: no
//   observe  observed across the radio, then a file: yes, then no
#include "track_test.h"

static void load(mpv_handle *h, const char *url, const char *opts)
{
    const char *cmd[] = {"loadfile", url, "replace", "-1", opts, NULL};
    mpv_command(h, cmd);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);
}

static void expect(mpv_handle *h, int want, const char *when)
{
    int v = -1;
    double d = -1;
    int r = mpv_get_property(h, "source-live", MPV_FORMAT_FLAG, &v);
    mt_double(h, "duration", &d);
    mt_check(r >= 0 && v == want, "%s: %s (%s, duration %.2f s)", when,
             want ? "live" : "not live",
             r < 0 ? mpv_error_string(r) : v ? "yes" : "no", d);
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *port = getenv("HTTP_PORT");
    char file[1024], base[64];
    snprintf(file, sizeof file, "%s/a.flac", argv[2]);
    snprintf(base, sizeof base, "http://127.0.0.1:%s", port ? port : "0");
    mpv_handle *h = an_create();
    mpv_initialize(h);

    char url[256];
    if (!strcmp(mode, "none")) {
        int v;
        int r = mpv_get_property(h, "source-live", MPV_FORMAT_FLAG, &v);
        mt_check(r == MPV_ERROR_PROPERTY_UNAVAILABLE, "no file: unavailable (%s)",
                 mpv_error_string(r));
    } else if (!strcmp(mode, "file")) {
        load(h, file, "");
        expect(h, 0, "a file");
    } else if (!strcmp(mode, "length")) {
        snprintf(url, sizeof url, "%s/hint.opus", base);
        load(h, url, "");
        expect(h, 0, "a size");
    } else if (!strcmp(mode, "radio") || !strcmp(mode, "hinted")) {
        int hinted = mode[0] == 'h';
        snprintf(url, sizeof url, "%s/hint.opus", base);
        load(h, url, hinted ? "waveform-duration-hint=30" : "");
        expect(h, !hinted, "at the start");
        double t0 = mt_now();
        while (mt_now() - t0 < 2)
            mpv_wait_event(h, 0.1);
        expect(h, !hinted, "2 s later");
    } else if (!strcmp(mode, "vod") || !strcmp(mode, "air")) {
        snprintf(url, sizeof url, "%s/hls.m3u8", base);
        load(h, url, "");
        expect(h, mode[0] == 'a', "HLS");
    } else if (!strcmp(mode, "event")) {
        snprintf(url, sizeof url, "%s/event.m3u8", base);
        load(h, url, "");
        expect(h, 1, "EVENT");
        struct reply r = t_open(h, "yes");
        mt_check(!strcmp(r.status, "ok") && !r.live, "read as a track (%s, live %d)",
                 r.status, r.live);
        load(h, url, "waveform-duration-hint=4");
        expect(h, 0, "EVENT with the length known");
    } else if (!strcmp(mode, "observe")) {
        mpv_observe_property(h, 1, "source-live", MPV_FORMAT_FLAG);
        snprintf(url, sizeof url, "%s/hint.opus", base);
        const char *names[] = {url, file};
        for (int k = 0; k < 2; k++) {
            mt_cmd(h, "loadfile", names[k], NULL, NULL);
            int last = -1;
            double t0 = mt_now();
            while (last != !k && mt_now() - t0 < mt_ceil(10)) {
                mpv_event *e = mpv_wait_event(h, 0.05);
                mpv_event_property *p = e->data;
                if (e->event_id == MPV_EVENT_PROPERTY_CHANGE &&
                    p->format == MPV_FORMAT_FLAG)
                    last = *(int *)p->data;
            }
            mt_check(last == !k, "a change says %s (%d)", k ? "no" : "yes", last);
        }
    } else {
        return 2;
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
