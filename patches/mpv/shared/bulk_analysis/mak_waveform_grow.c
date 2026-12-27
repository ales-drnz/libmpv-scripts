/* MAK_WAVEFORM_PATCH_V5 ─── the waveform that grows from playback.
 *
 * PROGRESSIVE (a known length, a source that cannot be decoded ahead) and
 * ROLLING (a live source, a window that follows the demuxer's cache), both
 * folded from the af-tap (mak_waveform_tap_in). */
#include "audio/mak_waveform_internal.h"

/* Arm PROGRESSIVE mode: lay out a fixed bin axis from [duration_secs] and
 * let the af-tap grow the envelope from playback (mak_waveform_fold_samples).
 * Used for sources we cannot parallel-decode (DASH/HLS transcode, live,
 * non-seekable). No-op if a newer generation has started. Without a usable
 * duration there is no axis, so the state goes FAILED: none, or one past
 * MAK_WAVEFORM_FED_MAX_SECS, the longest axis (checked in double, before
 * any conversion to an integer). */
void mak_waveform_arm_progressive(int my_gen, double duration_secs)
{
    bool usable = duration_secs > 0 && duration_secs <= MAK_WAVEFORM_FED_MAX_SECS;
    int pbins = usable ? (int)fmin(duration_secs / 0.04, MAK_WAVEFORM_BINS) : 0;
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) != my_gen) {
        mp_mutex_unlock(&g_wave_lock);
        return;
    }
    mak_wave_reset_locked();
    if (pbins >= 1) {
        float    *pmin = av_calloc(pbins, sizeof(float));
        float    *pmax = av_calloc(pbins, sizeof(float));
        double   *psq  = av_calloc(pbins, sizeof(double));
        uint32_t *pn   = av_calloc(pbins, sizeof(uint32_t));
        uint8_t  *pfil = av_calloc(pbins, sizeof(uint8_t));
        if (pmin && pmax && psq && pn && pfil) {
            g_wave.bins          = pbins;
            g_wave.valid_bins    = 0;  /* grows via fold high-water */
            g_wave.bins_min      = pmin;
            g_wave.bins_max      = pmax;
            g_wave.bins_sq       = psq;
            g_wave.bins_n        = pn;
            g_wave.bins_filled   = pfil;
            g_wave.duration_secs = duration_secs;
            g_wave.duration_us   = (int64_t)(duration_secs * 1e6);
            g_wave.progressive   = true;
            g_wave.state         = MAK_WAVE_PROGRESSIVE;
        } else {
            if (pmin) av_free(pmin);
            if (pmax) av_free(pmax);
            if (psq)  av_free(psq);
            if (pn)   av_free(pn);
            if (pfil) av_free(pfil);
            g_wave.state = MAK_WAVE_FAILED;
        }
    } else {
        g_wave.state = MAK_WAVE_FAILED;
    }
    mp_mutex_unlock(&g_wave_lock);
}

/* Arm ROLLING mode for a true-live source (unknown duration). Unlike
 * PROGRESSIVE, which lays a fixed axis over a known total, this keeps a
 * sliding window of ABSOLUTE media-time bins, retained in lockstep with the
 * demuxer's seekable cache (mak_waveform_update_cache_range). The af-tap
 * grows it via mak_waveform_fold_samples, exactly as progressive does. */
