// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The commands mak-track-* and their answers, for the tests of the reader.
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "analysis_test.h"

struct reply {
    char status[32];
    int64_t id, entry, stream, rate, channels, offset, count, silent;
    double duration;
    int seeks, end, growing, live;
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
        else if (!strcmp(k, "growing"))
            r->growing = v->u.flag;
        else if (!strcmp(k, "live"))
            r->live = v->u.flag;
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

// The <tmpdir> of the test: the log of slow_http.py is next to it.
static const char *log_path;

// Ends what the server does until a request for /up (slow_http.py).
static inline void up(void)
{
    static const char ask_up[] = "GET /up HTTP/1.0\r\n\r\n";
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(getenv("HTTP_PORT")))};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    char buf[64];
    mt_check(connect(fd, (struct sockaddr *)&a, sizeof a) == 0 &&
             write(fd, ask_up, strlen(ask_up)) > 0 && read(fd, buf, sizeof buf) > 0,
             "the server is back");
    close(fd);
}

// The lines of the server's log that start with [what].
static int logged(const char *what)
{
    char path[1100], line[256];
    snprintf(path, sizeof path, "%s.http.log", log_path);
    FILE *f = fopen(path, "r");
    int n = 0;
    while (f && fgets(line, sizeof line, f))
        n += !strncmp(line, what, strlen(what));
    if (f)
        fclose(f);
    return n;
}

static struct reply t_growth(mpv_handle *h, int64_t id)
{
    char i[32];
    snprintf(i, sizeof i, "%lld", (long long)id);
    const char *c[] = {"mak-track-growth", i, NULL};
    mpv_command_async(h, ++last_tag, c);
    struct reply r;
    ask(h, last_tag, &r);
    return r;
}
