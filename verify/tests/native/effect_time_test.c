// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// effect_time_test <mode> <fixtures> <tmpdir>: time-pos is the time of the
// track, and goes at the speed it is heard at, with an effect that changes
// how long the audio lasts: asetrate and atempo (patch_effect_time.py).
// Each of the first modes sets the effect while a file plays on ao=null,
// seeks, seeks by an offset, loops and plays to the end.
//   rate24, rate96   asetrate to half and to twice the rate
//   tempo05, tempo2  atempo
//   chain      both, with filters that count samples on each side of them:
//              the speeds multiply, and go through a filter that has none
//   kit        both, back to a speed of 1, with a filter after each
//   graph      both in one lavfi graph that resamples
//   speed      atempo with the speed of the player
//   plain      an equalizer and a compressor (control, green without the patch)
//   command    atempo changed with af-command while it plays
//   change     asetrate set, changed and taken out while it plays: the
//              position goes on from where it is
//   next       atempo kept from one file to the next of a gapless change:
//              the position of the second starts from 0
//   exact      asetrate from `start` to `end` gives every sample that is
//              there, and no other
//   after      a filter that reads the times gets ones that go on with the
//              samples: aresample leaves nothing out, afade has no step
//   branches   a tempo in each of two branches counts once
//   told       an observer of audio-params is told a new rate that the output
//              does not follow (patch_audio_params.py)
//   tap        the tap after asetrate gives the samples that are heard
#include <math.h>
#include <stdlib.h>

#include "playback_test.h"

// What the output holds at the end of a file or of a turn of a loop, in
// seconds: nothing says the position while it is played out. 0.6 s, and with
// dynaudnorm, which gives its last second at once, up to 1.2.
#define HELD 1.5

static double pos(mpv_handle *h)
{
    double v = NAN;
    return mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &v) < 0 ? NAN : v;
}

static void drain(mpv_handle *h)
{
    while (mpv_wait_event(h, 0)->event_id != MPV_EVENT_NONE)
        ;
}

static void seek(mpv_handle *h, const char *to, const char *how)
{
    drain(h);
    mt_cmd(h, "seek", to, how, NULL);
    pb_restarted(h);
}

// Waits for time-pos to move, and returns where to.
static double moved(mpv_handle *h, double *when)
{
    double p = pos(h);
    mt_wait_until(5, pos(h) != p, usleep(1000));
    *when = mt_now();
    return pos(h);
}

// The position goes on at [speed] for [secs].
static void pace(mpv_handle *h, double speed, double secs, const char *what)
{
    if (!mt_real_time(what))
        return;
    double t0, t1, a = moved(h, &t0), last = a, back = 0;
    while (mt_now() - t0 < secs) {
        usleep(3000);
        double p = pos(h);
        back = fmax(back, last - p);
        last = p;
    }
    double b = moved(h, &t1), got = (b - a) / (t1 - t0);
    mt_check(fabs(got - speed) < 0.06 * speed + 0.03 && back < 0.03,
             "%s: %.3f s a second, %.3f expected, back by %.3f", what, got, speed, back);
}

static void near(mpv_handle *h, double want, double speed, const char *what)
{
    double p = pos(h);
    mt_check(p > want - 0.03 && p < want + mt_bound(0.15 * fmax(1, speed), 2),
             "%s: %.3f, %.3f expected", what, p, want);
}

static mpv_handle *open_file(const char *dir, const char *name, const char *af)
{
    char file[4096];
    snprintf(file, sizeof file, "%s/%s", dir, name);
    mpv_handle *h = pb_create();
    if (af)
        mpv_set_option_string(h, "af", af);
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    mt_wait_until(10, pos(h) > 0.3, mpv_wait_event(h, 0.01));
    return h;
}

