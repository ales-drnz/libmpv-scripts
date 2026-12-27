/* MAK_WAVEFORM_PATCH_V5 ─── the waveform that grows from playback.
 *
 * PROGRESSIVE (a known length, a source that cannot be decoded ahead) and
 * ROLLING (a live source, a window that follows the demuxer's cache), both
 * folded from the af-tap (mak_waveform_tap_in). */
#include "audio/mak_core.h"
#include "audio/mak_waveform_internal.h"

/* Arm PROGRESSIVE mode: lay out a fixed bin axis from [duration_secs] and
 * let the af-tap grow the envelope from playback (mak_waveform_fold_samples).
 * Used for sources we cannot parallel-decode (DASH/HLS transcode, live,
 * non-seekable). No-op once [an] was cancelled. Without a usable
 * duration there is no axis, so the state goes FAILED: none, or one past
 * MAK_WAVEFORM_FED_MAX_SECS, the longest axis (checked in double, before
 * any conversion to an integer). */
void mak_waveform_arm_progressive(struct mak_analysis *an, double duration_secs)
{
    bool usable = duration_secs > 0 && duration_secs <= MAK_WAVEFORM_FED_MAX_SECS;
    int pbins = usable ? (int)fmin(duration_secs / 0.04, MAK_WAVEFORM_BINS) : 0;
    mp_mutex_lock(&an->wave_lock);
    if (!mak_analysis_live(an)) {
        mp_mutex_unlock(&an->wave_lock);
        return;
    }
    mak_wave_reset_locked(an);
    if (pbins >= 1) {
        float    *pmin = av_calloc(pbins, sizeof(float));
        float    *pmax = av_calloc(pbins, sizeof(float));
        double   *psq  = av_calloc(pbins, sizeof(double));
        uint32_t *pn   = av_calloc(pbins, sizeof(uint32_t));
        uint8_t  *pfil = av_calloc(pbins, sizeof(uint8_t));
        if (pmin && pmax && psq && pn && pfil) {
            an->wave.bins          = pbins;
            an->wave.valid_bins    = 0;  /* grows via fold high-water */
            an->wave.bins_min      = pmin;
            an->wave.bins_max      = pmax;
            an->wave.bins_sq       = psq;
            an->wave.bins_n        = pn;
            an->wave.bins_filled   = pfil;
            an->wave.duration_secs = duration_secs;
            an->wave.duration_us   = (int64_t)(duration_secs * 1e6);
            an->wave.progressive   = true;
            an->wave.state         = MAK_WAVE_PROGRESSIVE;
        } else {
            if (pmin) av_free(pmin);
            if (pmax) av_free(pmax);
            if (psq)  av_free(psq);
            if (pn)   av_free(pn);
            if (pfil) av_free(pfil);
            an->wave.state = MAK_WAVE_FAILED;
        }
    } else {
        an->wave.state = MAK_WAVE_FAILED;
    }
    mp_mutex_unlock(&an->wave_lock);
}

/* Arm ROLLING mode for a true-live source (unknown duration). Unlike
 * PROGRESSIVE, which lays a fixed axis over a known total, this keeps a
 * sliding window of ABSOLUTE media-time bins, retained in lockstep with the
 * demuxer's seekable cache (mak_waveform_update_cache_range). The af-tap
 * grows it via mak_waveform_fold_samples, exactly as progressive does. */
void mak_waveform_arm_rolling(struct mak_analysis *an)
{
    mp_mutex_lock(&an->wave_lock);
    if (!mak_analysis_live(an)) {
        mp_mutex_unlock(&an->wave_lock);
        return;
    }
    mak_wave_reset_locked(an);
    const int cap = MAK_WAVE_ROLL_BINS;
    float    *pmin = av_calloc(cap, sizeof(float));
    float    *pmax = av_calloc(cap, sizeof(float));
    double   *psq  = av_calloc(cap, sizeof(double));
    uint32_t *pn   = av_calloc(cap, sizeof(uint32_t));
    uint8_t  *pfil = av_calloc(cap, sizeof(uint8_t));
    if (pmin && pmax && psq && pn && pfil) {
        an->wave.bins           = cap;
        an->wave.valid_bins     = 0;
        an->wave.bins_min       = pmin;
        an->wave.bins_max       = pmax;
        an->wave.bins_sq        = psq;
        an->wave.bins_n         = pn;
        an->wave.bins_filled    = pfil;
        an->wave.progressive    = true;   /* shares the af-tap fold path */
        an->wave.rolling        = true;
        an->wave.roll_base_bin  = 0;
        an->wave.roll_bin_secs  = MAK_WAVE_ROLL_BIN_SECS;
        an->wave.duration_secs  = 0;
        an->wave.duration_us    = 0;
        an->wave.state          = MAK_WAVE_ROLLING;
    } else {
        if (pmin) av_free(pmin);
        if (pmax) av_free(pmax);
        if (psq)  av_free(psq);
        if (pn)   av_free(pn);
        if (pfil) av_free(pfil);
        an->wave.state = MAK_WAVE_FAILED;
    }
    mp_mutex_unlock(&an->wave_lock);
}