void mak_waveform_arm_rolling(int my_gen)
{
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) != my_gen) {
        mp_mutex_unlock(&g_wave_lock);
        return;
    }
    mak_wave_reset_locked();
    const int cap = MAK_WAVE_ROLL_BINS;
    float    *pmin = av_calloc(cap, sizeof(float));
    float    *pmax = av_calloc(cap, sizeof(float));
    double   *psq  = av_calloc(cap, sizeof(double));
    uint32_t *pn   = av_calloc(cap, sizeof(uint32_t));
    uint8_t  *pfil = av_calloc(cap, sizeof(uint8_t));
    if (pmin && pmax && psq && pn && pfil) {
        g_wave.bins           = cap;
        g_wave.valid_bins     = 0;
        g_wave.bins_min       = pmin;
        g_wave.bins_max       = pmax;
        g_wave.bins_sq        = psq;
        g_wave.bins_n         = pn;
        g_wave.bins_filled    = pfil;
        g_wave.progressive    = true;   /* shares the af-tap fold path */
        g_wave.rolling        = true;
        g_wave.roll_base_bin  = 0;
        g_wave.roll_bin_secs  = MAK_WAVE_ROLL_BIN_SECS;
        g_wave.duration_secs  = 0;
        g_wave.duration_us    = 0;
        g_wave.state          = MAK_WAVE_ROLLING;
    } else {
        if (pmin) av_free(pmin);
        if (pmax) av_free(pmax);
        if (psq)  av_free(psq);
        if (pn)   av_free(pn);
        if (pfil) av_free(pfil);
        g_wave.state = MAK_WAVE_FAILED;
    }
    mp_mutex_unlock(&g_wave_lock);
}

/* After the rolling window moved: the bins past valid_bins hold nothing.
 * All five arrays, not the filled flags alone: a gap that later lands
 * there is read with filled == 0, and would show the minimum, the maximum
 * and the energy the window held before it moved. Under g_wave_lock. */
static void mak_wave_roll_clear_tail(int cap)
{
    const size_t n = (size_t)(cap - g_wave.valid_bins);
    memset(g_wave.bins_min + g_wave.valid_bins, 0, n * sizeof(float));
    memset(g_wave.bins_max + g_wave.valid_bins, 0, n * sizeof(float));
    memset(g_wave.bins_sq + g_wave.valid_bins, 0, n * sizeof(double));
    memset(g_wave.bins_n + g_wave.valid_bins, 0, n * sizeof(uint32_t));
    memset(g_wave.bins_filled + g_wave.valid_bins, 0, n);
}

/* Evict the rolling window in lockstep with the demuxer's seekable cache:
 * [begin_secs, end_secs] is the cached range (negative = unknown). Drops
 * only bins older than begin (which are no longer seekable), so nothing
 * still reachable by a backward seek is forgotten. Records the absolute
 * span for the reader. No-op outside ROLLING mode. Runs on the core thread
 * from the property getter, at the wrapper's poll cadence. */
void mak_waveform_update_cache_range(double begin_secs, double end_secs)
{
    mp_mutex_lock(&g_wave_lock);
    if (g_wave.rolling && g_wave.state == MAK_WAVE_ROLLING &&
        g_wave.roll_bin_secs > 0 && g_wave.bins > 0 &&
        g_wave.bins_min && g_wave.bins_max && g_wave.bins_sq &&
        g_wave.bins_n && g_wave.bins_filled) {
        const int cap = g_wave.bins;
        /* A range past the bound of every axis is no bin number. */
        if (begin_secs >= 0 && begin_secs <= MAK_WAVEFORM_FED_MAX_SECS) {
            int64_t new_base = (int64_t)(begin_secs / g_wave.roll_bin_secs);
            if (new_base > g_wave.roll_base_bin) {
                int64_t shift = new_base - g_wave.roll_base_bin;
                if (shift >= g_wave.valid_bins) {
                    g_wave.valid_bins = 0;
                } else {
                    int keep = g_wave.valid_bins - (int)shift;
                    memmove(g_wave.bins_min, g_wave.bins_min + shift,
                            (size_t)keep * sizeof(float));
                    memmove(g_wave.bins_max, g_wave.bins_max + shift,
                            (size_t)keep * sizeof(float));
                    memmove(g_wave.bins_sq, g_wave.bins_sq + shift,
                            (size_t)keep * sizeof(double));
                    memmove(g_wave.bins_n, g_wave.bins_n + shift,
                            (size_t)keep * sizeof(uint32_t));
                    memmove(g_wave.bins_filled, g_wave.bins_filled + shift,
                            (size_t)keep);
                    g_wave.valid_bins = keep;
                }
                g_wave.roll_base_bin = new_base;
                mak_wave_roll_clear_tail(cap);
            }
        }
        /* The reported range is derived from the bin grid by the reader
         * (bin-quantized → stable); eviction here only advances the base. The
         * demuxer forward edge (end_secs) is not part of the folded waveform,
         * so it's ignored for the axis. */
        (void)end_secs;
    }
    mp_mutex_unlock(&g_wave_lock);
}

