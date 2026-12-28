// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// exclusive_output_test <mode> <fixtures> <tmpdir>: audio-exclusive-state
// with the null output, a driver that does not know audio-exclusive. What
// coreaudio_exclusive says needs a Mac.
//   property  off without an output, off when not asked for, unsupported once
//             asked for, off after stop
//   observe   the same as an observer hears it. An output that opens again
//             may say off in between, as audio-output-state says closed
#include "playback_test.h"

struct seen { char last[32]; int n; };

static void pump(mpv_handle *h, int ms, struct seen *s)
{
    double end = mt_now() + ms / 1000.0;
    do {
        mpv_event *e = mpv_wait_event(h, 0.01);
        if (e->event_id != MPV_EVENT_PROPERTY_CHANGE)
            continue;
        mpv_event_property *p = e->data;
        if (p->format == MPV_FORMAT_STRING) {
            snprintf(s->last, sizeof s->last, "%s", *(char **)p->data);
            s->n++;
        }
    } while (mt_now() < end);
}

static void check_state(mpv_handle *h, struct seen *s, int observe,
                        const char *want, const char *what)
{
    if (!observe) {
        mt_wait_until(5, mt_str_is(h, "audio-exclusive-state", want), pump(h, 20, s));
        mt_check(mt_str_is(h, "audio-exclusive-state", want), "%s: %s", what, want);
        return;
    }
    mt_wait_until(5, !strcmp(s->last, want), pump(h, 20, s));
    pump(h, 300, s);
    mt_check(!strcmp(s->last, want), "%s: the last event is %s (%d, %s)", what, want, s->n,
             s->last);
}

int main(int argc, char **argv)
{
    int observe = argc > 1 && !strcmp(argv[1], "observe");
    if (argc != 4 || (!observe && strcmp(argv[1], "property"))) {
        fprintf(stderr, "usage: exclusive_output_test property|observe <fixtures> <tmpdir>\n");
        return 2;
    }
    char file[1024];
    snprintf(file, sizeof file, "%s/g_full.flac", argv[2]);
    struct seen s = {0};
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "loop-file", "inf");
    mpv_initialize(h);
    if (observe)
        mpv_observe_property(h, 1, "audio-exclusive-state", MPV_FORMAT_STRING);
    check_state(h, &s, observe, "off", "no output");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    mt_wait_until(5, mt_str_is(h, "audio-output-state", "active"), pump(h, 20, &s));
    check_state(h, &s, observe, "off", "not asked for");
    mpv_set_property_string(h, "audio-exclusive", "yes");
    check_state(h, &s, observe, "unsupported", "asked for");
    mt_cmd(h, "ao-reload", NULL, NULL, NULL);
    check_state(h, &s, observe, "unsupported", "opened again");
    mt_cmd(h, "stop", NULL, NULL, NULL);
    check_state(h, &s, observe, "off", "stopped");
    mpv_terminate_destroy(h);
    return mt_result();
}
