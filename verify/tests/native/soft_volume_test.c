// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// soft_volume_test <mode> <fixtures> <tmpdir>: every sample that ao_pcm gets
// is the one of the file times the gain, rounded. The volume is cubic, so 10
// of 100 is a gain of 0.001: mpv made it a whole number of 256ths, which is 0.
//   u8, s16, s24   volumes from 3 to 99 on a file of that depth (an output of
//                  24 bits gets 32)
//   full           at volume 100 the samples are the ones of the file
//   clip           volume 130: the samples stop at the ends of the format
#include <math.h>
#include "playback_test.h"

enum { N = 24000 };

static void le(FILE *f, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        fputc(v >> (8 * i) & 255, f);
}

// One channel, a sine at 0.9 of the scale; src gets the samples written.
static void write_wav(const char *path, int bits, int32_t *src)
{
    FILE *f = fopen(path, "wb");
    int b = bits / 8;
    fputs("RIFF", f); le(f, 36 + N * b, 4);
    fputs("WAVEfmt ", f); le(f, 16, 4); le(f, 1, 2); le(f, 1, 2);
    le(f, 48000, 4); le(f, 48000 * b, 4); le(f, b, 2); le(f, bits, 2);
    fputs("data", f); le(f, N * b, 4);
    for (int n = 0; n < N; n++) {
        src[n] = lrint(0.9 * ((1 << (bits - 1)) - 1) * sin(2 * M_PI * 440 * n / 48000));
        le(f, bits == 8 ? src[n] + 128 : src[n], b);
    }
    fclose(f);
}

// Plays the file at that volume into out; returns the samples read back.
static int play(const char *wav, const char *raw, const char *volume, int bytes,
                int32_t *out)
{
    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "ao", "pcm");
    mpv_set_option_string(h, "ao-pcm-file", raw);
    mpv_set_option_string(h, "ao-pcm-waveheader", "no");
    mpv_set_option_string(h, "volume", volume);
    mpv_initialize(h);
    mt_cmd(h, "loadfile", wav, NULL, NULL);
    struct pb_ev ev = {0};
    mt_wait_until(20, ev.end_files, pb_pump(h, 20, &ev));
    mpv_terminate_destroy(h);
    FILE *f = fopen(raw, "rb");
    int n = 0;
    uint8_t s[4];
    while (f && n < N && fread(s, bytes, 1, f) == 1) {
        out[n++] = bytes == 1 ? s[0] - 128 : bytes == 2 ? (int16_t)(s[0] | s[1] << 8) :
                   (int32_t)(s[0] | s[1] << 8 | s[2] << 16 | (uint32_t)s[3] << 24);
    }
    if (f)
        fclose(f);
    return n;
}

int main(int argc, char **argv)
{
    int bits = argc != 4 ? 0 : !strcmp(argv[1], "u8") ? 8 : !strcmp(argv[1], "s24") ? 24 : 16;
    if (!bits) {
        fprintf(stderr, "usage: soft_volume_test u8|s16|s24|full|clip <fixtures> <tmpdir>\n");
        return 2;
    }
    int full = !strcmp(argv[1], "full"), clip = !strcmp(argv[1], "clip");
    const char *all[] = {"3", "5", "10", "12", "13", "17", "20", "50", "99", NULL};
    const char *one[] = {full ? "100" : "130", NULL};
    const char **volumes = full || clip ? one : all;
    static int32_t src[N], got[N];
    char wav[1024], raw[1024];
    snprintf(wav, sizeof wav, "%s/s.wav", argv[3]);
    snprintf(raw, sizeof raw, "%s/s.raw", argv[3]);
    write_wav(wav, bits, src);
    // The gain applies to the 32 bits the output has.
    int up = bits == 24 ? 256 : 1;
    double hi = bits == 24 ? INT32_MAX : (1 << (bits - 1)) - 1;
    for (; *volumes; volumes++) {
        int n = play(wav, raw, *volumes, bits == 24 ? 4 : bits / 8, got);
        // As audio_get_gain() does, in float.
        float v = atof(*volumes) / 100.0;
        double gain = (float)pow(v, 3), worst = 0, peak = 0, want_peak = 0;
        for (int i = 0; i < n; i++) {
            double want = fmin(fmax(rint((double)src[i] * up * gain), -hi - 1), hi);
            worst = fmax(worst, fabs(got[i] - want));
            peak = fmax(peak, abs(got[i]));
            want_peak = fmax(want_peak, fabs(want));
        }
        mt_check(n == N && worst == 0, "volume %s: %d samples, peak %.0f of %.0f, worst "
                 "difference %.0f", *volumes, n, peak, want_peak, worst);
    }
    return mt_result();
}
