/* MAK_TAP_PATCH_V7 ─── the rings of the per-filter tap and what its parts
 * share: mak_tap.c (the slots and the writer), mak_tap_convert.c (samples to
 * Float32, and the fold of the waveform) and mak_tap_read.c (the reader). Not
 * an API: only these include it. */
#ifndef MP_AUDIO_MAK_TAP_INTERNAL_H_
#define MP_AUDIO_MAK_TAP_INTERNAL_H_

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mpv_talloc.h"
#include <mpv/client.h>

#include "audio/aframe.h"
#include "audio/format.h"
#include "audio/mak_core.h"
#include "audio/mak_tap.h"
#include "osdep/threads.h"

/* Format-adaptive ring sizing.
 *
 * The ring is allocated dynamically at format-detection time
 * (see mak_tap_write) so a 44.1 kHz mono stream and a 384 kHz
 * 5.1 stream both get a buffer that covers the same number of
 * SECONDS of audio rather than the same number of bytes. The
 * audio thread allocates only when the format changes (rare,
 * about as often as a file load), never in the per-frame hot
 * path.
 *
 * TAP_BUFFER_SECONDS — target coverage in seconds. 3.0 s
 *   covers mpv's observed ~1.2 s chain pre-buffer with a 2.5×
 *   safety margin.
 *
 * TAP_MAX_RING_BYTES — per-ring memory cap. 16 MB is enough for
 *   3 s at 384 kHz stereo float (12 MB) but caps the worst case
 *   at 384 kHz 7.1 (1 s coverage) and 768 kHz 7.1 (520 ms). Total
 *   worst case if every slot were active: 8 slots × 2 sides ×
 *   16 MB = 256 MB. Typical case (1 pro window, 48 kHz stereo):
 *   ~2.3 MB total.
 *
 * When the requested PTS-aligned read falls outside the ring's
 * coverage (only possible at the cap, on extreme hi-res), the
 * reader degrades gracefully to "latest available window" rather
 * than freezing on a stale slice. */
#define TAP_BUFFER_SECONDS  3.0
#define TAP_MAX_RING_BYTES  (16 * 1024 * 1024)
#define TAP_MAX_CHANNELS    8
/* Scratch space for one frame conversion to interleaved Float32 — */
/* must fit the largest frame the chain may produce. 8K floats =     */
/* 4 K stereo samples or 2 K 4-ch samples, plenty for typical mpv.   */
#define TAP_SCRATCH_FLOATS (8 * 1024)
/* Bound of the reader's snapshot loop. The reader holds
 * write_lock, so the sequence is always even there and the loop
 * runs once; the bound only keeps it finite. */
#define TAP_SEQLOCK_MAX_RETRIES 1024

struct tap_ring {
    /* Write count: odd while a write runs, even after. Every access
     * holds write_lock, so a reader sees it even; it returns it
     * as the write generation the client compares across polls. */
    _Atomic uint_fast32_t seq;

    int     sample_rate;
    int     channels;
    /* Playback PTS (seconds) of the *next-to-be-written* sample,
     * i.e. the time-coordinate of the byte at write_pos. Updated
     * after every successful write. NaN until the first write
     * with a valid frame PTS. */
    double  end_pts_secs;
    /* Seconds of the track in a second of the samples (the speed of the
     * last frame): not 1 after asetrate or atempo (patch_effect_time.py). */
    double  speed;
    size_t  write_pos;     /* next byte to write (wraps) */
    size_t  valid_bytes;   /* total valid bytes in ring */
    /* Allocated and effective capacity in bytes. The buf is
     * a child of the table, made on the first write, and again on a
     * format that needs more, sized to cover TAP_BUFFER_SECONDS at that
     * format and capped at TAP_MAX_RING_BYTES; set_active frees it. Every access holds write_lock, so no reader
     * sees a freed buffer.
     *
     * alloc_bytes — total bytes allocated for buf (0 without one).
     * capacity    — frame-aligned working size for the current
     *   (sample_rate, channels): `(alloc_bytes / frame_bytes) *
     *   frame_bytes`. The wrap math (writer + reader) uses capacity,
     *   not alloc_bytes, so the tail (< frame_bytes) is unused. */
    size_t   alloc_bytes;
    size_t   capacity;
    uint8_t *buf;
};

struct tap_slot {
    /* Atomic so find_slot() can probe without a lock. The audio
     * thread runs find_slot per frame; we want zero overhead
     * when no taps are active. */
    _Atomic bool     used;
    /* Hash of the name (tap_name_hash), what find_slot() compares: it
     * probes with no lock, and set_active rewrites the name while a
     * writer that already saw `used` may still be comparing. 0 while the
     * slot has no name. */
    _Atomic uint_fast32_t name_hash;
    /* Written and read under write_lock (set_active also holds
     * the activation lock, which is enough for get_active and the
     * reader's snapshot). */
    char             name[64];
    struct tap_ring  pre;
    struct tap_ring  post;
};

struct mak_tap_table {
    /* Serialises set_active / get_active calls — these touch the
     * whole slot table at once and run rarely (on subscriber
     * subscribe / unsubscribe), so a mutex is fine. */
    mp_mutex         activation_lock;
    /* Guards the rings and the scratch. Lock order: activation_lock
     * before this one. */
    mp_mutex         write_lock;
    struct tap_slot  slots[MAK_TAP_MAX];
    /* Conversion scratch and mono downmix: guarded by write_lock. */
    float            scratch[TAP_SCRATCH_FLOATS];
    float            mono[TAP_SCRATCH_FLOATS];
};

/* The table of [core], or NULL when nothing made it: the path of every
 * frame. */
static inline struct mak_tap_table *mak_tap_table(struct mak_core *core)
{
    return atomic_load_explicit(&core->taps, memory_order_acquire);
}

/* The same, made on first use. Core thread. */
struct mak_tap_table *mak_tap_table_make(struct mak_core *core);

size_t mak_tap_convert(struct mp_aframe *aframe, int offset,
                       float *dst, size_t dst_cap,
                       int *out_channels, int *out_rate);

#endif
