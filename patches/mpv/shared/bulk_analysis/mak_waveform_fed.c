/* MAK_WAVEFORM_PATCH_V5 ─── the waveform one sequential decode fills.
 *
 * The cache-fed pass (mak_feed.c) and the single worker of the bulk scan
 * fold here, on an axis that doubles when the audio is longer than the file
 * declares. */
#include "audio/mak_waveform_internal.h"

/* Arm the PROGRESSIVE envelope the cache-fed engine (mak_feed.c) grows
 * through mak_waveform_fold_fed, with the af-tap fold off: the bulk
 * resolution over the bulk axis, so a fed envelope equals a parallel one.
 * With [grows] the audio may go on past the declared length: up to
 * MAK_SCAN_OVER_SLACK_SECS of it joins the last bin, and more doubles the
 * axis as often as it takes, each time joining the bins two by two, which
 * gives the same bins as an axis of that length from the start.
 * Returns false, leaving the state as it is, when [my_gen] is stale, the
 * duration or the rate is out of range, or an allocation fails. */
bool mak_waveform_arm_fed(int my_gen, double duration_secs, int rate,
                          bool grows)
{
    /* The whole file is decoded, so the bulk resolution applies: one bin per
     * sample at most for a very short track. The axis is the one the bulk
     * coordinator builds from the same duration (whole microseconds times
     * the rate, truncated), so the two paths produce the same bins. */
    if (!(duration_secs > 0 && duration_secs <= MAK_WAVEFORM_FED_MAX_SECS) ||
        rate <= 0 || rate > MAK_WAVEFORM_FED_MAX_RATE)
        return false;
    int64_t duration_us = llround(duration_secs * 1e6);
    int64_t total = duration_us * rate / 1000000;
    int fbins = total > MAK_WAVEFORM_BINS ? MAK_WAVEFORM_BINS : (int)total;
    if (fbins < 1)
        return false;
    const int cap = 2 * fbins;
    float    *fmin = av_calloc(cap, sizeof(float));
    float    *fmax = av_calloc(cap, sizeof(float));
    double   *fsq  = av_calloc(cap, sizeof(double));
    uint32_t *fn   = av_calloc(cap, sizeof(uint32_t));
    uint8_t  *ffil = av_calloc(cap, sizeof(uint8_t));
    bool armed = false;
    mp_mutex_lock(&g_wave_lock);
    if (fmin && fmax && fsq && fn && ffil &&
        atomic_load(&g_wave.current_gen) == my_gen) {
        mak_wave_reset_locked();
        g_wave.bins          = fbins;
        g_wave.bins_min      = fmin;
        g_wave.bins_max      = fmax;
        g_wave.bins_sq       = fsq;
        g_wave.bins_n        = fn;
        g_wave.bins_filled   = ffil;
        g_wave.duration_secs = duration_secs;
        g_wave.duration_us   = duration_us;
        g_wave.progressive   = true;
        g_wave.fed           = true;
        g_wave.fed_total     = total;
        g_wave.fed_grows     = grows;
        g_wave.fed_slack     = (int64_t)(MAK_SCAN_OVER_SLACK_SECS * rate);
        g_wave.fed_max       = (int64_t)MAK_WAVEFORM_FED_MAX_SECS * rate;
        g_wave.state         = MAK_WAVE_PROGRESSIVE;
        armed = true;
    }
    mp_mutex_unlock(&g_wave_lock);
    if (!armed) {
        av_free(fmin);
        av_free(fmax);
        av_free(fsq);
        av_free(fn);
        av_free(ffil);
    }
    return armed;
}

/* Adds bin [from] of the fed envelope to bin [to] and empties it. */
static void fed_join_bin_locked(int to, int from)
{
    if (!g_wave.bins_filled[from])
        return;
    float    lo = g_wave.bins_min[from], hi = g_wave.bins_max[from];
    double   sq = g_wave.bins_sq[from];
    uint32_t n  = g_wave.bins_n[from];
    g_wave.bins_min[from] = g_wave.bins_max[from] = 0;
    g_wave.bins_sq[from]     = 0;
    g_wave.bins_n[from]      = 0;
    g_wave.bins_filled[from] = 0;
    mak_fold_run(lo, hi, sq, n, &g_wave.bins_min[to], &g_wave.bins_max[to],
                 &g_wave.bins_sq[to], &g_wave.bins_n[to],
                 &g_wave.bins_filled[to]);
}

/* Doubles the axis of the fed envelope. The bin of a sample on an axis twice
 * as long is half its bin on this one, rounded down. Returns false at the
 * longest axis there is. */
