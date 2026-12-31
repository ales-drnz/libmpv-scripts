// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// live_samples_test <mode> <fixtures> <tmpdir>: mak-track-* on a radio, sent
// by slow_http.py (run.sh) with no length and no ranges, and on an HLS stream
// on the air. <name>.f32 holds the samples the ffmpeg tool gives for the
// file; the offset of a reader says which of them its sample 0 is.
//   mp3 adts opus flac
//             opened when it begins: every sample is the reference's, from
//             the first to the last, and the server is asked once
//   latemp3, lateadts, lateflac
//             opened when the cache has dropped its start: sample 0 is one
//             the cache has, and every sample from there is the reference's
//   slipmp3   a reader that is left behind: "not_kept" for what went, and
//             what the cache has is read all the same
//   slipadts  the same where a seek would not be exact: the next reader
//             reads it
//   seekadts  AAC with exact=no: it goes to the last samples at once, and
//             what it reads is at the right place
//   measure   a measure of what is there: its bins are the reference's
//   changed   the radio goes from stereo to mono: the reader ends there, and
//             the next one is mono
//   jump      segments of an HLS stream do not come: the reader stops
//             growing there and says "not_kept", the next one begins after
#include <stdbool.h>
#include "track_test.h"

static char url[256];

static struct reply open_live(mpv_handle *h, const char *exact)
{
    const char *c[] = {"mak-track-open", exact, "0", "", "yes", NULL};
    mpv_command_async(h, ++last_tag, c);
    struct reply r;
    ask(h, last_tag, &r);
    return r;
}

// [keep]: the bytes the cache holds behind the playback, for one that plays.
static mpv_handle *radio(const char *file, const char *keep)
{
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0", file);
    mpv_handle *h = an_create();
    mpv_set_option_string(h, "ao-null-untimed", "yes");
    if (keep) {
        mpv_set_option_string(h, "demuxer-max-back-bytes", keep);
        mpv_set_option_string(h, "demuxer-donate-buffer", "no");
    }
    mpv_initialize(h);
    mpv_set_property_string(h, "pause", keep ? "no" : "yes");
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);
    int live = 0;
    mpv_get_property(h, "source-live", MPV_FORMAT_FLAG, &live);
    mt_check(live, "it is live");
    return h;
}

static void play_to(mpv_handle *h, double secs)
{
    double pos = 0;
    mt_wait_until(40, (mt_double(h, "time-pos", &pos), pos >= secs), usleep(20000));
    mt_check(pos >= secs, "plays at %.1f s", pos);
}

// Where in [ref] sample [at] of a reader is, less its offset. The clock of an
// HLS stream on the air begins at its first segment or at the one it plays
// first, as the version of FFmpeg has it, and the frame an encoder adds at the
// start is no part of it.
static int64_t shift(mpv_handle *h, const struct reply *o, int64_t at,
                     const float *ref, int64_t total)
{
    struct reply r = t_read(h, o->id, at, 1000);
    int64_t found = -1;
    for (int64_t from = 0; r.count == 1000 && found < 0 && from + 1000 <= total; from++) {
        if (!memcmp(ref + from * 2, r.data, 2000 * sizeof(float)))
            found = from;
    }
    free(r.data);
    mt_check(found >= 0, "its samples are in the reference (%s)", r.status);
    return found < 0 ? 0 : found - o->offset - at;
}

// The place of [data] in [ref] near [at]: how far off the best match is.
static int off_by(const float *data, const float *ref, int64_t at)
{
    int best = 0;
    double least = INFINITY;
    for (int s = -1100; s <= 1100; s++) {
        double sum = 0;
        for (int i = 0; i < 4000; i++)
            sum += fabs(data[i] - ref[(at + s) * 2 + i]);
        if (sum < least) {
            least = sum;
            best = s;
        }
    }
    printf("     off by %d, %.6f a value\n", best, least / 4000);
    return best;
}

