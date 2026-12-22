// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// seek_while_loading_test <mode> <fixtures> <tmpdir>: a seek sent while a file
// opens (patch_seek_while_loading.py). The on_preloaded hook holds the load of
// sine60.flac (60 s) after its demuxer opened and before its playback
// started: the seek goes in there, the hook goes on, and the first position
// of the file is checked. The file loads paused, so the position stays.
//   abs      seek 20 absolute                 accepted, plays from 20
//   rel      seek 5 relative, twice           accepted, plays from 10
//   percent  seek 50 absolute-percent         accepted, plays from 30
//   start    start=30, seek 5 relative        accepted, plays from 35 (a
//            relative seek counts from start)
//   startabs start=30, seek 10 absolute       accepted, plays from 10 (the
//            seek of the user replaces start)
//   relpct   seek 10 relative-percent         refused, plays from 0 (no
//            position to count from yet)
//   none     no seek                          control: plays from 0
//   idle     seek with nothing loaded         refused, as upstream
// Upstream refuses every seek before the playback starts, so abs, rel,
// percent, start and startabs fail there (startabs plays from 30).
#include "playback_test.h"

struct mode {
    const char *name, *start, *amount, *flags;
    int twice, accepted;
    double at;
};

int main(int argc, char **argv)
{
    static const struct mode modes[] = {
        {"abs", NULL, "20", "absolute", 0, 1, 20},
        {"rel", NULL, "5", "relative", 1, 1, 10},
        {"percent", NULL, "50", "absolute-percent", 0, 1, 30},
        {"start", "30", "5", "relative", 0, 1, 35},
        {"startabs", "30", "10", "absolute", 0, 1, 10},
        {"relpct", NULL, "10", "relative-percent", 0, 0, 0},
        {"none", NULL, NULL, NULL, 0, 1, 0},
        {NULL},
    };
    if (argc < 4)
        return 2;
    const char *name = argv[1];
    char path[4096];
    snprintf(path, sizeof path, "%s/sine60.flac", argv[2]);

    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "pause", "yes");
    mpv_set_option_string(h, "keep-open", "yes");
    mpv_set_option_string(h, "idle", "yes");
    if (mpv_initialize(h) < 0)
        return 2;

    if (!strcmp(name, "idle")) {
        const char *args[] = {"seek", "20", "absolute", NULL};
        int r = mpv_command(h, args);
        mt_check(r < 0, "a seek with nothing loaded fails (%s)", mpv_error_string(r));
        mpv_terminate_destroy(h);
        return mt_result();
    }
    const struct mode *m = modes;
    while (m->name && strcmp(m->name, name))
        m++;
    if (!m->name) {
        printf("unknown mode %s\n", name);
        return 2;
    }
    if (m->start)
        mpv_set_property_string(h, "start", m->start);

    mpv_hook_add(h, 1, "on_preloaded", 0);
    mt_cmd(h, "loadfile", path, NULL, NULL);
    int hooked = 0, restarts = 0, failed = 0;
    double until = mt_now() + 10;
    while (mt_now() < until && !restarts) {
        mpv_event *e = mpv_wait_event(h, 0.1);
        if (e->event_id == MPV_EVENT_HOOK) {
            mpv_event_hook *hk = e->data;
            hooked++;
            // Not loaded yet: what upstream refuses.
            int64_t init = 0;
            mt_check(mt_int(h, "playback-time", &init) < 0,
                     "%s: no playback yet in on_preloaded", name);
            if (m->amount) {
                for (int n = 0; n <= m->twice; n++) {
                    const char *args[] = {"seek", m->amount, m->flags, NULL};
                    int r = mpv_command(h, args);
                    if (r < 0)
                        failed++;
                    printf("     seek %s %s: %s\n", m->amount, m->flags, mpv_error_string(r));
                }
            }
            mpv_hook_continue(h, hk->id);
        } else if (e->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            restarts++;
        } else if (e->event_id == MPV_EVENT_END_FILE) {
            break;
        }
    }
    mt_check(hooked == 1, "%s: the on_preloaded hook ran (%d)", name, hooked);
    mt_check(restarts >= 1, "%s: the playback started", name);
    if (m->amount) {
        if (m->accepted)
            mt_check(!failed, "%s: the seek is accepted while the file opens", name);
        else
            mt_check(failed, "%s: the seek is refused while the file opens", name);
    }
    double pos = -1;
    mt_double(h, "time-pos", &pos);
    mt_check(pos >= m->at - 0.5 && pos <= m->at + 0.5,
             "%s: the playback starts at %.1f (time-pos %.3f)", name, m->at, pos);
    mpv_terminate_destroy(h);
    return mt_result();
}
