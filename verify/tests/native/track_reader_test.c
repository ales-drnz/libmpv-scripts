// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// track_reader_test <mode> <fixtures> <tmpdir>: mak-track-open, -read and
// -close. The reference is not our own decode: <name>.f32 holds the samples
// the ffmpeg tool gives for the file from its start.
//   <file>    (wav flac mp3 mp3low mp3mp4 alac wavpack tta aac aaccut ac3
//             opus vorbis wma flacmka mp3cat oggcat) 200 reads at positions in any order, by the
//             edges, near the end and at random, then the whole file in
//             blocks: every sample is the reference's, bit by bit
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
//   two       two players read two files: each its own
//   http      flac.flac over HTTP (served by run.sh), as <file>
//   cancel    a read over a slow HTTP server, aborted: "cancelled" at once
#include <math.h>
#include "analysis_test.h"

struct reply {
    char status[32];
    int64_t id, rate, channels, offset, count, silent;
    int seeks, end;
    float *data;   // malloc'ed, count * channels
    size_t floats;
};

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
        else if (!strcmp(k, "data")) {
            r->floats = v->u.ba->size / sizeof(float);
            r->data = malloc(v->u.ba->size + 1);
            memcpy(r->data, v->u.ba->data, v->u.ba->size);
        }
    }
}

// Runs a command and waits for its answer, dropping other events.
static void ask(mpv_handle *h, uint64_t tag, struct reply *r)
{
    double t0 = mt_now();
    memset(r, 0, sizeof *r);
    snprintf(r->status, sizeof r->status, "<timeout>");
    while (mt_now() - t0 < mt_ceil(30)) {
        mpv_event *e = mpv_wait_event(h, 0.5);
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
    const int64_t len[] = {1, 100, 5000, 60000};
    int bad = 0, told = !strcmp(name, "mp3cat");   // the tag at the joint
    unsigned seed = 11;
    for (int i = 0; i < 200; i++) {
        int64_t at = i == 0 ? 0 : i == 1 ? total - 1 : i == 2 ? 1 :
                     i < 24 ? total - 1 - rand_r(&seed) % 20000 :
                              (int64_t)(rand_r(&seed) / (RAND_MAX + 1.0) * total);
        if (at < 0)
            at = 0;
        int64_t n = len[i % 4], want = at + n > total ? total - at : n;
        struct reply r = t_read(h, o.id, at, n);
        int ok = !strcmp(r.status, "ok") && r.count == want &&
                 r.floats == (size_t)want * ch && r.end == (want < n) && (!r.silent || told) &&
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
    mt_check(!strcmp(a.status, "ok") && !strcmp(b.status, "ok") && a.id != b.id,
             "two readers (%s, %s)", a.status, b.status);
    mt_check(!strcmp(c.status, "busy"), "not a third (%s)", c.status);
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
    // The two answers come in any order: the second is refused at once.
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
    mt_check(!strcmp(first.status, "ok") &&
             (!strcmp(second.status, "busy") || !strcmp(second.status, "ok")),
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
        {"oggcat", "oggcat.ogg"}, {"destroy", "aac.m4a"}, {"core", "ac3.mka"},
        {"inexact", "aac.m4a"}, {"stop", "aac.m4a"}, {"two", "wav.wav"},
    };
    char url[1024] = "";
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        if (!strcmp(mode, files[i][0]))
            snprintf(url, sizeof url, "%s/%s", dir, files[i][1]);
    int http = !strcmp(mode, "http"), cancel = !strcmp(mode, "cancel");
    if (http || cancel)
        snprintf(url, sizeof url, "http://127.0.0.1:%s/flac.flac",
                 getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0");
    if (!strcmp(mode, "commands")) {
        commands(dir);
        return mt_result();
    }
    if (!url[0])
        return 2;
    mpv_handle *h = player(url);
    if (!strncmp(mode, "broken", 6)) {
        broken(h, dir, mode[6]);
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
