/* MAK_LOUDNESS_PATCH_V4 ─── offline loudness scan (EBU R128 / BS.1770).
 * The merge of the workers' slices, the result and its reader. See
 * mak_loudness.h for the architecture and the merge math. */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>

#include "mpv_talloc.h"
#include "osdep/threads.h"
#include <mpv/client.h>

#include "audio/mak_analysis.h"
#include "audio/mak_core.h"
#include "audio/mak_loudness.h"
#include "audio/mak_wave_fold.h"
#include "audio/mak_waveform.h"

/* ─── the result ─────────────────────────────────────────────────── */

static const char *loud_state_string(enum mak_loud_state s)
{
    switch (s) {
        case MAK_LOUD_SCANNING:    return "scanning";
        case MAK_LOUD_READY:       return "ready";
        case MAK_LOUD_FAILED:      return "failed";
        case MAK_LOUD_UNAVAILABLE: return "unavailable";
        case MAK_LOUD_IDLE:
        default:                   return "idle";
    }
}

/* Under loud_lock. */
static void loud_clear_locked(struct mak_analysis *an, enum mak_loud_state s)
{
    an->loud = (struct mak_loud){.state = s};
}

/* The flag and the cancel are checked under the lock, as publish does, and
 * the core sets either before it takes that lock to write its own state: a
 * late thread then either writes first, and is overwritten, or writes
 * nothing. */
static void loud_set_state(struct mak_analysis *an, enum mak_loud_state s)
{
    mp_mutex_lock(&an->loud_lock);
    if (atomic_load(&an->loud_on) && mak_analysis_live(an))
        loud_clear_locked(an, s);
    mp_mutex_unlock(&an->loud_lock);
}

void mak_loudness_mark_scanning(struct mak_analysis *an)    { loud_set_state(an, MAK_LOUD_SCANNING); }
void mak_loudness_mark_unavailable(struct mak_analysis *an) { loud_set_state(an, MAK_LOUD_UNAVAILABLE); }
void mak_loudness_mark_failed(struct mak_analysis *an)      { loud_set_state(an, MAK_LOUD_FAILED); }

void mak_loudness_cancelled(struct mak_analysis *an)
{
    mp_mutex_lock(&an->loud_lock);
    if (atomic_load(&an->loud_on))
        loud_clear_locked(an, MAK_LOUD_FAILED);
    mp_mutex_unlock(&an->loud_lock);
}

bool mak_loudness_set_enabled(struct mak_core *core, bool on)
{
    bool was_on = core->loudness_on;
    core->loudness_on = on;
    struct mak_analysis *an = mak_analysis_current(core);
    atomic_store(&an->loud_on, on);
    if (!on) {
        mp_mutex_lock(&an->loud_lock);
        loud_clear_locked(an, MAK_LOUD_IDLE);
        mp_mutex_unlock(&an->loud_lock);
    }
    return was_on;
}

bool mak_loudness_is_enabled(struct mak_core *core)
{
    return core->loudness_on;
}

bool mak_loudness_wanted(struct mak_analysis *an)
{
    return atomic_load(&an->loud_on);
}

bool mak_loudness_is_scanning(struct mak_analysis *an)
{
    mp_mutex_lock(&an->loud_lock);
    bool scanning = an->loud.state == MAK_LOUD_SCANNING;
    mp_mutex_unlock(&an->loud_lock);
    return scanning;
}

bool mak_loudness_is_ready(struct mak_analysis *an)
{
    mp_mutex_lock(&an->loud_lock);
    bool ready = an->loud.state == MAK_LOUD_READY;
    mp_mutex_unlock(&an->loud_lock);
    return ready;
}

