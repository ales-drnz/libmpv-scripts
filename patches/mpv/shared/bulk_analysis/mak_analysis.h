/* MAK_WAVEFORM_PATCH_V5 ─── one analysis of one loaded file.
 *
 * Its waveform, its loudness, and whether it was given up. mak_scan_start
 * makes a new one for each scan and cancels the one before; the core of a
 * player points at the current one (mak_core.h), whose results the
 * properties read.
 *
 * Counted by reference: the core holds one, and so does every detached
 * thread that works for it (a coordinator, a cache-fed pass; the workers
 * borrow their coordinator's, which joins them). A thread never touches the
 * core. One that is late writes nothing, or into an object nobody reads:
 * neither another file nor another player can get its result. */
#ifndef MP_AUDIO_MAK_ANALYSIS_H_
#define MP_AUDIO_MAK_ANALYSIS_H_

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "osdep/threads.h"

struct mak_core;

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
};

enum mak_loud_state {
    MAK_LOUD_IDLE        = 0,
    MAK_LOUD_SCANNING    = 1,
    MAK_LOUD_READY       = 2,
    MAK_LOUD_FAILED      = 3,
    MAK_LOUD_UNAVAILABLE = 4,
};

struct mak_loud {
    enum mak_loud_state state;
    double  integrated_lufs;
    double  lra_lu;
    double  sample_peak;
    double  true_peak;
    int64_t gated_block_count;
};

/* What tells the scanned source apart besides its URL: the track the
 * player plays, and for a local file its size and modification time. */
struct mak_scan_key {
    char   *url;          /* NULL: this result is not kept for a reload */
    double  duration, hint;
    int     lavf_index, mkv_id, ordinal;
    int64_t size, mtime_s, mtime_ns;
};

struct mak_analysis {
    atomic_int  refs;
    /* Set once, by the core: the threads stop at their next check. Whoever
     * writes a result checks it under the lock of that result. The core
     * sets it before it takes that lock to write a state of its own, which
     * a late thread therefore never overwrites. */
    atomic_bool cancelled;

    mp_mutex        wave_lock;   /* never held with loud_lock */
    struct mak_wave wave;

    /* The loudness is wanted: read by the threads, and checked under
     * loud_lock before a result is written. */
    atomic_bool     loud_on;
    mp_mutex        loud_lock;
    struct mak_loud loud;

    /* The ad-lavc-ac3drc option of the player, for mak_scan_open_decoder.
     * Written before any thread starts. */
    float ac3drc;

    struct mak_scan_key key;     /* core thread */
};

/* The process is ending: every analysis of every core stops (mak_scan.c). */
extern atomic_bool mak_analysis_exiting;

/* Whether the threads of [an] go on. */
static inline bool mak_analysis_live(struct mak_analysis *an)
{
    return !atomic_load(&an->cancelled) && !atomic_load(&mak_analysis_exiting);
}

/* The current analysis of [core], an idle one before the first scan. */
struct mak_analysis *mak_analysis_current(struct mak_core *core);

/* Cancels the current analysis and puts a new one in its place, its
 * waveform decoding. */
struct mak_analysis *mak_analysis_begin(struct mak_core *core);

/* Cancels the current analysis and lets go of it: the core goes. These
 * three on the core thread. */
void mak_analysis_drop(struct mak_core *core);

/* From any thread. */
struct mak_analysis *mak_analysis_ref(struct mak_analysis *an);
void mak_analysis_unref(struct mak_analysis *an);

#endif
