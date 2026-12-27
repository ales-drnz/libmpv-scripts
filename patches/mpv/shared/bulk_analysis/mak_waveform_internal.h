/* MAK_WAVEFORM_PATCH_V5 ─── the state of the waveform and what its parts share.
 *
 * mak_waveform.c holds the state, its generations and the bulk scan's
 * results, mak_waveform_grow.c the envelope that grows from playback,
 * mak_waveform_fed.c the one a sequential decode fills, mak_waveform_read.c
 * the reader. Not an API: only these include it. */
#ifndef MP_AUDIO_MAK_WAVEFORM_INTERNAL_H_
#define MP_AUDIO_MAK_WAVEFORM_INTERNAL_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <libavutil/mem.h>

#include "mpv_talloc.h"
#include "osdep/threads.h"
#include <mpv/client.h>

#include "audio/mak_waveform.h"
#include "audio/mak_wave_fold.h"
#include "audio/mak_scan.h"

/* States surfaced through the property — match the C string exactly
 * with the Dart-side enum. */
enum mak_wave_state {
    MAK_WAVE_IDLE        = 0,
    MAK_WAVE_DECODING    = 1,
    MAK_WAVE_READY       = 2,
    MAK_WAVE_FAILED      = 3,
    MAK_WAVE_PROGRESSIVE = 4,  /* network: envelope grown from playback */
    MAK_WAVE_ROLLING     = 5,  /* live: cache-aligned sliding window */
};

struct mak_wave {
    enum mak_wave_state state;
    int64_t  duration_us;
    int      bins;
    /* High-water mark of filled bins. BULK: trims the flat dead tail left
     * when the duration estimate overshoots (VBR / rounded-duration
     * containers). PROGRESSIVE: the furthest bin playback has reached, so
     * the reader emits only what has been played. 0 = "not computed",
     * reader falls back to bins. */
    int      valid_bins;
    /* BULK live publish: count of envelope bins the parallel workers have
     * SEALED so far (union across all worker regions). Drives the decode
     * progress fraction while state == DECODING; not used in other states. */
    int      coverage_bins;
    float   *bins_min;
    float   *bins_max;
    /* Per-bin energy: sum of squares and sample count, same indexing as
     * bins_min/max. The reader turns them into the "rms" array. */
    double   *bins_sq;
    uint32_t *bins_n;
    /* Per-bin "has a sample yet" flag. Lets the reader expose "filled" so
     * the UI tells unplayed bins (0) from played-but-silent (1). BULK fills
     * it as each region's bins seal; PROGRESSIVE grows it as the af-tap folds
     * frames. */
    bool     progressive;
    /* PROGRESSIVE grown by the cache-fed engine (mak_feed.c) instead of the
     * af-tap: the af-tap fold stays off, and a gapless pass turns it READY. */
    bool     fed;
    /* The cache-fed axis in source samples, derived as the bulk coordinator
     * derives its total_samples, so both paths bin a sample alike. */
    int64_t  fed_total;
    /* The audio may go on past that axis, which is then a wrong length (see
     * mak_waveform_arm_fed). The fed arrays hold 2 * bins: the second half
     * takes what is past the axis until it is known how much there is. */
    bool     fed_grows;
    bool     fed_grown;
    int64_t  fed_slack, fed_max;   /* in samples */
    uint8_t *bins_filled;
    double   duration_secs;
    /* ROLLING (true live, unknown duration): a cache-aligned sliding window.
     * Reuses bins_min/max/filled as a LINEAR buffer where index k holds the
     * absolute bin (roll_base_bin + k); valid_bins is the count held. The
     * base advances only when the demuxer evicts that audio from its
     * back-buffer (see mak_waveform_update_cache_range), so a bin is never
     * dropped while it is still seekable. The absolute media span surfaced to
     * the wrapper for placement + seeking is derived in mak_waveform_read
     * straight from the bin grid (roll_base_bin/roll_lead/valid_bins). */
    bool     rolling;
    int64_t  roll_base_bin;
    double   roll_bin_secs;
    /* Generation: bumped on every mak_waveform_begin_generation()/stop(). A
     * coordinator/worker carries its own gen; if g_wave.current_gen drifts
     * past it, it self-cancels on the next sample-boundary check. */
    atomic_int current_gen;
};

/* Fixed bin width for the ROLLING (live) window — 40 ms, matching the
 * progressive cadence. MAK_WAVE_ROLL_BIN_US is that same width as an exact
 * integer so the surfaced axis carries no float drift.
 *
 * Cache-driven eviction (mak_waveform_update_cache_range) is the normal way
 * bins leave the window; MAK_WAVE_ROLL_BINS is only a memory backstop against
 * a pathologically large demuxer back-buffer. 131072 bins × 40 ms ≈ 87 min
 * (~2.8 MB across the five arrays) — comfortably past mpv's default 125 MiB
 * back-buffer at typical audio bitrates, so eviction fires first and never
 * drops a still-seekable bin. If the back-buffer is enlarged far beyond that
 * AND the user scrolls past the cap, the oldest bins are dropped silently
 * (graceful: the absolute axis stays consistent). Raise this to cover a
 * deliberately huge back-buffer. */
#define MAK_WAVE_ROLL_BIN_SECS 0.04
#define MAK_WAVE_ROLL_BIN_US   40000   /* 0.04 s, exact — no float rounding */
#define MAK_WAVE_ROLL_BINS     131072

/* The master gate, the state and its lock (mak_waveform.c). */
extern atomic_bool g_wave_enabled;
extern mp_mutex g_wave_lock;
extern struct mak_wave g_wave;
/* Frees the arrays and clears the axis. Under g_wave_lock. */
void mak_wave_reset_locked(void);

#endif
