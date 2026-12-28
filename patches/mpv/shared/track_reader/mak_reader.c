/* MAK_TRACK_READER_PATCH_V2 ─── exact reads of the samples of a track.
 * See mak_reader.h. */
#include "audio/mak_reader.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "audio/mak_scan_internal.h"
#include "misc/thread_tools.h"
#include "osdep/timer.h"

#if __has_include("audio/mak_loudness.h")
#include "audio/mak_loudness.h"
#define MAK_READER_LOUDNESS 1
#else
#define MAK_READER_LOUDNESS 0
#endif

/* How far back of the first sample wanted a read starts after a seek. An MP3
 * frame takes bits from the frames before it: at 8 kbit/s up to 5 s of them.
 * The rest needs nothing, and a reader that is not exact settles for 1 s. */
#define MP3_PREROLL_SECS   10
#define INEXACT_PREROLL_SECS 1

/* A read this close ahead decodes on, without a seek. */
#define DECODE_ON_SECS     10

/* A hole longer than this is a broken timestamp, not frames that are gone. */
#define MAX_HOLE_SECS      600

struct mak_reader {
    atomic_int  refs;
    atomic_bool closed;
    /* The command that reads now, for the interrupt callback of its own
     * thread. */
    struct mp_cancel *cancel;
    /* The open failed: its thread closes the source, and waits for nothing. */
    bool failed;
    struct mak_reader_source src;

    AVFormatContext *fmt;
    AVCodecContext  *dec;
    SwrContext      *swr;
    AVPacket        *pkt;
    AVFrame         *frame;
    int              stream;

    /* Of the first frame, for good. */
    int     rate, channels;
    double  start_secs;   /* the file's own start */
    double  duration_secs;
    int64_t origin;       /* the timestamp of sample 0, in samples */
    bool    has_origin;
    int64_t preroll;      /* of a seek, in samples; -1: from the start */

    enum AVSampleFormat swr_format;
    int64_t next;         /* the sample the next frame starts with; -1 after
                           * a seek, when its timestamp says */
    bool    broken;       /* a packet did not decode since the last frame */
    bool    draining, ended;
    bool    changed;      /* it ended where the rate or the channels change */

    /* The last frame decoded: [buf_n] samples from [buf_first]. */
    float  *buf;
    size_t  buf_size;
    int64_t buf_first;
    int     buf_n;

    /* The measure, from the first call to mak_reader_measure. */
    struct mak_levels *levels;
    bool    spent;        /* it failed, or was aborted */
#if MAK_READER_LOUDNESS
    struct mak_loud_worker *meter;
#endif
    struct mak_loud loud;
};

/* ─── lifetime ───────────────────────────────────────────────────── */

struct mak_reader *mak_reader_new(struct mak_reader_source src)
{
    struct mak_reader *r = calloc(1, sizeof(*r));
    if (!r) {
        free(src.url);
        mak_scan_close_fd(src.fd);
        av_dict_free(&src.net_opts);
        return NULL;
    }
    atomic_store(&r->refs, 1);
    r->src = src;
    return r;
}

struct mak_reader *mak_reader_ref(struct mak_reader *r)
{
    atomic_fetch_add(&r->refs, 1);
    return r;
}

static void close_source(struct mak_reader *r)
{
    avcodec_free_context(&r->dec);
    if (r->fmt)
        mak_scan_close_source(&r->fmt);
}

void mak_reader_unref(struct mak_reader *r)
{
    if (!r || atomic_fetch_sub(&r->refs, 1) != 1)
        return;
    close_source(r);
    swr_free(&r->swr);
    av_packet_free(&r->pkt);
    av_frame_free(&r->frame);
    av_free(r->buf);
    mak_levels_free(r->levels);
#if MAK_READER_LOUDNESS
    if (r->meter)
        mak_loud_worker_destroy(r->meter);
#endif
    free(r->src.url);
    mak_scan_close_fd(r->src.fd);
    av_dict_free(&r->src.net_opts);
    free(r);
}

void mak_reader_close(struct mak_reader *r)
{
    atomic_store(&r->closed, true);
}

bool mak_reader_closed(struct mak_reader *r)
{
    return atomic_load(&r->closed);
}

