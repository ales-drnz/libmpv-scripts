/* MAK_TRACK_READER_PATCH_V3 ─── where a reader takes the packets of a track:
 * its file, opened again apart from playback. See mak_source.h. */
#include "audio/mak_source.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "audio/mak_scan_internal.h"

struct mak_source {
    struct mak_source_spec spec;
    int  (*stopped)(void *);
    void  *opaque;

    AVFormatContext *fmt;
    int              stream;
    double           start_secs, duration_secs;
};

void mak_source_spec_free(struct mak_source_spec *spec)
{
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
    return s;
}

void mak_source_close(struct mak_source *s)
{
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
    return s->fmt;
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
    return MAK_READ_OK;
}

struct mak_source_info mak_source_info(struct mak_source *s)
{
    const AVStream *st = s->fmt->streams[s->stream];
    return (struct mak_source_info){
        .par = st->codecpar,
        .time_base = st->time_base,
        .format = s->fmt->iformat->name,
        .stream = s->stream,
        .start = s->start_secs,
        .duration = s->duration_secs,
    };
}

enum mak_read_result mak_source_next(struct mak_source *s, AVPacket *pkt,
                                     bool *end)
{
    *end = false;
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

bool mak_source_seek(struct mak_source *s, int64_t ts)
{
    return av_seek_frame(s->fmt, s->stream, ts, AVSEEK_FLAG_BACKWARD) >= 0;
}
