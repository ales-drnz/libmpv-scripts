/* MAK_TRACK_READER_PATCH_V5 ─── where a reader takes the packets of a track:
 * the cache of the player, or its file opened again. See mak_source.h. */
#include "audio/mak_source.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "audio/mak_scan_internal.h"
#include "common/common.h"
#include "demux/mak_cursor.h"
#include "demux/packet.h"

/* The packets one look at the cache takes. */
#define BATCH 64

/* A seek further than this past the download goes to the file. */
#define PAST_DOWNLOAD_SECS 10

struct mak_source {
    struct mak_source_spec spec;
    int  (*stopped)(void *);
    void  *opaque;

    AVFormatContext *fmt;
    int              stream;
    double           start_secs, duration_secs;

    /* The first packet of the track, once the cache gave it, and for
     * mak_source_place how many come before the one of the last seek: -1
     * until that is read, and when it is not known. */
    bool             began;
    int64_t          first_pts;
    bool             sought;
    int64_t          nth, elapsed;

    /* Whether the packets come from the cache: for mak_source_reach, from
     * another thread, which never sees it go back to true. */
    atomic_bool          cached;
    bool                 open;
    struct demux_packet *batch[BATCH];
    int                  batch_n, batch_at;
    enum mak_cursor_next batch_next;
};

void mak_source_spec_free(struct mak_source_spec *spec)
{
    mak_cursor_free(spec->cursor);
    avcodec_parameters_free(&spec->par);
    free(spec->format);
    free(spec->url);
    mak_scan_close_fd(spec->fd);
    av_dict_free(&spec->net_opts);
    *spec = (struct mak_source_spec){.fd = -1};
}

struct mak_source *mak_source_new(struct mak_source_spec spec,
                                  int (*stopped)(void *), void *opaque)
{
    struct mak_source *s = calloc(1, sizeof(*s));
    if (!s) {
        mak_source_spec_free(&spec);
        return NULL;
    }
    s->spec = spec;
    s->stopped = stopped;
    s->opaque = opaque;
    atomic_store(&s->cached, spec.cursor != NULL);
    return s;
}

static void drop_batch(struct mak_source *s)
{
    while (s->batch_at < s->batch_n)
        free_demux_packet(s->batch[s->batch_at++]);
    s->batch_at = s->batch_n = 0;
    s->batch_next = MAK_CURSOR_MORE;
}

void mak_source_close(struct mak_source *s)
{
    drop_batch(s);
    s->open = false;
    if (s->fmt)
        mak_scan_close_source(&s->fmt);
}

void mak_source_free(struct mak_source *s)
{
    if (!s)
        return;
    mak_source_close(s);
    mak_source_spec_free(&s->spec);
    free(s);
}

bool mak_source_is_open(struct mak_source *s)
{
    return s->open;
}

static enum mak_read_result failure(struct mak_source *s)
{
    return s->stopped(s->opaque) ? MAK_READ_CANCELLED : MAK_READ_FAILED;
}

/* Whether the address leads to a playlist of segments, or to a stream that
 * cannot seek. Reads its first bytes alone: to open it would load the first
 * segments, which starts a transcode. */
static bool is_stream(struct mak_source *s)
{
    AVIOContext *pb = NULL;
    const AVInputFormat *format = NULL;
    AVDictionary *opts = NULL;
    AVIOInterruptCB cb = {s->stopped, s->opaque};
    if (!strstr(s->spec.url, "://"))
        return false;
    av_dict_copy(&opts, s->spec.net_opts, 0);
    av_dict_set(&opts, "rw_timeout", "5000000", 0);
    bool stream = false;
    if (avio_open2(&pb, s->spec.url, AVIO_FLAG_READ, &cb, &opts) >= 0) {
        stream = !(pb->seekable & AVIO_SEEKABLE_NORMAL) ||
            (av_probe_input_buffer2(pb, &format, s->spec.url, NULL, 0, 0) >= 0 &&
             (strstr(format->name, "hls") || strstr(format->name, "dash")));
    }
    avio_closep(&pb);
    av_dict_free(&opts);
    return stream;
}

