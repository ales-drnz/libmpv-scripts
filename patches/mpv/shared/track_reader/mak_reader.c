/* MAK_TRACK_READER_PATCH_V5 ─── exact reads of the samples of a track.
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

/* What a decoder that starts in the middle of a live stream gives before this
 * is left out. */
#define LIVE_LEAD_SECS 1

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
    float ac3drc;
    bool  exact;

    struct mak_source *from;
    AVCodecContext  *dec;
    SwrContext      *swr;
    AVPacket        *pkt;
    AVFrame         *frame;

    /* Of the first frame, for good. */
    int     rate, channels;
    int64_t origin;       /* the timestamp of sample 0, in samples */
    bool    has_origin;
    int64_t lead;         /* the samples before the first one that is given:
                           * those of the functions below count from there,
                           * all others from the first decoded */
    int64_t preroll;      /* of a seek, in samples; -1: from the start, as
                           * before mak_reader_open knows */
    int     frame_size;   /* the longest one so far */

    enum AVSampleFormat swr_format;
    int64_t next;         /* the sample the next frame starts with; -1 after
                           * a seek, when its timestamp says */
    bool    misplaced;    /* the timestamp of the last seek is not where the
                           * packets before it end */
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

    struct mak_reader_info info;   /* from the open */
    _Atomic int64_t total;         /* of the track, 0 before its end */
};

/* ─── lifetime ───────────────────────────────────────────────────── */

/* Whether the thread that reads must stop: also for a process that exits
 * without destroying its cores, which waits for it (mak_scan.c). */
static int stopped(void *opaque)
{
    struct mak_reader *r = opaque;
    return atomic_load(&r->closed) || r->failed || atomic_load(&mak_analysis_exiting) ||
           (r->cancel && mp_cancel_test(r->cancel));
}

