// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// track_reader_test <mode> <fixtures> <tmpdir>: mak-track-open, -read and
// -close. The reference is not our own decode: <name>.f32 holds the samples
// the ffmpeg tool gives for the file from its start.
//   <file>    (wav flac mp3 mp3low mp3mp4 alac wavpack tta aac aaccut ac3
//             opus vorbis wma flacmka mp3cat oggcat) 200 reads at positions in any order, by the
//             edges, near the end and at random, then the whole file in
//             blocks: every sample is the reference's, bit by bit, and a
//             read that reaches the last one tells the end
//   broken    mp3mp4.mp4 with the header of two frames overwritten: the
//             samples well after them keep the place and the value they have
//             in mp3mp4.mp4, theirs are told as silent, and a read after a
//             seek agrees with the decode from the start
//   brokenbare the same damage in a bare MP3, whose demuxer loses a frame
//             without a trace: the seek still agrees with the decode
//   inexact   aac.m4a with exact=no: it seeks, and what it reads is at the
//             right place (best match with the reference at no shift)
//   commands  the answers when it cannot read: no file, a third reader, a
//             read past the end, one too large, a closed id
//   stop      the file ends during a read: it answers "closed" at once
//   destroy   the player goes during a read
//   core      the core answers while a read decodes the whole file
//   measure, measureaac, measurecat
//             mak-track-measure on flac.flac, aac.m4a and mp3cat.mp3: the
//             points are the lowest, highest and RMS of the reference, the
//             length its own, and the loudness that of the scan
//   bins, binsaac
//             mak-track-bins without a measure: any bin of the reference
//   entry     an entry that does not play is read and measured, and its
//             reader stays when the file that plays ends
//   entrygone an entry that is not in the playlist
//   entryhttp an entry with headers of its own: they reach its server, those
//             of the file that plays do not
//   entrylist an HLS entry is refused before it loads a segment
//   two       two players read two files: each its own
//   http      flac.flac over HTTP (served by run.sh), as <file>
//   cancel    a read over a slow HTTP server, aborted: "cancelled" at once
//   loading   a file that opens over that server: "loading", not "no_track",
//             and never the reader of the file before
//   changed   stereo, then mono: it ends there, and has no loudness
#include <math.h>
#include "analysis_test.h"

struct reply {
    char status[32];
    int64_t id, entry, stream, rate, channels, offset, count, silent;
    double duration;
    int seeks, end;
    float *data;   // malloc'ed, count * channels
    size_t floats;
    int64_t bins, samples, base;
    double lufs, peak;
    char loudness[16];        // why there is none
    float *min, *max, *rms;   // malloc'ed, bins * channels
};

static float *copy_floats(mpv_node *v)
{
    float *d = malloc(v->u.ba->size + 1);
    memcpy(d, v->u.ba->data, v->u.ba->size);
    return d;
}

static void take(mpv_node *n, struct reply *r)
{
    memset(r, 0, sizeof *r);
    snprintf(r->status, sizeof r->status, "<none>");
    for (int i = 0; n->format == MPV_FORMAT_NODE_MAP && i < n->u.list->num; i++) {
        const char *k = n->u.list->keys[i];
        mpv_node *v = &n->u.list->values[i];
        if (!strcmp(k, "status"))
            snprintf(r->status, sizeof r->status, "%s", v->u.string);
        else if (!strcmp(k, "id"))
            r->id = v->u.int64;
        else if (!strcmp(k, "entry"))
            r->entry = v->u.int64;
        else if (!strcmp(k, "stream"))
            r->stream = v->u.int64;
        else if (!strcmp(k, "duration"))
            r->duration = v->u.double_;
        else if (!strcmp(k, "rate"))
            r->rate = v->u.int64;
        else if (!strcmp(k, "channels"))
            r->channels = v->u.int64;
        else if (!strcmp(k, "offset"))
            r->offset = v->u.int64;
        else if (!strcmp(k, "count"))
            r->count = v->u.int64;
        else if (!strcmp(k, "silent"))
            r->silent = v->u.int64;
        else if (!strcmp(k, "seeks"))
            r->seeks = v->u.flag;
        else if (!strcmp(k, "end"))
            r->end = v->u.flag;
        else if (!strcmp(k, "bins"))
            r->bins = v->u.int64;
        else if (!strcmp(k, "samples"))
            r->samples = v->u.int64;
        else if (!strcmp(k, "base"))
            r->base = v->u.int64;
        else if (!strcmp(k, "integrated_lufs"))
            r->lufs = v->u.double_;
        else if (!strcmp(k, "loudness"))
            snprintf(r->loudness, sizeof r->loudness, "%s", v->u.string);
        else if (!strcmp(k, "true_peak"))
            r->peak = v->u.double_;
        else if (!strcmp(k, "min"))
            r->min = copy_floats(v);
        else if (!strcmp(k, "max"))
            r->max = copy_floats(v);
        else if (!strcmp(k, "rms"))
            r->rms = copy_floats(v);
        else if (!strcmp(k, "data")) {
            r->floats = v->u.ba->size / sizeof(float);
            r->data = malloc(v->u.ba->size + 1);
            memcpy(r->data, v->u.ba->data, v->u.ba->size);
        }
    }
}

