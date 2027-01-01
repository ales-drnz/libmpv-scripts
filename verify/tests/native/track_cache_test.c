// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// track_cache_test <mode> <fixtures> <tmpdir>: mak-track-* on a file that the
// player downloads from slow_http.py (run.sh), read from its cache. The
// reference is not our own decode: <name>.f32 holds the samples the ffmpeg
// tool gives for the file. The log of the server counts the requests.
//   <file>    (flac mp3 aac faststart adts opus vorbis alac wavpack) read in blocks while it
//             downloads: "pending" with what there is, every sample is the
//             reference's, what mak-track-growth tells can be read at once,
//             then 30 reads in any order; no request after the player's own
//   norange, norangeaac, norangeadts
//             the same from a server that cannot seek, which is never asked
//             twice, with a first read far past the download
//   measure, measureaac
//             measured while it downloads: the points are the reference's
//   bins      bins read while it downloads
//   far       a read far past the download takes the file, exactly
//   away      the player seeks past the download while a reader reads: it
//             goes on in the file, sample after sample
//   awaymeasure
//             the same for a measure
//   back, backaac
//             the player seeks past the download and back to the start
//   idle      the read-ahead (cache-secs) stops: the rest is read in the file
//   dropped   the cache dropped the start of the file: read in the file
//   gone      the same from a server that cannot seek: "not_kept", and what
//             is there before it is right
//   slides    the same, growth being asked for once before and once after the
//             cache dropped all there was then: it goes on
//   idlewait  a stream whose read-ahead stops: "pending", not lost
//   stop      the file goes during a wait: "closed"
//   hlsaac, hlsmp3, hlsfmp4, hlsflac, dashaac, dashopus
//             the first one of these modes on a stream in segments, each of
//             which the server is asked for once
//   hlsaway   the player seeks past the download: "not_kept" where that
//             stopped, and what is before it is right
//   hlsnear   the same within the first second, and back to the start: what
//             there is of it is still the start of the track, once the player
//             asked for the rest of that segment
//   hlsover   the same a little past the first second
//   hlsrestart
//             the same in the middle of a segment, and back to the start: the
//             server encodes that segment again, from another start. No
//             sample of the second encode goes after those of the first
//   hlsjump, hlspage
//             segments are not there, which the times tell, or one is a web
//             page: "not_kept" from there on
//   hlsevent, nexthlsevent
//             the playlist of a transcode under way: it plays and is read
//             from its first segment, prefetched too (not in run.sh: the system
//             FFmpeg has no patch_ffmpeg_segment_skips.py)
//   hint, nexthint
//             a stream with no length but the one the client knows, which is
//             that of the track
//   nextradio one with none, prefetched: "unseekable"
//   next, nextaac, nexthls
//             the entry that comes next, while the one before plays: from what
//             the prefetch downloads, on while it begins to play, and the
//             server is asked once
//   nextstart, nexthlsstart
//             it begins at 12 s, where the prefetch goes: a file is read from
//             its first sample all the same, a stream has none
//   nextdrop, nexthlsdrop
//             another entry takes its place, and the prefetch goes: a file is
//             read on to its end, a stream is "not_kept"
//   wavehls, wavedash
//             the waveform and the loudness of the player's own scan: they
//             are those of the whole, and each segment is asked for once
//   wavelost  a segment is not there: no loudness of the others
//   drop      the connection drops and the player goes on: the same download
#include "track_test.h"

static int gets(void) { return logged("GET "); }
static int restarted(void) { return logged("RESTARTED "); }

// The files the server was asked for more than once.
static int twice(void)
{
    char path[1100], line[256], names[512][64];
    snprintf(path, sizeof path, "%s.http.log", log_path);
    FILE *f = fopen(path, "r");
    int n = 0, bad = 0;
    while (f && n < 512 && fgets(line, sizeof line, f)) {
        if (sscanf(line, "GET %63s", names[n]) != 1)
            continue;
        for (int i = 0; i < n; i++) {
            if (!strcmp(names[i], names[n])) {
                printf("     again: %s", line);
                bad++;
                break;
            }
        }
        n++;
    }
    if (f)
        fclose(f);
    return bad;
}

struct track {
    mpv_handle *h;
    int64_t id, total;
    int ch, waits, bad;
    float *ref;
    char status[32];   // of the last answer
    int end;
};

