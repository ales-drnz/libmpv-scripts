/* MAK_LOUDNESS_PATCH_V4 ─── offline loudness scan (EBU R128 / BS.1770).
 *
 * Rides the bulk waveform analyzer's decode pass: each bulk worker owns
 * a mak_loud_worker that K-weights the PER-CHANNEL signal (before the
 * waveform's mono downmix), accumulates 100 ms sub-block energies on a
 * global grid, and tracks sample/true peak. The coordinator merges the
 * per-worker slices after the join: BS.1770 gating blocks are 400 ms
 * with 75 % overlap == one new block per 100 ms hop, so concatenating
 * the sub-block arrays and sliding a 4-sub-block window reproduces the
 * EXACT single-pass measurement — no overlap between workers, no
 * mergeable-filter-state problem (the reason ffmpeg's af_ebur128 can't
 * be used here).
 *
 * Worker slice grid: worker w owns sub-blocks k with k*hop inside its
 * [sample_start, sample_end) — contiguous and disjoint across workers
 * by construction. The worker decodes up to mak_loud_worker_decode_end()
 * (its slice end rounded UP to the next hop boundary, ≤ one hop extra)
 * so its trailing sub-block completes. Samples decoded before the first
 * owned sub-block (the keyframe pre-roll the bulk worker already
 * decodes-and-discards) warm up the K-filter and true-peak FIR states
 * without being accumulated.
 *
 * Merge math (ITU-R BS.1770-4 / EBU R128):
 *   momentary blocks  E(k) = sum(sub[k..k+3]) / count(sub[k..k+3])
 *   absolute gate     keep L(k) > -70 LUFS
 *   relative gate     keep L(k) > (mean of abs-gated) - 10 LU
 *   integrated        -0.691 + 10·log10(mean of kept E)
 *   LRA (Tech 3342)   short-term 3 s windows on the same grid, abs gate
 *                     -70, relative gate -20; LRA = p95 - p10
 *   true peak         4-phase polyphase 4× oversampler per channel on
 *                     the raw (pre-K) signal
 *
 * Results surface through the read-only `loudness-scan-data` property,
 * gated by the read-write `loudness-scan-enabled` flag (OFF by
 * default). Sources the bulk path cannot decode up-front (adaptive /
 * live / non-seekable → PROGRESSIVE / ROLLING waveform) report state
 * "unavailable" — live metering via the af chain covers those. */
#ifndef MP_AUDIO_MAK_LOUDNESS_H_
#define MP_AUDIO_MAK_LOUDNESS_H_

#include <stdbool.h>
#include <stdint.h>

struct mpv_node;
struct mak_analysis;   /* mak_analysis.h */
struct mak_core;
struct mak_loud;       /* mak_analysis.h */
struct AVCodecParameters;
struct AVFrame;

/* One BS.1770 gating sub-block per 100 ms; hop in samples is
 * (rate + 5) / 10 so non-multiple-of-10 rates stay consistent. */
#define MAK_LOUD_SUBBLOCK_HOPS_PER_SEC 10

/* The longest file the scan measures, 48 hours: its accumulators hold 16
 * bytes per 100 ms of the length the file declares, allocated before a
 * sample is decoded, and the merge four times as much. A file that
 * declares more (58 days fit the waveform's axis) reports "unavailable"
 * instead of taking hundreds of megabytes for its header's word. */
#define MAK_LOUD_MAX_SECS (48 * 3600)

/* Per-worker accumulator (opaque — owned by one bulk worker thread). */
struct mak_loud_worker;

/* Why a worker has no slice for the merge. */
enum mak_loud_miss {
    MAK_LOUD_MISS_NONE = 0,     /* it has one, or owns no sub-block */
    MAK_LOUD_MISS_UNAVAILABLE,  /* the scan cannot measure this file */
    MAK_LOUD_MISS_FAILED,       /* an allocation or a conversion failed */
};

/* The finished output of one worker: weighted K-energy sums and sample
 * counts per owned 100 ms sub-block, placed on the global grid via
 * first_subblock, plus the slice's raw peaks. */
struct mak_loud_slice {
    double  *subblock_sums;   /* channel-weighted K-energy sum per sub-block */
    int64_t *subblock_counts; /* samples accumulated per sub-block */
    int64_t  first_subblock;  /* global index of subblock_sums[0] */
    int      n_subblocks;
    double   sample_peak;     /* linear absolute */
    double   true_peak;       /* linear absolute, 4× oversampled */
};

/* Create the accumulator for a bulk worker covering source samples
 * [slice_sample_start, slice_sample_end). [par] supplies the channel
 * layout and sample format for the internal converter. Returns NULL when
 * the slice owns no sub-block (a file shorter than the workers' hops),
 * when the file is longer than MAK_LOUD_MAX_SECS, and on an allocation or
 * converter failure: mak_loud_slice_miss() tells which, and the merge
 * publishes nothing when a slice that should exist is missing. */