// The on_load hook that holds the file back, 0 for none yet (loading).
static uint64_t held;

static void keep_hook(const mpv_event *e)
{
    if (e->event_id == MPV_EVENT_HOOK)
        held = ((mpv_event_hook *)e->data)->id;
}

// Runs a command and waits for its answer, dropping other events but a hook.
static void ask(mpv_handle *h, uint64_t tag, struct reply *r)
{
    double t0 = mt_now();
    memset(r, 0, sizeof *r);
    snprintf(r->status, sizeof r->status, "<timeout>");
    while (mt_now() - t0 < mt_ceil(30)) {
        mpv_event *e = mpv_wait_event(h, 0.5);
        keep_hook(e);
        if (e->event_id != MPV_EVENT_COMMAND_REPLY || e->reply_userdata != tag)
            continue;
        if (e->error < 0)
            snprintf(r->status, sizeof r->status, "<%s>", mpv_error_string(e->error));
        else
            take(&((mpv_event_command *)e->data)->result, r);
        return;
    }
}

static uint64_t last_tag;

static uint64_t send_open(mpv_handle *h, const char *exact)
{
    const char *c[] = {"mak-track-open", exact, NULL};
    mpv_command_async(h, ++last_tag, c);
    return last_tag;
}

static uint64_t send_read(mpv_handle *h, int64_t id, int64_t first, int64_t count)
{
    char i[32], f[32], n[32];
    snprintf(i, sizeof i, "%lld", (long long)id);
    snprintf(f, sizeof f, "%lld", (long long)first);
    snprintf(n, sizeof n, "%lld", (long long)count);
    const char *c[] = {"mak-track-read", i, f, n, NULL};
    mpv_command_async(h, ++last_tag, c);
    return last_tag;
}

static struct reply t_open(mpv_handle *h, const char *exact)
{
    struct reply r;
    ask(h, send_open(h, exact), &r);
    return r;
}

static struct reply t_read(mpv_handle *h, int64_t id, int64_t first, int64_t count)
{
    struct reply r;
    ask(h, send_read(h, id, first, count), &r);
    return r;
}

static void t_close(mpv_handle *h, int64_t id)
{
    char i[32];
    snprintf(i, sizeof i, "%lld", (long long)id);
    mt_cmd(h, "mak-track-close", i, NULL, NULL);
}

static struct reply t_open_entry(mpv_handle *h, int64_t entry, const char *url)
{
    char e[32];
    snprintf(e, sizeof e, "%lld", (long long)entry);
    const char *c[] = {"mak-track-open", "yes", e, url, NULL};
    mpv_command_async(h, ++last_tag, c);
    struct reply r;
    ask(h, last_tag, &r);
    return r;
}

static struct reply t_bins(mpv_handle *h, int64_t id, int64_t first, int64_t per_bin,
                           int64_t bins)
{
    char v[4][32];
    const int64_t n[] = {id, first, per_bin, bins};
    for (int i = 0; i < 4; i++)
        snprintf(v[i], sizeof v[i], "%lld", (long long)n[i]);
    const char *c[] = {"mak-track-bins", v[0], v[1], v[2], v[3], NULL};
    mpv_command_async(h, ++last_tag, c);
    struct reply r;
    ask(h, last_tag, &r);
    return r;
}

// Measures to the end; [calls] counts the answers.
// Each call works 0.25 s at most, so a slow run (memcheck) takes more of them.
static struct reply t_measure_to(mpv_handle *h, int64_t id, int64_t until, int *calls)
{
    char i[32], u[32];
    snprintf(i, sizeof i, "%lld", (long long)id);
    snprintf(u, sizeof u, "%lld", (long long)until);
    const char *c[] = {"mak-track-measure", i, u, "yes", NULL};
    struct reply r;
    *calls = 0;
    do {
        mpv_command_async(h, ++last_tag, c);
        ask(h, last_tag, &r);
        ++*calls;
    } while (!strcmp(r.status, "ok") && !r.end && r.samples < until);
    return r;
}

