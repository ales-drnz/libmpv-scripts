/* MAK_WAVEFORM_PATCH_V5 ─── waveform product (min/max/RMS amplitude envelope).
 *
 * Owns the visible waveform state `g_wave`: the generation/lifecycle, the
 * gate, and the interface (begin_generation / mark_* / publish_partial /
 * commit / drop_partial) the bulk engine (mak_scan_coord.c) fills it through.
 * The other parts are listed in mak_waveform_internal.h.
 *
 * References no loudness symbol, so the bulk patch compiles and links
 * standalone. See mak_waveform.h for the API and patch_bulk_analysis.py for the
 * design rationale. */
#include <math.h>
#include "audio/mak_waveform_internal.h"

/* Master gate. OFF by default — the analyzer does nothing until a
 * waveform-enabled set lands. */
atomic_bool g_wave_enabled = false;

/* The lock lives OUTSIDE the state struct on purpose: Darwin's
 * PTHREAD_MUTEX_INITIALIZER carries a non-zero signature, and a single
 * initialized member drags the WHOLE struct out of __bss into __data —
 * every embedded buffer byte then ships as on-disk zeros (~0.5 MiB per
 * Apple slice for the ring structs). A separate statically-initialized
 * lock plus a zero-init struct keeps identical semantics at zero file
 * cost. (ELF/PE are immune: their static lock initializers are all
 * zero.) */
mp_mutex g_wave_lock = MP_STATIC_MUTEX_INITIALIZER;
struct mak_wave g_wave;   /* zero-init: state == MAK_WAVE_IDLE */

void mak_wave_reset_locked(void)
{
    if (g_wave.bins_min) {
        av_free(g_wave.bins_min);
        g_wave.bins_min = NULL;
    }
    if (g_wave.bins_max) {
        av_free(g_wave.bins_max);
        g_wave.bins_max = NULL;
    }
    if (g_wave.bins_sq) {
        av_free(g_wave.bins_sq);
        g_wave.bins_sq = NULL;
    }
    if (g_wave.bins_n) {
        av_free(g_wave.bins_n);
        g_wave.bins_n = NULL;
    }
    if (g_wave.bins_filled) {
        av_free(g_wave.bins_filled);
        g_wave.bins_filled = NULL;
    }
    g_wave.bins          = 0;
    g_wave.valid_bins    = 0;
    g_wave.coverage_bins = 0;
    g_wave.duration_us   = 0;
    g_wave.progressive   = false;
    g_wave.fed           = false;
    g_wave.fed_total     = 0;
    g_wave.fed_grows     = false;
    g_wave.fed_grown     = false;
    g_wave.duration_secs = 0;
    g_wave.rolling        = false;
    g_wave.roll_base_bin  = 0;
    g_wave.roll_bin_secs  = 0;
}

static void set_state_if_current(int gen, enum mak_wave_state s)
{
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen)
        g_wave.state = s;
    mp_mutex_unlock(&g_wave_lock);
}

/* ── scan-engine interface ────────────────────────────────────────────── */

int mak_waveform_begin_generation(void)
{
    /* Bump the generation up front so any in-flight coordinator/workers and
     * af-tap folds from the previous track self-cancel, and reset the visible
     * state to "decoding" so a wrapper polling before the strategy arms does
     * not see a stale "ready" from the previous track. */
    int new_gen = atomic_fetch_add(&g_wave.current_gen, 1) + 1;
    mp_mutex_lock(&g_wave_lock);
    g_wave.state = MAK_WAVE_DECODING;
    mak_wave_reset_locked();
    mp_mutex_unlock(&g_wave_lock);
    return new_gen;
}

int mak_waveform_ready_gen(void)
{
    mp_mutex_lock(&g_wave_lock);
    int gen = g_wave.state == MAK_WAVE_READY
            ? atomic_load(&g_wave.current_gen) : 0;
    mp_mutex_unlock(&g_wave_lock);
    return gen;
}

void mak_waveform_mark_decoding(int gen) { set_state_if_current(gen, MAK_WAVE_DECODING); }
void mak_waveform_mark_failed(int gen)   { set_state_if_current(gen, MAK_WAVE_FAILED); }

int mak_waveform_cancel_running(void)
{
    int new_gen = 0;
    mp_mutex_lock(&g_wave_lock);
    /* Checked and bumped in one critical section: a commit checks the
     * generation under this lock too, so a READY that just landed stays,
     * and one that comes after is refused. */
    if (g_wave.state == MAK_WAVE_DECODING ||
        (g_wave.fed && g_wave.state == MAK_WAVE_PROGRESSIVE)) {
        new_gen = atomic_fetch_add(&g_wave.current_gen, 1) + 1;
        mak_wave_reset_locked();
        g_wave.state = MAK_WAVE_FAILED;
    }
    mp_mutex_unlock(&g_wave_lock);
    return new_gen;
}