static void whole(const char *dir, const char *af, double speed, const char *player)
{
    mpv_handle *h = open_file(dir, "sine60.flac", NULL);
    double before = pos(h), t0 = mt_now();
    mt_check(mpv_set_property_string(h, "af", af) >= 0, "af=%s", af);
    if (player)
        mpv_set_property_string(h, "speed", player);
    mt_wait_until(5, pos(h) > before + 0.1, mpv_wait_event(h, 0.01));
    double p = pos(h), most = before + (mt_now() - t0) * fmax(1, speed) + 0.1;
    mt_check(p >= before - 0.03 && p < mt_bound(most, 60),
             "set at %.3f, it reads %.3f", before, p);
    mt_sleep_ms(1000); // what the output holds has no effect yet
    pace(h, speed, 1.5, "after the effect is set");

    seek(h, "30", "absolute+exact");
    near(h, 30, speed, "a seek to 30");
    pace(h, speed, 1, "after the seek");
    // In pause nothing moves between a seek and what it says.
    mpv_set_property_string(h, "pause", "yes");
    static const struct { const char *by, *how; double to; } seeks[] = {
        {"40", "absolute+exact", 40}, {"5", "relative+exact", 45},
        {"-10", "relative+exact", 35}, {"12.5", "absolute+exact", 12.5},
    };
    for (size_t i = 0; i < sizeof seeks / sizeof seeks[0]; i++) {
        seek(h, seeks[i].by, seeks[i].how);
        double p = pos(h);
        mt_check(fabs(p - seeks[i].to) < 0.005, "a seek in pause: %.3f, %.3f expected", p,
                 seeks[i].to);
    }
    mpv_set_property_string(h, "ab-loop-a", "20");
    mpv_set_property_string(h, "ab-loop-b", "21");
    seek(h, "20.5", "absolute+exact");
    mpv_set_property_string(h, "pause", "no");
    double last = NAN, low = 99, high = 0, at[3] = {0};
    int turns = 0;
    mt_wait_until(15, turns == 3, {
        usleep(2000);
        double q = pos(h);
        if (q < last - 0.1)
            at[turns++] = mt_now();
        low = fmin(low, q);
        high = fmax(high, q);
        last = q;
    });
    mt_check(turns == 3 && low > 19.99 && high < 21.03 && high > 21 - HELD * speed,
             "the loop turned %d times, from %.3f to %.3f", turns, low, high);
    if (mt_real_time("how long a turn lasts"))
        mt_check(fabs(at[2] - at[0] - 2 / speed) < 0.15,
                 "two turns of 1 s last %.3f s, %.3f expected", at[2] - at[0], 2 / speed);
    mpv_set_property_string(h, "ab-loop-a", "no");
    mpv_set_property_string(h, "ab-loop-b", "no");

    seek(h, "58", "absolute+exact");
    drain(h);
    t0 = mt_now();
    int ended = 0;
    double end = 0;
    mt_wait_until(10, ended, {
        ended = mpv_wait_event(h, 0.005)->event_id == MPV_EVENT_END_FILE;
        end = fmax(end, pos(h));
    });
    double took = mt_now() - t0;
    mt_check(ended && end > 60 - HELD * speed && end < 60.1, "it ends at %.3f", end);
    if (mt_real_time("how long the end lasts"))
        mt_check(fabs(took - 2 / speed) < 0.35, "the last 2 s take %.3f s, %.3f expected",
                 took, 2 / speed);
    mpv_terminate_destroy(h);
}

static void command(const char *dir)
{
    mpv_handle *h = open_file(dir, "sine60.flac", "@t:lavfi-atempo=tempo=0.5");
    const char *to[] = {"2", "0.5", "1", "1.5"};
    pace(h, 0.5, 1, "at 0.5");
    for (int i = 0; i < 4; i++) {
        const char *args[] = {"af-command", "t", "tempo", to[i], "atempo", NULL};
        mt_check(mpv_command(h, args) >= 0, "tempo %s", to[i]);
        mt_sleep_ms(1000); // what the output holds was made at the tempo before
        pace(h, atof(to[i]), 1, to[i]);
    }
    seek(h, "30", "absolute+exact");
    near(h, 30, 1.5, "a seek to 30");
    for (int i = 0; i <= 50; i++) {
        char v[16];
        snprintf(v, sizeof v, "%.2f", 1 + i / 50.0);
        const char *args[] = {"af-command", "t", "tempo", v, "atempo", NULL};
        mpv_command(h, args);
        mt_sleep_ms(20);
    }
    mt_sleep_ms(1000);
    pace(h, 2, 1, "after a slider that is dragged to 2");
    // No error stays behind: the file ends at its length.
    double end = 0;
    int ended = 0;
    mt_wait_until(30, ended, {
        ended = mpv_wait_event(h, 0.005)->event_id == MPV_EVENT_END_FILE;
        end = fmax(end, pos(h));
    });
    mt_check(ended && end > 60 - HELD * 2 && end < 60.1, "it ends at %.3f", end);
    mpv_terminate_destroy(h);
}