/* Whether the thread that reads must stop: also for a process that exits
 * without destroying its cores, which waits for it (mak_scan.c). */
static int stopped(void *opaque)
{
    struct mak_reader *r = opaque;
    return atomic_load(&r->closed) || r->failed || atomic_load(&mak_analysis_exiting) ||
           (r->cancel && mp_cancel_test(r->cancel));
}

static enum mak_read_result failure(struct mak_reader *r)
{
    return stopped(r) ? MAK_READ_CANCELLED : MAK_READ_FAILED;
}

/* ─── the source ─────────────────────────────────────────────────── */

/* The samples a seek must land before the first one wanted, or -1 for a
 * source to decode from its start: every one not known to be exact. */
static int64_t preroll_of(struct mak_reader *r)
{
    const char *name = r->fmt->iformat->name;
    const AVStream *st = r->fmt->streams[r->stream];
    enum AVCodecID id = st->codecpar->codec_id;
    /* A time base that tells one sample from the next: not that of Matroska,
     * in milliseconds. */
    int64_t ticks = (int64_t)r->rate * st->time_base.num;
    if (!r->has_origin || ticks <= 0 || st->time_base.den % ticks)
        return -1;
    bool mp3 = id == AV_CODEC_ID_MP3;
    bool lossless = (id >= AV_CODEC_ID_PCM_S16LE &&
                     id < AV_CODEC_ID_ADPCM_IMA_QT) ||
                    id == AV_CODEC_ID_FLAC || id == AV_CODEC_ID_ALAC ||
                    id == AV_CODEC_ID_WAVPACK || id == AV_CODEC_ID_TTA;
    /* Ogg numbers its pages, and can hold one stream after the other, whose
     * numbers start again. */
    if (!strcmp(name, "ogg"))
        return -1;
    if (mp3 && (!strcmp(name, "mp3") || strstr(name, "mp4")))
        return (int64_t)MP3_PREROLL_SECS * r->rate;
    if (!mak_scan_exact_seek_format(name))
        return -1;
    if (lossless)
        return 0;
    if (!r->src.exact && mak_scan_exact_seek_codec(id))
        return (int64_t)INEXACT_PREROLL_SECS * r->rate;
    return -1;
}

static void forget_position(struct mak_reader *r, int64_t next)
{
    r->next = next;
    r->buf_n = 0;
    r->broken = r->draining = r->ended = r->changed = false;
}

/* Whether the address leads to a playlist of segments, or to a stream that
 * cannot seek. Reads its first bytes alone: to open it would load the first
 * segments, which starts a transcode. */
static bool is_stream(struct mak_reader *r)
{
    AVIOContext *pb = NULL;
    const AVInputFormat *format = NULL;
    AVDictionary *opts = NULL;
    AVIOInterruptCB cb = {stopped, r};
    if (!strstr(r->src.url, "://"))
        return false;
    av_dict_copy(&opts, r->src.net_opts, 0);
    av_dict_set(&opts, "rw_timeout", "5000000", 0);
    bool stream = false;
    if (avio_open2(&pb, r->src.url, AVIO_FLAG_READ, &cb, &opts) >= 0) {
        stream = !(pb->seekable & AVIO_SEEKABLE_NORMAL) ||
            (av_probe_input_buffer2(pb, &format, r->src.url, NULL, 0, 0) >= 0 &&
             (strstr(format->name, "hls") || strstr(format->name, "dash")));
    }
    avio_closep(&pb);
    av_dict_free(&opts);
    return stream;
}