struct mak_loud_worker *mak_loud_worker_create(
    const struct AVCodecParameters *par, int sample_rate,
    int64_t slice_sample_start, int64_t slice_sample_end,
    int64_t total_samples);

/* The slice is the last of the file, and the audio may go on past the
 * declared total: it is measured to its end. */
void mak_loud_worker_open_end(struct mak_loud_worker *w);

/* What it means that mak_loud_worker_create() returned NULL for this
 * slice: NONE when the slice owns no sub-block, so nothing of the measure
 * is missing, UNAVAILABLE for a file longer than MAK_LOUD_MAX_SECS,
 * FAILED otherwise. */
enum mak_loud_miss mak_loud_slice_miss(int sample_rate,
                                       int64_t slice_sample_start,
                                       int64_t slice_sample_end,
                                       int64_t total_samples);

/* Whether the accumulator still measures, asked before its finish: NONE,
 * UNAVAILABLE once a frame came in another format or channel count than
 * the one it converts (two files joined) or the audio went past
 * MAK_LOUD_MAX_SECS, FAILED after an allocation or a
 * conversion error. Its slice is then invalid. */
enum mak_loud_miss mak_loud_worker_miss(const struct mak_loud_worker *w);

/* The sample position the bulk worker must decode up to so the slice's
 * trailing sub-block completes: slice end rounded up to the next hop
 * boundary, clamped to the track total (≤ one hop past sample_end). */
int64_t mak_loud_worker_decode_end(const struct mak_loud_worker *w);

/* Feed one decoded frame whose first sample sits at absolute source
 * position [abs_sample_pos]. Frames before the owned grid warm up the
 * filters without accumulating. Safe to call with any frame from the
 * worker's stream; returns <0 only on conversion failure (sticky — the
 * slice is then marked invalid and the merge ignores it). */
int mak_loud_worker_feed(struct mak_loud_worker *w,
                         const struct AVFrame *frame,
                         int64_t abs_sample_pos);

/* Detach the finished slice (ownership moves to *out) and free the
 * accumulator. Returns false when the slice is invalid (failed feed or
 * empty) — *out is then zeroed and nothing needs freeing. */
bool mak_loud_worker_finish(struct mak_loud_worker *w,
                            struct mak_loud_slice *out);

/* Free an accumulator without extracting its slice (worker error path). */
void mak_loud_worker_destroy(struct mak_loud_worker *w);

/* Free a slice extracted by mak_loud_worker_finish. */
void mak_loud_slice_free(struct mak_loud_slice *s);

/* Merges [n] slices (any order, placed by first_subblock) and computes
 * integrated, LRA and peaks into [out]. False without a sub-block, or out of
 * memory. Always consumes the slices. */
bool mak_loudness_merge(struct mak_loud_slice *slices, int n, int sample_rate,
                        struct mak_loud *out);

/* Merges [n] slices and publishes the result of [an].
 * No-op (slices still freed) once [an] was cancelled or its loudness
 * turned off. Always consumes the slices. */
void mak_loudness_publish(struct mak_analysis *an,
                          struct mak_loud_slice *slices, int n,
                          int sample_rate);

/* State transitions, none once [an] was cancelled or with the flag off:
 * scanning (a bulk decode started), unavailable (source can only be
 * grown from playback — adaptive/live/non-seekable), failed. */
void mak_loudness_mark_scanning(struct mak_analysis *an);
void mak_loudness_mark_unavailable(struct mak_analysis *an);
void mak_loudness_mark_failed(struct mak_analysis *an);

/* The core cancelled [an] (mak_waveform_cancel_running): failed too. */
void mak_loudness_cancelled(struct mak_analysis *an);

/* The loudness-scan-enabled gate of a player. OFF by default. Disabling
 * clears the published result; it does NOT cancel the analysis (a
 * concurrent waveform-only scan keeps running). Returns the previous
 * value. Core thread. */
bool mak_loudness_set_enabled(struct mak_core *core, bool on);
bool mak_loudness_is_enabled(struct mak_core *core);
/* The same for the threads of [an]. */
bool mak_loudness_wanted(struct mak_analysis *an);

/* Whether the published state is "scanning" (a pass is in flight). */
bool mak_loudness_is_scanning(struct mak_analysis *an);
bool mak_loudness_is_ready(struct mak_analysis *an);

/* Builds an MPV_FORMAT_NODE_MAP:
 *   { state, integrated_lufs, lra_lu, sample_peak, true_peak,
 *     gated_block_count, progress }
 * state ∈ idle | scanning | ready | failed | unavailable. The measurement
 * fields are meaningful only when state == "ready" (otherwise 0). `progress`
 * is the live scan fraction [0,1], meaningful while state == "scanning"
 * (1.0 at "ready", 0 otherwise). Always returns 0. */
int mak_loudness_read(struct mak_analysis *an, struct mpv_node *out);

#endif
