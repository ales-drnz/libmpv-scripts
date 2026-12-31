/* MAK_TRACK_READER_PATCH_V5 ─── where a reader takes the packets of a track.
 *
 * It is the cache of the player's demuxer (demux/mak_cursor.h), while the
 * download goes on from the start, and the file opened again when that does
 * not have the packets: both give the same ones, in the same order.
 *
 * The packets come in the order of the track, from its start, or from where
 * a seek lands. The source knows nothing of samples: mak_reader.c decodes
 * and counts them.
 *
 * One thread at a time uses it. */
#ifndef MP_AUDIO_MAK_SOURCE_H_
#define MP_AUDIO_MAK_SOURCE_H_

#include <stdbool.h>
#include <stdint.h>

#include <libavcodec/packet.h>
#include <libavutil/rational.h>

#include "audio/mak_scan.h"

struct AVCodecParameters;
struct AVDictionary;

enum mak_read_result {
    MAK_READ_OK,
    MAK_READ_CANCELLED,   /* its command was aborted, or the reader closed */
    MAK_READ_FAILED,      /* the source cannot be opened or read */
    MAK_READ_UNSEEKABLE,  /* a live source, or a stream that is not in the cache */
    MAK_READ_MISUSED,     /* a read of a reader that measures */
    MAK_READ_PENDING,     /* the player did not download it yet: nothing is
                           * lost, and the same call goes on later */
    MAK_READ_NOT_KEPT,    /* the cache of the player does not have it, and
                           * the source is never opened twice */
    MAK_READ_MOVED,       /* the source is the file from here on: see
                           * mak_source_next */
};

/* What a source reads: the cache of the player, the file opened again, or the
 * one and then the other. It owns every pointer
 * and [fd]. */
struct mak_source_spec {
    /* The cache, or NULL, and what its demuxer says of the track. */
    struct mak_cursor        *cursor;
    struct AVCodecParameters *par;
    AVRational                time_base;
    char                     *format;     /* malloc'ed */
    double                    duration;
    /* The file: NULL for a stream, which is read from the cache alone. */
    char                 *url;       /* malloc'ed */
    int                   fd;        /* a duplicate for fd://N, or -1 */
    struct AVDictionary  *net_opts;
    /* start_secs NAN: the start the file itself gives. */
    struct mak_scan_track track;
    /* A radio, or a stream on the air: read from what the cache has of it. */
    bool                  live;
    /* An entry the player has not opened: nothing said yet that it is a
     * file, and an adaptive stream is refused before its segments load. */
    bool                  unknown;
};

void mak_source_spec_free(struct mak_source_spec *spec);

/* Of the track, while the source is open. */
struct mak_source_info {
    const struct AVCodecParameters *par;
    AVRational  time_base;
    const char *format;     /* the name FFmpeg gives the container */
    int         stream;     /* the index FFmpeg gives the audio track */
    double      start;      /* the file's own, in seconds */
    double      duration;   /* what the file says, in seconds, or 0 */
};

struct mak_source;

/* A closed source, or NULL: then [spec] was freed. [stopped] says whether to
 * give up a read, on the thread that reads. */
struct mak_source *mak_source_new(struct mak_source_spec spec,
                                  int (*stopped)(void *), void *opaque);
void mak_source_free(struct mak_source *s);

/* Opens it, or opens it again, at the start of the track. */
enum mak_read_result mak_source_open(struct mak_source *s);
/* Lets go of what it holds open. mak_source_open begins again. */
void mak_source_close(struct mak_source *s);
bool mak_source_is_open(struct mak_source *s);
struct mak_source_info mak_source_info(struct mak_source *s);

/* The next packet of the track into [pkt], or [end] after the last one.
 * MAK_READ_MOVED when the cache has it no more and the file does: the source
 * is closed, and opens the file from then on. */
enum mak_read_result mak_source_next(struct mak_source *s, AVPacket *pkt,
                                     bool *end);
/* The next packet is one at [ts], in the time base of the track, or before.
 * [found] false when it does not seek there. MAK_READ_MOVED as above. */
enum mak_read_result mak_source_seek(struct mak_source *s, int64_t ts,
                                     bool *found);

bool mak_source_live(struct mak_source *s);
/* Whether the first packet is not the first one of the connection: a decoder
 * that starts there lacks what came before. Known with the first packet. */
bool mak_source_mid(struct mak_source *s);
/* The packet given last begins another format. */
void mak_source_changed(struct mak_source *s);

/* The packet the last seek went to: how many of the track come before it, and
 * how long after the first one its timestamp is, in the time base of the
 * track. The two do not agree in a file joined from several without encoding
 * it again, and in one whose timestamps were rounded. False when the number is
 * not known, as in a fragmented file. */
bool mak_source_place(struct mak_source *s, int64_t *nth, int64_t *elapsed);

/* What can be read without a wait, from any thread: up to the timestamp [end]
 * in seconds, which is that of the end of the track with [ended]. False for a
 * file, and before the first packet. */
struct mak_source_reach {
    double end;
    int64_t skip;     /* the samples before [end] that are no audio */
    bool   ended;     /* the end of the track is there */
    bool   growing;   /* more comes */
};
bool mak_source_reach(struct mak_source *s, struct mak_source_reach *reach);

#endif
