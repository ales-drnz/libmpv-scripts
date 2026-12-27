/* MAK_WAVEFORM_PATCH_V5 ─── waveform product (min/max/RMS amplitude envelope).
 *
 * The gate, and the interface (mark_* / publish_partial / commit /
 * drop_partial) the bulk engine (mak_scan_coord.c) fills the waveform of an
 * analysis through.
 * The other parts are listed in mak_waveform_internal.h.
 *
 * References no loudness symbol, so the bulk patch compiles and links
 * standalone. See mak_waveform.h for the API and patch_bulk_analysis.py for the
 * design rationale. */
#include <math.h>
#include "audio/mak_core.h"
#include "audio/mak_waveform_internal.h"

void mak_wave_reset_locked(struct mak_analysis *an)
{
    if (an->wave.bins_min) {
        av_free(an->wave.bins_min);
        an->wave.bins_min = NULL;
    }
    if (an->wave.bins_max) {
        av_free(an->wave.bins_max);
        an->wave.bins_max = NULL;
    }
    if (an->wave.bins_sq) {
        av_free(an->wave.bins_sq);
        an->wave.bins_sq = NULL;
    }
    if (an->wave.bins_n) {
        av_free(an->wave.bins_n);
        an->wave.bins_n = NULL;
    }
    if (an->wave.bins_filled) {
        av_free(an->wave.bins_filled);
        an->wave.bins_filled = NULL;
    }
    an->wave.bins          = 0;
    an->wave.valid_bins    = 0;
    an->wave.coverage_bins = 0;
    an->wave.duration_us   = 0;
    an->wave.progressive   = false;
    an->wave.fed           = false;
    an->wave.fed_total     = 0;
    an->wave.fed_grows     = false;
    an->wave.fed_grown     = false;
    an->wave.duration_secs = 0;
    an->wave.rolling        = false;
    an->wave.roll_base_bin  = 0;
    an->wave.roll_bin_secs  = 0;
}

static void set_state_if_live(struct mak_analysis *an, enum mak_wave_state s)
{
    mp_mutex_lock(&an->wave_lock);
    if (mak_analysis_live(an))
        an->wave.state = s;
    mp_mutex_unlock(&an->wave_lock);
}

/* ── scan-engine interface ────────────────────────────────────────────── */

bool mak_waveform_is_ready(struct mak_analysis *an)
{
    mp_mutex_lock(&an->wave_lock);
    bool ready = an->wave.state == MAK_WAVE_READY;
    mp_mutex_unlock(&an->wave_lock);
    return ready;
}

void mak_waveform_mark_decoding(struct mak_analysis *an) { set_state_if_live(an, MAK_WAVE_DECODING); }
void mak_waveform_mark_failed(struct mak_analysis *an)   { set_state_if_live(an, MAK_WAVE_FAILED); }

bool mak_waveform_cancel_running(struct mak_analysis *an)
{
    bool cancelled = false;
    mp_mutex_lock(&an->wave_lock);
    /* Checked and cancelled in one critical section: a commit checks under
     * this lock too, so a READY that just landed stays, and one that comes
     * after is refused. */
    if (an->wave.state == MAK_WAVE_DECODING ||
        (an->wave.fed && an->wave.state == MAK_WAVE_PROGRESSIVE)) {
        atomic_store(&an->cancelled, true);
        mak_wave_reset_locked(an);
        an->wave.state = MAK_WAVE_FAILED;
        cancelled = true;
    }
    mp_mutex_unlock(&an->wave_lock);
    return cancelled;
}