static void change(const char *dir)
{
    mpv_handle *h = open_file(dir, "sine60.flac", NULL);
    static const struct { const char *af; double speed; } to[] = {
        {"@r:lavfi-asetrate=sample_rate=24000", 0.5},
        {"@r:lavfi-asetrate=sample_rate=96000", 2},
        {"@r:lavfi-asetrate=sample_rate=96000,@t:lavfi-atempo=tempo=0.5", 1},
        {"", 1},
        {"@t:lavfi-atempo=tempo=0.5", 0.5},
        {"", 1},
    };
    for (size_t i = 0; i < sizeof to / sizeof to[0]; i++) {
        double before = pos(h), t0 = mt_now(), worst = 0;
        mt_check(mpv_set_property_string(h, "af", to[i].af) >= 0, "af=%s", to[i].af);
        while (mt_now() - t0 < 0.8) {
            usleep(3000);
            double p = pos(h);
            if (!isnan(p))
                worst = fmax(worst, fmax(before - p, p - before - (mt_now() - t0) * 2));
        }
        mt_check(worst < mt_bound(0.25, 60), "from %.3f it strays by %.3f", before, worst);
        pace(h, to[i].speed, 1, to[i].af[0] ? to[i].af : "none");
    }
    mpv_terminate_destroy(h);
}

static void next(const char *dir)
{
    char second[4096];
    snprintf(second, sizeof second, "%s/g_b.flac", dir);
    mpv_handle *h = open_file(dir, "g_a.flac", "lavfi-atempo=tempo=0.5");
    mpv_set_property_string(h, "gapless-audio", "weak");
    mt_cmd(h, "loadfile", second, "append", NULL);
    int loaded = 0;
    drain(h);
    mt_wait_until(15, loaded,
                  loaded = mpv_wait_event(h, 0.005)->event_id == MPV_EVENT_PLAYBACK_RESTART);
    double low = 99, high = 0;
    int ended = 0;
    mt_wait_until(15, ended, {
        ended = mpv_wait_event(h, 0.005)->event_id == MPV_EVENT_END_FILE;
        double p = pos(h);
        low = fmin(low, p);
        high = fmax(high, p);
    });
    mt_check(loaded && ended && low < 0.3 && high > 2 - 0.6 && high < 2.1,
             "the second file goes from %.3f to %.3f, it lasts 2", low, high);
    mpv_terminate_destroy(h);
}

static long render(const char *dir, const char *name, const char *af, const char *out,
                   const char *from, const char *to, float **d)
{
    char file[4096];
    snprintf(file, sizeof file, "%s/%s", dir, name);
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "pcm");
    mpv_set_option_string(h, "ao-pcm-file", out);
    mpv_set_option_string(h, "ao-pcm-waveheader", "no");
    mpv_set_option_string(h, "audio-format", "float");
    mpv_set_option_string(h, "audio-channels", "mono");
    mpv_set_option_string(h, "af", af);
    if (from)
        mpv_set_option_string(h, "start", from);
    if (to)
        mpv_set_option_string(h, "end", to);
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mt_cmd(h, "loadfile", file, NULL, NULL);
    struct pb_ev ev = {0};
    mt_wait_until(20, ev.end_files, pb_pump(h, 20, &ev));
    mpv_terminate_destroy(h);
    FILE *f = fopen(out, "rb");
    *d = malloc(1 << 22 << 2);
    long n = f ? fread(*d, sizeof(float), 1 << 22, f) : 0;
    if (f)
        fclose(f);
    return n;
}

