/* MAK_TRACK_READER_PATCH_V4 ─── what a decode of a whole track measures.
 *
 * Fed with every sample in order from sample 0, it keeps:
 *
 *   points     the lowest, the highest and the mean square of each channel
 *              over [base] samples. 256 at first, doubled each time there
 *              are MAK_LEVELS_POINTS of them, 25 minutes at 44.1 kHz: a
 *              longer track costs no more memory.
 *   energy     the RMS of all the channels over each 100 ms
 *   silences   where no channel goes over MAK_LEVELS_SILENCE for 100 ms or
 *              longer, to 10 ms: of each channel, since the mean of two in
 *              opposition is silent.
 *
 * One thread at a time; no lock. */
#ifndef MP_AUDIO_MAK_LEVELS_H_
#define MP_AUDIO_MAK_LEVELS_H_

#include <stdbool.h>
#include <stdint.h>

#define MAK_LEVELS_BASE     256
#define MAK_LEVELS_POINTS   262144     /* a power of two */
#define MAK_LEVELS_SILENCE  0.001f     /* -60 dBFS */
#define MAK_LEVELS_ENERGY_PER_SEC 10

struct mak_range {
    float  min, max;
    double sum;       /* of the squares */
};

struct mak_silence {
    int64_t start, end;   /* samples, [end] not in it */
};

struct mak_levels {
    int     rate, channels;
    int64_t total;            /* samples so far */
    bool    ended;

    int     base;             /* samples per point */
    int     points;           /* whole ones, and the last one once ended */
    struct mak_range *point;  /* [points] times [channels] */

    float  *energy;
    int     energies;
    struct mak_silence *silence;
    int     silences;

    /* What is not whole yet: a point, a 10 ms block, 100 ms of energy. */
    struct mak_range *open;
    int64_t block, block_end;
    float   block_peak;
    double  energy_sum;
    int64_t energy_start;
    int64_t quiet_from;       /* the first sample of the silence, or -1 */
    int     point_cap, energy_cap, silence_cap;
};

/* NULL out of memory. */
struct mak_levels *mak_levels_new(int rate, int channels);
void mak_levels_free(struct mak_levels *l);

/* The next [n] samples, interleaved; NULL for silence. False out of memory:
 * nothing more can be added. */
bool mak_levels_add(struct mak_levels *l, const float *samples, int64_t n);
/* There are no more: what is not whole is closed as it is. */
bool mak_levels_end(struct mak_levels *l);

/* Up to [bins] bins of [per_bin] samples from [first], the values of one bin
 * after the other, of each channel. The bins it gives: those measured, of
 * which the last is shorter at the end. -1 unless [per_bin] and [first] are
 * multiples of the base. */
int mak_levels_bins(const struct mak_levels *l, int64_t first, int64_t per_bin,
                    int bins, float *min, float *max, float *rms);

/* Adds [n] samples of [channels], interleaved, to one range for each. */
void mak_range_add(struct mak_range *r, int channels, const float *samples,
                   int64_t n);
void mak_range_clear(struct mak_range *r, int channels);

#endif