static struct reply t_measure(mpv_handle *h, int64_t id, int *calls)
{
    return t_measure_to(h, id, 9000000000000000000, calls);
}

static void free_bins(struct reply *r)
{
    free(r->min);
    free(r->max);
    free(r->rms);
}

// How many of the bins of [r] are not those of the reference.
static int wrong_bins(const struct reply *r, const float *ref, int64_t total, int ch,
                      int64_t first, int64_t per_bin)
{
    int bad = 0;
    for (int b = 0; b < r->bins; b++) {
        int64_t from = first + b * per_bin;
        int64_t to = from + per_bin < total ? from + per_bin : total;
        for (int c = 0; c < ch; c++) {
            float lo = INFINITY, hi = -INFINITY;
            double sum = 0;
            for (int64_t i = from; i < to; i++) {
                float v = ref[i * ch + c];
                lo = fminf(lo, v);
                hi = fmaxf(hi, v);
                sum += (double)v * v;
            }
            bad += r->min[b * ch + c] != lo || r->max[b * ch + c] != hi ||
                   fabs(r->rms[b * ch + c] - sqrt(sum / (to - from))) > 1e-6;
        }
    }
    return bad;
}

static float *reference(const char *dir, const char *name, size_t *floats)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.f32", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("     no %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    float *d = malloc(size);
    *floats = fread(d, sizeof(float), size / sizeof(float), f);
    fclose(f);
    return d;
}

static mpv_handle *player(const char *url)
{
    mpv_handle *h = an_create();
    mpv_initialize(h);
    mpv_set_property_string(h, "pause", "yes");
    if (url) {
        mt_cmd(h, "loadfile", url, NULL, NULL);
        mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "%s loaded", url);
    }
    return h;
}

static void whole_file(mpv_handle *h, const char *dir, const char *name)
{
    size_t floats;
    float *ref = reference(dir, name, &floats);
    struct reply o = t_open(h, "yes");
    mt_check(!strcmp(o.status, "ok"), "opens (%s)", o.status);
    if (strcmp(o.status, "ok"))
        return;
    int ch = o.channels;
    int64_t total = floats / ch;
    printf("     %lld Hz, %d channels, offset %lld, %s; %lld samples\n",
           (long long)o.rate, ch, (long long)o.offset,
           o.seeks ? "seeks" : "from the start", (long long)total);
    mt_check(o.entry > 0 && o.stream == 0, "names the entry and the stream "
             "(%lld, %lld)", (long long)o.entry, (long long)o.stream);
    // One file after the other in one: the header tells the first alone.
    if (!strstr(name, "cat"))
        mt_check(fabs(o.duration - total / (double)o.rate) < 0.2,
                 "and how long it is (%.3f of %.3f s)", o.duration,
                 total / (double)o.rate);
    const int64_t len[] = {1, 100, 5000, 60000};
    int bad = 0, told = !strcmp(name, "mp3cat");   // the tag at the joint
    unsigned seed = 11;
    for (int i = 0; i < 200; i++) {
        int64_t at = i == 0 ? 0 : i == 1 ? total - 1 : i == 2 ? 1 :
                     i == 3 ? total - 60000 : i == 4 ? total - 1 :
                     i < 24 ? total - 1 - rand_r(&seed) % 20000 :
                              (int64_t)(rand_r(&seed) / (RAND_MAX + 1.0) * total);
        if (at < 0)
            at = 0;
        int64_t n = len[i % 4], want = at + n > total ? total - at : n;
        struct reply r = t_read(h, o.id, at, n);
        int ok = !strcmp(r.status, "ok") && r.count == want &&
                 r.floats == (size_t)want * ch && r.end == (at + n >= total) && (!r.silent || told) &&
                 !memcmp(r.data, ref + at * ch, r.floats * sizeof(float));
        if (!ok && bad++ < 4) {
            size_t k = 0;
            while (k < r.floats && r.data[k] == ref[at * ch + k])
                k++;
            printf("     read %d at %lld for %lld: %s, %lld samples (%lld wanted), "
                   "end %d, silent %lld, the first other one at %zu\n", i,
                   (long long)at, (long long)n, r.status, (long long)r.count,
                   (long long)want, r.end, (long long)r.silent, k / ch);
        }
        free(r.data);
    }
    mt_check(!bad, "200 reads in any order are the reference (%d are not)", bad);
    int64_t at = 0;
    int same = 1, end = 0;
    double t0 = mt_now();
    while (same && !end) {
        struct reply r = t_read(h, o.id, at, 7919 * 4);
        same = !strcmp(r.status, "ok") && (at + r.count) * ch <= (int64_t)floats &&
               !memcmp(r.data, ref + at * ch, r.floats * sizeof(float));
        at += r.count;
        end = r.end;
        free(r.data);
    }
    mt_check(same && at == total, "the file in blocks is the reference (%lld of "
             "%lld samples, %.2f s)", (long long)at, (long long)total, mt_now() - t0);
    t_close(h, o.id);
    free(ref);
}

