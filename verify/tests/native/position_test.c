// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// position_test <mode> <fixtures> <tmpdir>: time-pos is where the client put
// it, on ao=null, a push output with 0.2 s in its device.
//   pause     an exact seek in pause, more than one in the same pause: the
//             delay kept at the pause belonged to what the seek threw away
//             (patch_gapless_tail.py)
//   resume    playback goes on from the target of such a seek
//   abloop    an A-B loop never reads before A, while the output still plays
//             the end of the pass before (patch_entry_tail.py)
//   loopfile  the same for a file with a start time that repeats whole
//   speed, speedpitch
//             the position goes on from where it is when the speed changes,
//             with and without the pitch kept: what the output holds was
//             made at the speed before (patch_position_speed.py)
#include <math.h>

#include "playback_test.h"

static double pos(mpv_handle *h)
{
    double v = NAN;
    return mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &v) < 0 ? NAN : v;
}

static void seek_paused(mpv_handle *h, const char *to)
{
    while (mpv_wait_event(h, 0)->event_id != MPV_EVENT_NONE)
        ;
    mt_cmd(h, "seek", to, "absolute+exact", NULL);
    pb_restarted(h);
    double p = pos(h);
    mt_check(fabs(p - atof(to)) < 0.005, "seek to %s in pause reads %.3f", to, p);
}

static void play_for(mpv_handle *h, double secs)
{
    double from = pos(h);
    mpv_set_property_string(h, "pause", "no");
    mt_wait_until(10, pos(h) > from + secs, mpv_wait_event(h, 0.01));
    mpv_set_property_string(h, "pause", "yes");
}

// Follows time-pos until the loop turned `turns` times.
static void follow(mpv_handle *h, double a, double b, int turns)
{
    double last = NAN, low = b, first[8] = {0};
    int turned = 0;
    mt_wait_until(20, turned == turns, {
        mpv_wait_event(h, 0.002);
        double p = pos(h);
        if (!isnan(p)) {
            if (p < last - (b - a) / 2)
                first[turned++] = p;
            if (turned && p < low)
                low = p;
            last = p;
        }
    });
    mt_check(turned == turns, "the loop turned %d times", turned);
    mt_check(low >= a - 1e-3 && low < a + 0.1, "the lowest position is %.3f, A is %.3f",
             low, a);
    printf("     first read of a turn %.3f\n", first[0]);
}

// Where time-pos last moved to, and when.
static double last = NAN, moved;

// Follows time-pos for [secs]: how far it goes back, or past what the fastest
// speed allows since it last moved (the player updates it every 0.05 s).
static double jump(mpv_handle *h, double secs, double fastest)
{
    double t0 = mt_now(), worst = 0;
    if (isnan(last)) {
        last = pos(h);
        moved = t0;
    }
    while (mt_now() - t0 < secs) {
        usleep(3000);
        double p = pos(h), now = mt_now();
        if (p == last)
            continue;
        worst = fmax(worst, fmax(last - p, p - last - (now - moved) * fastest));
        last = p;
        moved = now;
    }
    return worst;
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1];
#define IS(m) (!strcmp(mode, m))
    char file[4096];
    snprintf(file, sizeof file, "%s/%s", argv[2],
             IS("loopfile") ? "g_a.flac"
             : !strncmp(mode, "speed", 5) ? "sine60.flac" : "g_full.flac");
    mpv_handle *h = pb_create();
    if (IS("loopfile"))
        mpv_set_option_string(h, "loop-file", "inf");
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    mt_wait_until(10, pos(h) > 0.3, mpv_wait_event(h, 0.01));
    double length = 0;
    mpv_get_property(h, "duration", MPV_FORMAT_DOUBLE, &length);
    if (IS("pause")) {
        mpv_set_property_string(h, "pause", "yes");
        seek_paused(h, "1.5");
        seek_paused(h, "0.5");
        play_for(h, 0.3);
        seek_paused(h, "2");
    } else if (IS("resume")) {
        mpv_set_property_string(h, "pause", "yes");
        seek_paused(h, "1");
        double t0 = mt_now();
        mpv_set_property_string(h, "pause", "no");
        double low = 9;
        mt_wait_until(10, pos(h) > 1.5, {
            mpv_wait_event(h, 0.005);
            low = fmin(low, pos(h));
        });
        double took = mt_now() - t0;
        mt_check(low >= 0.995, "nothing before the target is read, down to %.3f", low);
        if (mt_real_time("half a second of audio takes half a second"))
            mt_check(took > 0.4 && took < 0.9, "0.5 s took %.2f s", took);
    } else if (!strncmp(mode, "speed", 5)) {
        if (IS("speedpitch"))
            mpv_set_property_string(h, "audio-pitch-correction", "no");
        int paced = mt_real_time("the position follows the clock");
        const char *speeds[] = {"2", "1", "1.5", "0.5", "1"};
        for (int i = 0; i < 5; i++) {
            jump(h, 0.6, 2);
            mpv_set_property_string(h, "speed", speeds[i]);
            double far = jump(h, 1, 2);
            mt_check(!paced || far < 0.06, "to %s it jumps by %.3f s", speeds[i], far);
        }
        // A slider that is dragged.
        double far = 0;
        for (int i = 0; i <= 20; i++) {
            char to[16];
            snprintf(to, sizeof to, "%.2f", 1 + i / 20.0);
            mpv_set_property_string(h, "speed", to);
            far = fmax(far, jump(h, 0.03, 2));
        }
        far = fmax(far, jump(h, 1, 2));
        mt_check(!paced || far < 0.06, "dragged to 2 it jumps by %.3f s", far);
        // From a move to a move, not from the middle of a step.
        double from = last, t0 = moved;
        jump(h, 3, 2);
        double pace = (last - from) / (moved - t0);
        mt_check(!paced || fabs(pace - 2) < 0.1, "then it goes at %.2f", pace);
    } else if (IS("abloop")) {
        mpv_set_property_string(h, "ab-loop-a", "1");
        mpv_set_property_string(h, "ab-loop-b", "2");
        follow(h, 1, 2, 4);
    } else {
        follow(h, 0, length, 2);
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
