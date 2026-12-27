// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// track_levels_test <mode>: audio/mak_levels.c against the plain sums.
//   chunks   a signal given in pieces of any length, at rates 100 divides and
//            does not: points, energy and silences are those of the whole
//   full     more points than it keeps: the base doubles, every bin holds
//   quiet    where a silence starts and ends, and what is none: 90 ms, two
//            channels in opposition, one that plays while the other rests
//   empty    no samples, and less than one point
#include "audio/mak_levels.c"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(int ok, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("%s ", ok ? "ok  " : "FAIL");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures += !ok;
}

// The bin [from, to) of one channel, sample by sample.
static struct mak_range plain(const float *s, int ch, int c, int64_t from, int64_t to)
{
    struct mak_range r = {INFINITY, -INFINITY, 0};
    for (int64_t i = from; i < to; i++) {
        float v = s[i * ch + c];
        r.min = fminf(r.min, v);
        r.max = fmaxf(r.max, v);
        r.sum += (double)v * v;
    }
    return r;
}

static int bins_hold(struct mak_levels *l, const float *s, int64_t total,
                     int64_t first, int64_t per_bin, int bins)
{
    int ch = l->channels, bad = 0;
    float *v = malloc(3 * bins * ch * sizeof(float));
    float *lo = v, *hi = v + bins * ch, *rms = hi + bins * ch;
    int got = mak_levels_bins(l, first, per_bin, bins, lo, hi, rms);
    int64_t want = (total - first + per_bin - 1) / per_bin;
    if (got != (want < bins ? want : bins)) {
        printf("     %d bins, %lld wanted\n", got, (long long)want);
        bad++;
    }
    for (int b = 0; b < got; b++) {
        int64_t from = first + b * per_bin, to = from + per_bin;
        to = to < total ? to : total;
        for (int c = 0; c < ch; c++) {
            struct mak_range r = plain(s, ch, c, from, to);
            bad += lo[b * ch + c] != r.min || hi[b * ch + c] != r.max ||
                   fabs(rms[b * ch + c] - sqrt(r.sum / (to - from))) > 1e-6;
        }
    }
    free(v);
    return !bad;
}

static void chunks(int rate)
{
    int ch = 2;
    int64_t total = rate * 3 + 100;
    float *s = malloc(total * ch * sizeof(float));
    unsigned seed = rate;
    for (int64_t i = 0; i < total; i++) {
        double loud = (i / (rate / 4)) % 3 ? 0.5 : 0.0;   // rests of 250 ms
        for (int c = 0; c < ch; c++)
            s[i * ch + c] = loud * (rand_r(&seed) / (double)RAND_MAX - 0.4);
    }
    struct mak_levels *l = mak_levels_new(rate, ch);
    for (int64_t at = 0; at < total;) {
        int64_t n = 1 + rand_r(&seed) % 3000;
        n = n < total - at ? n : total - at;
        mak_levels_add(l, s + at * ch, n);
        at += n;
    }
    mak_levels_end(l);
    check(l->total == total && l->base == 256, "%d Hz: all in (%lld)", rate, (long long)l->total);
    check(bins_hold(l, s, total, 0, 256, 100000), "every point");
    check(bins_hold(l, s, total, 512 * 3, 1024, 40), "bins of four, from the sixth");
    int bad = 0;
    for (int k = 0; k < l->energies; k++) {
        int64_t from = (int64_t)k * rate / 10, to = (int64_t)(k + 1) * rate / 10;
        to = to < total ? to : total;
        double sum = plain(s, ch, 0, from, to).sum + plain(s, ch, 1, from, to).sum;
        bad += fabs(l->energy[k] - sqrt(sum / ((to - from) * ch))) > 1e-6;
    }
    int64_t want = (total * 10 + rate - 1) / rate;
    check(!bad && l->energies == want, "energy each 100 ms (%d of %lld, %d wrong)",
          l->energies, (long long)want, bad);
    // The rests: every third quarter of a second, to a block of 10 ms.
    bad = 0;
    for (int k = 0; k < l->silences; k++) {
        int64_t from = (int64_t)k * 3 * (rate / 4), to = from + rate / 4;
        bad += llabs(l->silence[k].start - from) > rate / 100 + 1 ||
               llabs(l->silence[k].end - to) > rate / 100 + 1;
    }
    check(!bad && l->silences == 4, "the rests are found (%d, %d wrong)", l->silences, bad);
    mak_levels_free(l);
    free(s);
}