// Reads from sample [at] on, to [to] or to where it stops, and gives where
// that is. [last] is the last answer.
static int64_t compare(mpv_handle *h, const struct reply *o, int64_t at, int64_t to,
                       const float *ref, int64_t total, struct reply *last)
{
    int64_t bad = 0, first_bad = -1;
    double t0 = mt_now();
    *last = (struct reply){0};
    while (at < to && !last->end && mt_now() - t0 < mt_ceil(60)) {
        *last = t_read(h, o->id, at, to - at < 20000 ? to - at : 20000);
        for (int64_t i = 0; i < last->count; i++) {
            int64_t r = o->offset + at + i;
            if (ref && (r < 0 || r >= total ||
                        memcmp(ref + r * o->channels, last->data + i * o->channels,
                               o->channels * sizeof(float))))
            {
                if (!bad++)
                    first_bad = at + i;
            }
        }
        at += last->count;
        free(last->data);
        if (!strcmp(last->status, "pending"))
            usleep(20000);
        else if (strcmp(last->status, "ok"))
            break;
    }
    mt_check(!bad, "the samples to %lld are the reference's (%lld are not, from %lld)",
             (long long)at, (long long)bad, (long long)first_bad);
    return at;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <mode> <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1], *dir = argv[2];
    log_path = argv[3];
    bool late = !strncmp(mode, "late", 4), slip = !strncmp(mode, "slip", 4);
    bool measure = !strcmp(mode, "measure"), jump = !strcmp(mode, "jump");
    bool changed = !strcmp(mode, "changed"), seek = !strcmp(mode, "seekadts");
    const char *codec = late || slip || seek ? mode + 4 : measure ? "mp3" : mode;
    char name[64], file[80];
    snprintf(name, sizeof name, jump ? "hlsaac" : "radio%s", codec);
    snprintf(file, sizeof file, "%s.%s", name,
             !strcmp(codec, "adts") ? "aac" : !strcmp(codec, "flac") ? "ogg"
             : !strcmp(codec, "opus") ? "opus" : "mp3");
    if (jump)
        snprintf(file, sizeof file, "livejump.m3u8");
    size_t floats = 0;
    float *ref = changed ? NULL : reference(dir, name, &floats);
    int64_t total = floats / 2;
    mpv_handle *h = radio(file, !late && !slip ? NULL
                               : slip                     ? "600000"
                               : !strcmp(codec, "flac") ? "800000"
                                                        : "100000");
    if (late || slip)
        play_to(h, 20);

    struct reply r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "unseekable"), "not without asking for it (%s)", r.status);
    struct reply o = open_live(h, seek ? "no" : "yes");
    mt_check(!strcmp(o.status, "ok"), "opens (%s)", o.status);
    if (strcmp(o.status, "ok"))
        return mt_result();
    printf("     sample 0 is %lld of the stream, %lld are there\n",
           (long long)o.offset, (long long)o.samples);

    if (changed) {
        mt_check(o.channels == 2, "stereo first");
        int64_t at = compare(h, &o, 0, INT64_MAX / 8, NULL, 0, &r);
        struct reply g = t_growth(h, o.id);
        mt_check(r.end && !g.growing && g.samples == at,
                 "it ends where the format changes, at %lld", (long long)at);
        t_close(h, o.id);
        o = open_live(h, "yes");
        mt_check(!strcmp(o.status, "ok") && o.channels == 1, "then mono (%s)", o.status);
        compare(h, &o, 0, INT64_MAX / 8, NULL, 0, &r);
        mt_check(r.end, "to its end (%s)", r.status);
    } else if (seek) {
        mt_check(o.seeks, "it seeks");
        mt_wait_until(40, t_growth(h, o.id).samples > 60 * o.rate, usleep(50000));
        for (int i = 1; i < 6; i++) {
            int64_t at = i * 10 * o.rate + 77 * i;
            r = t_read(h, o.id, at, 2000);
            mt_check(!strcmp(r.status, "ok") && r.count == 2000 &&
                     !off_by(r.data, ref, o.offset + at),
                     "2000 from %lld are there", (long long)at);
            free(r.data);
        }
    } else if (jump) {
        while (o.samples < 10000) {
            usleep(50000);
            o.samples = t_growth(h, o.id).samples;
        }
        // It is paused where it began, which the cache still has.
        double pos = -1;
        mt_double(h, "time-pos", &pos);
        mt_check(fabs((double)o.offset / o.rate - pos) < 0.1,
                 "sample 0 is at %.3f s, the player at %.3f",
                 (double)o.offset / o.rate, pos);
        // The first frame lacks the one before it, for the player too.
        int64_t s = shift(h, &o, 4096, ref, total);
        o.offset += s;
        int64_t at = compare(h, &o, 4096, INT64_MAX / 8, ref, total, &r);
        struct reply g = t_growth(h, o.id);
        mt_check(!strcmp(r.status, "not_kept") && !g.growing && g.samples <= at,
                 "nothing follows %lld (%s)", (long long)at, r.status);
        struct reply p = open_live(h, "yes");
        mt_check(!strcmp(p.status, "ok") && p.offset + s > o.offset + at + 3 * p.rate,
                 "the next one begins %.2f s later",
                 (double)(p.offset + s - o.offset - at) / p.rate);
        p.offset += s;
        compare(h, &p, 0, p.rate, ref, total, &r);
    } else if (slip) {
        play_to(h, 65);
        // Past the packets it took when it opened.
        r = t_read(h, o.id, 5 * o.rate, 1000);
        mt_check(!strcmp(r.status, "not_kept") && !r.count, "its start went (%s)", r.status);
        free(r.data);
        struct reply g = t_growth(h, o.id);
        // Unless all of it came by now, on a slow machine.
        mt_check(g.growing || o.offset + g.samples == total,
                 "it grows on (%lld of %lld)", (long long)(o.offset + g.samples),
                 (long long)total);
        if (strcmp(codec, "mp3")) {
            t_close(h, o.id);
            o = open_live(h, "yes");
            g = o;
        }
        mt_check(g.samples > 20000, "%lld are there", (long long)g.samples);
        compare(h, &o, g.samples - 20000, g.samples, ref, total, &r);
        mt_check(!strcmp(r.status, "ok"), "the last ones are there (%s)", r.status);
    } else if (measure) {
        int calls;
        r = t_measure_to(h, o.id, 5 * o.rate, &calls);
        while (!strcmp(r.status, "pending")) {
            usleep(50000);
            r = t_measure_to(h, o.id, 5 * o.rate, &calls);
        }
        struct reply b = t_bins(h, o.id, 0, 2560, 80);
        mt_check(!strcmp(b.status, "ok") && b.bins == 80 &&
                 !wrong_bins(&b, ref + o.offset * 2, total - o.offset, 2, 0, 2560),
                 "80 bins of what is there (%s)", b.status);
        free_bins(&b);
    } else {
        mt_check(late ? o.offset > 0 : o.offset == 0, "sample 0 is %lld",
                 (long long)o.offset);
        // Not to the end when late: the cache drops more than it plays.
        int64_t at = compare(h, &o, 0, late ? 5 * o.rate : INT64_MAX / 8, ref, total, &r);
        if (!late)
            mt_check(r.end && at == total, "to the last one, %lld", (long long)at);
    }
    if (!jump)
        mt_check(logged("GET ") == 1, "asked for once");
    free(ref);
    mpv_terminate_destroy(h);
    return mt_result();
}