/* Opens the source again, at its start. */
static enum mak_read_result open_source(struct mak_reader *r)
{
    close_source(r);
    forget_position(r, 0);
    r->fmt = avformat_alloc_context();
    if (!r->fmt)
        return MAK_READ_FAILED;
    r->fmt->interrupt_callback.callback = stopped;
    r->fmt->interrupt_callback.opaque = r;
#ifdef __EMSCRIPTEN__
    /* A reader can stay open unread, and a browser gives six connections to
     * a server (webio.c). */
    av_dict_set(&r->src.net_opts, "let_go", "1", 0);
#endif
    if (mak_scan_open_source(&r->fmt, r->src.url, r->src.fd,
                             r->src.net_opts) < 0 ||
        avformat_find_stream_info(r->fmt, NULL) < 0)
        return failure(r);
    /* The frame numbers of an MP3 damaged in the middle are not those of its
     * whole decode (patch_ffmpeg_quick_seek.py). */
    av_opt_set_int(r->fmt, "mak_frame_seek", 0, AV_OPT_SEARCH_CHILDREN);
    /* As the coordinator of the scan classifies it: a second reader of an
     * adaptive stream would start its transcode again, and what cannot seek
     * is not a whole file. */
    if (!mak_scan_is_file(r->fmt))
        return MAK_READ_UNSEEKABLE;
    r->stream = mak_scan_pick_stream(r->fmt, &r->src.track);
    if (r->stream < 0)
        return MAK_READ_FAILED;
    r->start_secs = r->fmt->start_time == AV_NOPTS_VALUE ? 0
                  : r->fmt->start_time / (double)AV_TIME_BASE;
    r->duration_secs = r->fmt->duration > 0
                     ? r->fmt->duration / (double)AV_TIME_BASE : 0;
    AVStream *st = r->fmt->streams[r->stream];
    for (unsigned i = 0; i < r->fmt->nb_streams; i++)
        r->fmt->streams[i]->discard = (int)i == r->stream ? AVDISCARD_DEFAULT
                                                          : AVDISCARD_ALL;
    r->dec = mak_scan_open_decoder(r->src.ac3drc, st->codecpar, st->time_base);
    return r->dec ? MAK_READ_OK : MAK_READ_FAILED;
}

/* ─── frames ─────────────────────────────────────────────────────── */

/* Converts the decoder's frame into the buffer. */
static bool convert_frame(struct mak_reader *r)
{
    const AVFrame *f = r->frame;
    if (!r->swr || r->swr_format != f->format) {
        swr_free(&r->swr);
        if (swr_alloc_set_opts2(&r->swr, &f->ch_layout, AV_SAMPLE_FMT_FLT,
                                r->rate, &f->ch_layout, f->format, r->rate,
                                0, NULL) < 0 || swr_init(r->swr) < 0)
            return false;
        r->swr_format = f->format;
    }
    size_t size = (size_t)f->nb_samples * r->channels * sizeof(float);
    if (size > r->buf_size) {
        av_free(r->buf);
        r->buf = av_malloc(size);
        r->buf_size = r->buf ? size : 0;
        if (!r->buf)
            return false;
    }
    return swr_convert(r->swr, (uint8_t *[]){(uint8_t *)r->buf}, f->nb_samples,
                       (const uint8_t **)f->extended_data,
                       f->nb_samples) == f->nb_samples;
}

/* Where the frame [r->frame] starts. False when nothing says it. */
static bool place_frame(struct mak_reader *r, int64_t *first)
{
    const AVFrame *f = r->frame;
    int64_t at = f->pts;
    if (at != AV_NOPTS_VALUE) {
        at = av_rescale_q(at, r->fmt->streams[r->stream]->time_base,
                          (AVRational){1, r->rate});
        if (!r->has_origin && r->next == 0) {
            r->origin = at;
            r->has_origin = true;
        }
    }
    bool known = at != AV_NOPTS_VALUE && r->has_origin;
    if (r->next < 0) {
        *first = at - r->origin;
        return known;
    }
    *first = r->next;
    /* Frames that did not decode left a hole as long as their timestamps
     * say, in whole frames: a coarse time base is off by some samples. */
    if (r->broken && known) {
        int64_t hole = at - r->origin - r->next;
        int64_t frames = (hole + f->nb_samples / 2) / f->nb_samples;
        if (frames > 0 && hole < (int64_t)MAX_HOLE_SECS * r->rate)
            *first = r->next + frames * f->nb_samples;
    }
    return true;
}

/* Decodes the next frame into the buffer. At the end of the audio [ended] is
 * set and the buffer is empty. */