// Reads [n] samples from [at] in as many answers as it takes, and compares
// each with the reference. How many it got.
static int64_t read_on(struct track *t, int64_t at, int64_t n)
{
    int64_t got = 0;
    double t0 = mt_now();
    t->end = 0;
    while (got < n && !t->end && mt_now() - t0 < mt_ceil(40)) {
        struct reply r = t_read(t->h, t->id, at + got, n - got);
        snprintf(t->status, sizeof t->status, "%s", r.status);
        int wait = !strcmp(r.status, "pending");
        if (r.count && ((at + got + r.count) > t->total || r.silent ||
                        memcmp(r.data, t->ref + (at + got) * t->ch,
                               r.floats * sizeof(float))) && t->bad++ < 4)
            printf("     %lld samples at %lld (%s) are not the reference's\n",
                   (long long)r.count, (long long)(at + got), r.status);
        got += r.count;
        t->end = r.end;
        free(r.data);
        if (!wait && strcmp(r.status, "ok"))
            break;
        t->waits += wait;
        if (wait)
            usleep(30000);
    }
    return got;
}

static struct track open_track(mpv_handle *h, const char *dir, const char *name)
{
    size_t floats;
    struct track t = {.h = h, .ref = reference(dir, name, &floats)};
    struct reply o = t_open(h, "yes");
    mt_check(!strcmp(o.status, "ok"), "opens (%s)", o.status);
    t.id = o.id;
    t.ch = o.channels ? o.channels : 2;
    t.total = floats / t.ch;
    return t;
}

// The whole of it in blocks from [at], as it downloads.
static void blocks(struct track *t, int64_t at)
{
    while (at < t->total && !t->end) {
        int64_t got = read_on(t, at, 30011);
        at += got;
        if (!got || strcmp(t->status, "ok"))
            break;
    }
    mt_check(at == t->total && !t->bad && t->end,
             "read to %lld of %lld (%s, end %d, %d wrong, %d waits)", (long long)at,
             (long long)t->total, t->status, t->end, t->bad, t->waits);
}

static void any_order(struct track *t)
{
    unsigned seed = 5;
    int bad = t->bad, shorter = 0;
    for (int i = 0; i < 30; i++) {
        int64_t n = i % 3 ? 3000 : 40000;
        int64_t at = i == 0 ? 0 : i == 1 ? t->total - n :
            (int64_t)(rand_r(&seed) / (RAND_MAX + 1.0) * t->total);
        shorter += read_on(t, at, n) != (at + n > t->total ? t->total - at : n);
    }
    mt_check(t->bad == bad && !shorter, "30 reads in any order (%d wrong, %d short)",
             t->bad - bad, shorter);
}

static void grows(mpv_handle *h, const char *dir, const char *name, int far)
{
    struct track t = open_track(h, dir, name);
    struct reply g;
    // The player goes to the start of the audio after it read the index.
    do {
        usleep(20000);
        g = t_growth(h, t.id);
    } while (g.growing && !g.samples);
    int before = gets();
    printf("     %lld of %lld samples at first, growing %d\n", (long long)g.samples,
           (long long)t.total, g.growing);
    mt_check(g.growing && g.samples < t.total, "it grows");
    if (far)
        mt_check(read_on(&t, t.total - 5000, 1000) == 1000 && !t.bad && t.waits,
                 "a read past the download waits for it (%s, %d waits)", t.status, t.waits);
    int wrong = 0, shrank = 0, looks = 0;
    int64_t at = 0, last = 0;
    while (at < t.total && !t.end) {
        g = t_growth(h, t.id);
        shrank += g.samples < last;
        last = g.samples;
        // The last ones it tells, at once.
        if (g.growing && g.samples > at + 100) {
            struct reply r = t_read(h, t.id, g.samples - 100, 100);
            int short_of = strcmp(r.status, "ok") || r.count != 100;
            if (short_of && wrong++ < 3)
                printf("     told %lld, %lld there (%s)\n", (long long)g.samples,
                       (long long)(g.samples - 100 + r.count), r.status);
            looks++;
            free(r.data);
        }
        int64_t got = read_on(&t, at, 30011);
        at += got;
        if (!got || strcmp(t.status, "ok"))
            break;
    }
    mt_check(at == t.total && !t.bad && t.end && t.waits,
             "read to %lld of %lld (%s, end %d, %d wrong, %d waits)", (long long)at,
             (long long)t.total, t.status, t.end, t.bad, t.waits);
    mt_check(!wrong && !shrank && (looks || far), "what it tells is there (%d of %d not), "
             "and only grows (%d)", wrong, looks, shrank);
    g = t_growth(h, t.id);
    mt_check(!g.growing && g.samples == t.total, "it ended: %lld samples (%lld), growing %d",
             (long long)g.samples, (long long)t.total, g.growing);
    any_order(&t);
    // The player asks for each segment itself: main() counts those.
    if (strncmp(name, "hls", 3) && strncmp(name, "dash", 4))
        mt_check(gets() == before, "no request of its own (%d, %d)", before, gets());
    t_close(h, t.id);
    free(t.ref);
}