struct mak_reader *mak_reader_new(struct mak_reader_source src)
{
    struct mak_reader *r = calloc(1, sizeof(*r));
    if (!r) {
        mak_source_spec_free(&src.from);
        return NULL;
    }
    atomic_store(&r->refs, 1);
    r->ac3drc = src.ac3drc;
    r->exact = src.exact;
    r->preroll = -1;
    r->from = mak_source_new(src.from, stopped, r);
    if (!r->from) {
        free(r);
        return NULL;
    }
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
    mak_source_close(r->from);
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
    mak_source_free(r->from);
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

/* ─── the source ─────────────────────────────────────────────────── */

static bool is_lossless(struct mak_reader *r)
{
    enum AVCodecID id = mak_source_info(r->from).par->codec_id;
    return (id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT) ||
           id == AV_CODEC_ID_FLAC || id == AV_CODEC_ID_ALAC ||
           id == AV_CODEC_ID_WAVPACK || id == AV_CODEC_ID_TTA;
}

/* Whether a seek in a live stream is placed by its packets, a frame each: the
 * clock of an MPEG-TS does not tell one sample from the next. */
static bool counts_packets(struct mak_reader *r)
{
    enum AVCodecID id = mak_source_info(r->from).par->codec_id;
    return mak_source_live(r->from) && !r->exact &&
           (id == AV_CODEC_ID_AAC || id == AV_CODEC_ID_AC3 ||
            id == AV_CODEC_ID_EAC3);
}

/* The samples a seek must land before the first one wanted, or -1 for a
 * source to decode from its start: every one not known to be exact. */
static int64_t preroll_of(struct mak_reader *r)
{
    struct mak_source_info info = mak_source_info(r->from);
    const char *name = info.format;
    enum AVCodecID id = info.par->codec_id;
    if (r->has_origin && counts_packets(r))
        return (int64_t)INEXACT_PREROLL_SECS * r->rate;
    /* A time base that tells one sample from the next: not that of Matroska,
     * in milliseconds. */
    int64_t ticks = (int64_t)r->rate * info.time_base.num;
    if (!r->has_origin || ticks <= 0 || info.time_base.den % ticks)
        return -1;
    bool mp3 = id == AV_CODEC_ID_MP3;
    /* Ogg numbers its pages, and can hold one stream after the other, whose
     * numbers start again. */
    if (!strcmp(name, "ogg"))
        return -1;
    if (mp3 && (!strcmp(name, "mp3") || strstr(name, "mp4")))
        return (int64_t)MP3_PREROLL_SECS * r->rate;
    if (!mak_scan_exact_seek_format(name))
        return -1;
    if (is_lossless(r))
        return 0;
    if (!r->exact && mak_scan_exact_seek_codec(id))
        return (int64_t)INEXACT_PREROLL_SECS * r->rate;
    return -1;
}

static void forget_position(struct mak_reader *r, int64_t next)
{
    r->next = next;
    r->buf_n = 0;
    r->misplaced = r->broken = r->draining = r->ended = r->changed = false;
}

/* Opens the source again, at its start. */
static enum mak_read_result open_source(struct mak_reader *r)
{
    close_source(r);
    forget_position(r, 0);
    enum mak_read_result res = mak_source_open(r->from);
    if (res != MAK_READ_OK)
        return res;
    struct mak_source_info info = mak_source_info(r->from);
    r->dec = mak_scan_open_decoder(r->ac3drc, info.par, info.time_base);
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

/* How much longer the packets of an MP4 before the one of the last seek are
 * than the timestamps say, in samples: each of them is a whole frame. Without
 * a count [misplaced] is set for who needs to know. */
static int64_t seek_lead(struct mak_reader *r)
{
    struct mak_source_info info = mak_source_info(r->from);
    enum AVCodecID id = info.par->codec_id;
    bool checked = id == AV_CODEC_ID_MP3 || id == AV_CODEC_ID_FLAC ||
                   id == AV_CODEC_ID_ALAC;
    if (!strstr(info.format, "mp4") || (!checked && id != AV_CODEC_ID_AAC))
        return 0;
    int64_t nth, elapsed, lead = 0;
    bool counted = mak_source_place(r->from, &nth, &elapsed);
    if (counted)
        lead = nth * r->frame_size - av_rescale_q(elapsed, info.time_base,
                                                  (AVRational){1, r->rate});
    if (!checked)
        return lead;
    /* A FLAC block can be short, and the count is wrong then. */
    r->misplaced = !counted || lead;
    return 0;
}

/* Where the frame [r->frame] starts. False when nothing says it. */
static bool place_frame(struct mak_reader *r, int64_t *first)
{
    const AVFrame *f = r->frame;
    int64_t at = f->pts;
    if (at != AV_NOPTS_VALUE) {
        at = av_rescale_q(at, mak_source_info(r->from).time_base,
                          (AVRational){1, r->rate});
        if (!r->has_origin && r->next == 0) {
            r->origin = at;
            r->has_origin = true;
        }
    }
    bool known = at != AV_NOPTS_VALUE && r->has_origin;
    if (r->next < 0 && counts_packets(r)) {
        int64_t nth, elapsed;
        r->misplaced = !known || r->broken ||
                       !mak_source_place(r->from, &nth, &elapsed) ||
                       llabs(nth * r->frame_size - (at - r->origin)) > r->frame_size;
        *first = r->misplaced ? 0 : nth * r->frame_size;
        return true;
    }
    if (r->next < 0) {
        *first = at - r->origin + seek_lead(r);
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
static enum mak_read_result decode_frame(struct mak_reader *r)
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
                mak_source_changed(r->from);
                break;
            }
            r->frame_size = MPMAX(r->frame_size, f->nb_samples);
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
        bool end;
        enum mak_read_result res = mak_source_next(r->from, r->pkt, &end);
        if (res != MAK_READ_OK)
            return res;
        if (end) {
            r->draining = true;
            avcodec_send_packet(r->dec, NULL);
            continue;
        }
        if (avcodec_send_packet(r->dec, r->pkt) < 0)
            r->broken = true;
        av_packet_unref(r->pkt);
    }
    if (r->next > 0)
        atomic_store(&r->total, r->next);
    return MAK_READ_OK;
}

static enum mak_read_result go_to(struct mak_reader *r, int64_t first);

/* decode_frame, which goes on in the file from the sample it is at when the
 * cache of the player has no more. */
static enum mak_read_result next_frame(struct mak_reader *r)
{
    int64_t at = r->next;
    enum mak_read_result res = decode_frame(r);
    if (res != MAK_READ_MOVED || at < 0)
        return res;
    res = go_to(r, at);
    /* The frames before it, the one of a seek first. */
    while (res == MAK_READ_OK && !r->ended && r->buf_first + r->buf_n <= at)
        res = decode_frame(r);
    return res;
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

static struct mak_reader_info read_info(struct mak_reader *r)
{
    /* As demux_lavf.c takes it. */
    struct mak_source_info info = mak_source_info(r->from);
    return (struct mak_reader_info){
        .rate = r->rate,
        .channels = r->channels,
        .offset = r->origin + r->lead - llround(info.start * r->rate),
        .seeks = r->preroll >= 0,
        .stream = info.stream,
        .duration = info.duration,
    };
}

/* next_frame, which waits for the download. */
static enum mak_read_result wait_frame(struct mak_reader *r)
{
    enum mak_read_result res = next_frame(r);
    while (res == MAK_READ_PENDING && !stopped(r)) {
        mp_cancel_wait(r->cancel, 0.02);
        res = next_frame(r);
    }
    return res;
}

/* Goes past what the decoder lacks the start of. */
static enum mak_read_result skip_lead(struct mak_reader *r)
{
    enum mak_read_result res = MAK_READ_OK;
    if (!mak_source_mid(r->from) || is_lossless(r))
        return res;
    while (res == MAK_READ_OK && r->buf_n &&
           r->buf_first < (int64_t)LIVE_LEAD_SECS * r->rate)
        res = wait_frame(r);
    r->lead = r->buf_n ? r->buf_first : 0;
    return res;
}

enum mak_read_result mak_reader_open(struct mak_reader *r,
                                     struct mp_cancel *cancel)
{
    r->cancel = cancel;
    r->pkt = av_packet_alloc();
    r->frame = av_frame_alloc();
    enum mak_read_result res = !r->pkt || !r->frame ? MAK_READ_FAILED
        : open_source(r);
    /* The player opened it, and its first packets are on their way. */
    if (res == MAK_READ_OK)
        res = wait_frame(r);
    if (res == MAK_READ_OK && r->buf_n)
        res = skip_lead(r);
    if (res == MAK_READ_OK && !r->buf_n)
        res = MAK_READ_FAILED;   /* no audio in it */
    if (res == MAK_READ_OK) {
        r->preroll = preroll_of(r);
        r->info = read_info(r);
        /* What is in the cache is walked here, with the core unlocked. */
        int64_t samples;
        mak_reader_growth(r, &samples);
    }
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
    return r->info;
}

bool mak_reader_growth(struct mak_reader *r, int64_t *samples)
{
    struct mak_source_reach reach;
    /* Counted by a decode to the end. */
    *samples = atomic_load(&r->total);
    if (*samples) {
        *samples -= r->lead;
        return false;
    }
    if (!mak_source_reach(r->from, &reach)) {
        *samples = llround(r->info.duration * r->rate);
        return false;
    }
    *samples = MPMAX(llround(reach.end * r->rate) - reach.skip - r->origin -
                     r->lead, 0);
    return reach.growing;
}

/* Seeks so that decoding on reaches [first] with the values it has in a
 * decode from the start. A seek that fails or lands late is tried again
 * further back, down to the start. */
static enum mak_read_result seek_before(struct mak_reader *r, int64_t first)
{
    int64_t back = r->preroll;
    while (first - back > 0) {
        AVRational tb = mak_source_info(r->from).time_base;
        int64_t ts = av_rescale_q_rnd(first - back + r->origin,
                                      (AVRational){1, r->rate}, tb,
                                      AV_ROUND_DOWN);
        bool found;
        enum mak_read_result res = mak_source_seek(r->from, ts, &found);
        if (found) {
            avcodec_flush_buffers(r->dec);
            forget_position(r, -1);
            res = decode_frame(r);
            if (res == MAK_READ_CANCELLED || res == MAK_READ_PENDING)
                return res;
            if (r->misplaced) {
                r->preroll = -1;   /* nothing else says where a seek goes */
                break;
            }
            if (res == MAK_READ_OK && r->buf_n && r->buf_first <= first - back)
                return MAK_READ_OK;
        }
        if (stopped(r))
            return MAK_READ_CANCELLED;
        /* From the cache to the file: the same seek, there. */
        if (res == MAK_READ_MOVED) {
            res = open_source(r);
            if (res != MAK_READ_OK)
                return res;
            continue;
        }
        back = back * 4 + r->rate;
    }
    return open_source(r);
}

/* Brings the decoder to where decoding on reaches [first]. */
static enum mak_read_result go_to(struct mak_reader *r, int64_t first)
{
    if (!r->dec || !mak_source_is_open(r->from)) {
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
    first += r->lead;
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
    /* Where it stopped is not known: the next read starts again. One that is
     * short of the download goes on from there. */
    if (after != MAK_READ_OK && after != MAK_READ_PENDING)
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
    first += r->lead;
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
    if (res != MAK_READ_OK && res != MAK_READ_PENDING)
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
    int64_t first = r->buf_first - r->lead;
    if (first > l->total && !mak_levels_add(l, NULL, first - l->total))
        return false;
#if MAK_READER_LOUDNESS
    if (r->meter)
        mak_loud_worker_feed(r->meter, r->frame, first);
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
        if (!r->dec || r->next < 0 || !r->buf_n || r->buf_first != r->lead) {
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
        if (r->buf_n && r->buf_first < r->lead) {
            r->buf_n = 0;
        } else if (r->buf_n) {
            /* From the cache to the file, between two frames of the same
             * track: another one starts elsewhere. */
            if (r->buf_first - r->lead < r->levels->total || !measure_frame(r))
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
    if (res != MAK_READ_OK && res != MAK_READ_PENDING)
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