static enum mak_read_result next_frame(struct mak_reader *r)
{
    r->buf_n = 0;
    while (!r->ended) {
        if (stopped(r))
            return MAK_READ_CANCELLED;
        int ret = avcodec_receive_frame(r->dec, r->frame);
        if (ret == 0) {
            const AVFrame *f = r->frame;
            if (f->nb_samples <= 0)
                continue;
            if (!r->rate) {
                r->rate = f->sample_rate;
                r->channels = f->ch_layout.nb_channels;
                if (r->rate <= 0 || r->channels <= 0)
                    return MAK_READ_FAILED;
            }
            if (f->sample_rate != r->rate ||
                f->ch_layout.nb_channels != r->channels) {
                r->ended = r->changed = true;
                break;
            }
            int64_t first;
            if (!place_frame(r, &first) || !convert_frame(r))
                return MAK_READ_FAILED;
            r->buf_first = first;
            r->buf_n = f->nb_samples;
            r->next = first + f->nb_samples;
            r->broken = false;
            return MAK_READ_OK;
        }
        if (ret == AVERROR_EOF || r->draining) {
            r->ended = true;
            break;
        }
        if (ret != AVERROR(EAGAIN))
            r->broken = true;
        ret = av_read_frame(r->fmt, r->pkt);
        if (ret < 0) {
            /* A connection that drops is not the end of the audio. */
            if (stopped(r) || (r->fmt->pb && r->fmt->pb->error < 0))
                return failure(r);
            r->draining = true;
            avcodec_send_packet(r->dec, NULL);
            continue;
        }
        if (r->pkt->stream_index == r->stream &&
            avcodec_send_packet(r->dec, r->pkt) < 0)
            r->broken = true;
        av_packet_unref(r->pkt);
    }
    return MAK_READ_OK;
}

/* ─── reads ──────────────────────────────────────────────────────── */

static void store_bin(struct mak_range *bin, int channels, int64_t samples,
                      int at, float *min, float *max, float *rms)
{
    for (int c = 0; c < channels; c++) {
        min[at * channels + c] = bin[c].min;
        max[at * channels + c] = bin[c].max;
        rms[at * channels + c] = sqrt(bin[c].sum / samples);
    }
    mak_range_clear(bin, channels);
}

enum mak_read_result mak_reader_open(struct mak_reader *r,
                                     struct mp_cancel *cancel)
{
    r->cancel = cancel;
    r->pkt = av_packet_alloc();
    r->frame = av_frame_alloc();
    enum mak_read_result res = !r->pkt || !r->frame ? MAK_READ_FAILED
        : r->src.unknown && r->src.fd < 0 && is_stream(r) ? MAK_READ_UNSEEKABLE
        : open_source(r);
    if (res == MAK_READ_OK)
        res = next_frame(r);
    if (res == MAK_READ_OK && !r->buf_n)
        res = MAK_READ_FAILED;   /* no audio in it */
    if (res == MAK_READ_OK)
        r->preroll = preroll_of(r);
    r->cancel = NULL;
    if (res != MAK_READ_OK) {
        /* Here and not with the last reference, which goes with the core
         * locked: an SMB server that does not answer holds its close. */
        r->failed = true;
        close_source(r);
    }
    return res;
}

struct mak_reader_info mak_reader_info(struct mak_reader *r)
{
    /* As demux_lavf.c takes it. */
    double start = r->src.track.start_secs;
    if (isnan(start))
        start = r->start_secs;
    return (struct mak_reader_info){
        .rate = r->rate,
        .channels = r->channels,
        .offset = r->origin - llround(start * r->rate),
        .seeks = r->preroll >= 0,
        .stream = r->stream,
        .duration = r->duration_secs,
    };
}

/* Seeks so that decoding on reaches [first] with the values it has in a
 * decode from the start. A seek that fails or lands late is tried again
 * further back, down to the start. */
static enum mak_read_result seek_before(struct mak_reader *r, int64_t first)
{
    const AVStream *st = r->fmt->streams[r->stream];
    for (int64_t back = r->preroll; first - back > 0; back = back * 4 + r->rate) {
        int64_t ts = av_rescale_q_rnd(first - back + r->origin,
                                      (AVRational){1, r->rate}, st->time_base,
                                      AV_ROUND_DOWN);
        if (av_seek_frame(r->fmt, r->stream, ts, AVSEEK_FLAG_BACKWARD) >= 0) {
            avcodec_flush_buffers(r->dec);
            forget_position(r, -1);
            enum mak_read_result res = next_frame(r);
            if (res == MAK_READ_CANCELLED)
                return res;
            if (res == MAK_READ_OK && r->buf_n && r->buf_first <= first - back)
                return MAK_READ_OK;
        }
        if (stopped(r))
            return MAK_READ_CANCELLED;
    }
    return open_source(r);
}