static void measured(struct track *t, int *waits)
{
    struct reply r;
    int calls;
    double t0 = mt_now();
    *waits = 0;
    while (1) {
        r = t_measure(t->h, t->id, &calls);
        if (strcmp(r.status, "pending") || mt_now() - t0 > mt_ceil(40))
            break;
        ++*waits;
        usleep(30000);
    }
    mt_check(!strcmp(r.status, "ok") && r.end && r.samples == t->total,
             "measured to %lld of %lld (%s, %d waits, %.2f LUFS)", (long long)r.samples,
             (long long)t->total, r.status, *waits, r.lufs);
    struct reply b = t_bins(t->h, t->id, 0, 256, t->total / 256 + 1);
    int bad = wrong_bins(&b, t->ref, t->total, t->ch, 0, 256);
    mt_check(!strcmp(b.status, "ok") && b.bins == (t->total + 255) / 256 && !bad,
             "every point (%s, %d wrong)", b.status, bad);
    free_bins(&b);
}

// The scan of the player, against the measure of the exact samples.
static void scanned(mpv_handle *h, const char *dir, const char *name, int lost)
{
    struct an_wave w = {0};
    struct an_loud l = {0};
    double t0 = mt_now();
    do {
        mpv_wait_event(h, 0.05);
        an_wave_free(&w);
        an_wave_read(h, &w);
        an_loud_read(h, &l);
    } while (mt_now() - t0 < mt_ceil(40) && !(an_final_loud(l.state) &&
             (an_final_wave(w.state) || lost)));
    printf("     waveform %s, %d of %d bins filled; loudness %s (%.2f LUFS)\n", w.state,
           w.filled, w.bins, l.state, l.integrated);
    if (lost) {
        mt_check(strcmp(w.state, "ready"), "the waveform has a hole (%s)", w.state);
        mt_check(!strcmp(l.state, "unavailable"), "no loudness (%s)", l.state);
        an_wave_free(&w);
        return;
    }
    // FFmpeg leaves 23 ms out at each of the 12 segments of the DASH stream,
    // on bins of 12 ms: a hole there, and the rest at its time.
    int holes = strncmp(name, "dash", 4) ? 0 : 2 * 12;
    mt_check(!strcmp(w.state, "ready") && w.bins >= w.total_bins - 2 &&
             w.filled >= w.bins - holes, "the whole waveform (%s, %d of %d, %lld)",
             w.state, w.filled, w.bins, (long long)w.total_bins);
    struct track t = open_track(h, dir, name);
    int calls;
    struct reply r = t_measure(h, t.id, &calls);
    mt_check(!strcmp(l.state, "ready") && r.end && fabs(l.integrated - r.lufs) < 0.02,
             "the loudness of its samples (%s, %.3f, %.3f)", l.state, l.integrated, r.lufs);
    mt_check(!twice(), "each file asked for once");
    free(t.ref);
    an_wave_free(&w);
}

