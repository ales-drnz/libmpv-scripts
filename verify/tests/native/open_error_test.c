// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// open_error_test <mode> <fixtures> <tmpdir>: why a file failed to open
// (patch_open_error.py), in mak_open_cause and mak_open_error of END_FILE
// (patch_read_error.py V5), read through a copy of the patched layout. Each
// mode loads one file that fails to open, then short.flac: END_FILE of the
// first has reason error, the error of upstream (loading failed or
// unrecognized file format) and the cause below, and short.flac loads after
// it, as upstream (the hold is patch_network_hold.py's, off here). Upstream
// gives cause 0 for each. The HTTP files come from slow_http.py on
// $HTTP_PORT (run.sh), which answers them with the status CASES names.
//   refused   a port nothing listens on                1 the network
//   dns       a name under .invalid (RFC 6761)         1
//   closed    the connection closes before the reply   1 (V2; the content,
//             (EOF of the reply)                         2, before)
//   probecut  the body cut at byte 3000 while the      1 (V2; the content,
//             demuxer probes, the server gone after     2, before)
//   s429      HTTP 429                                 1
//   s404      HTTP 404                                 2 the content
//   missing   a local file that is not there           2, -ENOENT
//   notaudio  a local text file                        2, no code
//   corrupt   corrupt.flac of fixtures.sh, local: fLaC,  2, AVERROR_INVALIDDATA
//             then bytes that are no FLAC; the demuxer
//             takes it and fails on it
//   corrupthttp  the same over HTTP: the content, not    2, AVERROR_INVALIDDATA
//             the network, which a hold would wait on
//             for good
//   unsupported  unsupported.au over HTTP, a Sun audio     2, a code below 0
//             file of an encoding FFmpeg does not know: the
//             content (V4; the network before, from the
//             AVERROR_PATCHWELCOME of its demuxer)
//   nostreams nostreams.ts, MPEG-TS packets with no     2, AVERROR_EOF
//             program in them, over HTTP: it opens, and
//             avformat_find_stream_info() fails
//   denied    a local file the user may not read         2, -EACCES (the
//             (mode 000; as root, which reads it, the      app may not read
//             mode checks nothing)                         it: the content)
//   s401      HTTP 401                                 3 blocked
//   s403      HTTP 403                                 3
//   page      200 with a text/html page (a portal)     3, no code or
//                                                        invalid data
//   s500      HTTP 500                                 4 the server
//   s503      HTTP 503 with Retry-After: 9, which the patched http.c leaves
//             in the options of the failed open (http-openrefused of
//             read_errors_test.c): 4, and mak_open_retry_after 9. The
//             FFmpeg of the host has no such patch, so avio_open2() below
//             leaves it in its place. 0 in every other mode.
// The node form of the event (a script, JSON IPC) carries open_cause and
// open_error as well; mode refused reads it through a second client.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <libavformat/avio.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include "playback_test.h"

// mpv_event_end_file with the fields of patch_read_error.py V5.
struct mak_end_file {
    mpv_end_file_reason reason;
    int error;
    int64_t playlist_entry_id;
    int64_t playlist_insert_id;
    int playlist_insert_num_entries;
    int mak_read_error;
    int64_t mak_skipped_segments;
    double mak_duration;
    double mak_position;
    int mak_open_cause;
    int mak_open_error;
    int64_t mak_open_retry_after;
};

// Stands before the one of libavformat for libmpv too: the options of an
// open refused with a 503 come back with the Retry-After, as from the
// patched http.c.
int avio_open2(AVIOContext **s, const char *url, int flags, const AVIOInterruptCB *cb,
               AVDictionary **options)
{
    static int (*next)(AVIOContext **, const char *, int, const AVIOInterruptCB *,
                       AVDictionary **);
    static int (*set)(AVDictionary **, const char *, const char *, int);
    if (!next) {
        next = (void *)dlsym(RTLD_NEXT, "avio_open2");
        set = (void *)dlsym(RTLD_NEXT, "av_dict_set");
    }
    int r = next(s, url, flags, cb, options);
    if (r < 0 && options && strstr(url, "/s503.flac"))
        set(options, "mak_retry_after", "9", 0);
    return r;
}

struct st {
    int loaded, ends;
    struct mak_end_file end[4];
    int64_t node_cause, node_error; // from the node form, -1 for none
    int64_t fields; // mak-end-file-fields: how much of the struct is there
};