/* Brings the decoder to where decoding on reaches [first]. */
static enum mak_read_result go_to(struct mak_reader *r, int64_t first)
{
    if (!r->dec) {
        enum mak_read_result res = open_source(r);
        if (res != MAK_READ_OK)
            return res;
    }
    bool ahead = r->next >= 0 && first >= (r->buf_n ? r->buf_first : r->next);
    if (r->preroll < 0)
        return ahead ? MAK_READ_OK : open_source(r);
    if (ahead && (r->ended || first - r->next <
                                  (int64_t)DECODE_ON_SECS * r->rate))
        return MAK_READ_OK;
    return seek_before(r, first);
}

enum mak_read_result mak_reader_read(struct mak_reader *r, int64_t first,
                                     int64_t count, struct mp_cancel *cancel,
                                     float *out, int64_t *got, int64_t *silent,
                                     bool *end)
{
    *got = *silent = 0;
    *end = false;
    if (r->levels)
        return MAK_READ_MISUSED;
    r->cancel = cancel;
    memset(out, 0, (size_t)count * r->channels * sizeof(float));
    enum mak_read_result res = go_to(r, first);
    int64_t at = first;
    while (res == MAK_READ_OK && at < first + count) {
        int64_t stop = r->buf_first + r->buf_n;
        if (!r->buf_n || stop <= at) {
            if (r->ended)
                break;
            res = next_frame(r);
            continue;
        }
        if (r->buf_first > at) {
            int64_t hole = MPMIN(r->buf_first, first + count) - at;
            *silent += hole;
            at += hole;
            continue;
        }
        int64_t n = MPMIN(stop, first + count) - at;
        memcpy(out + (at - first) * r->channels,
               r->buf + (at - r->buf_first) * r->channels,
               (size_t)n * r->channels * sizeof(float));
        at += n;
    }
    /* A read of all it asked for ends the track too, when no frame follows.
     * What fails there fails the next read, not this one. */
    enum mak_read_result after = res;
    while (after == MAK_READ_OK && !r->ended && r->buf_first + r->buf_n <= at)
        after = next_frame(r);
    /* Where it stopped is not known: the next read starts again. */
    if (after != MAK_READ_OK)
        forget_position(r, -1);
    *got = at - first;
    *end = after == MAK_READ_OK && r->ended && r->buf_first + r->buf_n <= at;
    r->cancel = NULL;
    return res;
}

enum mak_read_result mak_reader_bins(struct mak_reader *r, int64_t first,
                                     int64_t per_bin, int bins,
                                     struct mp_cancel *cancel, float *min,
                                     float *max, float *rms, int *got)
{
    *got = 0;
    if (r->levels)
        return MAK_READ_MISUSED;
    int ch = r->channels;
    struct mak_range *bin = calloc(ch, sizeof(*bin));
    if (!bin)
        return MAK_READ_FAILED;
    r->cancel = cancel;
    enum mak_read_result res = go_to(r, first);
    int64_t at = first, last = first + bins * per_bin;
    mak_range_clear(bin, ch);
    while (res == MAK_READ_OK && at < last) {
        int64_t stop = r->buf_first + r->buf_n;
        if (!r->buf_n || stop <= at) {
            if (r->ended)
                break;
            res = next_frame(r);
            continue;
        }
        bool hole = r->buf_first > at;
        int64_t bin_end = first + (*got + 1) * per_bin;
        int64_t n = MPMIN(hole ? r->buf_first : stop, bin_end) - at;
        mak_range_add(bin, ch,
                      hole ? NULL : r->buf + (at - r->buf_first) * ch, n);
        at += n;
        if (at == bin_end) {
            store_bin(bin, ch, per_bin, *got, min, max, rms);
            ++*got;
        }
    }
    int64_t rest = at - first - *got * per_bin;
    if (res == MAK_READ_OK && rest > 0) {
        store_bin(bin, ch, rest, *got, min, max, rms);
        ++*got;
    }
    if (res != MAK_READ_OK)
        forget_position(r, -1);
    free(bin);
    r->cancel = NULL;
    return res;
}