/* Whether a PROGRESSIVE analysis is live and wants per-frame folds from
 * the af-tap dispatcher. Cheap gate checked once per input frame. */
bool mak_waveform_wants_frames(void)
{
    if (!atomic_load(&g_wave_enabled)) return false;
    mp_mutex_lock(&g_wave_lock);
    bool want = g_wave.progressive && !g_wave.fed &&
                (g_wave.state == MAK_WAVE_PROGRESSIVE ||
                 g_wave.state == MAK_WAVE_ROLLING);
    mp_mutex_unlock(&g_wave_lock);
    return want;
}

/* Whether the live generation is a PLAYBACK-GROWN envelope (PROGRESSIVE or
 * ROLLING) — a source the bulk path cannot decode up-front (network adaptive /
 * non-seekable, or a coordinator-classified local-adaptive playlist). A fresh
 * scan on such a source can only re-arm an empty axis and re-grow it from the
 * current playhead, so it would WIPE the accumulated envelope while producing
 * nothing a one-shot decode could not. A caller that merely wants to ride the
 * decode pass (the offline loudness scan) checks this first and skips the
 * restart when it is true. Reports the structural MODE under g_wave_lock;
 * unlike mak_waveform_wants_frames() it is NOT gated on g_wave_enabled, so a
 * loudness-only session — which never folds (wants_frames stays false) yet is
 * still PROGRESSIVE/ROLLING — classifies correctly. References no loudness
 * symbol, so the bulk patch still compiles and links standalone. */
bool mak_waveform_is_progressive_live(void)
{
    mp_mutex_lock(&g_wave_lock);
    /* A cache-fed envelope is not playback-grown: a restart replays the
     * cache, so the loudness scan may supersede it. */
    bool live = g_wave.progressive && !g_wave.fed &&
                (g_wave.state == MAK_WAVE_PROGRESSIVE ||
                 g_wave.state == MAK_WAVE_ROLLING);
    mp_mutex_unlock(&g_wave_lock);
    return live;
}

/* Fold [n] mono Float32 samples — already converted + downmixed by the
 * af-tap dispatcher — into the PROGRESSIVE envelope, per-bin by source
 * position. The first sample is at media time [pts_secs]; [rate] is the
 * frame's sample rate (sample j sits at pts_secs + j/rate). Binning goes
 * through the shared kernel (same mapping as the bulk path); a run-walk
 * reduces each contiguous same-bin run to one min/max widen plus one energy
 * add (mak_fold_run). [gen] must
 * still be current or the frame is dropped. Grows the high-water
 * valid_bins so the reader emits only what playback has reached. */