static void broken(mpv_handle *h, const char *dir, int bare)
{
    size_t floats;
    float *ref = reference(dir, "mp3mp4", &floats);
    struct reply o = t_open(h, "yes");
    int64_t total = floats / 2, hole = 460 * 1152;
    int64_t silent = 0, at = 0;
    float *all = calloc(floats, sizeof(float));
    for (int end = 0; !end && at < total;) {
        struct reply r = t_read(h, o.id, at, 44100);
        if (strcmp(r.status, "ok"))
            break;
        if (at + r.count > total)
            r.count = total - at;
        memcpy(all + at * 2, r.data, r.count * 2 * sizeof(float));
        silent += r.silent;
        at += r.count;
        end = r.end;
        free(r.data);
    }
    if (!bare) {
        mt_check(at == total, "as long as the whole file (%lld and %lld samples)",
                 (long long)at, (long long)total);
        int64_t before = hole - 44100, after = hole + 44100;
        mt_check(!memcmp(all, ref, before * 2 * sizeof(float)), "the same before the hole");
        mt_check(!memcmp(all + after * 2, ref + after * 2,
                         (total - after) * 2 * sizeof(float)), "the same a second after it");
    }
    mt_check(silent > 0 && silent < 44100 / 4 && silent % 1152 == 0,
             "whole frames of silence between (%lld samples)", (long long)silent);
    // Well past the 10 s of pre-roll, then back to just after the damage.
    int64_t back[] = {total - 60000, hole + 60000, hole - 60000};
    for (int i = 0; i < 3; i++) {
        struct reply r = t_read(h, o.id, back[i], 5000);
        mt_check(!strcmp(r.status, "ok") && r.count == 5000 &&
                 !memcmp(r.data, all + back[i] * 2, r.floats * sizeof(float)),
                 "a read at %lld agrees", (long long)back[i]);
        free(r.data);
    }
    free(all);
    free(ref);
}

static void inexact(mpv_handle *h, const char *dir)
{
    size_t floats;
    float *ref = reference(dir, "aac", &floats);
    struct reply o = t_open(h, "no");
    mt_check(!strcmp(o.status, "ok") && o.seeks, "opens, and seeks (%s, %d)",
             o.status, o.seeks);
    free(t_read(h, o.id, 0, 100).data);
    struct reply r = t_read(h, o.id, 250000, 8000);
    int best = 9999;
    double top = -1e9;
    for (int s = -1500; s <= 1500 && r.count == 8000; s++) {
        double sum = 0;
        for (int i = 0; i < 8000; i++)
            sum += r.data[i * 2] * ref[(250000 + s + i) * 2];
        if (sum > top) {
            top = sum;
            best = s;
        }
    }
    mt_check(best == 0, "a read after a seek is in its place (off by %d)", best);
    free(r.data);
    free(ref);
}

static double scan_lufs(mpv_handle *h)
{
    double lufs = 0;
    int ready = 0;
    for (double t0 = mt_now(); !ready && mt_now() - t0 < mt_ceil(20); usleep(20000)) {
        mpv_node n;
        if (mpv_get_property(h, "loudness-scan-data", MPV_FORMAT_NODE, &n) < 0)
            continue;
        for (int i = 0; i < n.u.list->num; i++) {
            if (!strcmp(n.u.list->keys[i], "state"))
                ready = !strcmp(n.u.list->values[i].u.string, "ready");
            else if (!strcmp(n.u.list->keys[i], "integrated_lufs"))
                lufs = n.u.list->values[i].u.double_;
        }
        mpv_free_node_contents(&n);
    }
    return ready ? lufs : 99;
}