/* After the rolling window moved: the bins past valid_bins hold nothing.
 * All five arrays, not the filled flags alone: a gap that later lands
 * there is read with filled == 0, and would show the minimum, the maximum
 * and the energy the window held before it moved. Under wave_lock. */
static void mak_wave_roll_clear_tail(struct mak_analysis *an, int cap)
{
    const size_t n = (size_t)(cap - an->wave.valid_bins);
    memset(an->wave.bins_min + an->wave.valid_bins, 0, n * sizeof(float));
    memset(an->wave.bins_max + an->wave.valid_bins, 0, n * sizeof(float));
    memset(an->wave.bins_sq + an->wave.valid_bins, 0, n * sizeof(double));
    memset(an->wave.bins_n + an->wave.valid_bins, 0, n * sizeof(uint32_t));
    memset(an->wave.bins_filled + an->wave.valid_bins, 0, n);
}

/* Evict the rolling window in lockstep with the demuxer's seekable cache:
 * [begin_secs, end_secs] is the cached range (negative = unknown). Drops
 * only bins older than begin (which are no longer seekable), so nothing
 * still reachable by a backward seek is forgotten. Records the absolute
 * span for the reader. No-op outside ROLLING mode. Runs on the core thread
 * from the property getter, at the wrapper's poll cadence. */
void mak_waveform_update_cache_range(struct mak_analysis *an,
                                     double begin_secs, double end_secs)
{
    mp_mutex_lock(&an->wave_lock);
    if (an->wave.rolling && an->wave.state == MAK_WAVE_ROLLING &&
        an->wave.roll_bin_secs > 0 && an->wave.bins > 0 &&
        an->wave.bins_min && an->wave.bins_max && an->wave.bins_sq &&
        an->wave.bins_n && an->wave.bins_filled) {
        const int cap = an->wave.bins;
        /* A range past the bound of every axis is no bin number. */
        if (begin_secs >= 0 && begin_secs <= MAK_WAVEFORM_FED_MAX_SECS) {
            int64_t new_base = (int64_t)(begin_secs / an->wave.roll_bin_secs);
            if (new_base > an->wave.roll_base_bin) {
                int64_t shift = new_base - an->wave.roll_base_bin;
                if (shift >= an->wave.valid_bins) {
                    an->wave.valid_bins = 0;
                } else {
                    int keep = an->wave.valid_bins - (int)shift;
                    memmove(an->wave.bins_min, an->wave.bins_min + shift,
                            (size_t)keep * sizeof(float));
                    memmove(an->wave.bins_max, an->wave.bins_max + shift,
                            (size_t)keep * sizeof(float));
                    memmove(an->wave.bins_sq, an->wave.bins_sq + shift,
                            (size_t)keep * sizeof(double));
                    memmove(an->wave.bins_n, an->wave.bins_n + shift,
                            (size_t)keep * sizeof(uint32_t));
                    memmove(an->wave.bins_filled, an->wave.bins_filled + shift,
                            (size_t)keep);
                    an->wave.valid_bins = keep;
                }
                an->wave.roll_base_bin = new_base;
                mak_wave_roll_clear_tail(an, cap);
            }
        }
        /* The reported range is derived from the bin grid by the reader
         * (bin-quantized → stable); eviction here only advances the base. The
         * demuxer forward edge (end_secs) is not part of the folded waveform,
         * so it's ignored for the axis. */
        (void)end_secs;
    }
    mp_mutex_unlock(&an->wave_lock);
}

/* Whether a PROGRESSIVE analysis is live and wants per-frame folds from
 * the af-tap dispatcher. Cheap gate checked once per input frame. */
bool mak_waveform_wants_frames(struct mak_core *core)
{
    struct mak_analysis *an = core->analysis;
    if (!core->waveform_on || !an) return false;
    mp_mutex_lock(&an->wave_lock);
    bool want = an->wave.progressive && !an->wave.fed &&
                (an->wave.state == MAK_WAVE_PROGRESSIVE ||
                 an->wave.state == MAK_WAVE_ROLLING);
    mp_mutex_unlock(&an->wave_lock);
    return want;
}

/* Whether the analysis is a PLAYBACK-GROWN envelope (PROGRESSIVE or
 * ROLLING) — a source the bulk path cannot decode up-front (network adaptive /
 * non-seekable, or a coordinator-classified local-adaptive playlist). A fresh
 * scan on such a source can only re-arm an empty axis and re-grow it from the
 * current playhead, so it would WIPE the accumulated envelope while producing
 * nothing a one-shot decode could not. A caller that merely wants to ride the
 * decode pass (the offline loudness scan) checks this first and skips the
 * restart when it is true. Reports the structural MODE under wave_lock;
 * unlike mak_waveform_wants_frames() it is NOT gated on the waveform flag, so a
 * loudness-only session — which never folds (wants_frames stays false) yet is
 * still PROGRESSIVE/ROLLING — classifies correctly. References no loudness
 * symbol, so the bulk patch still compiles and links standalone. */