// [mode] on the entry that follows a short one: [file] of the server.
static void follows(mpv_handle *h, const char *mode, const char *dir, const char *name,
                    const char *url)
{
    char first[1100], other[1100];
    snprintf(first, sizeof first, "%s/../reader/flac.flac", dir);
    snprintf(other, sizeof other, "%s/../reader/mp3.mp3", dir);
    int drop = strstr(mode, "drop") != NULL, hls = !strncmp(name, "hls", 3);
    mpv_set_property_string(h, "pause", "yes");
    mt_cmd(h, "loadfile", first, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "the first one loaded");
    int start = strstr(mode, "start") != NULL;
    const char *next[] = {"loadfile", url, "append", "-1", start ? "start=12" :
                          strstr(mode, "hint") ? "waveform-duration-hint=23" : "", NULL};
    mpv_command(h, next);
    double t0 = mt_now();
    while (mt_str_is(h, "prefetch-state", "idle") && mt_now() - t0 < mt_ceil(10))
        usleep(10000);
    int64_t entry = 0;
    mpv_get_property(h, "playlist/1/id", MPV_FORMAT_INT64, &entry);
    struct reply o;
    int loads = 0;
    while (o = t_open_entry(h, entry, ""), !strcmp(o.status, "loading") &&
           mt_now() - t0 < mt_ceil(20)) {
        loads++;
        usleep(20000);
    }
    if (start && hls) {
        mt_check(!strcmp(o.status, "not_kept") && !twice(), "says it has none (%s)", o.status);
        return;
    }
    if (strstr(mode, "radio")) {
        mt_check(!strcmp(o.status, "unseekable") && gets() == 1, "a radio (%s)", o.status);
        return;
    }
    mt_check(!strcmp(o.status, "ok"), "opens (%s, %d times loading)", o.status, loads);
    if (strstr(mode, "hint"))
        mt_check(o.duration == 23, "as long as the client says (%.3f)", o.duration);
    size_t floats;
    struct track t = {.h = h, .ref = reference(dir, name, &floats), .id = o.id,
                      .ch = o.channels ? o.channels : 2};
    t.total = floats / t.ch;
    int64_t at = read_on(&t, 0, 60000);
    if (!start)
        mt_check(t.waits && !t.bad, "as it downloads (%d waits)", t.waits);
    if (drop)
        mt_cmd(h, "loadfile", other, "insert-next", NULL);
    else
        mt_cmd(h, "playlist-next", NULL, NULL, NULL);
    if (strstr(mode, "event")) {
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        double pos = -1;
        mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &pos);
        mt_check(pos >= 0 && pos < 0.1, "plays from its start (%.3f)", pos);
        mt_check(read_on(&t, at, 800000) == 800000 && !t.bad, "read from it (%s, %d wrong)",
                 t.status, t.bad);
        mt_check(logged("GET /hlsaac0.ts") == 1, "its first segment asked for once");
        free(t.ref);
        return;
    }
    while (at < t.total && !t.end) {
        int64_t got = read_on(&t, at, 30011);
        at += got;
        if (!got || strcmp(t.status, "ok"))
            break;
    }
    if (drop && hls) {
        mt_check(!strcmp(t.status, "not_kept") && at < t.total && !t.bad,
                 "ends with the prefetch (%s, %lld, %d wrong)", t.status, (long long)at, t.bad);
    } else {
        mt_check(at == t.total && t.end && !t.bad, "read to %lld of %lld (%s, %d wrong)",
                 (long long)at, (long long)t.total, t.status, t.bad);
        any_order(&t);
    }
    if (!drop) {
        int64_t playing = 0;
        mpv_get_property(h, "playlist-playing-pos", MPV_FORMAT_INT64, &playing);
        mt_check(playing == 1, "while it plays (%lld)", (long long)playing);
        if (!start)
            mt_check(hls ? !twice() : gets() == 1, "asked for once (%d)", gets());
    }
    t_close(h, t.id);
    free(t.ref);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <mode> <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1], *dir = argv[2];
    log_path = argv[3];
    static const char *const files[][3] = {
        {"flac", "flac.flac", "flac"}, {"mp3", "mp3.mp3", "mp3"},
        {"aac", "aac.m4a", "aac"}, {"opus", "opus.opus", "opus"},
        {"vorbis", "vorbis.ogg", "vorbis"}, {"alac", "alac.m4a", "alac"},
        {"wavpack", "wavpack.wv", "wavpack"},
        {"faststart", "faststart.m4a", "faststart"}, {"adts", "adts.aac", "adts"},
        {"backaac", "aac.m4a", "aac"}, {"norangeadts", "adts.aac", "adts"},
        {"hlsaac", "hlsaac.m3u8", "hlsaac"}, {"hlsmp3", "hlsmp3.m3u8", "hlsmp3"},
        {"hlsfmp4", "hlsfmp4.m3u8", "hlsfmp4"}, {"hlsflac", "hlsflac.m3u8", "hlsflac"},
        {"dashaac", "dashaac.mpd", "dashaac"}, {"dashopus", "dashopus.mpd", "dashopus"},
        {"hlsaway", "hlsaac.m3u8", "hlsaac"}, {"hlsnear", "hlsflac.m3u8", "hlsflac"},
        {"hlsover", "hlsflac.m3u8", "hlsflac"},
        {"hlsrestart", "hlsaac.m3u8", "hlsaac"},
        {"hlsjump", "hlsjump.m3u8", "hlsaac"}, {"hlspage", "hlsaac.m3u8", "hlsaac"},
        {"hlsevent", "hlsevent.m3u8", "hlsaac"}, {"nexthlsevent", "hlsevent.m3u8", "hlsaac"},
        {"hint", "adts.aac", "adts"}, {"nexthint", "adts.aac", "adts"}, {"nextradio", "adts.aac", "adts"},
        {"wavehls", "hlsaac.m3u8", "hlsaac"},
        {"wavedash", "dashaac.mpd", "dashaac"}, {"wavelost", "hlsaac.m3u8", "hlsaac"},
        {"next", "flac.flac", "flac"}, {"nextaac", "faststart.m4a", "faststart"},
        {"nexthls", "hlsaac.m3u8", "hlsaac"}, {"nextstart", "flac.flac", "flac"},
        {"nexthlsstart", "hlsaac.m3u8", "hlsaac"}, {"nextdrop", "flac.flac", "flac"},
        {"nexthlsdrop", "hlsaac.m3u8", "hlsaac"},
        {"norangeaac", "faststart.m4a", "faststart"}, {"measureaac", "aac.m4a", "aac"},
    };
    const char *file = "flac.flac", *name = "flac";
    int whole = 0;
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        if (strcmp(mode, files[i][0]))
            continue;
        file = files[i][1];
        name = files[i][2];
        whole = strncmp(mode, "measure", 7) && strcmp(mode, "backaac") &&
                strcmp(mode, "hlsaway") && strcmp(mode, "hlsnear") &&
                strcmp(mode, "hlsover") &&
                strcmp(mode, "hlsrestart") &&
                strcmp(mode, "hlsjump") && strcmp(mode, "hlspage") &&
                strcmp(mode, "hlsevent") && strcmp(mode, "hint") &&
                strncmp(mode, "wave", 4) &&
                strncmp(mode, "next", 4);
    }
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s",
             getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0", file);
    int drops = !strcmp(mode, "dropped") || !strcmp(mode, "gone") || !strcmp(mode, "slides");
    int idle = !strcmp(mode, "idle") || !strcmp(mode, "idlewait");
    mpv_handle *h = an_create();
    if (idle)
        mpv_set_option_string(h, "cache-secs", "5");
    if (!strcmp(mode, "hint"))
        mpv_set_option_string(h, "waveform-duration-hint", "23");
    if (drops) {
        mpv_set_option_string(h, "demuxer-max-back-bytes", "300KiB");
        mpv_set_option_string(h, "demuxer-donate-buffer", "no");
    }
    if (!strcmp(mode, "drop"))
        mpv_set_option_string(h, "network-hold", "yes");
    if (!strncmp(mode, "next", 4)) {
        mpv_set_option_string(h, "prefetch-playlist", "yes");
        mpv_set_option_string(h, "cache", "yes");
    }
    mpv_initialize(h);
    if (!strncmp(mode, "next", 4)) {
        follows(h, mode, dir, name, url);
        mpv_terminate_destroy(h);
        return mt_result();
    }
    if (!strncmp(mode, "wave", 4)) {
        an_flag(h, "waveform-enabled", 1);
        an_flag(h, "loudness-scan-enabled", 1);
    }
    mpv_set_property_string(h, "pause", "yes");
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);
    if (whole || !strcmp(mode, "norange")) {
        grows(h, dir, name, !strncmp(mode, "norange", 7));
        if (!strncmp(mode, "hls", 3) || !strncmp(mode, "dash", 4))
            mt_check(!twice(), "each file asked for once");
        mpv_terminate_destroy(h);
        return mt_result();
    }
    if (!strncmp(mode, "wave", 4)) {
        scanned(h, dir, name, !strcmp(mode, "wavelost"));
        mpv_terminate_destroy(h);
        return mt_result();
    }
    struct track t = open_track(h, dir, name);
    int before = gets(), waits;
    if (!strcmp(mode, "hlsevent")) {
        double at = -1;
        mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &at);
        mt_check(at >= 0 && at < 0.1, "plays from its start (%.3f)", at);
        mt_check(read_on(&t, 0, 900000) == 900000 && !t.bad, "read from it (%s, %d wrong)",
                 t.status, t.bad);
        mt_check(logged("GET /hlsaac0.ts") == 1, "its first segment asked for once");
    } else if (!strcmp(mode, "hint")) {
        struct reply o = t_open(h, "yes");
        mt_check(o.duration == 23, "as long as the client says (%.3f)", o.duration);
    } else if (!strcmp(mode, "hlsjump") || !strcmp(mode, "hlspage")) {
        int64_t got = 0, told = 0;
        for (t.end = 0; got < t.total && !t.end;) {
            int64_t n = read_on(&t, got, 30011);
            got += n;
            struct reply g = t_growth(h, t.id);
            told = g.samples > told ? g.samples : told;
            if (strcmp(t.status, "ok"))
                break;
        }
        struct reply g = t_growth(h, t.id);
        mt_check(!strcmp(t.status, "not_kept") && got > 5 * 44100 && got < 11 * 44100 && !t.bad,
                 "ends where they are missing (%s, %lld, %d wrong)", t.status, (long long)got, t.bad);
        mt_check(!g.growing && told <= got && g.samples > got - 5000,
                 "and says so: %lld, %lld before, growing %d", (long long)g.samples,
                 (long long)told, g.growing);
    } else if (!strncmp(mode, "measure", 7)) {
        measured(&t, &waits);
        mt_check(waits && gets() == before, "as it downloads (%d waits), with no request "
                 "of its own (%d, %d)", waits, before, gets());
    } else if (!strcmp(mode, "bins")) {
        int64_t at = 0;
        int bad = 0;
        double t0 = mt_now();
        waits = 0;
        while (at < 1000 && mt_now() - t0 < mt_ceil(40)) {
            struct reply b = t_bins(h, t.id, at * 512, 512, 1000 - at);
            int wait = !strcmp(b.status, "pending");
            if (!wait && strcmp(b.status, "ok"))
                break;
            bad += wrong_bins(&b, t.ref, t.total, t.ch, at * 512, 512);
            at += b.bins;
            waits += wait;
            free_bins(&b);
            usleep(20000);
        }
        mt_check(at == 1000 && !bad && waits, "1000 bins as they come (%lld, %d wrong, "
                 "%d waits)", (long long)at, bad, waits);
        mt_check(gets() == before, "with no request of its own");
    } else if (!strcmp(mode, "far")) {
        mt_check(read_on(&t, t.total - 5000, 5000) == 5000 && !t.bad && !t.waits,
                 "the end of the file, at once (%s, %d wrong, %d waits)", t.status, t.bad, t.waits);
        mt_check(gets() > before, "from the file (%d, %d)", before, gets());
        any_order(&t);
    } else if (!strncmp(mode, "away", 4)) {
        int measures = mode[4];
        if (measures) {
            int calls;
            struct reply r = t_measure_to(h, t.id, 20000, &calls);
            printf("     measured %lld (%s)\n", (long long)r.samples, r.status);
        } else {
            read_on(&t, 0, 20000);
        }
        mt_cmd(h, "seek", "20", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        if (measures) {
            measured(&t, &waits);
        } else {
            blocks(&t, 20000);
            any_order(&t);
        }
    } else if (!strcmp(mode, "hlsaway")) {
        read_on(&t, 0, 20000);
        // Past the first segment, which the player asks for again otherwise.
        struct reply g;
        mt_wait_until(30, (g = t_growth(h, t.id)).samples > 4 * 44100, usleep(20000));
        mt_cmd(h, "seek", "20", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        int64_t got = 20000 + read_on(&t, 20000, t.total - 20000);
        mt_check(!strcmp(t.status, "not_kept") && got < t.total && !t.bad,
                 "ends where the download was left (%s, %lld, %d wrong)", t.status,
                 (long long)got, t.bad);
        g = t_growth(h, t.id);
        mt_check(!g.growing && g.samples <= got && g.samples > got - 5000,
                 "and says so: %lld, growing %d", (long long)g.samples, g.growing);
        mt_cmd(h, "seek", "0", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        mt_check(read_on(&t, 0, 20000) == 20000 && !t.bad, "its start still (%s)", t.status);
        mt_check(logged("GET /hlsaac0.ts") == 1, "which the player had: not asked again");
    } else if (!strcmp(mode, "hlsnear") || !strcmp(mode, "hlsover")) {
        int over = !strcmp(mode, "hlsover"), seeking = 0;
        int64_t n = read_on(&t, 0, 10000), had = -1;
        // All that the server sends until the player left.
        mt_wait_until(20, logged("WAIT at"), usleep(20000));
        for (struct reply g; (g = t_growth(h, t.id)).samples != had; usleep(500000))
            had = g.samples;
        mt_cmd(h, "seek", "20", "absolute", NULL);
        mt_wait_until(10, mpv_get_property(h, "seeking", MPV_FORMAT_FLAG, &seeking) >= 0 && seeking,
                      an_pump(h, 0.02, 0));
        up();
        mt_wait_until(20, logged("GET /hlsflac9.m4s"), an_pump(h, 0.02, 0));
        n += read_on(&t, n, t.total - n);
        mt_check(!strcmp(t.status, "not_kept") && !t.bad && (over ? n > 46000 && n < 86000 : n < 43000),
                 "ends %s the first second (%s, %lld, %d wrong)", over ? "past" : "within",
                 t.status, (long long)n, t.bad);
        mt_cmd(h, "seek", "0", "absolute", NULL);
        double to = 0;
        mt_wait_until(20, mpv_get_property(h, "demuxer-cache-time", MPV_FORMAT_DOUBLE, &to) >= 0 &&
                      to > 5 && to < 19, an_pump(h, 0.02, 0));
        mt_check(to > 5 && to < 19, "the player goes on from there (%.3f)", to);
        mt_check(logged("GET /hlsflac0.m4s") == 2, "and asks for the rest of that segment");
        int64_t again = 0;
        do
            again += read_on(&t, again, 30011);
        while (again < t.total && !t.end && !strcmp(t.status, "ok"));
        mt_check(again == n && !strcmp(t.status, "not_kept") && !t.bad,
                 "the same %lld samples, then not_kept (%lld, %s, %d wrong)", (long long)n,
                 (long long)again, t.status, t.bad);
        struct reply o = t_open(h, "yes");
        mt_check(!strcmp(o.status, "ok"), "another reader opens (%s)", o.status);
    } else if (!strcmp(mode, "hlsrestart")) {
        struct reply g;
        double t0 = mt_now();
        do {
            usleep(20000);
            g = t_growth(h, t.id);
        } while (g.samples < 7 * 44100 && mt_now() - t0 < mt_ceil(20));
        mt_cmd(h, "seek", "20", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        mt_cmd(h, "seek", "0", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        // Until the player has it all: the two downloads are one range.
        for (t0 = mt_now(); mt_now() - t0 < mt_ceil(30); usleep(50000)) {
            double to = 0;
            mpv_get_property(h, "demuxer-cache-time", MPV_FORMAT_DOUBLE, &to);
            if (to > 23.5)
                break;
        }
        mt_check(restarted() > 0, "the server encoded %d segments again", restarted());
        int64_t got = 0;
        do
            got += read_on(&t, got, 30011);
        while (got < t.total && !t.end && !strcmp(t.status, "ok"));
        mt_check(!strcmp(t.status, "not_kept") && got > 7 * 44100 - 5000 && got < t.total && !t.bad,
                 "ends where the first encode did (%s, %lld, %d wrong)", t.status,
                 (long long)got, t.bad);
        g = t_growth(h, t.id);
        mt_check(!g.growing && g.samples <= got, "and says so: %lld, growing %d",
                 (long long)g.samples, g.growing);
    } else if (!strncmp(mode, "back", 4)) {
        mt_cmd(h, "seek", "20", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        mt_cmd(h, "seek", "0", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        blocks(&t, 0);
        // AAC would download the file again for each read that goes back.
        if (!mode[4])
            any_order(&t);
    } else if (idle) {
        int wait = !strcmp(mode, "idlewait");
        double t0 = mt_now();
        int64_t at = 0;
        while (mt_now() - t0 < (wait ? 4 : mt_ceil(30)) && at < t.total) {
            struct reply r = t_read(h, t.id, at, 30011);
            t.bad += r.count && memcmp(r.data, t.ref + at * t.ch, r.floats * sizeof(float));
            at += r.count;
            snprintf(t.status, sizeof t.status, "%s", r.status);
            free(r.data);
            usleep(20000);
        }
        if (wait) {
            struct reply g = t_growth(h, t.id);
            mt_check(!strcmp(t.status, "pending") && at < t.total && !t.bad && g.growing,
                     "it waits at %lld (%s, growing %d)", (long long)at, t.status, g.growing);
            mt_check(gets() == before, "never asked again");
        } else {
            mt_check(at == t.total && !t.bad, "read to %lld (%s, %d wrong)", (long long)at,
                     t.status, t.bad);
        }
    } else if (!strcmp(mode, "slides")) {
        // The reader goes on ahead of the playback.
        struct reply g = t_growth(h, t.id);
        int64_t first = g.samples, got = 0;
        for (int to = 3; to <= 18; to++) {
            char pos[16];
            snprintf(pos, sizeof pos, "%d", to);
            got += read_on(&t, got, (to + 2) * 44100 - got);
            mt_cmd(h, "seek", pos, "absolute", NULL);
            an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
            mpv_set_property_string(h, "pause", "no");
            usleep(100000);
            mpv_set_property_string(h, "pause", "yes");
        }
        struct reply gone = t_open(h, "yes");
        g = t_growth(h, t.id);
        mt_check(!strcmp(gone.status, "not_kept"), "its start went (%s)", gone.status);
        mt_check(first < 10 * 44100 && g.samples >= 18 * 44100 && got == 20 * 44100 && !t.bad,
                 "growth %lld, then %lld (read %lld, %s)", (long long)first,
                 (long long)g.samples, (long long)got, t.status);
    } else if (drops) {
        read_on(&t, 0, 20000);
        // The whole of it, then the playback goes past its start.
        for (double t0 = mt_now(); t_growth(h, t.id).growing && mt_now() - t0 < mt_ceil(12);)
            usleep(30000);
        mt_cmd(h, "seek", "15", "absolute", NULL);
        an_wait_event(h, MPV_EVENT_PLAYBACK_RESTART, 10);
        mpv_set_property_string(h, "pause", "no");
        usleep(700000);
        mpv_set_property_string(h, "pause", "yes");
        if (!strcmp(mode, "dropped")) {
            blocks(&t, 20000);
            any_order(&t);
        } else {
            int64_t got = read_on(&t, 20000, 500000);
            mt_check(!strcmp(t.status, "not_kept") && got < 500000 && !t.bad,
                     "not there any more (%s, %lld before it, %d wrong)", t.status,
                     (long long)got, t.bad);
            struct reply r = t_read(h, t.id, 0, 10);
            free(r.data);
            mt_check(!strcmp(r.status, "not_kept"), "nor its start (%s)", r.status);
            mt_check(gets() == before, "never asked again");
        }
    } else if (!strcmp(mode, "stop")) {
        struct reply r;
        for (int i = 0; i < 20; i++) {
            uint64_t tag = send_read(h, t.id, i * 5000, 50000);
            if (i == 19)
                mt_cmd(h, "stop", NULL, NULL, NULL);
            ask(h, tag, &r);
            free(r.data);
        }
        mt_check(!strcmp(r.status, "closed") || !strcmp(r.status, "pending") ||
                 !strcmp(r.status, "ok"), "an answer (%s)", r.status);
        an_wait_event(h, MPV_EVENT_END_FILE, 5);
        r = t_read(h, t.id, 0, 10);
        free(r.data);
        mt_check(!strcmp(r.status, "closed"), "then closed (%s)", r.status);
        r = t_growth(h, t.id);
        mt_check(!strcmp(r.status, "closed"), "its growth too (%s)", r.status);
    } else if (!strcmp(mode, "drop")) {
        blocks(&t, 0);
        // The player's own goes on where the first was cut.
        mt_check(gets() == before + 1, "one request more, the player's (%d, %d)", before, gets());
    } else {
        return 2;
    }
    free(t.ref);
    mpv_terminate_destroy(h);
    return mt_result();
}