static void pump(mpv_handle *h, int ms, struct st *s)
{
    double until = mt_now() + ms / 1000.0;
    for (;;) {
        double left = until - mt_now();
        mpv_event *e = mpv_wait_event(h, left > 0 ? left : 0);
        if (e->event_id == MPV_EVENT_NONE) {
            if (left <= 0)
                return;
            continue;
        }
        if (e->event_id == MPV_EVENT_FILE_LOADED)
            s->loaded++;
        if (e->event_id == MPV_EVENT_END_FILE && s->ends < 4) {
            struct mak_end_file *ef = e->data;
            memcpy(&s->end[s->ends], ef, s->fields >= 7 ? sizeof *ef :
                   offsetof(struct mak_end_file, mak_open_retry_after));
            printf("END_FILE %d: reason %d, error %d, mak_open_cause %d, mak_open_error %d\n",
                   s->ends, ef->reason, ef->error, ef->mak_open_cause, ef->mak_open_error);
            s->ends++;
        }
    }
}

// The END_FILE of the node form, as a script gets it: mpv_event_to_node.
static void pump_node(mpv_handle *h, int ms, struct st *s)
{
    double until = mt_now() + ms / 1000.0;
    while (mt_now() < until && s->node_cause < 0) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id != MPV_EVENT_END_FILE)
            continue;
        mpv_node n;
        if (mpv_event_to_node(&n, e) < 0)
            continue;
        mpv_node *c = pb_field(&n, "open_cause"), *r = pb_field(&n, "open_error");
        s->node_cause = c && c->format == MPV_FORMAT_INT64 ? c->u.int64 : 0;
        s->node_error = r && r->format == MPV_FORMAT_INT64 ? r->u.int64 : 0;
        mpv_free_node_contents(&n);
    }
}

// A port of 127.0.0.1 nothing listens on: bound, then closed.
static int closed_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    socklen_t len = sizeof a;
    int port = 0;
    if (fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof a) == 0 &&
        getsockname(fd, (struct sockaddr *)&a, &len) == 0)
        port = ntohs(a.sin_port);
    if (fd >= 0)
        close(fd);
    return port;
}

// FFmpeg 7.1 gave 429 its own code; before it, a 429 is any other 4xx, and
// content like the others. The release builds pin a FFmpeg that has it; the
// suite links the system one (FFmpeg 6.1 on Ubuntu 24.04).
#ifdef AVERROR_HTTP_TOO_MANY_REQUESTS
#define S429_CAUSE 1
#define S429_ERROR AVERROR_HTTP_TOO_MANY_REQUESTS
#else
#define S429_CAUSE 2
#define S429_ERROR AVERROR_HTTP_OTHER_4XX
#endif