enum mak_read_result mak_source_open(struct mak_source *s)
{
    mak_source_close(s);
    s->sought = false;
    s->nth = -1;
    if (atomic_load(&s->cached)) {
        mak_cursor_restart(s->spec.cursor);
        s->start_secs = s->spec.track.start_secs;
        s->duration_secs = s->spec.duration;
        s->stream = s->spec.track.lavf_index;
        s->open = true;
        return MAK_READ_OK;
    }
    /* Once: what opened is no stream. */
    if (s->spec.unknown && s->spec.fd < 0 && is_stream(s))
        return MAK_READ_UNSEEKABLE;
    s->spec.unknown = false;
    s->fmt = avformat_alloc_context();
    if (!s->fmt)
        return MAK_READ_FAILED;
    s->fmt->interrupt_callback.callback = s->stopped;
    s->fmt->interrupt_callback.opaque = s->opaque;
#ifdef __EMSCRIPTEN__
    /* A reader can stay open unread, and a browser gives six connections to
     * a server (webio.c). */
    av_dict_set(&s->spec.net_opts, "let_go", "1", 0);
#endif
    if (mak_scan_open_source(&s->fmt, s->spec.url, s->spec.fd,
                             s->spec.net_opts) < 0 ||
        avformat_find_stream_info(s->fmt, NULL) < 0)
        return failure(s);
    /* The frame numbers of an MP3 damaged in the middle are not those of its
     * whole decode (patch_ffmpeg_quick_seek.py). */
    av_opt_set_int(s->fmt, "mak_frame_seek", 0, AV_OPT_SEARCH_CHILDREN);
    /* As the coordinator of the scan classifies it: a second reader of an
     * adaptive stream would start its transcode again, and what cannot seek
     * is not a whole file. */
    if (!mak_scan_is_file(s->fmt))
        return MAK_READ_UNSEEKABLE;
    s->stream = mak_scan_pick_stream(s->fmt, &s->spec.track);
    if (s->stream < 0)
        return MAK_READ_FAILED;
    /* As demux_lavf.c takes it, or what the player said. */
    s->start_secs = !isnan(s->spec.track.start_secs) ? s->spec.track.start_secs
                  : s->fmt->start_time == AV_NOPTS_VALUE ? 0
                  : s->fmt->start_time / (double)AV_TIME_BASE;
    s->duration_secs = s->fmt->duration > 0
                     ? s->fmt->duration / (double)AV_TIME_BASE : 0;
    for (unsigned i = 0; i < s->fmt->nb_streams; i++)
        s->fmt->streams[i]->discard = (int)i == s->stream ? AVDISCARD_DEFAULT
                                                          : AVDISCARD_ALL;
    s->open = true;
    return MAK_READ_OK;
}

struct mak_source_info mak_source_info(struct mak_source *s)
{
    bool cached = atomic_load(&s->cached);
    const AVStream *st = cached ? NULL : s->fmt->streams[s->stream];
    return (struct mak_source_info){
        .par = cached ? s->spec.par : st->codecpar,
        .time_base = cached ? s->spec.time_base : st->time_base,
        .format = cached ? s->spec.format : s->fmt->iformat->name,
        .stream = s->stream,
        .start = s->start_secs,
        .duration = s->duration_secs,
    };
}

/* The cache cannot go on: the file does, when there is one. */
static enum mak_read_result leave_cache(struct mak_source *s,
                                        enum mak_read_result otherwise)
{
    if (!s->spec.url)
        return otherwise;
    mak_source_close(s);
    atomic_store(&s->cached, false);
    return MAK_READ_MOVED;
}

/* [dp] as FFmpeg read it, with the data it holds. */
static bool to_av_packet(struct mak_source *s, const struct demux_packet *dp,
                         AVPacket *pkt)
{
    if (dp->avpacket ? av_packet_ref(pkt, dp->avpacket) < 0
                     : av_new_packet(pkt, dp->len) < 0)
        return false;
    if (!dp->avpacket)
        memcpy(pkt->data, dp->buffer, dp->len);
    pkt->data = dp->avpacket ? dp->buffer : pkt->data;
    pkt->size = dp->len;
    double tick = av_q2d(s->spec.time_base);
    pkt->pts = dp->pts == MP_NOPTS_VALUE ? AV_NOPTS_VALUE : llrint(dp->pts / tick);
    pkt->dts = dp->dts == MP_NOPTS_VALUE ? AV_NOPTS_VALUE : llrint(dp->dts / tick);
    pkt->duration = dp->duration > 0 ? llrint(dp->duration / tick) : 0;
    if (dp->keyframe)
        pkt->flags |= AV_PKT_FLAG_KEY;
    return true;
}

static enum mak_read_result next_cached(struct mak_source *s, AVPacket *pkt,
                                        bool *end)
{
    if (s->batch_at == s->batch_n) {
        drop_batch(s);
        s->batch_n = mak_cursor_take(s->spec.cursor, s->batch, BATCH,
                                     &s->batch_next);
    }
    if (s->batch_at < s->batch_n) {
        struct demux_packet *dp = s->batch[s->batch_at++];
        bool ok = to_av_packet(s, dp, pkt);
        free_demux_packet(dp);
        return ok ? MAK_READ_OK : MAK_READ_FAILED;
    }
    switch (s->batch_next) {
    case MAK_CURSOR_END:
        *end = true;
        return MAK_READ_OK;
    case MAK_CURSOR_IDLE:
        return leave_cache(s, MAK_READ_PENDING);
    case MAK_CURSOR_LOST:
        return leave_cache(s, MAK_READ_NOT_KEPT);
    case MAK_CURSOR_FAILED:
        return leave_cache(s, MAK_READ_FAILED);
    default:
        return MAK_READ_PENDING;
    }
}

