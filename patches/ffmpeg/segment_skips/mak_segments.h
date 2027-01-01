/* MAK_SEGMENT_SKIPS_V5: the segments that do not come, one rule for the HLS
 * and the DASH demuxer (patch_ffmpeg_segment_skips.py). It holds with the
 * option mak_network_hold; without it both do as upstream. */
#ifndef AVFORMAT_MAK_SEGMENTS_H
#define AVFORMAT_MAK_SEGMENTS_H

#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#include "libavutil/avstring.h"
#include "libavutil/error.h"
#include "libavutil/log.h"
#include "libavutil/macros.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/time.h"
#include "avio_internal.h"
#include "url.h"

/* Of patch_ffmpeg_open_errors.py, which can be left out. */
#ifndef AVERROR_MAK_SOURCE_GONE
#define AVERROR_MAK_SOURCE_GONE FFERRTAG(0xF8, 'G', 'N', 'E')
#define AVERROR_MAK_HTTP_LATER  FFERRTAG(0xF8, 'L', 'T', 'R')
#define AVERROR_MAK_REDIRECTS   FFERRTAG(0xF8, 'R', 'D', 'R')
#endif

/* What a playlist (HLS) or a representation (DASH) keeps. */
typedef struct MAKSegments {
    /* Whether any segment opened since the file did. */
    int begun;
    /* The error that stopped the reading, handed on until a seek, or the
     * next read of a live one, reads again; whether the caller had it. */
    int error, told;
    /* How many times in a row the segment to open was refused. */
    int asked;
    /* The number of the segment that a server answered with an error when it
     * was asked for ahead of its turn, 0 for none. */
    int64_t ahead;
    /* The number of the segment that stopped the reading, and of the furthest
     * one that did, up to which a seek that reads on finds what was read. */
    int64_t stopped, reached;
    /* The last one skipped; bit n of skips is the segment n before that one. */
    int64_t skipped;
    uint64_t skips;
} MAKSegments;

enum {
    MAK_SEGMENT_CONTENT, /* its content: skipped and counted, as upstream */
    MAK_SEGMENT_HELD,    /* the network, a block, the server */
    MAK_SEGMENT_REFUSED, /* the server says that it has no such segment */
};

/* Why a segment, an init section or a playlist failed with err. At the open
 * (open 1) the end of the file is a connection closed before the reply
 * (http.c), lost to the network too. */
static int mak_segment_class(int err, int open)
{
    switch (err) {
    case AVERROR_EOF:
        return open ? MAK_SEGMENT_HELD : MAK_SEGMENT_CONTENT;
    case AVERROR_HTTP_BAD_REQUEST:
    case AVERROR_HTTP_NOT_FOUND:
    case AVERROR_HTTP_OTHER_4XX:
        return MAK_SEGMENT_REFUSED;
    /* The content, as mak_open_cause() of mpv (patch_open_error.py)
     * classes a file that failed to open with it. */
    case AVERROR_EXIT:
    case AVERROR_INVALIDDATA:
    case AVERROR_PROTOCOL_NOT_FOUND:
    case AVERROR_DEMUXER_NOT_FOUND:
    case AVERROR_DECODER_NOT_FOUND:
    case AVERROR_STREAM_NOT_FOUND:
    case AVERROR_PATCHWELCOME:
    case AVERROR_BUG:
    case AVERROR(ENOENT):
    case AVERROR(ENOTDIR):
    case AVERROR(EISDIR):
    case AVERROR(ENOMEM):
    case AVERROR(EINVAL):
    case AVERROR(ENOSYS):
        return MAK_SEGMENT_CONTENT;
    }
    return err < 0 ? MAK_SEGMENT_HELD : MAK_SEGMENT_CONTENT;
}

/* Whether to ask at once again for a segment that failed to open with err, on a
 * new connection too. With the hold not when the server answered: a refusal
 * has its own pace (mak_segment_refused()), and after any other answer the
 * client waits, for as long as the server says. */
static int mak_segment_retry(int hold, int err)
{
    switch (err) {
    case AVERROR_HTTP_UNAUTHORIZED:
    case AVERROR_HTTP_FORBIDDEN:
    case AVERROR_HTTP_TOO_MANY_REQUESTS:
    case AVERROR_HTTP_SERVER_ERROR:
    case AVERROR_MAK_HTTP_LATER:
    case AVERROR_MAK_REDIRECTS:
        return !hold;
    }
    return !hold || mak_segment_class(err, 1) != MAK_SEGMENT_REFUSED;
}