static void measure(mpv_handle *h, const char *dir, const char *name)
{
    size_t floats;
    float *ref = reference(dir, name, &floats);
    int64_t total = floats / 2;
    mpv_set_property_string(h, "loudness-scan-enabled", "yes");
    mpv_set_property_string(h, "waveform-enabled", "yes");
    struct reply o = t_open(h, "yes");
    struct reply r = t_bins(h, o.id, 0, 256, 1);   // of the samples, unmeasured
    mt_check(!strcmp(r.status, "ok") && r.bins == 1, "a bin before (%s)", r.status);
    free_bins(&r);
    // To a sample first: it stops there, and says it is not at the end.
    int calls;
    r = t_measure_to(h, o.id, 100000, &calls);
    mt_check(!strcmp(r.status, "ok") && !r.end && r.samples >= 100000 &&
             r.samples < 110000, "to sample 100000 (%s, %lld)", r.status, (long long)r.samples);
    r = t_bins(h, o.id, 0, 1024, 1000);
    mt_check(!strcmp(r.status, "not_measured"), "no bins past it: %s", r.status);
    r = t_measure(h, o.id, &calls);
    printf("     %s after %d answers: %lld samples, base %lld, %.3f LUFS, peak %.4f\n",
           r.status, calls, (long long)r.samples, (long long)r.base, r.lufs, r.peak);
    mt_check(!strcmp(r.status, "ok") && r.samples == total, "as long as the reference (%lld)",
             (long long)total);
    double scan = scan_lufs(h);
    // The scan counts from the timestamp of the first frame, not from sample
    // 0: its 100 ms lie elsewhere by some milliseconds.
    mt_check(fabs(scan - r.lufs) < 0.05, "the loudness of the scan (%.3f)", scan);
    struct reply b = t_bins(h, o.id, 0, 256, 100000);
    int bad = wrong_bins(&b, ref, total, 2, 0, 256);
    mt_check(!strcmp(b.status, "ok") && b.bins == (total + 255) / 256 && !bad,
             "every point (%s, %lld, %d wrong)", b.status, (long long)b.bins, bad);
    free_bins(&b);
    b = t_bins(h, o.id, 25600, 4096, 20);
    bad = wrong_bins(&b, ref, total, 2, 25600, 4096);
    mt_check(b.bins == 20 && !bad, "bins of 4096 (%d wrong)", bad);
    free_bins(&b);
    b = t_bins(h, o.id, 0, 100, 5);
    mt_check(!strcmp(b.status, "not_measured"), "finer than it kept: %s", b.status);
    b = t_read(h, o.id, 0, 10);
    mt_check(!strcmp(b.status, "misused"), "it does not read any more: %s", b.status);
    free(ref);
}

static void bins(mpv_handle *h, const char *dir, const char *name)
{
    size_t floats;
    float *ref = reference(dir, name, &floats);
    int64_t total = floats / 2;
    struct reply o = t_open(h, "yes");
    const int64_t at[][3] = {{0, 1, 500}, {123457, 37, 300}, {90001, 1000, 9},
                             {total - 1050, 100, 20}, {5000, 100000, 2}};
    for (int i = 0; i < 5; i++) {
        struct reply r = t_bins(h, o.id, at[i][0], at[i][1], at[i][2]);
        int64_t want = i == 3 ? 11 : at[i][2];
        int bad = wrong_bins(&r, ref, total, 2, at[i][0], at[i][1]);
        mt_check(!strcmp(r.status, "ok") && r.bins == want && !bad,
                 "%lld bins of %lld from %lld (%s, %lld, %d wrong)", (long long)want,
                 (long long)at[i][1], (long long)at[i][0], r.status, (long long)r.bins, bad);
        free_bins(&r);
    }
    free(ref);
}

// The id of the [n]-th entry.
static int64_t entry_id(mpv_handle *h, int n)
{
    char name[64];
    int64_t id = 0;
    snprintf(name, sizeof name, "playlist/%d/id", n);
    mpv_get_property(h, name, MPV_FORMAT_INT64, &id);
    return id;
}