void mak_waveform_publish_partial(struct mak_analysis *an, int bins, int64_t duration_us,
                                  int nregions, const int *bin_start,
                                  const int *cnt, const float *src_min,
                                  const float *src_max, const double *src_sq,
                                  const uint32_t *src_n,
                                  const uint8_t *const *src_filled,
                                  int coverage_bins)
{
    mp_mutex_lock(&an->wave_lock);
    if (!mak_analysis_live(an)) {
        mp_mutex_unlock(&an->wave_lock);
        return;
    }
    /* First call: allocate the partial buffer the analysis OWNS (a new one
     * has none). We NEVER alias the engine's worker arrays into it, so
     * mak_wave_reset_locked() on the core thread frees only its own memory. valid_bins stays 0 so the reader emits the
     * FULL axis and the per-bin mask drives rendering. */
    if (!an->wave.bins_min && !an->wave.bins_max && !an->wave.bins_filled) {
        float    *pmin = av_calloc(bins, sizeof(float));
        float    *pmax = av_calloc(bins, sizeof(float));
        double   *psq  = av_calloc(bins, sizeof(double));
        uint32_t *pn   = av_calloc(bins, sizeof(uint32_t));
        uint8_t  *pfil = av_calloc(bins, sizeof(uint8_t));
        if (pmin && pmax && psq && pn && pfil) {
            an->wave.bins          = bins;
            an->wave.valid_bins    = 0;
            an->wave.coverage_bins = 0;
            an->wave.bins_min      = pmin;
            an->wave.bins_max      = pmax;
            an->wave.bins_sq       = psq;
            an->wave.bins_n        = pn;
            an->wave.bins_filled   = pfil;
            an->wave.progressive   = false;
            an->wave.rolling       = false;
            an->wave.duration_us   = duration_us;
            an->wave.state         = MAK_WAVE_DECODING;
        } else {
            if (pmin) av_free(pmin);
            if (pmax) av_free(pmax);
            if (psq)  av_free(psq);
            if (pn)   av_free(pn);
            if (pfil) av_free(pfil);
            mp_mutex_unlock(&an->wave_lock);
            return;   /* alloc failed: skip live surfacing, commit at join */
        }
    }
    /* Copy each region's sealed prefix into the owned arrays. The
     * caller's ACQUIRE of the high-waters happened-before this on the same
     * thread, so bins [0,cnt) are visible; the workers only touch indices
     * >= cnt, so no slot is concurrently read and written.
     *
     * Source-array asymmetry: src_min/src_max/src_sq/src_n are the engine's
     * GLOBAL bin arrays (read at +off, the region's global offset), but
     * src_filled[w] is
     * the worker's PER-REGION mask, local-indexed from 0 — both land the same
     * global destination range [off, off+h). */
    if (an->wave.bins == bins && an->wave.bins_min && an->wave.bins_max &&
        an->wave.bins_sq && an->wave.bins_n && an->wave.bins_filled) {
        for (int w = 0; w < nregions; w++) {
            int off = bin_start[w];
            int h   = cnt[w];
            if (h <= 0) continue;
            if (off < 0 || off + h > bins) continue;   /* defensive */
            memcpy(an->wave.bins_min + off, src_min + off,
                   (size_t)h * sizeof(float));
            memcpy(an->wave.bins_max + off, src_max + off,
                   (size_t)h * sizeof(float));
            memcpy(an->wave.bins_sq + off, src_sq + off,
                   (size_t)h * sizeof(double));
            memcpy(an->wave.bins_n + off, src_n + off,
                   (size_t)h * sizeof(uint32_t));
            if (src_filled[w])
                memcpy(an->wave.bins_filled + off, src_filled[w], (size_t)h);
        }
        an->wave.coverage_bins = coverage_bins;
    }
    mp_mutex_unlock(&an->wave_lock);
}

bool mak_waveform_commit(struct mak_analysis *an, int bins, int64_t duration_us,
                         float *min, float *max, double *sq, uint32_t *n,
                         uint8_t *filled, int valid_bins)
{
    bool took = false;
    mp_mutex_lock(&an->wave_lock);
    if (mak_analysis_live(an)) {
        if (an->wave.bins_min) av_free(an->wave.bins_min);
        if (an->wave.bins_max) av_free(an->wave.bins_max);
        if (an->wave.bins_sq) av_free(an->wave.bins_sq);
        if (an->wave.bins_n) av_free(an->wave.bins_n);
        if (an->wave.bins_filled) av_free(an->wave.bins_filled);
        an->wave.bins          = bins;
        an->wave.valid_bins    = valid_bins;
        an->wave.coverage_bins = valid_bins;   /* fully covered at READY */
        an->wave.bins_min      = min;
        an->wave.bins_max      = max;
        an->wave.bins_sq       = sq;
        an->wave.bins_n        = n;
        an->wave.bins_filled   = filled;
        an->wave.duration_us   = duration_us;
        an->wave.state         = MAK_WAVE_READY;
        took = true;
    }
    mp_mutex_unlock(&an->wave_lock);
    return took;
}

void mak_waveform_drop_partial(struct mak_analysis *an)
{
    /* The engine's fail path: drop any partial bulk envelope so FAILED never
     * leaves stale partial data referenced. Only our own bulk partial (state
     * DECODING) is dropped; a cancelled one was cleared already. The buffer is owned, so reset frees it. */
    mp_mutex_lock(&an->wave_lock);
    if (mak_analysis_live(an) &&
        an->wave.state == MAK_WAVE_DECODING)
        mak_wave_reset_locked(an);
    mp_mutex_unlock(&an->wave_lock);
}

/* ── public entry points ─────────────────────────────────────────── */

void mak_waveform_stop(struct mak_analysis *an)
{
    mp_mutex_lock(&an->wave_lock);
    atomic_store(&an->cancelled, true);
    an->wave.state = MAK_WAVE_IDLE;
    mak_wave_reset_locked(an);
    mp_mutex_unlock(&an->wave_lock);
}

bool mak_waveform_set_enabled(struct mak_core *core, bool on)
{
    bool was_on = core->waveform_on;
    core->waveform_on = on;
    /* Turning the gate off also cancels any in-flight analysis and
     * clears the visible state. Only on a real change: with the flag
     * already off the running pass belongs to the loudness scan. */
    if (!on && was_on)
        mak_waveform_stop(mak_analysis_current(core));
    return was_on;
}

bool mak_waveform_is_enabled(struct mak_core *core)
{
    return core->waveform_on;
}