static void exact(const char *dir, const char *tmp)
{
    char out[4096];
    snprintf(out, sizeof out, "%s/exact.raw", tmp);
    float *all, *part;
    const char *name = "g_full.flac", *af = "lavfi-asetrate=sample_rate=24000";
    long na = render(dir, name, af, out, NULL, NULL, &all), from = 72000, want = 48000;
    long n = render(dir, name, af, out, "1.5", "2.5", &part), wrong = 0;
    for (long i = 0; i < n && from + i < na; i++)
        wrong += fabsf(all[from + i] - part[i]) > 1e-6;
    mt_check(na == 192000, "the whole file has %ld samples", na);
    mt_check(n == want && !wrong, "from 1.5 to 2.5: %ld samples, %ld expected, %ld wrong",
             n, want, wrong);
    free(all);
    free(part);
}

static void after(const char *dir, const char *tmp)
{
    char out[4096];
    snprintf(out, sizeof out, "%s/after.raw", tmp);
    static const struct { const char *af; long want; } to[] = {
        {"lavfi-atempo=tempo=0.5,lavfi-aresample=async=1", 384000},
        {"lavfi-atempo=tempo=2,lavfi-aresample=async=1", 96000},
        {"lavfi-asetrate=sample_rate=24000,lavfi-aresample=async=1000", 192000},
        {"lavfi=[asetrate=24000],lavfi=[aresample=48000],lavfi-aresample=async=1", 384000},
    };
    float *d;
    for (size_t i = 0; i < sizeof to / sizeof to[0]; i++) {
        long n = render(dir, "g_full.flac", to[i].af, out, NULL, NULL, &d);
        mt_check(labs(n - to[i].want) < 2500, "%s: %ld samples, %ld expected", to[i].af, n,
                 to[i].want);
        free(d);
    }
    // A fade is the one of a single graph, where no time is made by mpv.
    float *e;
    long n = render(dir, "g_full.flac",
                    "lavfi-atempo=tempo=0.5,lavfi-afade=t=in:d=0.5", out, NULL, NULL, &d);
    long m = render(dir, "g_full.flac",
                    "lavfi=[atempo=0.5,afade=t=in:d=0.5]", out, NULL, NULL, &e);
    double off = 0;
    for (long i = 0; i < n && i < m; i++)
        off = fmax(off, fabs(d[i] - e[i]));
    mt_check(n == m && n > 300000 && off < 1e-3, "afade is off by %.4f", off);
    free(d);
    free(e);
}

// The loudest sample of the newest 1024 frames the tap after the filter gives,
// and the time it says they end at.
static double tap_peak(mpv_handle *h, double *at)
{
    mpv_node n;
    double peak = NAN;
    if (mpv_get_property(h, "audio-tap-frames", MPV_FORMAT_NODE, &n) < 0)
        return NAN;
    mpv_node *post = pb_field(pb_field(&n, "x"), "post");
    mpv_node *data = pb_field(post, "samples"), *pts = pb_field(post, "pts_ns");
    if (data && data->format == MPV_FORMAT_BYTE_ARRAY && data->u.ba->size >= 2048 * 4) {
        const float *s = data->u.ba->data;
        long len = data->u.ba->size / 4;
        peak = 0;
        *at = pts ? pts->u.int64 / 1e9 : NAN;
        for (long i = len - 2048; i < len; i++)
            peak = fmax(peak, fabsf(s[i]));
    }
    mpv_free_node_contents(&n);
    return peak;
}

static void tap(const char *dir)
{
    // 2 s of sound, then silence.
    mpv_handle *h = open_file(dir, "loud_silent.flac", "@x:lavfi-asetrate=sample_rate=24000");
    mpv_set_property_string(h, "analyzer-taps", "x");
    int loud = 0, silent = 0, wrong = 0;
    double off = 0;
    mt_wait_until(15, pos(h) > 2.4, {
        usleep(5000);
        double at = NAN;
        double peak = tap_peak(h, &at);
        double p = pos(h);
        if (isnan(peak) || isnan(at) || p < 1)
            continue;
        off = fmax(off, fabs(at - p));
        loud += at < 1.98 && peak > 0.1;
        silent += at > 2.05 && peak < 0.01;
        wrong += (at < 1.98 && peak < 0.1) || (at > 2.05 && peak > 0.01);
    });
    mt_check(loud > 5 && silent > 5 && !wrong,
             "the tap gives the audio of the time it says: %d loud, %d silent, %d wrong",
             loud, silent, wrong);
    // time-pos moves in steps of up to 0.2 s.
    mt_check(off < mt_bound(0.25, 2), "which is the one that is heard, give or take %.3f", off);
    mpv_terminate_destroy(h);
}