/* Whether what opened in place of a segment or a playlist is a web page, of a
 * login or of a captive portal: the type and the text both say so, since some
 * servers call good audio text/html. The text stays to be read. */
static int mak_segment_page(AVIOContext *pb)
{
    enum { MAX_BLANKS = 256 };
    uint8_t *type = NULL;
    int64_t start;
    int page, c, n = 0;

    if (!pb->av_class)
        return 0;
    av_opt_get(pb, "mime_type", AV_OPT_SEARCH_CHILDREN, &type);
    page = type && !av_strncasecmp((char *)type, "text/html", 9);
    av_free(type);
    if (!page || ffio_ensure_seekback(pb, MAX_BLANKS) < 0)
        return 0;
    start = avio_tell(pb);
    do {
        c = avio_r8(pb);
    } while (++n < MAX_BLANKS && c && strchr(" \t\r\n\xEF\xBB\xBF", c));
    avio_seek(pb, start, SEEK_SET);
    return c == '<';
}

/* Keeps the error of what did not come, for the caller to hand on. Returns 0
 * for one that does not stop the reading. fixed: the segment is of a list that
 * is not live, and not its last. A refusal at the open is the matter of
 * mak_segment_refused(); one of the rest of a segment, asked for after its
 * connection dropped, stops the reading here. */
static int mak_segment_hold(MAKSegments *m, int fixed, int64_t seq, int *err, int open)
{
    int what = mak_segment_class(*err, open);

    if (what == MAK_SEGMENT_CONTENT || (what == MAK_SEGMENT_REFUSED && (open || !fixed)))
        return 0;
    if (what == MAK_SEGMENT_REFUSED) {
        *err = AVERROR_MAK_SOURCE_GONE;
    } else if (*err == AVERROR_EOF) {
        *err = AVERROR(ECONNRESET);
    }
    m->error   = *err;
    m->stopped = seq;
    m->told    = 0;
    return 1;
}

/* Waits ms milliseconds; 0 when the caller interrupts it. Not
 * ff_network_sleep_interruptible(): the web build has no network.c. */
static int mak_segment_wait(int ms, AVIOInterruptCB *cb)
{
    int64_t end = av_gettime_relative() + ms * INT64_C(1000);

    while (!ff_check_interrupt(cb)) {
        int64_t left = end - av_gettime_relative();
        if (left <= 0)
            return 1;
        av_usleep(FFMIN(left, 50000));
    }
    return 0;
}

/* What a server refuses it may be about to have: it is asked for four times in
 * all, over 2.5 s, counted in *asked. Returns 1 to ask again, 0 when that is
 * done, -1 when the caller interrupts the wait. */
static int mak_ask_again(int *asked, AVIOInterruptCB *cb)
{
    static const int wait_ms[] = { 500, 1000, 1000 };

    if (*asked < FF_ARRAY_ELEMS(wait_ms))
        return mak_segment_wait(wait_ms[(*asked)++], cb) ? 1 : -1;
    *asked = 0;
    return 0;
}

/* What the segments cannot do without failed to open with *err, asked for
 * *asked times before: the list as it loads again, the init section of a live
 * one. Any refusal has the code of a file that is gone, since there is nothing
 * to skip. Returns 1 to ask again, 0 to end with *err. */
static int mak_needed_failed(void *log, const char *what, MAKSegments *m, int *asked,
                             int *err, AVIOInterruptCB *cb)
{
    int again;

    if (mak_segment_class(*err, 1) != MAK_SEGMENT_REFUSED) {
        mak_segment_hold(m, 0, 0, err, 1);
        return 0;
    }
    if ((again = mak_ask_again(asked, cb)) > 0)
        return 1;
    if (again < 0) {
        *err = AVERROR_EXIT;
        return 0;
    }
    av_log(log, AV_LOG_WARNING, "The %s is refused, the source is gone: %s\n",
           what, av_err2str(*err));
    m->error = *err = AVERROR_HTTP_NOT_FOUND;
    m->told  = 0;
    return 0;
}