static void entry(mpv_handle *h, const char *dir)
{
    char url[1024];
    size_t floats;
    float *ref = reference(dir, "wav", &floats);
    snprintf(url, sizeof url, "%s/wav.wav", dir);
    mt_cmd(h, "loadfile", url, "append", NULL);   // plays when the first one ends
    mt_cmd(h, "loadfile", "resolved://by-the-client", "append", NULL);
    int64_t id = entry_id(h, 2);
    struct reply a = t_open(h, "yes"), o = t_open_entry(h, id, url);
    mt_check(!strcmp(a.status, "ok") && !strcmp(o.status, "ok"),
             "the one that plays and a later one (%s, %s)", a.status, o.status);
    mpv_set_property_string(h, "pause", "no");
    mt_cmd(h, "seek", "100", "absolute-percent", NULL);
    an_wait_event(h, MPV_EVENT_END_FILE, 10);
    struct reply r = t_read(h, a.id, 0, 10);
    mt_check(!strcmp(r.status, "closed"), "its file ended: %s", r.status);
    free(r.data);
    r = t_read(h, o.id, 70000, 5000);
    mt_check(!strcmp(r.status, "ok") &&
             !memcmp(r.data, ref + 140000, 10000 * sizeof(float)), "the later one reads on: %s",
             r.status);
    free(r.data);
    int calls;
    r = t_measure(h, o.id, &calls);
    mt_check(!strcmp(r.status, "ok") && r.samples == (int64_t)floats / 2, "and is measured");
    free(ref);
}

static void entry_http(const char *mode)
{
    char base[64], url[128];
    snprintf(base, sizeof base, "http://127.0.0.1:%s", getenv("HTTP_PORT"));
    mpv_handle *h = player(NULL);
    snprintf(url, sizeof url, "%s/flac.flac", base);
    const char *a[] = {"loadfile", url, "replace", "-1", "http-header-fields=X-Key: flac", NULL};
    mpv_command(h, a);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 15), "plays with its key");
    int list = !strcmp(mode, "entrylist");
    snprintf(url, sizeof url, "%s/%s", base, list ? "list.m3u8" : "wav.wav");
    const char *b[] = {"loadfile", url, "append", "-1",
                       list ? "http-header-fields=X-Key: list" : "http-header-fields=X-Key: wav",
                       NULL};
    mpv_command(h, b);
    struct reply o = t_open_entry(h, entry_id(h, 1), "");
    mt_check(!strcmp(o.status, list ? "unseekable" : "ok"), "the next with its own: %s", o.status);
    if (!list) {
        // An entry without the header gets none, not that of the one that plays.
        const char *c[] = {"loadfile", url, "append", NULL};
        mpv_command(h, c);
        o = t_open_entry(h, entry_id(h, 2), "");
        mt_check(!strcmp(o.status, "failed"), "one without: %s", o.status);
        char *now = mpv_get_property_string(h, "file-local-options/http-header-fields");
        mt_check(now && !strcmp(now, "X-Key: flac"), "the file that plays keeps its own (%s)",
                 now ? now : "none");
        mpv_free(now);
        o = t_open(h, "yes");
        mt_check(!strcmp(o.status, "ok"), "and opens again: %s", o.status);
    }
    mpv_terminate_destroy(h);
}

static void loading(const char *dir)
{
    char url[1024];
    snprintf(url, sizeof url, "%s/wav.wav", dir);
    mpv_handle *h = player(url);
    struct reply r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "ok"), "a local file (%s)", r.status);
    int64_t before = r.entry;
    // The hook keeps the next file from opening until it was asked about.
    mpv_hook_add(h, 0, "on_load", 0);
    snprintf(url, sizeof url, "http://127.0.0.1:%s/flac.flac", getenv("HTTP_PORT"));
    mt_cmd(h, "loadfile", url, NULL, NULL);
    r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "loading"), "the next one loads (%s)", r.status);
    int64_t id = entry_id(h, 0);
    mt_wait_until(15, held, keep_hook(mpv_wait_event(h, 0.05)));
    r = t_open_entry(h, id, "");
    mt_check(!strcmp(r.status, "loading"), "also by its id (%s)", r.status);
    mpv_hook_continue(h, held);
    mt_check(an_wait_event(h, MPV_EVENT_FILE_LOADED, 30), "it loaded");
    r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "ok") && r.entry == id && id != before, "and opens (%s)", r.status);
    mt_cmd(h, "stop", NULL, NULL, NULL);
    an_wait_event(h, MPV_EVENT_END_FILE, 15);
    r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "no_track"), "idle: no_track (%s)", r.status);
    mpv_terminate_destroy(h);
}

