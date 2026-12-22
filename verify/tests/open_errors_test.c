// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The codes of patch_ffmpeg_open_errors.py, against the static FFmpeg of
// network_test.sh. Upstream ends each of these opens with AVERROR(EIO),
// and with reconnect_on_network_error http opens again until
// reconnect_delay_max (4 s here: the waits of 0, 1 and 2 s, then 4).
//   tls       tls:// to an openssl s_server with a self signed certificate,
//             tls_verify on: AVERROR_MAK_TLS_VERIFY.
//   https     https:// to the same server with reconnect and
//             reconnect_on_network_error: AVERROR_MAK_TLS_VERIFY within
//             1.5 s, no new open.
//   dns       http:// to a name under .invalid (RFC 6761): AVERROR_MAK_DNS
//             within 1.5 s.
//   dns-reconnect  the same with reconnect and reconnect_on_network_error:
//             the name may resolve once the network is back, so http opens
//             again as upstream, for 3 s, then AVERROR_MAK_DNS (V2; V1 did
//             not open again, so a client that asks FFmpeg to wait for the
//             network lost a phone with no network at once).
//   refused   http:// to a port nothing listens on: still AVERROR(ECONNREFUSED),
//             the network.
//   denied    http:// with every connect() refused by the system with
//             EACCES, EPERM and EINVAL (a firewall for the app, Android's
//             data saver, no route on some systems): AVERROR(ENETUNREACH),
//             the network (V2; those codes mean a file that may not be read
//             or a bad argument to the caller, so mpv took them for a login
//             refused or a bad file).
// The text of av_strerror() names each new code.
//
// Usage: open_errors_test <mode> <port of the TLS server> <closed port>
//        <a certificate the server does not have>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>

// An FFmpeg without the patch has neither: the checks fail on EIO.
#ifndef AVERROR_MAK_TLS_VERIFY
#define AVERROR_MAK_TLS_VERIFY FFERRTAG(0xF8, 'T', 'L', 'V')
#endif
#ifndef AVERROR_MAK_DNS
#define AVERROR_MAK_DNS FFERRTAG(0xF8, 'D', 'N', 'S')
#endif

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// connect() of the linked FFmpeg (-Wl,--wrap=connect): denied fails it.
static int denied;
int __real_connect(int fd, const struct sockaddr *addr, socklen_t len);
int __wrap_connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (!denied)
        return __real_connect(fd, addr, len);
    errno = denied;
    return -1;
}

static const char *other_ca;

// Opens url with the reconnect options; returns the code, *secs the time.
static int open_url(const char *url, int retry, double *secs)
{
    AVIOContext *io = NULL;
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "tls_verify", "1", 0);
    // Another certificate as the only root: the self signed server is
    // refused whatever the system trusts.
    av_dict_set(&opts, "ca_file", other_ca, 0);
    if (retry) {
        av_dict_set(&opts, "reconnect", "1", 0);
        av_dict_set(&opts, "reconnect_on_network_error", "1", 0);
        av_dict_set(&opts, "reconnect_delay_max", "4", 0);
    }
    av_dict_set(&opts, "timeout", "5000000", 0);
    double t0 = now();
    int r = avio_open2(&io, url, AVIO_FLAG_READ, NULL, &opts);
    *secs = now() - t0;
    av_dict_free(&opts);
    if (r >= 0)
        avio_closep(&io);
    char e[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(r, e, sizeof e);
    printf("     %s: %d (%s) in %.2f s\n", url, r, e, *secs);
    return r;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: open_errors_test tls|https|dns|dns-reconnect|refused|denied <tls port> <closed port>"
                " <other certificate>\n");
        return 2;
    }
    const char *mode = argv[1];
    int tls = atoi(argv[2]), closed = atoi(argv[3]);
    other_ca = argv[4];
    av_log_set_level(AV_LOG_WARNING);
    avformat_network_init();
    char url[128], e[AV_ERROR_MAX_STRING_SIZE];
    double secs = 0;
    int r;

    if (!strcmp(mode, "tls")) {
        snprintf(url, sizeof url, "tls://127.0.0.1:%d", tls);
        r = open_url(url, 0, &secs);
        check(r == AVERROR_MAK_TLS_VERIFY, "tls: AVERROR_MAK_TLS_VERIFY");
        av_strerror(AVERROR_MAK_TLS_VERIFY, e, sizeof e);
        check(!strcmp(e, "TLS certificate refused"), "its text: TLS certificate refused");
    } else if (!strcmp(mode, "https")) {
        snprintf(url, sizeof url, "https://127.0.0.1:%d/a.flac", tls);
        r = open_url(url, 1, &secs);
        check(r == AVERROR_MAK_TLS_VERIFY, "https: AVERROR_MAK_TLS_VERIFY");
        check(secs < 1.5, "https: no new open (under 1.5 s)");
    } else if (!strcmp(mode, "dns")) {
        r = open_url("http://mak-open-errors.invalid/a.flac", 0, &secs);
        check(r == AVERROR_MAK_DNS, "dns: AVERROR_MAK_DNS");
        check(secs < 1.5, "dns: no new open (under 1.5 s)");
        av_strerror(AVERROR_MAK_DNS, e, sizeof e);
        check(!strcmp(e, "Host name not resolved"), "its text: Host name not resolved");
    } else if (!strcmp(mode, "dns-reconnect")) {
        r = open_url("http://mak-open-errors.invalid/a.flac", 1, &secs);
        check(r == AVERROR_MAK_DNS, "dns-reconnect: AVERROR_MAK_DNS");
        check(secs >= 2.9, "dns-reconnect: opened again for 3 s");
    } else if (!strcmp(mode, "denied")) {
        static const int codes[] = {EACCES, EPERM, EINVAL};
        snprintf(url, sizeof url, "http://127.0.0.1:%d/a.flac", closed);
        for (int n = 0; n < 3; n++) {
            denied = codes[n];
            r = open_url(url, 0, &secs);
            snprintf(e, sizeof e, "denied with %s: AVERROR(ENETUNREACH)", strerror(codes[n]));
            check(r == AVERROR(ENETUNREACH), e);
        }
    } else if (!strcmp(mode, "refused")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%d/a.flac", closed);
        r = open_url(url, 0, &secs);
        check(r == AVERROR(ECONNREFUSED), "refused: AVERROR(ECONNREFUSED), as upstream");
    } else {
        fprintf(stderr, "unknown mode %s\n", mode);
        return 2;
    }
    avformat_network_deinit();
    printf("RESULT %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