bool mak_waveform_is_progressive_live(struct mak_analysis *an)
{
    mp_mutex_lock(&an->wave_lock);
    /* A cache-fed envelope is not playback-grown: a restart replays the
     * cache, so the loudness scan may supersede it. */
    bool live = an->wave.progressive && !an->wave.fed &&
                (an->wave.state == MAK_WAVE_PROGRESSIVE ||
                 an->wave.state == MAK_WAVE_ROLLING);
    mp_mutex_unlock(&an->wave_lock);
    return live;
}

/* Fold [n] mono Float32 samples — already converted + downmixed by the
 * af-tap dispatcher — into the PROGRESSIVE envelope, per-bin by source
 * position. The first sample is at media time [pts_secs]; [rate] is the
 * frame's sample rate (sample j sits at pts_secs + j/rate). Binning goes
 * through the shared kernel (same mapping as the bulk path); a run-walk
 * reduces each contiguous same-bin run to one min/max widen plus one energy
 * add (mak_fold_run). The
 * frame is dropped once [an] was cancelled. Grows the high-water
 * valid_bins so the reader emits only what playback has reached. */
void mak_waveform_fold_samples(struct mak_analysis *an, const float *mono,
                               int n, double pts_secs, int rate)
{
    if (!mono || n <= 0 || rate <= 0) return;
    if (!(pts_secs >= 0)) return;            /* also rejects NaN */
    /* The bounds of every axis (see mak_waveform_arm_fed): a timestamp or
     * a rate past them has no bin, and their products below, sample
     * positions and bin numbers, stay inside an int64. */
    if (pts_secs > MAK_WAVEFORM_FED_MAX_SECS ||
        rate > MAK_WAVEFORM_FED_MAX_RATE)
        return;
    mp_mutex_lock(&an->wave_lock);
    if (mak_analysis_live(an) && an->wave.progressive && an->wave.bins > 0 &&
        an->wave.bins_min && an->wave.bins_max && an->wave.bins_sq &&
        an->wave.bins_n && an->wave.bins_filled) {
        if (an->wave.rolling && an->wave.state == MAK_WAVE_ROLLING &&
            an->wave.roll_bin_secs > 0) {
            /* ROLLING: absolute media-time bins into the linear sliding
             * window. Invariant: bins_filled[k]==0 for k >= valid_bins, so a
             * first touch always seeds; eviction (memmove + memset) keeps it. */
            const double bs  = an->wave.roll_bin_secs;
            const int    cap = an->wave.bins;
            int i = 0;
            while (i < n) {
                int64_t ab = (int64_t)((pts_secs + (double)i / rate) / bs);
                if (ab < an->wave.roll_base_bin) { i++; continue; }
                int64_t local = ab - an->wave.roll_base_bin;
                /* Backstop: slide the window forward if it would overflow
                 * capacity (the demuxer normally evicts well before this). */
                if (local >= cap) {
                    int64_t shift = local - (cap - 1);
                    if (shift >= an->wave.valid_bins) {
                        an->wave.valid_bins = 0;
                    } else {
                        int keep = an->wave.valid_bins - (int)shift;
                        memmove(an->wave.bins_min, an->wave.bins_min + shift,
                                (size_t)keep * sizeof(float));
                        memmove(an->wave.bins_max, an->wave.bins_max + shift,
                                (size_t)keep * sizeof(float));
                        memmove(an->wave.bins_sq, an->wave.bins_sq + shift,
                                (size_t)keep * sizeof(double));
                        memmove(an->wave.bins_n, an->wave.bins_n + shift,
                                (size_t)keep * sizeof(uint32_t));
                        memmove(an->wave.bins_filled, an->wave.bins_filled + shift,
                                (size_t)keep);
                        an->wave.valid_bins = keep;
                    }
                    an->wave.roll_base_bin += shift;
                    mak_wave_roll_clear_tail(an, cap);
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
                             &an->wave.bins_min[li], &an->wave.bins_max[li],
                             &an->wave.bins_sq[li], &an->wave.bins_n[li],
                             &an->wave.bins_filled[li]);
                if (li + 1 > an->wave.valid_bins)
                    an->wave.valid_bins = li + 1;
                i = j;
            }
        } else if (an->wave.state == MAK_WAVE_PROGRESSIVE &&
                   an->wave.duration_secs > 0) {
            const int     bins  = an->wave.bins;
            const int64_t total = (int64_t)(an->wave.duration_secs * rate);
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
                             &an->wave.bins_min[b], &an->wave.bins_max[b],
                             &an->wave.bins_sq[b], &an->wave.bins_n[b],
                             &an->wave.bins_filled[b]);
                if ((int)b + 1 > an->wave.valid_bins)
                    an->wave.valid_bins = (int)b + 1;
                i = j;
            }
        }
    }
    mp_mutex_unlock(&an->wave_lock);
}
