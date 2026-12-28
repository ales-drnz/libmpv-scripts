/* MAK_TRACK_READER_PATCH_V2 ─── see mak_levels.h. */
#include "audio/mak_levels.h"

#include <math.h>
#include <stdlib.h>

#include "common/common.h"

void mak_range_clear(struct mak_range *r, int channels)
{
    for (int c = 0; c < channels; c++)
        r[c] = (struct mak_range){INFINITY, -INFINITY, 0};
}

/* One channel: every [step]-th value. NULL for silence. */
static void add_channel(struct mak_range *r, int step, const float *samples,
                        int64_t n)
{
    float lo = r->min, hi = r->max;
    double sum = 0;
    for (int64_t i = 0; i < n; i++) {
        float v = samples ? samples[i * step] : 0;
        if (!isfinite(v))
            v = 0;
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
        sum += (double)v * v;
    }
    r->min = lo;
    r->max = hi;
    r->sum += sum;
}

void mak_range_add(struct mak_range *r, int channels, const float *samples,
                   int64_t n)
{
    for (int c = 0; c < channels; c++)
        add_channel(&r[c], channels, samples ? samples + c : NULL, n);
}

static void join(struct mak_range *to, const struct mak_range *from)
{
    to->min = MPMIN(to->min, from->min);
    to->max = MPMAX(to->max, from->max);
    to->sum += from->sum;
}

struct mak_levels *mak_levels_new(int rate, int channels)
{
    struct mak_levels *l = calloc(1, sizeof(*l));
    if (!l)
        return NULL;
    l->rate = rate;
    l->channels = channels;
    l->base = MAK_LEVELS_BASE;
    l->quiet_from = -1;
    l->open = calloc(channels, sizeof(*l->open));
    if (!l->open) {
        free(l);
        return NULL;
    }
    mak_range_clear(l->open, channels);
    /* The end of 10 ms block k is at (k + 1) * rate / 100, so that a rate it
     * does not divide drifts nowhere. */
    l->block_end = MPMAX(1, rate / 100);
    return l;
}

void mak_levels_free(struct mak_levels *l)
{
    if (!l)
        return;
    free(l->point);
    free(l->energy);
    free(l->silence);
    free(l->open);
    free(l);
}

/* Room for one more element of [size] bytes, doubling. */
static bool grow(void **array, int count, int *cap, size_t size)
{
    if (count < *cap)
        return true;
    int bigger = *cap ? *cap * 2 : 1024;
    void *p = realloc(*array, bigger * size);
    if (!p)
        return false;
    *array = p;
    *cap = bigger;
    return true;
}

static bool close_point(struct mak_levels *l)
{
    int ch = l->channels;
    if (l->points == MAK_LEVELS_POINTS) {
        for (int p = 0; p < MAK_LEVELS_POINTS / 2; p++) {
            for (int c = 0; c < ch; c++) {
                struct mak_range r = l->point[2 * p * ch + c];
                join(&r, &l->point[(2 * p + 1) * ch + c]);
                l->point[p * ch + c] = r;
            }
        }
        l->points /= 2;
        l->base *= 2;
        return true;   /* the open one goes on: it is half full now */
    }
    if (!grow((void **)&l->point, l->points, &l->point_cap,
              ch * sizeof(*l->point)))
        return false;
    for (int c = 0; c < ch; c++)
        l->point[l->points * ch + c] = l->open[c];
    l->points++;
    mak_range_clear(l->open, ch);
    return true;
}

static bool close_silence(struct mak_levels *l, int64_t end)
{
    int64_t start = l->quiet_from;
    l->quiet_from = -1;
    if (start < 0 || end - start < l->rate / 10)
        return true;
    if (!grow((void **)&l->silence, l->silences, &l->silence_cap,
              sizeof(*l->silence)))
        return false;
    l->silence[l->silences++] = (struct mak_silence){start, end};
    return true;
}

static bool close_energy(struct mak_levels *l)
{
    int64_t n = (l->total - l->energy_start) * l->channels;
    if (!grow((void **)&l->energy, l->energies, &l->energy_cap,
              sizeof(*l->energy)))
        return false;
    l->energy[l->energies++] = n > 0 ? sqrt(l->energy_sum / n) : 0;
    l->energy_sum = 0;
    l->energy_start = l->total;
    return true;
}

static bool close_block(struct mak_levels *l)
{
    int64_t start = l->block * l->rate / 100;
    bool ok = true;
    if (l->block_peak > MAK_LEVELS_SILENCE)
        ok = close_silence(l, start);
    else if (l->quiet_from < 0)
        l->quiet_from = start;
    l->block_peak = 0;
    l->block++;
    l->block_end = MPMAX(l->total + 1, (l->block + 1) * l->rate / 100);
    if (l->block % (100 / MAK_LEVELS_ENERGY_PER_SEC) == 0)
        ok = close_energy(l) && ok;
    return ok;
}

bool mak_levels_add(struct mak_levels *l, const float *samples, int64_t n)
{
    int ch = l->channels;
    while (n > 0) {
        int64_t point_end = ((int64_t)l->points + 1) * l->base;
        int64_t run = MPMIN(n, MPMIN(point_end, l->block_end) - l->total);
        for (int c = 0; c < ch; c++) {
            struct mak_range part;
            mak_range_clear(&part, 1);
            add_channel(&part, ch, samples ? samples + c : NULL, run);
            join(&l->open[c], &part);
            l->block_peak = MPMAX(l->block_peak, MPMAX(part.max, -part.min));
            l->energy_sum += part.sum;
        }
        l->total += run;
        n -= run;
        if (samples)
            samples += run * ch;
        if (l->total == point_end && !close_point(l))
            return false;
        if (l->total == l->block_end && !close_block(l))
            return false;
    }
    return true;
}

bool mak_levels_end(struct mak_levels *l)
{
    if (l->ended)
        return true;
    l->ended = true;
    bool ok = true;
    if (l->total > l->block * l->rate / 100)
        ok = close_block(l);
    if (l->total > l->energy_start)
        ok = close_energy(l) && ok;
    ok = close_silence(l, l->total) && ok;
    if (l->total > (int64_t)l->points * l->base) {
        ok = close_point(l) && ok;
        /* The points were full: they made room first. */
        if (l->total > (int64_t)l->points * l->base)
            ok = close_point(l) && ok;
    }
    return ok;
}

int mak_levels_bins(const struct mak_levels *l, int64_t first, int64_t per_bin,
                    int bins, float *min, float *max, float *rms)
{
    if (per_bin <= 0 || first < 0 || per_bin % l->base || first % l->base)
        return -1;
    int ch = l->channels;
    int64_t step = per_bin / l->base, from = first / l->base;
    int b = 0;
    for (; b < bins; b++) {
        int64_t p = from + b * step, end = MPMIN(p + step, l->points);
        if (p >= l->points || (end < p + step && !l->ended))
            break;
        int64_t n = MPMIN((p + step) * l->base, l->total) - p * l->base;
        for (int c = 0; c < ch; c++) {
            struct mak_range r;
            mak_range_clear(&r, 1);
            for (int64_t k = p; k < end; k++)
                join(&r, &l->point[k * ch + c]);
            min[b * ch + c] = r.min;
            max[b * ch + c] = r.max;
            rms[b * ch + c] = sqrt(r.sum / n);
        }
    }
    return b;
}