static void told(const char *dir)
{
    // One file of two parts, at 48 and at 44.1 kHz: no output is opened again.
    char edl[4096];
    snprintf(edl, sizeof edl, "edl://%s/g_a.flac,0,1;%s/r44.flac,0,3", dir, dir);
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "af", "lavfi-aresample=sample_rate=48000");
    mt_check(mpv_initialize(h) >= 0, "initialized");
    mpv_observe_property(h, 1, "audio-params/samplerate", MPV_FORMAT_INT64);
    mt_cmd(h, "loadfile", edl, NULL, NULL);
    int64_t rate = 0, real = 0;
    mt_wait_until(10, pos(h) > 2.5, {
        mpv_event *e = mpv_wait_event(h, 0.01);
        mpv_event_property *p = e->data;
        if (e->event_id == MPV_EVENT_PROPERTY_CHANGE && p->format == MPV_FORMAT_INT64)
            rate = *(int64_t *)p->data;
    });
    mpv_get_property(h, "audio-params/samplerate", MPV_FORMAT_INT64, &real);
    mt_check(real == 44100 && rate == real, "the rate is %d, the observer was told %d",
             (int)real, (int)rate);
    mpv_terminate_destroy(h);
}

int main(int argc, char **argv)
{
    if (argc < 4)
        return 2;
    const char *mode = argv[1], *dir = argv[2];
    static const struct { const char *mode, *af; double speed; const char *player; } whole_[] = {
        {"rate24", "lavfi-asetrate=sample_rate=24000", 0.5, NULL},
        {"rate96", "lavfi-asetrate=sample_rate=96000", 2, NULL},
        {"tempo05", "lavfi-atempo=tempo=0.5", 0.5, NULL},
        {"tempo2", "lavfi-atempo=tempo=2", 2, NULL},
        {"chain", "lavfi-bass=g=3,lavfi-asetrate=sample_rate=32000,lavfi-superequalizer,"
                  "lavfi-compand,lavfi-atempo=tempo=0.75,lavfi-bass=g=3,lavfi-dynaudnorm", 0.5, NULL},
        {"kit", "lavfi-asetrate=sample_rate=96000,lavfi-equalizer=f=1000:g=3,"
                "lavfi-atempo=tempo=0.5,lavfi-bass=g=3", 1, NULL},
        {"branches", "lavfi=[asplit[a][b];[a]atempo=0.5[x];[b]atempo=0.5[y];"
                     "[x][y]amix=inputs=2]", 0.5, NULL},
        {"graph", "lavfi=[asetrate=32000,aresample=48000,atempo=0.75]", 0.5, NULL},
        {"speed", "lavfi-atempo=tempo=0.5", 0.75, "1.5"},
        {"plain", "lavfi-equalizer=f=1000:g=3,lavfi-compand", 1, NULL},
    };
    int known = 0;
    for (size_t i = 0; i < sizeof whole_ / sizeof whole_[0]; i++) {
        if (!strcmp(mode, whole_[i].mode)) {
            whole(dir, whole_[i].af, whole_[i].speed, whole_[i].player);
            known = 1;
        }
    }
    if (known)
        return mt_result();
    if (!strcmp(mode, "command"))
        command(dir);
    else if (!strcmp(mode, "change"))
        change(dir);
    else if (!strcmp(mode, "next"))
        next(dir);
    else if (!strcmp(mode, "exact"))
        exact(dir, argv[3]);
    else if (!strcmp(mode, "after"))
        after(dir, argv[3]);
    else if (!strcmp(mode, "told"))
        told(dir);
    else if (!strcmp(mode, "tap"))
        tap(dir);
    else
        return 2;
    return mt_result();
}
