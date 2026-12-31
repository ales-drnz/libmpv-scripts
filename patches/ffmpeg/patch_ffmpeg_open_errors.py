#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""
The FFmpeg side of open_error: a refused certificate and a name that did
not resolve get codes of their own, and a connection the system refused to
start is the network.

Upstream ends the first two with AVERROR(EIO), the code of a connection
that dropped:

  - tls_openssl.c print_ssl_error() returns EIO for every failure of the
    handshake, a certificate the peer verification refused included;
  - tcp.c returns EIO when getaddrinfo() fails.

So mpv cannot tell a certificate refused, which needs the user (a
certificate to trust, a clock to set), from the network, and with
reconnect_on_network_error http.c opens again on a refused certificate, for
minutes at the most, for nothing.

And connect() of a system that does not let the app out (a firewall for the
app, Android's data saver, a sandbox) fails with EACCES or EPERM, and with
EINVAL on some systems with no route: for the caller these mean a file that
may not be read, a login refused or a bad argument.

Fix:

  - libavutil/error.h and error.c: AVERROR_MAK_TLS_VERIFY, AVERROR_MAK_DNS
    and AVERROR_MAK_WEB_BLOCKED (the web build's fetch refused by the
    browser, patch_ffmpeg_webio.py), with their av_strerror() text. A tag
    of 0xF8 as the HTTP codes, which no other code uses.
  - tls_openssl.c: a handshake that failed on
    SSL_R_CERTIFICATE_VERIFY_FAILED returns AVERROR_MAK_TLS_VERIFY. The
    error queue is read as before, every line logged.
  - tcp.c: a failed getaddrinfo() of the host returns AVERROR_MAK_DNS. It
    is the network for mpv (patch_open_error.py): Android answers a name
    that does not exist and a phone with no network with the same
    EAI_NODATA, so the client waits for the network on both, and tries on
    its own schedule.
  - tcp.c: a connect() that failed with EACCES, EPERM or EINVAL returns
    AVERROR(ENETUNREACH) (V2). ff_connect_parallel() logs the code of the
    system.
  - http.c http_should_reconnect(): no new open on a refused certificate,
    whatever reconnect_on_network_error says. V1 did the same on a name that
    did not resolve, and a client that leaves the network to FFmpeg
    (NetworkRecovery.off of mpv_audio_kit) lost at once a file that upstream
    opened when the network came back: V2 opens it again. The read loop of a body cut short
    (reconnect, http_read_stream) is left as it is.

V3 (libmpv-r33) adds two:

  - http.c ff_http_averror(): a 408 (Request Timeout) or a 425 (Too Early)
    returns AVERROR_MAK_HTTP_LATER. Both ask for the same request again, as a
    429 does, but upstream has them among the other 4XX, which mpv takes for
    a wrong file. http_should_reconnect() keeps them in the group "4xx".
  - tls_openssl.c: the dot that may end a host name ("example.com.") is left
    out of the name checked against the certificate and of the SNI. OpenSSL
    refuses a name with it, and the https open failed before it connected.

V4 (libmpv-r38) adds three:

  - AVERROR_MAK_SOURCE_GONE, which the HLS and DASH demuxers give for a
    segment the server goes on refusing (patch_ffmpeg_segment_skips.py V5).
  - http.c ff_http_averror(): a 410 (Gone) returns AVERROR_HTTP_NOT_FOUND, as
    a 404. Among the other 4XX nobody could tell it from a 416 or a 451, and
    a file whose address no longer holds is asked for at a new one
    (patch_network_hold.py).
  - http.c http_open_cnx(): more redirects than max_redirects end with
    AVERROR_MAK_REDIRECTS, not with EIO: a server answered each of them, and
    the same request again only repeats them all.

The codes are negative errors as any other: a caller that tests for EIO
alone sees a failure where it saw one.

Modifies:
  - libavutil/error.h, libavutil/error.c
  - libavformat/tls_openssl.c
  - libavformat/tcp.c
  - libavformat/http.c

Usage:
    python3 patch_ffmpeg_open_errors.py <ffmpeg_source_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_OPEN_ERRORS_V4'

ERROR_H = 'libavutil/error.h'
ERROR_C = 'libavutil/error.c'
TLS = 'libavformat/tls_openssl.c'
TCP = 'libavformat/tcp.c'
HTTP = 'libavformat/http.c'

CODES = '#define AVERROR_HTTP_SERVER_ERROR  FFERRTAG(0xF8,\'5\',\'X\',\'X\')\n'

CODES_NEW = CODES + (
    '/* ' + MARKER + ': the codes of libmpv-scripts (patch_ffmpeg_open_errors.py) */\n'
    '#define AVERROR_MAK_TLS_VERIFY     FFERRTAG(0xF8,\'T\',\'L\',\'V\') ///< the peer\'s certificate was refused\n'
    '#define AVERROR_MAK_DNS            FFERRTAG(0xF8,\'D\',\'N\',\'S\') ///< the host name did not resolve\n'
    '#define AVERROR_MAK_WEB_BLOCKED    FFERRTAG(0xF8,\'W\',\'B\',\'K\') ///< the browser refused the fetch (CORS, mixed content)\n'
    '#define AVERROR_MAK_HTTP_LATER     FFERRTAG(0xF8,\'L\',\'T\',\'R\') ///< 408 or 425: the same request may work later\n'
    '#define AVERROR_MAK_SOURCE_GONE    FFERRTAG(0xF8,\'G\',\'N\',\'E\') ///< a segment refused again and again (HLS, DASH)\n'
    '#define AVERROR_MAK_REDIRECTS      FFERRTAG(0xF8,\'R\',\'D\',\'R\') ///< too many redirects\n'
)

TEXTS = (
    '    E(HTTP_SERVER_ERROR,        "Server returned 5XX Server Error reply")                       \\\n'
)

TEXTS_NEW = TEXTS + (
    '    E(MAK_TLS_VERIFY,           "TLS certificate refused") /* ' + MARKER + ' */              \\\n'
    '    E(MAK_DNS,                  "Host name not resolved")                                       \\\n'
    '    E(MAK_WEB_BLOCKED,          "Request blocked by the browser")                               \\\n'
    '    E(MAK_HTTP_LATER,           "Server asked to send the request again (408 or 425)")          \\\n'
    '    E(MAK_SOURCE_GONE,          "The server refuses a segment of the stream")                   \\\n'
    '    E(MAK_REDIRECTS,            "Too many redirects")                                           \\\n'
)

TLS_LOOP = (
    '    while ((e = ERR_get_error()) != 0) {\n'
    '        av_log(h, AV_LOG_ERROR, "%s\\n", ERR_error_string(e, NULL));\n'
    '        printed = 1;\n'
    '    }\n'
)

TLS_LOOP_NEW = (
    '    int mak_verify = 0; // ' + MARKER + '\n'
    '    while ((e = ERR_get_error()) != 0) {\n'
    '        av_log(h, AV_LOG_ERROR, "%s\\n", ERR_error_string(e, NULL));\n'
    '        printed = 1;\n'
    '        mak_verify |= ERR_GET_LIB(e) == ERR_LIB_SSL &&\n'
    '                      ERR_GET_REASON(e) == SSL_R_CERTIFICATE_VERIFY_FAILED;\n'
    '    }\n'
)

TLS_RETURN = (
    '    if (!printed)\n'
    '        av_log(h, AV_LOG_ERROR, "Unknown error\\n");\n'
    '    return averr;\n'
    '}\n'
)

TLS_RETURN_NEW = (
    '    if (!printed)\n'
    '        av_log(h, AV_LOG_ERROR, "Unknown error\\n");\n'
    '    // ' + MARKER + ': a certificate refused is no network error.\n'
    '    if (mak_verify)\n'
    '        averr = AVERROR_MAK_TLS_VERIFY;\n'
    '    return averr;\n'
    '}\n'
)

TCP_RESOLVE = (
    '               "Failed to resolve hostname %s: %s\\n",\n'
    '               hostname, gai_strerror(ret));\n'
    '        return AVERROR(EIO);\n'
)

TCP_RESOLVE_NEW = (
    '               "Failed to resolve hostname %s: %s\\n",\n'
    '               hostname, gai_strerror(ret));\n'
    '        return AVERROR_MAK_DNS; // ' + MARKER + '\n'
)

TCP_CONNECT = (
    '        ret = ff_connect_parallel(ai, s->open_timeout / 1000, 3, h, &fd, customize_fd, s);\n'
    '        if (ret < 0)\n'
    '            goto fail1;\n'
)

TCP_CONNECT_NEW = (
    '        ret = ff_connect_parallel(ai, s->open_timeout / 1000, 3, h, &fd, customize_fd, s);\n'
    '        // ' + MARKER + ': the system did not let the connection start.\n'
    '        if (ret == AVERROR(EACCES) || ret == AVERROR(EPERM) || ret == AVERROR(EINVAL))\n'
    '            ret = AVERROR(ENETUNREACH);\n'
    '        if (ret < 0)\n'
    '            goto fail1;\n'
)

HTTP_RECONNECT = (
    '    switch (err) {\n'
    '    case AVERROR_HTTP_BAD_REQUEST:\n'
)

HTTP_RECONNECT_NEW = (
    '    switch (err) {\n'
    '    // ' + MARKER + ': the same answer on every new open.\n'
    '    case AVERROR_MAK_TLS_VERIFY:\n'
    '        return 0;\n'
    '\n'
    '    case AVERROR_MAK_HTTP_LATER:\n'
    '    case AVERROR_HTTP_BAD_REQUEST:\n'
)

HTTP_STATUS = '        case 429: return AVERROR_HTTP_TOO_MANY_REQUESTS;\n'

HTTP_STATUS_NEW = HTTP_STATUS + (
    '        // ' + MARKER + ': the same request may work later.\n'
    '        case 408:\n'
    '        case 425: return AVERROR_MAK_HTTP_LATER;\n'
    '        // Gone for good: no other 4xx says so.\n'
    '        case 410: return AVERROR_HTTP_NOT_FOUND;\n'
)

TLS_HOST = (
    '        struct addrinfo hints = { .ai_flags = AI_NUMERICHOST }, *ai = NULL;\n'
    '        int is_numeric_host = !getaddrinfo(s->host, NULL, &hints, &ai);\n'
)

TLS_HOST_NEW = (
    '        // ' + MARKER + ': the dot of a fully qualified name is no part of\n'
    '        // the name in a certificate, nor in the SNI.\n'
    '        size_t mak_len = strlen(s->host);\n'
    '        if (mak_len > 1 && s->host[mak_len - 1] == \'.\')\n'
    '            s->host[mak_len - 1] = 0;\n'
) + TLS_HOST

HTTP_CACHED = (
    '        if (redirects++ >= s->max_redirects)\n'
    '            return AVERROR(EIO);\n'
    '\n'
    '        av_free(s->location);\n'
)

HTTP_MOVED = (
    '        if (redirects++ >= s->max_redirects)\n'
    '            return AVERROR(EIO);\n'
    '\n'
    '        if (!s->expires) {\n'
)


def redirects(text):
    return text.replace('AVERROR(EIO);', 'AVERROR_MAK_REDIRECTS; // ' + MARKER)


def apply(p):
    p.edits(ERROR_H, [('the HTTP codes', CODES, CODES_NEW)])
    p.edits(ERROR_C, [('AVERROR_LIST', TEXTS, TEXTS_NEW)])
    p.edits(TLS, [
        ('print_ssl_error queue', TLS_LOOP, TLS_LOOP_NEW),
        ('print_ssl_error return', TLS_RETURN, TLS_RETURN_NEW),
        ('tls_open host', TLS_HOST, TLS_HOST_NEW),
    ])
    p.edits(TCP, [
        ('tcp_open getaddrinfo', TCP_RESOLVE, TCP_RESOLVE_NEW),
        ('tcp_open connect', TCP_CONNECT, TCP_CONNECT_NEW),
    ])
    p.edits(HTTP, [
        ('http_should_reconnect', HTTP_RECONNECT, HTTP_RECONNECT_NEW),
        ('ff_http_averror', HTTP_STATUS, HTTP_STATUS_NEW),
        ('cached redirect', HTTP_CACHED, redirects(HTTP_CACHED)),
        ('redirect', HTTP_MOVED, redirects(HTTP_MOVED)),
    ])


anchor.main(apply, 'patch_ffmpeg_open_errors', marker=MARKER,
            usage='<ffmpeg_src_dir>')