/* The segment seq is skipped, until a seek that does not read on. */
static void mak_segment_add(MAKSegments *m, int64_t seq)
{
    if (!m->skips || seq > m->skipped) {
        uint64_t ahead = seq - m->skipped;
        m->skips   = ahead < 64 ? m->skips << ahead : 0;
        m->skipped = seq;
    }
    if (m->skipped - seq < 64)
        m->skips |= UINT64_C(1) << (m->skipped - seq);
}

/* Whether it is. */
static int mak_segment_skips(const MAKSegments *m, int64_t seq)
{
    uint64_t before = m->skipped - seq;

    return before < 64 && m->skips >> before & 1;
}

/* Whether the client just let the segment before seq be skipped, and seq was
 * not asked for since. It waited for the one before already: the first refusal
 * of this one says that the source is gone. Not in the open, where no reading
 * can begin again, nor at the place where the reading stopped last: a seek
 * that reads on with nothing more to skip wants to know whether it is there. */
static int mak_segment_follows(const MAKSegments *m, int64_t seq)
{
    return m->begun && seq > m->reached && mak_segment_skips(m, seq - 1);
}

/* A segment of a list that is not live, or its init section, failed to open
 * with *err. A refused one is asked for again (mak_ask_again()), unless it
 * follows one just skipped (mak_segment_follows()); then the source is gone,
 * and the reading stops there. It goes on past the segment only when that is
 * the last of several (last): the count of a manifest is often rounded up; or
 * when the client let this open skip one (*may_skip). With 2 it asked for the
 * first one just before, and that is skipped at the first refusal. Behind
 * what was read nothing is lost: it goes on at the first too.
 * Returns 1 to open the segment *seq (the same or the next one), -1 to end
 * with *err, 0 when it was not refused. */
static int mak_segment_refused(void *log, MAKSegments *m, int last, int *may_skip,
                               int64_t *seq, int64_t *skipped, int *err, AVIOInterruptCB *cb)
{
    int again;

    if (mak_segment_class(*err, 1) != MAK_SEGMENT_REFUSED)
        return 0;
    if (*seq < m->reached) {
        m->asked = 0;
        mak_segment_add(m, (*seq)++);
        return 1;
    }
    if ((*may_skip < 2 || m->begun) && !mak_segment_follows(m, *seq) &&
        (again = mak_ask_again(&m->asked, cb))) {
        if (again < 0)
            *err = AVERROR_EXIT;
        return again;
    }
    if (last || *may_skip) {
        if (!last)
            *may_skip = 0;
        av_log(log, AV_LOG_WARNING, "Segment %"PRId64" refused, skipping: %s\n",
               *seq, av_err2str(*err));
        mak_segment_add(m, (*seq)++);
        (*skipped)++;
        return 1;
    }
    av_log(log, AV_LOG_WARNING, "Segment %"PRId64" refused, the source is gone: %s\n",
           *seq, av_err2str(*err));
    m->stopped = *seq;
    m->error   = *err = AVERROR_MAK_SOURCE_GONE;
    m->told    = 0;
    return -1;
}

/* The same for the one to open: the next one then. */
static int mak_segment_skip(void *log, MAKSegments *m, int64_t *seq)
{
    if (!mak_segment_skips(m, *seq))
        return 0;
    av_log(log, AV_LOG_WARNING, "Segment %"PRId64" skipped as asked\n", *seq);
    m->asked = 0;
    (*seq)++;
    return 1;
}

/* A seek reads again. One that reads on from where the reading stopped starts
 * a little before that, and passes over the segments skipped there with no
 * request; with *may_skip also over the one whose refusal stopped it, which
 * counts here, once. Any other asks for them all again. */
static void mak_segment_reset(MAKSegments *m, int read_on, int *may_skip, int64_t *skipped)
{
    if (!read_on)
        m->skips = 0;
    m->reached = read_on ? FFMAX(m->reached, m->stopped) : 0;
    if (*may_skip && m->error == AVERROR_MAK_SOURCE_GONE) {
        mak_segment_add(m, m->stopped);
        *may_skip = 0;
        (*skipped)++;
    }
    m->error = m->told = m->asked = 0;
    m->ahead = m->stopped = 0;
}

#endif /* AVFORMAT_MAK_SEGMENTS_H */