static bool fed_grow_locked(void)
{
    if (g_wave.fed_total > g_wave.fed_max / 2)
        return false;
    for (int b = 0; b < 2 * g_wave.bins; b++) {
        if (b / 2 != b)
            fed_join_bin_locked(b / 2, b);
    }
    g_wave.fed_total     *= 2;
    g_wave.duration_us   *= 2;
    g_wave.duration_secs *= 2;
    g_wave.valid_bins     = (g_wave.valid_bins + 1) / 2;
    g_wave.fed_grown      = true;
    return true;
}

bool mak_waveform_fed_complete(int gen)
{
    bool done = false;
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen && g_wave.fed &&
        g_wave.state == MAK_WAVE_PROGRESSIVE) {
        /* The little audio past the axis goes in its last bin. */
        for (int b = g_wave.bins; b < 2 * g_wave.bins && g_wave.bins_filled; b++)
            fed_join_bin_locked(g_wave.bins - 1, b);
        /* Trimmed like the bulk commit: the reader emits the bins up to the
         * last one filled, dropping the tail a duration overshoot leaves. */
        int valid = 0;
        for (int b = g_wave.bins - 1; b >= 0 && g_wave.bins_filled; b--) {
            if (g_wave.bins_filled[b]) {
                valid = b + 1;
                break;
            }
        }
        /* An axis that grew ends with the audio. */
        if (g_wave.fed_grown && valid > 0) {
            g_wave.duration_us   = g_wave.duration_us * valid / g_wave.bins;
            g_wave.duration_secs = g_wave.duration_us / 1e6;
            g_wave.bins          = valid;
        }
        g_wave.progressive   = false;
        g_wave.fed           = false;
        g_wave.valid_bins    = valid;
        g_wave.coverage_bins = valid;
        g_wave.state         = MAK_WAVE_READY;
        done = true;
    }
    mp_mutex_unlock(&g_wave_lock);
    return done;
}

bool mak_waveform_fed_abandon(int gen)
{
    bool done = false;
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen && g_wave.fed &&
        g_wave.state == MAK_WAVE_PROGRESSIVE) {
        /* Back to the state a fresh generation starts from, so the re-open
         * builds its envelope as if the feed had never run. */
        mak_wave_reset_locked();
        g_wave.state = MAK_WAVE_DECODING;
        done = true;
    }
    mp_mutex_unlock(&g_wave_lock);
    return done;
}

/* Fold [n] mono samples of the cache-fed pass, the first at sequential
 * source sample [first_sample]. Binned sample by sample as the bulk worker's
 * process_samples() does (same mapping, same accumulation order), so a fed
 * envelope equals a parallel one. Samples past an axis that does not grow are
 * dropped. */
void mak_waveform_fold_fed(const float *mono, int n, int64_t first_sample,
                           int gen)
{
    if (!mono || n <= 0) return;
    mp_mutex_lock(&g_wave_lock);
    if (atomic_load(&g_wave.current_gen) == gen && g_wave.fed &&
        g_wave.state == MAK_WAVE_PROGRESSIVE && g_wave.bins > 0 &&
        g_wave.fed_total > 0 && g_wave.bins_min && g_wave.bins_max &&
        g_wave.bins_sq && g_wave.bins_n && g_wave.bins_filled) {
        const int     bins  = g_wave.bins;
        int64_t       total = g_wave.fed_total;
        for (int i = 0; i < n; i++) {
            int64_t e = first_sample + i;
            if (e < 0)
                continue;
            /* Past the axis. It grows once the audio past it is more than
             * the slack, or than the bins kept for it. e * bins stays
             * inside int64 below the longest axis. */
            if (e >= total) {
                if (!g_wave.fed_grows || e >= g_wave.fed_max)
                    break;
                while ((e >= total + g_wave.fed_slack || e / 2 >= total) &&
                       fed_grow_locked())
                    total = g_wave.fed_total;
                if (e / 2 >= total)
                    break;
            }
            int64_t b = e * bins / total;
            if (b >= 2 * bins)
                break;
            float s = mono[i];
            if (!g_wave.bins_filled[b]) {
                g_wave.bins_min[b] = s;
                g_wave.bins_max[b] = s;
                g_wave.bins_filled[b] = 1;
            } else {
                if (s < g_wave.bins_min[b]) g_wave.bins_min[b] = s;
                if (s > g_wave.bins_max[b]) g_wave.bins_max[b] = s;
            }
            g_wave.bins_sq[b] += (double)s * s;
            g_wave.bins_n[b]++;
            if (b < bins && (int)b + 1 > g_wave.valid_bins)
                g_wave.valid_bins = (int)b + 1;
        }
    }
    mp_mutex_unlock(&g_wave_lock);
}
