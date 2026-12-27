/* MAK_TRACK_READER_PATCH_V1 ─── exact reads of the samples of a track.
 *
 * Sample N is the N-th that comes out of a decode of the whole file from its
 * start, without the delay and the padding of the encoder. A reader opens
 * the source once and stays open between two reads, so that one read after
 * the other decodes the file once.
 *
 * Lossless formats and MP3 are read with a seek, where the time base of the
 * file tells one sample from the next. Every other format is decoded from
 * its start: a seek gives AAC and AC-3 other values, whose decoders draw the
 * noise they fill in from a generator that runs from the first frame. To go
 * back in those the source is opened again, since a flush keeps the state of
 * that generator. A reader that is not [exact] seeks in more formats: its
 * values may differ from those of a decode from the start, never their
 * position.
 *
 * A frame that does not decode reads as silence, and the ones after it keep
 * their place. Bytes a demuxer skips without a trace, as in a bare MP3 whose
 * frame header is damaged, count for nothing: the player loses them too.
 *
 * One thread at a time reads. The core thread closes a reader at any time:
 * a read in progress stops at its next check, and the last reference frees
 * it. */
#ifndef MP_AUDIO_MAK_READER_H_
#define MP_AUDIO_MAK_READER_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "audio/mak_scan.h"

struct AVDictionary;
struct mpv_global;
struct mp_cancel;

enum mak_read_result {
    MAK_READ_OK,
    MAK_READ_CANCELLED,   /* its command was aborted, or the reader closed */
    MAK_READ_FAILED,      /* the source cannot be opened or read */
    MAK_READ_UNSEEKABLE,  /* a live or adaptive source, never opened twice */
};

/* What a reader opens. It owns [url], [fd] and [net_opts]. */
struct mak_reader_source {
    char                 *url;       /* malloc'ed */
    int                   fd;        /* a duplicate for fd://N, or -1 */
    struct AVDictionary  *net_opts;
    struct mak_scan_track track;
    float                 ac3drc;
    bool                  exact;
};

struct mak_reader;

/* A closed reader with one reference, or NULL: then [src] was freed. */
struct mak_reader *mak_reader_new(struct mak_reader_source src);
struct mak_reader *mak_reader_ref(struct mak_reader *r);
void mak_reader_unref(struct mak_reader *r);
/* Stops a read in progress, and every later one. */
void mak_reader_close(struct mak_reader *r);
bool mak_reader_closed(struct mak_reader *r);

/* Opens the source and decodes its first frame, which tells the format. */
enum mak_read_result mak_reader_open(struct mak_reader *r,
                                     struct mp_cancel *cancel);

/* What an open reader reads. */
struct mak_reader_info {
    int     rate, channels;
    /* Playback time of sample N, in samples: N + offset. */
    int64_t offset;
    bool    seeks;      /* a read far ahead or back does not decode it all */
};
struct mak_reader_info mak_reader_info(struct mak_reader *r);

/* Reads [count] samples from [first] into [out], interleaved. [got] is less
 * than [count] at the end of the audio alone, then [end] is set: also where
 * the rate or the channels change. A frame that does not decode reads as
 * silence of its length, counted in [silent]. */
enum mak_read_result mak_reader_read(struct mak_reader *r, int64_t first,
                                     int64_t count, struct mp_cancel *cancel,
                                     float *out, int64_t *got, int64_t *silent,
                                     bool *end);

/* Closes the readers of a player, whose file goes. With the core locked. */
void mak_readers_close(struct mpv_global *global);

#endif