/* [pkt] is the next one of the track. */
static void count_packet(struct mak_source *s, const AVPacket *pkt)
{
    bool cached = atomic_load(&s->cached);
    int64_t first = s->first_pts;
    if (cached && !s->began && !s->sought) {
        s->began = true;
        s->first_pts = pkt->pts;
    }
    if (!s->sought)
        return;
    s->sought = false;
    if (!cached) {
        AVStream *st = s->fmt->streams[s->stream];
        int entries = avformat_index_get_entries_count(st);
        s->nth = -1;
        /* The table of the whole track: that of a fragmented file fills as it
         * is read. An edit list leaves some out. */
        if (st->nb_frames > 0 && entries > 0 && entries <= st->nb_frames) {
            s->nth = av_index_search_timestamp(st, pkt->dts, AVSEEK_FLAG_ANY |
                                                             AVSEEK_FLAG_BACKWARD);
            first = avformat_index_get_entry(st, 0)->timestamp;
        }
    } else if (!s->began) {
        s->nth = -1;
    }
    if (pkt->pts == AV_NOPTS_VALUE || first == AV_NOPTS_VALUE)
        s->nth = -1;
    else
        s->elapsed = pkt->pts - first;
}

bool mak_source_live(struct mak_source *s)
{
    return s->spec.live;
}

bool mak_source_mid(struct mak_source *s)
{
    return s->spec.live && mak_cursor_mid(s->spec.cursor);
}

void mak_source_changed(struct mak_source *s)
{
    if (s->spec.live)
        mak_cursor_changed(s->spec.cursor, s->batch_n - s->batch_at);
}

bool mak_source_place(struct mak_source *s, int64_t *nth, int64_t *elapsed)
{
    *nth = s->nth;
    *elapsed = s->elapsed;
    return !s->sought && s->nth >= 0;
}

static enum mak_read_result next_packet(struct mak_source *s, AVPacket *pkt,
                                        bool *end)
{
    if (atomic_load(&s->cached))
        return next_cached(s, pkt, end);
    while (av_read_frame(s->fmt, pkt) >= 0) {
        if (pkt->stream_index == s->stream)
            return MAK_READ_OK;
        av_packet_unref(pkt);
        if (s->stopped(s->opaque))
            return MAK_READ_CANCELLED;
    }
    /* A connection that drops is not the end of the audio. */
    if (s->stopped(s->opaque) || (s->fmt->pb && s->fmt->pb->error < 0))
        return failure(s);
    *end = true;
    return MAK_READ_OK;
}

enum mak_read_result mak_source_next(struct mak_source *s, AVPacket *pkt,
                                     bool *end)
{
    *end = false;
    enum mak_read_result res = next_packet(s, pkt, end);
    if (res == MAK_READ_OK && !*end)
        count_packet(s, pkt);
    return res;
}

enum mak_read_result mak_source_seek(struct mak_source *s, int64_t ts,
                                     bool *found)
{
    *found = false;
    if (atomic_load(&s->cached)) {
        double pts = (ts + 0.5) * av_q2d(s->spec.time_base), start, end;
        int64_t skip;
        enum mak_cursor_next next;
        bool any = mak_cursor_reach(s->spec.cursor, &start, &end, &skip, &next);
        /* Short of the packet it wants, the download brings it. */
        if (any && pts > end + PAST_DOWNLOAD_SECS && next != MAK_CURSOR_END &&
            s->spec.url)
            return leave_cache(s, MAK_READ_NOT_KEPT);
        drop_batch(s);
        *found = mak_cursor_seek(s->spec.cursor, pts, &s->nth);
        s->sought = *found;
        return *found ? MAK_READ_OK : leave_cache(s, MAK_READ_OK);
    }
    *found = av_seek_frame(s->fmt, s->stream, ts, AVSEEK_FLAG_BACKWARD) >= 0;
    s->sought = *found;
    return MAK_READ_OK;
}

bool mak_source_reach(struct mak_source *s, struct mak_source_reach *reach)
{
    double start, end;
    int64_t skip;
    enum mak_cursor_next next;
    if (!atomic_load(&s->cached) ||
        !mak_cursor_reach(s->spec.cursor, &start, &end, &skip, &next))
        return false;
    *reach = (struct mak_source_reach){
        /* The decoder can hold the last packet back. */
        .end = next == MAK_CURSOR_END ? end : start,
        .skip = skip,
        .ended = next == MAK_CURSOR_END,
        .growing = next == MAK_CURSOR_PENDING || next == MAK_CURSOR_IDLE,
    };
    return true;
}
