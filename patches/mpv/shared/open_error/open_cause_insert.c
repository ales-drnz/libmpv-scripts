/* MAK_OPEN_ERROR_PATCH_V6 ─── why a file failed to open, for
 * mak_open_cause of MPV_EVENT_END_FILE. A client decides on it whether to
 * wait for the network, move to the next entry, or stop and tell the
 * user, so the platform's errno values stay here: AVERROR(ECONNREFUSED)
 * is a different number on Linux, Apple, Windows and the web.
 *
 *   err   the code the open failed with: an AVERROR of FFmpeg (a negative
 *         errno or an FFERRTAG), a negative errno of a local file, or 0
 *         when the stream opened and no demuxer took it
 *   net   the stream came from a protocol of FFmpeg (http, https, smb2,
 *         ftp ...), not from a local file
 *   page  the stream opened with a text/html answer: a captive portal or
 *         a login page in place of the file
 */
#include <errno.h>
#include <libavutil/error.h>

/* The codes of the FFmpeg patches of libmpv-scripts. Another FFmpeg never
 * returns them, so the cases below are dead there. */
#ifndef AVERROR_MAK_TLS_VERIFY
#define AVERROR_MAK_TLS_VERIFY FFERRTAG(0xF8, 'T', 'L', 'V')
#endif
#ifndef AVERROR_MAK_WEB_BLOCKED
#define AVERROR_MAK_WEB_BLOCKED FFERRTAG(0xF8, 'W', 'B', 'K')
#endif
#ifndef AVERROR_MAK_HTTP_LATER
#define AVERROR_MAK_HTTP_LATER FFERRTAG(0xF8, 'L', 'T', 'R')
#endif
#ifndef AVERROR_MAK_REDIRECTS
#define AVERROR_MAK_REDIRECTS FFERRTAG(0xF8, 'R', 'D', 'R')
#endif

enum mak_open_cause {
    MAK_OPEN_CAUSE_NONE = 0,
    MAK_OPEN_CAUSE_NETWORK = 1,
    MAK_OPEN_CAUSE_CONTENT = 2,
    MAK_OPEN_CAUSE_BLOCKED = 3,
    MAK_OPEN_CAUSE_SERVER = 4,
};

static int mak_open_cause(int err, bool net, bool page)
{
    if (err == AVERROR_EXIT)
        return MAK_OPEN_CAUSE_NONE;
    if (!err)
        return page ? MAK_OPEN_CAUSE_BLOCKED : MAK_OPEN_CAUSE_CONTENT;

    switch (err) {
    case AVERROR_HTTP_UNAUTHORIZED:
    case AVERROR_HTTP_FORBIDDEN:
    case AVERROR_MAK_TLS_VERIFY:
    case AVERROR_MAK_WEB_BLOCKED:
        return MAK_OPEN_CAUSE_BLOCKED;
#ifdef AVERROR_HTTP_TOO_MANY_REQUESTS
    case AVERROR_HTTP_TOO_MANY_REQUESTS:
        return MAK_OPEN_CAUSE_NETWORK;
#endif
    case AVERROR_HTTP_SERVER_ERROR:
    /* 408 and 425 (V5): the server answers and may take the same request
     * later, as with a 503. One that never does must not hold the playlist
     * as a network that is down does. */
    case AVERROR_MAK_HTTP_LATER:
    /* A server that answers with redirects without end (V6). */
    case AVERROR_MAK_REDIRECTS:
        return MAK_OPEN_CAUSE_SERVER;
    case AVERROR_HTTP_NOT_FOUND:
    case AVERROR_HTTP_BAD_REQUEST:
    case AVERROR_HTTP_OTHER_4XX:
    case AVERROR_MAK_SOURCE_GONE:
    case AVERROR_PROTOCOL_NOT_FOUND:
    case AVERROR_DEMUXER_NOT_FOUND:
    /* A format or a codec FFmpeg does not have, or a file it fails on. */
    case AVERROR_PATCHWELCOME:
    case AVERROR_BUG:
    case AVERROR_DECODER_NOT_FOUND:
    case AVERROR_STREAM_NOT_FOUND:
    case AVERROR(ENOENT):
    case AVERROR(ENOTDIR):
    case AVERROR(EISDIR):
    case AVERROR(ENOMEM):
    case AVERROR(EINVAL):
    case AVERROR(ENOSYS):
        return MAK_OPEN_CAUSE_CONTENT;
    case AVERROR_INVALIDDATA:
    case AVERROR_EOF:
        return page ? MAK_OPEN_CAUSE_BLOCKED : MAK_OPEN_CAUSE_CONTENT;
    case AVERROR(EACCES):
    case AVERROR(EPERM):
        /* A share or a server that refuses the login; a local file the
         * app may not read is the content of this entry. */
        return net ? MAK_OPEN_CAUSE_BLOCKED : MAK_OPEN_CAUSE_CONTENT;
    }
    /* Anything else from a protocol is the network: refused, reset,
     * timed out, unreachable, a name that did not resolve (FFmpeg's tcp.c
     * gives EIO for every getaddrinfo error), a raw WSAE code of Winsock.
     * From a local file it is the disk. */
    return net ? MAK_OPEN_CAUSE_NETWORK : MAK_OPEN_CAUSE_CONTENT;
}

/* The cause of a failed demux_open_url(): the stream did not open (s is
 * NULL, err and net from its open), or no demuxer took it. A cancel (stop,
 * quit, the next file) is no failure.
 *
 * V2: two ends of a protocol are the network, not the content. The end of
 * the reply before its status line (AVERROR_EOF of the open: a connection
 * that a proxy, a server or the network closed). A read of the stream that
 * failed while the demuxers probed it (stream->mak_read_err of
 * patch_read_error.py, kept past the seeks of the probe): they saw a file
 * cut short and failed on that.
 *
 * V4: any other error of a demuxer on an open stream is the content, whatever
 * its code (EPERM, EIO ...): the protocol did not fail. Not for a demuxer
 * that opens its files by itself (HLS, DASH, RTSP), whose error may be the
 * one of a protocol. */
static void mak_open_failed(struct demuxer_params *params, struct stream *s,
                            int err, bool net, struct mp_cancel *cancel)
{
    if (mp_cancel_test(cancel)) {
        params->mak_open_error = 0;
        params->mak_open_cause = MAK_OPEN_CAUSE_NONE;
        return;
    }
    bool page = false;
    if (s) {
        net = s->info && !strcmp(s->info->name, "ffmpeg");
        page = s->mime_type && !strncmp(s->mime_type, "text/html", 9);
        if (!err)
            err = params->mak_open_error;
        if (net && s->mak_read_err) {
            err = s->mak_read_err;
            params->mak_open_retry_after = s->mak_retry_after;
        } else if (!params->mak_open_nested) {
            params->mak_open_error = err;
            params->mak_open_cause = page ? MAK_OPEN_CAUSE_BLOCKED
                                          : MAK_OPEN_CAUSE_CONTENT;
            return;
        }
    } else if (net && err == AVERROR_EOF) {
        err = AVERROR(EIO);
    }
    params->mak_open_error = err;
    params->mak_open_cause = mak_open_cause(err, net, page);
}

