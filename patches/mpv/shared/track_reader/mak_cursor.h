/* MAK_TRACK_READER_PATCH_V5 ─── reads the packets of a track from the cache of
 * its demuxer, for an analysis that decodes on its own.
 *
 * A cursor gives the packets of one stream, in order, from the first one of
 * the track to the end of the first stretch: a stretch is what the demuxer
 * read without a seek and without losing a segment. What comes after is not
 * known to follow it, whatever its timestamps say: a transcode that started
 * again can repeat or skip a part of a second, with timestamps that look
 * continuous. The number of the stretch is on each packet (mak_run).
 *
 * It holds no packet back: the cache drops what it wants, and a cursor whose
 * next packet went says so. It never waits, and takes the lock of the
 * demuxer for a batch of packets at a time.
 *
 * One thread at a time reads a cursor. The demuxer can go at any time. */
#ifndef MP_DEMUX_MAK_CURSOR_H_
#define MP_DEMUX_MAK_CURSOR_H_

#include <stdbool.h>

struct demuxer;
struct demux_packet;
struct sh_stream;

struct mak_cursor;

/* What follows the packets a cursor gave. */
enum mak_cursor_next {
    MAK_CURSOR_MORE,     /* packets that are there already */
    MAK_CURSOR_PENDING,  /* the download goes on */
    MAK_CURSOR_IDLE,     /* it stopped, ahead of the playback */
    MAK_CURSOR_END,      /* the end of the track */
    MAK_CURSOR_LOST,     /* nothing that is known to follow, for good: a
                          * segment that did not come too */
    MAK_CURSOR_FAILED,   /* the download stopped on an error */
};

/* A cursor at the start of the track of [sh], or NULL when the cache cannot
 * give it: switched off, on disk, a timeline. With the core locked.
 *
 * A [live] stream has no start: its cursor begins at the first packet the
 * cache has of the stretch the download is in. A jump of the timestamps ends
 * a stretch too. */
struct mak_cursor *mak_cursor_new(struct demuxer *demuxer,
                                  struct sh_stream *sh, bool live);
void mak_cursor_free(struct mak_cursor *c);

/* Whether a live cursor began after the first packet of its connection. Once
 * it gave one. */
bool mak_cursor_mid(struct mak_cursor *c);
/* The format changes [after] packets before the last one taken: a live cursor
 * made from now on begins there. */
void mak_cursor_changed(struct mak_cursor *c, int after);

/* Back to the start of the track. */
void mak_cursor_restart(struct mak_cursor *c);
/* To the last packet that starts at [pts] or before, which has [nth] others
 * of the track before it. False when the cache
 * does not hold it, or begins after it; then the cursor stays. */
bool mak_cursor_seek(struct mak_cursor *c, double pts, int64_t *nth);

/* Up to [max] packets into [out], which the caller frees, and what follows
 * them. */
int mak_cursor_take(struct mak_cursor *c, struct demux_packet **out, int max,
                    enum mak_cursor_next *next);

/* How far the first stretch goes: the timestamp its last packet starts at in
 * [start] and ends at in [end], the samples the decoder leaves out after the
 * first packet and at the end, and what follows. False before the first
 * packet. From any thread. */
bool mak_cursor_reach(struct mak_cursor *c, double *start, double *end,
                      int64_t *skip, enum mak_cursor_next *next);

#endif