static void commands(const char *dir)
{
    mpv_handle *h = player(NULL);
    struct reply r = t_open(h, "yes");
    mt_check(!strcmp(r.status, "no_track"), "no file: no_track (%s)", r.status);
    r = t_read(h, 1, 0, 1);
    mt_check(!strcmp(r.status, "closed"), "an id never given: closed (%s)", r.status);
    char url[1024];
    snprintf(url, sizeof url, "%s/wav.wav", dir);
    mt_cmd(h, "loadfile", url, NULL, NULL);
    an_wait_event(h, MPV_EVENT_FILE_LOADED, 15);
    struct reply a = t_open(h, "yes"), b = t_open(h, "yes"), c = t_open(h, "yes");
    for (int i = 4; i <= 8; i++) {
        c = t_open(h, "yes");
        mt_check(!strcmp(c.status, "ok"), "reader %d (%s)", i, c.status);
    }
    c = t_open(h, "yes");
    mt_check(!strcmp(a.status, "ok") && !strcmp(b.status, "ok") && a.id != b.id,
             "two readers (%s, %s)", a.status, b.status);
    mt_check(!strcmp(c.status, "busy"), "not a ninth (%s)", c.status);
    t_close(h, a.id);
    c = t_open(h, "yes");
    mt_check(!strcmp(c.status, "ok"), "one closed makes room (%s)", c.status);
    r = t_read(h, a.id, 0, 1);
    mt_check(!strcmp(r.status, "closed"), "a closed one does not read (%s)", r.status);
    r = t_read(h, b.id, 10000000, 100);
    mt_check(!strcmp(r.status, "ok") && !r.count && r.end, "past the end: nothing, "
             "and the end (%s, %lld, %d)", r.status, (long long)r.count, r.end);
    free(r.data);
    r = t_read(h, b.id, 0, 2000000);
    mt_check(!strcmp(r.status, "too_large"), "16 MB in one read: too_large (%s)", r.status);
    uint64_t one = send_read(h, b.id, 200000, 90000), two = send_read(h, b.id, 0, 90000);
    struct reply first = {0}, second = {0};
    // Each command has its thread: the one that gets there second is refused,
    // whichever it is.
    for (int n = 0; n < 2;) {
        mpv_event *e = mpv_wait_event(h, 10);
        if (e->event_id == MPV_EVENT_NONE)
            break;
        if (e->event_id != MPV_EVENT_COMMAND_REPLY)
            continue;
        take(&((mpv_event_command *)e->data)->result,
             e->reply_userdata == one ? &first : &second);
        n += e->reply_userdata == one || e->reply_userdata == two;
    }
    int served = !strcmp(first.status, "ok") + !strcmp(second.status, "ok");
    int refused = !strcmp(first.status, "busy") + !strcmp(second.status, "busy");
    mt_check(served >= 1 && served + refused == 2,
             "two reads at once: never mixed (%s, %s)", first.status, second.status);
    free(first.data);
    free(second.data);
    mt_cmd(h, "stop", NULL, NULL, NULL);
    an_wait_event(h, MPV_EVENT_END_FILE, 5);
    r = t_read(h, b.id, 0, 1);
    mt_check(!strcmp(r.status, "closed"), "the file went: closed (%s)", r.status);
    mpv_terminate_destroy(h);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s <mode> <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *mode = argv[1], *dir = argv[2];
    static const char *const files[][2] = {
        {"wav", "wav.wav"}, {"flac", "flac.flac"}, {"mp3", "mp3.mp3"},
        {"mp3low", "mp3low.mp3"}, {"alac", "alac.m4a"}, {"wavpack", "wavpack.wv"},
        {"tta", "tta.tta"}, {"aac", "aac.m4a"}, {"aaccut", "aaccut.m4a"},
        {"ac3", "ac3.mka"}, {"opus", "opus.opus"}, {"vorbis", "vorbis.ogg"},
        {"wma", "wma.wma"}, {"flacmka", "flacmka.mka"}, {"mp3mp4", "mp3mp4.mp4"},
        {"broken", "broken.mp4"}, {"brokenbare", "brokenbare.mp3"},
        {"mp3cat", "mp3cat.mp3"},
        {"oggcat", "oggcat.ogg"}, {"destroy", "aac.m4a"},
        {"measure", "flac.flac"}, {"measureaac", "aac.m4a"}, {"measurecat", "mp3cat.mp3"},
        {"bins", "flac.flac"}, {"binsaac", "aac.m4a"}, {"entry", "flac.flac"},
        {"entrygone", "wav.wav"}, {"core", "ac3.mka"},
        {"changed", "chg.flac"}, {"inexact", "aac.m4a"}, {"stop", "aac.m4a"}, {"two", "wav.wav"},
    };
    char url[1024] = "";
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        if (!strcmp(mode, files[i][0]))
            snprintf(url, sizeof url, "%s/%s", dir, files[i][1]);
    int http = !strcmp(mode, "http"), cancel = !strcmp(mode, "cancel");
    if (http || cancel)
        snprintf(url, sizeof url, "http://127.0.0.1:%s/flac.flac",
                 getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    if (!strncmp(mode, "entryh", 6) || !strcmp(mode, "entrylist")) {
        entry_http(mode);
        return mt_result();
    }
    if (!strcmp(mode, "loading")) {
        loading(dir);
        return mt_result();
    }
    if (!strcmp(mode, "commands")) {
        commands(dir);
        return mt_result();
    }
    if (!url[0])
        return 2;
    mpv_handle *h = player(url);
    if (!strncmp(mode, "broken", 6)) {
        broken(h, dir, mode[6]);
    } else if (!strncmp(mode, "measure", 7)) {
        measure(h, dir, !mode[7] ? "flac" : !strcmp(mode + 7, "aac") ? "aac" : "mp3cat");
    } else if (!strncmp(mode, "bins", 4)) {
        bins(h, dir, mode[4] ? "aac" : "flac");
    } else if (!strcmp(mode, "entry")) {
        entry(h, dir);
    } else if (!strcmp(mode, "entrygone")) {
        struct reply o = t_open_entry(h, 9999, "");
        mt_check(!strcmp(o.status, "closed"), "no such entry: %s", o.status);
    } else if (!strcmp(mode, "changed")) {
        int calls;
        struct reply o = t_open(h, "yes"), r = t_measure(h, o.id, &calls);
        mt_check(!strcmp(r.status, "ok") && r.end, "measured to %lld (%s)",
                 (long long)r.samples, r.status);
        mt_check(!strcmp(r.loudness, "unavailable"), "its loudness: %s", r.loudness);
    } else if (!strcmp(mode, "inexact")) {
        inexact(h, dir);
    } else if (!strcmp(mode, "stop") || cancel) {
        struct reply o = t_open(h, "yes"), r;
        mt_check(!strcmp(o.status, "ok"), "opens (%s)", o.status);
        // The far end: the whole file to decode, or to download.
        uint64_t tag = send_read(h, o.id, cancel ? 1000000 : 300000, 1000);
        if (cancel)
            usleep(300000);
        double t0 = mt_now();
        if (cancel)
            mpv_abort_async_command(h, tag);
        else
            mt_cmd(h, "stop", NULL, NULL, NULL);
        ask(h, tag, &r);
        printf("     answer after %.0f ms\n", (mt_now() - t0) * 1000);
        mt_check(!strcmp(r.status, cancel ? "cancelled" : "closed") ||
                 (!cancel && !strcmp(r.status, "ok")), "the answer (%s)", r.status);
        mt_check(mt_now() - t0 < mt_ceil(0.5), "at once");
    } else if (!strcmp(mode, "destroy")) {
        // At several moments of the read: it must neither hang nor leak.
        for (int i = 0; i < 12; i++) {
            struct reply o = t_open(h, "yes");
            mt_check(!strcmp(o.status, "ok"), "opens (%s)", o.status);
            send_read(h, o.id, 250000, 50000);
            usleep(i * 500);
            double t0 = mt_now();
            mpv_terminate_destroy(h);
            mt_check(mt_now() - t0 < mt_ceil(1), "goes at once");
            h = player(url);
        }
    } else if (!strcmp(mode, "core")) {
        struct reply o = t_open(h, "yes"), r;
        double worst = 0;
        int asked = 0;
        for (int i = 0; i < 10; i++) {
            // From the start each time: AC-3 is read by counting.
            uint64_t tag = send_read(h, o.id, i % 2 ? 0 : 300000, 1000);
            for (int k = 0; k < 40; k++, asked++) {
                double t0 = mt_now();
                int64_t v;
                mpv_get_property(h, "playlist-count", MPV_FORMAT_INT64, &v);
                if (mt_now() - t0 > worst)
                    worst = mt_now() - t0;
            }
            ask(h, tag, &r);
            mt_check(!strcmp(r.status, "ok"), "reads (%s)", r.status);
            free(r.data);
        }
        printf("     the longest of %d answers of the core: %.2f ms\n", asked, worst * 1000);
        mt_check(worst < mt_ceil(0.05), "the core never waits for a read");
    } else if (!strcmp(mode, "two")) {
        snprintf(url, sizeof url, "%s/flac.flac", dir);
        mpv_handle *h2 = player(url);
        whole_file(h, dir, "wav");
        whole_file(h2, dir, "flac");
        mpv_terminate_destroy(h2);
    } else {
        whole_file(h, dir, http ? "flac" : mode);
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
