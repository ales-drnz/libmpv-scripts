/* MAK_TRACK_READER_PATCH_V3 ─── where a reader takes the packets of a track.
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
    MAK_READ_UNSEEKABLE,  /* a live or adaptive source, never opened twice */
    MAK_READ_MISUSED,     /* a read of a reader that measures */
};

/* What a source opens. It owns [url], [fd] and [net_opts]. */
struct mak_source_spec {
    char                 *url;       /* malloc'ed */
    int                   fd;        /* a duplicate for fd://N, or -1 */
    struct AVDictionary  *net_opts;
    /* start_secs NAN: the start the file itself gives. */
    struct mak_scan_track track;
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

/* The next packet of the track into [pkt], or [end] after the last one. */
enum mak_read_result mak_source_next(struct mak_source *s, AVPacket *pkt,
                                     bool *end);
/* The next packet is one at [ts], in the time base of the track, or before.
 * False when it does not seek. */
bool mak_source_seek(struct mak_source *s, int64_t ts);

#endif