/* ─── the measure ────────────────────────────────────────────────── */

/* Feeds the frame in the buffer: its samples, and the frame itself, which the
 * meter converts on its own. */
static bool measure_frame(struct mak_reader *r)
{
    struct mak_levels *l = r->levels;
    if (r->buf_first > l->total &&
        !mak_levels_add(l, NULL, r->buf_first - l->total))
        return false;
#if MAK_READER_LOUDNESS
    if (r->meter)
        mak_loud_worker_feed(r->meter, r->frame, r->buf_first);
#endif
    return mak_levels_add(l, r->buf, r->buf_n);
}

static void begin_meter(struct mak_reader *r)
{
#if MAK_READER_LOUDNESS
    AVCodecParameters *par = avcodec_parameters_alloc();
    if (par && avcodec_parameters_from_context(par, r->dec) >= 0 &&
        av_channel_layout_copy(&par->ch_layout, &r->frame->ch_layout) >= 0) {
        par->format = r->frame->format;
        /* A second at first: it goes on to the end of the audio. */
        r->meter = mak_loud_worker_create(par, r->rate, 0, r->rate, r->rate);
        mak_loud_worker_open_end(r->meter);
    }
    avcodec_parameters_free(&par);
#endif
}

static void end_meter(struct mak_reader *r)
{
#if MAK_READER_LOUDNESS
    struct mak_loud_slice slice;
    /* The loudness of a part is not that of the track. */
    bool cannot = r->changed || mak_loud_worker_miss(r->meter) ==
                                MAK_LOUD_MISS_UNAVAILABLE;
    if (cannot) {
        mak_loud_worker_destroy(r->meter);
        r->loud.state = MAK_LOUD_UNAVAILABLE;
    } else if (r->meter && mak_loud_worker_finish(r->meter, &slice)) {
        mak_loudness_merge(&slice, 1, r->rate, &r->loud);
    }
    r->meter = NULL;
#endif
}

enum mak_read_result mak_reader_measure(struct mak_reader *r, int64_t until,
                                        double secs, bool loudness,
                                        struct mp_cancel *cancel)
{
    enum mak_read_result res = r->spent ? MAK_READ_FAILED : MAK_READ_OK;
    r->cancel = cancel;
    if (res == MAK_READ_OK && !r->levels) {
        /* The first frame is in the buffer already, unless it was read. */
        if (!r->dec || r->next < 0 || !r->buf_n || r->buf_first != 0) {
            res = open_source(r);
            if (res == MAK_READ_OK)
                res = next_frame(r);
        }
        if (res == MAK_READ_OK) {
            r->levels = mak_levels_new(r->rate, r->channels);
            if (!r->levels)
                res = MAK_READ_FAILED;
            else if (loudness)
                begin_meter(r);
        }
    }
    int64_t deadline = mp_time_ns() + (int64_t)(secs * 1e9);
    while (res == MAK_READ_OK && !r->levels->ended) {
        if (r->buf_n) {
            if (!measure_frame(r))
                res = MAK_READ_FAILED;
            r->buf_n = 0;
        } else if (r->ended) {
            if (!mak_levels_end(r->levels))
                res = MAK_READ_FAILED;
            end_meter(r);
        }
        if (res != MAK_READ_OK || r->levels->total >= until ||
            mp_time_ns() >= deadline)
            break;
        if (!r->ended)
            res = next_frame(r);
    }
    /* A measure with a part missing is none, and the frame an abort cut may
     * be lost: this reader measures no more. */
    if (res != MAK_READ_OK)
        r->spent = true;
    r->cancel = NULL;
    return res;
}

const struct mak_levels *mak_reader_levels(struct mak_reader *r)
{
    return r->levels;
}

struct mak_loud mak_reader_loudness(struct mak_reader *r)
{
    return r->loud;
}

void mak_readers_close(struct mpv_global *global, uint64_t entry)
{
    struct mak_core *core = global->mak_core;
    for (int i = 0; i < MAK_READERS; i++) {
        struct mak_reader_slot *s = &core->readers[i];
        if (!s->reader || (entry && s->entry != entry))
            continue;
        mak_reader_close(s->reader);
        mak_reader_unref(s->reader);
        *s = (struct mak_reader_slot){0};
    }
}