// 10 ms blocks of 480 samples: [level] on each channel.
static void put(struct mak_levels *l, int blocks, float left, float right)
{
    float s[960];
    for (int i = 0; i < 480; i++) {
        s[i * 2] = i % 2 ? left : -left;
        s[i * 2 + 1] = i % 2 ? right : -right;
    }
    for (int b = 0; b < blocks; b++)
        mak_levels_add(l, s, 480);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "chunks")) {
        chunks(48000);
        chunks(44100);
        chunks(22050);
        chunks(11025);
    } else if (!strcmp(mode, "full")) {
        // Mono, 2.5 times what 256 samples a point can hold.
        int64_t total = (int64_t)MAK_LEVELS_POINTS * 256 * 5 / 2 + 777;
        float *s = malloc(total * sizeof(float));
        unsigned seed = 5;
        for (int64_t i = 0; i < total; i++)
            s[i] = rand_r(&seed) / (float)RAND_MAX - 0.5f;
        struct mak_levels *l = mak_levels_new(48000, 1);
        for (int64_t at = 0; at < total; at += 100000)
            mak_levels_add(l, s + at, total - at < 100000 ? total - at : 100000);
        check(l->base == 1024 && l->points <= MAK_LEVELS_POINTS,
              "the base doubled twice (%d, %d points)", l->base, l->points);
        float v[3];
        check(mak_levels_bins(l, 0, 256, 1, v, v + 1, v + 2) == -1, "finer is refused");
        check(mak_levels_bins(l, 0, total / 1024 * 1024 + 1024, 1, v, v + 1, v + 2) == 0,
              "a bin that is not whole yet is not given");
        mak_levels_end(l);
        check(bins_hold(l, s, total, 0, 1024, 1000000), "every point");
        check(bins_hold(l, s, total, 0, 1 << 20, 1000), "bins of a million");
        mak_levels_free(l);
        free(s);
    } else if (!strcmp(mode, "quiet")) {
        struct mak_levels *l = mak_levels_new(48000, 2);
        put(l, 20, 0.0005f, 0);        // 0-200 ms: a silence, below -60 dBFS
        put(l, 20, 0.5f, 0.5f);
        put(l, 9, 0, 0);               // 90 ms: too short
        put(l, 20, 0.5f, -0.5f);       // in opposition: not silent
        put(l, 20, 0, 0.002f);         // one channel at -54 dBFS: not silent
        mak_levels_add(l, NULL, 4800); // 890-990 ms: a hole reads as silence
        put(l, 1, 0.5f, 0);
        put(l, 12, 0, 0);              // to the end, 1000-1120 ms and a bit
        mak_levels_add(l, (float[200]){0}, 100);
        mak_levels_end(l);
        int64_t want[][2] = {{0, 9600}, {42720, 47520}, {48000, 53860}};
        int ok = l->silences == 3;
        for (int i = 0; i < l->silences; i++) {
            printf("     %lld-%lld\n", (long long)l->silence[i].start, (long long)l->silence[i].end);
            ok = ok && l->silence[i].start == want[i][0] && l->silence[i].end == want[i][1];
        }
        check(ok, "three silences where they are (%d)", l->silences);
        mak_levels_free(l);
    } else if (!strcmp(mode, "empty")) {
        struct mak_levels *l = mak_levels_new(44100, 2);
        float v[6];
        mak_levels_end(l);
        check(!l->points && !l->energies && !l->silences &&
              mak_levels_bins(l, 0, 256, 1, v, v + 2, v + 4) == 0, "nothing in, nothing out");
        mak_levels_free(l);
        l = mak_levels_new(44100, 2);
        mak_levels_add(l, (float[]){0.5f, -0.25f, -1, NAN}, 2);
        mak_levels_end(l);
        check(mak_levels_bins(l, 0, 256, 1, v, v + 2, v + 4) == 1 && v[0] == -1 &&
              v[1] == -0.25f && v[2] == 0.5f && v[3] == 0 && l->energies == 1,
              "two samples make a point, and one that is no number is 0");
        mak_levels_free(l);
    } else {
        return 2;
    }
    printf("RESULT %s (%d)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