int main(int argc, char **argv)
{
    static const struct {
        const char *mode;
        int cause;
        int error; // 0: any code below 0; 1: any, 0 too (no demuxer took a
                   // stream that opened: no code)
    } cases[] = {
        {"refused", 1, 0}, {"dns", 1, 0}, {"closed", 1, 0}, {"probecut", 1, 0},
        {"s429", S429_CAUSE, S429_ERROR},
        {"s404", 2, AVERROR_HTTP_NOT_FOUND}, {"missing", 2, AVERROR(ENOENT)}, {"notaudio", 2, 1},
        {"corrupt", 2, AVERROR_INVALIDDATA},
        {"corrupthttp", 2, AVERROR_INVALIDDATA}, {"nostreams", 2, AVERROR_EOF}, {"unsupported", 2, 0},
        {"denied", 2, AVERROR(EACCES)},
        {"s401", 3, AVERROR_HTTP_UNAUTHORIZED}, {"s403", 3, AVERROR_HTTP_FORBIDDEN},
        {"page", 3, 1}, {"s500", 4, AVERROR_HTTP_SERVER_ERROR},
        {"s503", 4, AVERROR_HTTP_SERVER_ERROR}, {NULL, 0, 0},
    };
    const char *mode = argc > 1 ? argv[1] : "";
    int c = 0;
    while (cases[c].mode && strcmp(cases[c].mode, mode))
        c++;
    if (argc < 4 || !cases[c].mode) {
        fprintf(stderr, "usage: %s refused|dns|closed|probecut|s429|s404|missing|notaudio|corrupt|corrupthttp|nostreams|unsupported|denied|s401|s403|page|s500|s503"
                " <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    const char *port = getenv("HTTP_PORT") ? getenv("HTTP_PORT") : "0";
    char url[1024], local[1024];
    if (!strcmp(mode, "refused")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%d/a.flac", closed_port());
    } else if (!strcmp(mode, "dns")) {
        snprintf(url, sizeof url, "http://mak-open-error.invalid/a.flac");
    } else if (!strcmp(mode, "missing")) {
        snprintf(url, sizeof url, "%s/missing.flac", argv[3]);
    } else if (!strcmp(mode, "notaudio")) {
        snprintf(url, sizeof url, "%s/notaudio.txt", argv[3]);
        FILE *f = fopen(url, "w");
        if (f) {
            for (int n = 0; n < 200; n++)
                fprintf(f, "name: not audio, line %d\n", n);
            fclose(f);
        }
    } else if (!strcmp(mode, "corrupt")) {
        snprintf(url, sizeof url, "%s/corrupt.flac", argv[2]);
    } else if (!strcmp(mode, "corrupthttp")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%s/corrupt.flac", port);
    } else if (!strcmp(mode, "nostreams")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%s/nostreams.ts", port);
    } else if (!strcmp(mode, "unsupported")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%s/unsupported.au", port);
    } else if (!strcmp(mode, "denied")) {
        snprintf(url, sizeof url, "%s/denied.flac", argv[3]);
        char src[1100];
        snprintf(src, sizeof src, "%s/short.flac", argv[2]);
        FILE *in = fopen(src, "rb"), *out = fopen(url, "wb");
        int ch;
        while (in && out && (ch = fgetc(in)) != EOF)
            fputc(ch, out);
        if (in)
            fclose(in);
        if (out)
            fclose(out);
        chmod(url, 0);
        if (access(url, R_OK) == 0) {
            printf("denied: the user reads a file of mode 000 (root), nothing to check\n");
            return mt_result();
        }
    } else if (!strcmp(mode, "probecut")) {
        // run.sh has slow_http.py cut it at byte 3000, then go silent.
        snprintf(url, sizeof url, "http://127.0.0.1:%s/n.flac", port);
    } else {
        // s429.flac, page.flac ...: CASES has slow_http.py answer each name.
        snprintf(url, sizeof url, "http://127.0.0.1:%s/%s.flac", port, mode);
    }
    snprintf(local, sizeof local, "%s/short.flac", argv[2]);

    mpv_handle *h = pb_create();
    // No reconnect: a refused connection fails at once, not after FFmpeg's
    // tries (they give the same code).
    mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
    mpv_set_option_string(h, "network-timeout", "5");
    mpv_initialize(h);
    mpv_handle *node = mpv_create_client(h, "node");

    int64_t fields = 0;
    int r = mpv_get_property(h, "mak-end-file-fields", MPV_FORMAT_INT64, &fields);
    mt_check(r >= 0 && fields == 7, "mak-end-file-fields 7 (%s, %lld)", mpv_error_string(r),
             (long long)fields);

    struct st s = {.node_cause = -1, .node_error = -1, .fields = fields};
    mt_cmd(h, "loadfile", url, NULL, NULL);
    mt_cmd(h, "loadfile", local, "append", NULL);
    mt_wait_until(20, s.ends >= 1 && s.loaded >= 1, pump(h, 20, &s));

    mt_check(s.ends >= 1, "%s: END_FILE of the file that failed", mode);
    if (s.ends >= 1) {
        struct mak_end_file *e = &s.end[0];
        mt_check(e->reason == MPV_END_FILE_REASON_ERROR, "%s: reason error (%d)", mode,
                 e->reason);
        mt_check(e->error == MPV_ERROR_LOADING_FAILED || e->error == MPV_ERROR_UNKNOWN_FORMAT,
                 "%s: the error of upstream (%d)", mode, e->error);
        mt_check(e->mak_open_cause == cases[c].cause, "%s: mak_open_cause %d (%d)", mode,
                 cases[c].cause, e->mak_open_cause);
        if (cases[c].error < 0)
            mt_check(e->mak_open_error == cases[c].error, "%s: mak_open_error %d (%d)", mode,
                     cases[c].error, e->mak_open_error);
        else if (cases[c].error == 0)
            mt_check(e->mak_open_error < 0, "%s: mak_open_error below 0 (%d)", mode,
                     e->mak_open_error);
        int want = !strcmp(mode, "s503") ? 9 : 0;
        mt_check(e->mak_open_retry_after == want, "%s: mak_open_retry_after %d (%lld)", mode,
                 want, (long long)e->mak_open_retry_after);
        mt_check(e->mak_read_error == 0, "%s: no read error (%d)", mode, e->mak_read_error);
    }
    mt_check(s.loaded >= 1, "%s: short.flac loaded after it, as upstream", mode);

    if (!strcmp(mode, "refused")) {
        pump_node(node, 2000, &s);
        mt_check(s.node_cause == 1 && s.node_error < 0,
                 "the node form: open_cause 1, open_error below 0 (%lld, %lld)",
                 (long long)s.node_cause, (long long)s.node_error);
    }
    mpv_destroy(node);
    mpv_terminate_destroy(h);
    return mt_result();
}