void mak_waveform_publish_partial(int gen, int bins, int64_t duration_us,
                                  int nregions, const int *bin_start,
                                  const int *cnt, const float *src_min,
                                  const float *src_max, const double *src_sq,
                                  const uint32_t *src_n,
                                  const uint8_t *const *src_filled,
                                  int coverage_bins)
{
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) != gen) {
        mp_mutex_unlock(&g_wave_lock);
        return;
    }
    /* First call: allocate the g_wave-OWNED partial buffer (begin_generation
     * reset g_wave, so the arrays are NULL). We NEVER alias the engine's worker
     * arrays into g_wave, so mak_wave_reset_locked() on the core thread frees
     * only g_wave-owned memory. valid_bins stays 0 so the reader emits the
     * FULL axis and the per-bin mask drives rendering. */
    if (!g_wave.bins_min && !g_wave.bins_max && !g_wave.bins_filled) {
        float    *pmin = av_calloc(bins, sizeof(float));
        float    *pmax = av_calloc(bins, sizeof(float));
        double   *psq  = av_calloc(bins, sizeof(double));
        uint32_t *pn   = av_calloc(bins, sizeof(uint32_t));
        uint8_t  *pfil = av_calloc(bins, sizeof(uint8_t));
        if (pmin && pmax && psq && pn && pfil) {
            g_wave.bins          = bins;
            g_wave.valid_bins    = 0;
            g_wave.coverage_bins = 0;
            g_wave.bins_min      = pmin;
            g_wave.bins_max      = pmax;
            g_wave.bins_sq       = psq;
            g_wave.bins_n        = pn;
            g_wave.bins_filled   = pfil;
            g_wave.progressive   = false;
            g_wave.rolling       = false;
            g_wave.duration_us   = duration_us;
            g_wave.state         = MAK_WAVE_DECODING;
        } else {
            if (pmin) av_free(pmin);
            if (pmax) av_free(pmax);
            if (psq)  av_free(psq);
            if (pn)   av_free(pn);
            if (pfil) av_free(pfil);
            mp_mutex_unlock(&g_wave_lock);
            return;   /* alloc failed: skip live surfacing, commit at join */
        }
    }
    /* Copy each region's sealed prefix into the g_wave-owned arrays. The
     * caller's ACQUIRE of the high-waters happened-before this on the same
     * thread, so bins [0,cnt) are visible; the workers only touch indices
     * >= cnt, so no slot is concurrently read and written.
     *
     * Source-array asymmetry: src_min/src_max/src_sq/src_n are the engine's
     * GLOBAL bin arrays (read at +off, the region's global offset), but
     * src_filled[w] is
     * the worker's PER-REGION mask, local-indexed from 0 — both land the same
     * global destination range [off, off+h). */
    if (g_wave.bins == bins && g_wave.bins_min && g_wave.bins_max &&
        g_wave.bins_sq && g_wave.bins_n && g_wave.bins_filled) {
        for (int w = 0; w < nregions; w++) {
            int off = bin_start[w];
            int h   = cnt[w];
            if (h <= 0) continue;
            if (off < 0 || off + h > bins) continue;   /* defensive */
            memcpy(g_wave.bins_min + off, src_min + off,
                   (size_t)h * sizeof(float));
            memcpy(g_wave.bins_max + off, src_max + off,
                   (size_t)h * sizeof(float));
            memcpy(g_wave.bins_sq + off, src_sq + off,
                   (size_t)h * sizeof(double));
            memcpy(g_wave.bins_n + off, src_n + off,
                   (size_t)h * sizeof(uint32_t));
            if (src_filled[w])
                memcpy(g_wave.bins_filled + off, src_filled[w], (size_t)h);
        }
        g_wave.coverage_bins = coverage_bins;
    }
    mp_mutex_unlock(&g_wave_lock);
}

bool mak_waveform_commit(int gen, int bins, int64_t duration_us,
                         float *min, float *max, double *sq, uint32_t *n,
                         uint8_t *filled, int valid_bins)
{
    bool took = false;
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen) {
        if (g_wave.bins_min) av_free(g_wave.bins_min);
        if (g_wave.bins_max) av_free(g_wave.bins_max);
        if (g_wave.bins_sq) av_free(g_wave.bins_sq);
        if (g_wave.bins_n) av_free(g_wave.bins_n);
        if (g_wave.bins_filled) av_free(g_wave.bins_filled);
        g_wave.bins          = bins;
        g_wave.valid_bins    = valid_bins;
        g_wave.coverage_bins = valid_bins;   /* fully covered at READY */
        g_wave.bins_min      = min;
        g_wave.bins_max      = max;
        g_wave.bins_sq       = sq;
        g_wave.bins_n        = n;
        g_wave.bins_filled   = filled;
        g_wave.duration_us   = duration_us;
        g_wave.state         = MAK_WAVE_READY;
        took = true;
    }
    mp_mutex_unlock(&g_wave_lock);
    return took;
}

void mak_waveform_drop_partial(int gen)
{
    /* The engine's fail path: drop any partial bulk envelope so FAILED never
     * leaves stale partial data referenced. Only our own bulk partial (state
     * DECODING) is dropped; a newer generation has its own buffer and is left
     * alone. The buffer is g_wave-owned, so reset frees it. */
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen &&
        g_wave.state == MAK_WAVE_DECODING)
        mak_wave_reset_locked();
    mp_mutex_unlock(&g_wave_lock);
}

/* ── public entry points ─────────────────────────────────────────── */

void mak_waveform_stop(void)
{
    int new_gen = atomic_fetch_add(&g_wave.current_gen, 1) + 1;
    mp_mutex_lock(&g_wave_lock);
    g_wave.state = MAK_WAVE_IDLE;
    mak_wave_reset_locked();
    mp_mutex_unlock(&g_wave_lock);
    (void)new_gen;
}

bool mak_waveform_set_enabled(bool on)
{
    bool was_on = atomic_exchange(&g_wave_enabled, on);
    /* Turning the gate off also cancels any in-flight analysis and
     * clears the visible state. Only on a real change: with the flag
     * already off the running pass belongs to the loudness scan. */
    if (!on && was_on)
        mak_waveform_stop();
    return was_on;
}

bool mak_waveform_is_enabled(void)
{
    return atomic_load(&g_wave_enabled);
}

/* Live generation, captured at the af-tap call site and handed back to
 * mak_waveform_fold_samples so a frame from a torn-down chain (the
 * previous track) is dropped instead of folded into the new envelope. */
int mak_waveform_current_gen(void)
{
    return atomic_load(&g_wave.current_gen);
}