/* energy → loudness; the -0.691 offset is the BS.1770 calibration. */
static inline double energy_to_lufs(double e)
{
    return -0.691 + 10.0 * log10(e > 0 ? e : 1e-15);
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

void mak_loudness_publish(struct mak_analysis *an,
                          struct mak_loud_slice *slices, int n,
                          int sample_rate)
{
    /* Concatenate the slices onto one global sub-block array. */
    int64_t first = INT64_MAX, last = INT64_MIN;
    double sample_peak = 0, true_peak = 0;
    for (int i = 0; i < n; i++) {
        if (slices[i].n_subblocks <= 0) continue;
        if (slices[i].first_subblock < first)
            first = slices[i].first_subblock;
        int64_t e = slices[i].first_subblock + slices[i].n_subblocks;
        if (e > last) last = e;
        if (slices[i].sample_peak > sample_peak)
            sample_peak = slices[i].sample_peak;
        if (slices[i].true_peak > true_peak)
            true_peak = slices[i].true_peak;
    }

    bool want = atomic_load(&an->loud_on) &&
                mak_analysis_live(an);
    /* The slices of one file span MAK_LOUD_MAX_SECS at most (their
     * accumulators refuse more); anything wider is not a grid to merge. */
    if (!want || first == INT64_MAX || last <= first ||
        last - first > (int64_t)MAK_LOUD_MAX_SECS *
                       MAK_LOUD_SUBBLOCK_HOPS_PER_SEC + 1) {
        for (int i = 0; i < n; i++) mak_loud_slice_free(&slices[i]);
        if (want) loud_set_state(an, MAK_LOUD_FAILED);
        return;
    }

    int total = (int)(last - first);
    double  *sums   = av_calloc(total, sizeof(double));
    int64_t *counts = av_calloc(total, sizeof(int64_t));
    /* worst case one momentary energy per sub-block */
    double *mom = av_malloc((size_t)total * sizeof(double));
    double *st  = av_malloc((size_t)total * sizeof(double));
    if (!sums || !counts || !mom || !st) {
        if (sums) av_free(sums);
        if (counts) av_free(counts);
        if (mom) av_free(mom);
        if (st) av_free(st);
        for (int i = 0; i < n; i++) mak_loud_slice_free(&slices[i]);
        loud_set_state(an, MAK_LOUD_FAILED);
        return;
    }
    for (int i = 0; i < n; i++) {
        struct mak_loud_slice *s = &slices[i];
        for (int k = 0; k < s->n_subblocks; k++) {
            int64_t g = s->first_subblock + k - first;
            if (g >= 0 && g < total) {
                sums[g]   += s->subblock_sums[k];
                counts[g] += s->subblock_counts[k];
            }
        }
        mak_loud_slice_free(s);
    }

    /* Expected samples per complete sub-block. */
    int64_t hop = ((int64_t)sample_rate + MAK_LOUD_SUBBLOCK_HOPS_PER_SEC / 2) /
                  MAK_LOUD_SUBBLOCK_HOPS_PER_SEC;

    /* Momentary 400 ms blocks: 4 consecutive complete sub-blocks. */
    int n_mom = 0;
    for (int k = 0; k + 4 <= total; k++) {
        double  esum = 0;
        int64_t csum = 0;
        bool complete = true;
        for (int j = 0; j < 4; j++) {
            if (counts[k + j] < hop) { complete = false; break; }
            esum += sums[k + j];
            csum += counts[k + j];
        }
        if (!complete || csum <= 0) continue;
        mom[n_mom++] = esum / (double)csum;
    }

    /* Integrated: absolute gate (-70), then relative gate (-10 LU). */
    double integrated = -HUGE_VAL;
    int64_t gated_blocks = 0;
    {
        double abs_sum = 0; int abs_n = 0;
        for (int k = 0; k < n_mom; k++) {
            if (energy_to_lufs(mom[k]) > -70.0) {
                abs_sum += mom[k];
                abs_n++;
            }
        }
        if (abs_n > 0) {
            double rel_thresh = energy_to_lufs(abs_sum / abs_n) - 10.0;
            double sum = 0; int cnt = 0;
            for (int k = 0; k < n_mom; k++) {
                if (energy_to_lufs(mom[k]) > -70.0 &&
                    energy_to_lufs(mom[k]) > rel_thresh) {
                    sum += mom[k];
                    cnt++;
                }
            }
            if (cnt > 0) {
                integrated = energy_to_lufs(sum / cnt);
                gated_blocks = cnt;
            }
        }
    }

    /* LRA (EBU Tech 3342): short-term 3 s windows on the same hop grid,
     * absolute gate -70, relative gate -20 LU below the abs-gated mean;
     * LRA = p95 - p10 of the surviving distribution. */
    double lra = 0.0;
    {
        int n_st = 0;
        for (int k = 0; k + 30 <= total; k++) {
            double  esum = 0;
            int64_t csum = 0;
            bool complete = true;
            for (int j = 0; j < 30; j++) {
                if (counts[k + j] < hop) { complete = false; break; }
                esum += sums[k + j];
                csum += counts[k + j];
            }
            if (!complete || csum <= 0) continue;
            st[n_st++] = esum / (double)csum;
        }
        double abs_sum = 0; int abs_n = 0;
        for (int k = 0; k < n_st; k++) {
            if (energy_to_lufs(st[k]) > -70.0) {
                abs_sum += st[k];
                abs_n++;
            }
        }
        if (abs_n > 0) {
            double rel = energy_to_lufs(abs_sum / abs_n) - 20.0;
            int cnt = 0;
            for (int k = 0; k < n_st; k++) {
                double l = energy_to_lufs(st[k]);
                if (l > -70.0 && l > rel)
                    st[cnt++] = l;   /* compact in place, as LUFS */
            }
            if (cnt >= 2) {
                qsort(st, cnt, sizeof(double), cmp_double);
                double p10 = st[(int)((cnt - 1) * 0.10 + 0.5)];
                double p95 = st[(int)((cnt - 1) * 0.95 + 0.5)];
                lra = p95 - p10;
            }
        }
    }

    av_free(sums);
    av_free(counts);
    av_free(mom);
    av_free(st);

    mp_mutex_lock(&an->loud_lock);
    if (atomic_load(&an->loud_on) && mak_analysis_live(an)) {
        if (integrated > -HUGE_VAL) {
            an->loud.state             = MAK_LOUD_READY;
            an->loud.integrated_lufs   = integrated;
            an->loud.lra_lu            = lra;
            an->loud.sample_peak       = sample_peak;
            an->loud.true_peak         = true_peak;
            an->loud.gated_block_count = gated_blocks;
        } else {
            /* nothing above the absolute gate — silence-only track */
            an->loud.state             = MAK_LOUD_READY;
            an->loud.integrated_lufs   = -70.0;
            an->loud.lra_lu            = 0;
            an->loud.sample_peak       = sample_peak;
            an->loud.true_peak         = true_peak;
            an->loud.gated_block_count = 0;
        }
    }
    mp_mutex_unlock(&an->loud_lock);
}

int mak_loudness_read(struct mak_analysis *an, struct mpv_node *out)
{
    if (!out) return -1;

    mp_mutex_lock(&an->loud_lock);
    enum mak_loud_state state = an->loud.state;
    double  integrated = an->loud.integrated_lufs;
    double  lra        = an->loud.lra_lu;
    double  speak      = an->loud.sample_peak;
    double  tpeak      = an->loud.true_peak;
    int64_t blocks     = an->loud.gated_block_count;
    mp_mutex_unlock(&an->loud_lock);

    /* Scanning progress [0,1]: the offline scan rides the bulk waveform decode
     * pass, so its progress IS the waveform's sealed-bin fraction. Read after
     * releasing loud_lock — mak_waveform_decode_fraction() takes wave_lock,
     * so this avoids nesting the two locks. 1.0 when ready, 0 otherwise. */
    double progress = 0.0;
    if (state == MAK_LOUD_SCANNING)
        progress = mak_waveform_decode_fraction(an);
    else if (state == MAK_LOUD_READY)
        progress = 1.0;

    struct mpv_node_list *list = talloc_zero(NULL, struct mpv_node_list);
    list->num    = 7;
    list->keys   = talloc_array(list, char *, 7);
    list->values = talloc_array(list, struct mpv_node, 7);

    list->keys[0] = talloc_strdup(list, "state");
    list->values[0] = (struct mpv_node){
        .format = MPV_FORMAT_STRING,
        .u.string = talloc_strdup(list, loud_state_string(state))};
    list->keys[1] = talloc_strdup(list, "integrated_lufs");
    list->values[1] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = integrated};
    list->keys[2] = talloc_strdup(list, "lra_lu");
    list->values[2] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = lra};
    list->keys[3] = talloc_strdup(list, "sample_peak");
    list->values[3] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = speak};
    list->keys[4] = talloc_strdup(list, "true_peak");
    list->values[4] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = tpeak};
    list->keys[5] = talloc_strdup(list, "gated_block_count");
    list->values[5] = (struct mpv_node){
        .format = MPV_FORMAT_INT64, .u.int64 = blocks};
    /* Live scan progress [0,1] — meaningful while state == "scanning"
     * (1.0 at "ready", 0 otherwise). */
    list->keys[6] = talloc_strdup(list, "progress");
    list->values[6] = (struct mpv_node){
        .format = MPV_FORMAT_DOUBLE, .u.double_ = progress};

    *out = (struct mpv_node){
        .format = MPV_FORMAT_NODE_MAP, .u.list = list};
    return 0;
}