void mak_waveform_fold_samples(const float *mono, int n, double pts_secs,
                               int rate, int gen)
{
    if (!mono || n <= 0 || rate <= 0) return;
    if (!(pts_secs >= 0)) return;            /* also rejects NaN */
    /* The bounds of every axis (see mak_waveform_arm_fed): a timestamp or
     * a rate past them has no bin, and their products below, sample
     * positions and bin numbers, stay inside an int64. */
    if (pts_secs > MAK_WAVEFORM_FED_MAX_SECS ||
        rate > MAK_WAVEFORM_FED_MAX_RATE)
        return;
    mp_mutex_lock(&g_wave_lock);
    const bool live_gen = atomic_load(&g_wave.current_gen) == gen;
    if (live_gen && g_wave.progressive && g_wave.bins > 0 &&
        g_wave.bins_min && g_wave.bins_max && g_wave.bins_sq &&
        g_wave.bins_n && g_wave.bins_filled) {
        if (g_wave.rolling && g_wave.state == MAK_WAVE_ROLLING &&
            g_wave.roll_bin_secs > 0) {
            /* ROLLING: absolute media-time bins into the linear sliding
             * window. Invariant: bins_filled[k]==0 for k >= valid_bins, so a
             * first touch always seeds; eviction (memmove + memset) keeps it. */
            const double bs  = g_wave.roll_bin_secs;
            const int    cap = g_wave.bins;
            int i = 0;
            while (i < n) {
                int64_t ab = (int64_t)((pts_secs + (double)i / rate) / bs);
                if (ab < g_wave.roll_base_bin) { i++; continue; }
                int64_t local = ab - g_wave.roll_base_bin;
                /* Backstop: slide the window forward if it would overflow
                 * capacity (the demuxer normally evicts well before this). */
                if (local >= cap) {
                    int64_t shift = local - (cap - 1);
                    if (shift >= g_wave.valid_bins) {
                        g_wave.valid_bins = 0;
                    } else {
                        int keep = g_wave.valid_bins - (int)shift;
                        memmove(g_wave.bins_min, g_wave.bins_min + shift,
                                (size_t)keep * sizeof(float));
                        memmove(g_wave.bins_max, g_wave.bins_max + shift,
                                (size_t)keep * sizeof(float));
                        memmove(g_wave.bins_sq, g_wave.bins_sq + shift,
                                (size_t)keep * sizeof(double));
                        memmove(g_wave.bins_n, g_wave.bins_n + shift,
                                (size_t)keep * sizeof(uint32_t));
                        memmove(g_wave.bins_filled, g_wave.bins_filled + shift,
                                (size_t)keep);
                        g_wave.valid_bins = keep;
                    }
                    g_wave.roll_base_bin += shift;
                    mak_wave_roll_clear_tail(cap);
                    local -= shift;
                }
                const int li = (int)local;
                float  rmin = mono[i];
                float  rmax = mono[i];
                double rsq  = (double)mono[i] * mono[i];
                int j = i + 1;
                while (j < n &&
                       (int64_t)((pts_secs + (double)j / rate) / bs) == ab) {
                    if (mono[j] < rmin) rmin = mono[j];
                    if (mono[j] > rmax) rmax = mono[j];
                    rsq += (double)mono[j] * mono[j];
                    j++;
                }
                mak_fold_run(rmin, rmax, rsq, (uint32_t)(j - i),
                             &g_wave.bins_min[li], &g_wave.bins_max[li],
                             &g_wave.bins_sq[li], &g_wave.bins_n[li],
                             &g_wave.bins_filled[li]);
                if (li + 1 > g_wave.valid_bins)
                    g_wave.valid_bins = li + 1;
                i = j;
            }
        } else if (g_wave.state == MAK_WAVE_PROGRESSIVE &&
                   g_wave.duration_secs > 0) {
            const int     bins  = g_wave.bins;
            const int64_t total = (int64_t)(g_wave.duration_secs * rate);
            const int64_t base  = (int64_t)llround(pts_secs * rate);
            int i = 0;
            /* Audio past the axis has no bin, as in the bulk and the
             * cache-fed folds: the axis can be shorter than the audio (a
             * duration estimated from the bitrate, a hinted length), and
             * the last bin would hold the peak of everything after it. */
            while (i < n && base + i < total) {
                int64_t b = mak_sample_to_bin(base + i, bins, total);
                float  rmin = mono[i];
                float  rmax = mono[i];
                double rsq  = (double)mono[i] * mono[i];
                int j = i + 1;
                while (j < n && base + j < total &&
                       mak_sample_to_bin(base + j, bins, total) == b) {
                    if (mono[j] < rmin) rmin = mono[j];
                    if (mono[j] > rmax) rmax = mono[j];
                    rsq += (double)mono[j] * mono[j];
                    j++;
                }
                mak_fold_run(rmin, rmax, rsq, (uint32_t)(j - i),
                             &g_wave.bins_min[b], &g_wave.bins_max[b],
                             &g_wave.bins_sq[b], &g_wave.bins_n[b],
                             &g_wave.bins_filled[b]);
                if ((int)b + 1 > g_wave.valid_bins)
                    g_wave.valid_bins = (int)b + 1;
                i = j;
            }
        }
    }
    mp_mutex_unlock(&g_wave_lock);
}
