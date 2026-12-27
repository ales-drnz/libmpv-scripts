/* MAK_TAP_PATCH_V6 ─── per-filter tap: a decoded frame as interleaved Float32,
 * and the fold of the input frames into the waveform. See mak_tap.c. */
#include "audio/mak_tap_internal.h"

/* The pre-DSP waveform fold feeds the bulk_analysis patch. Without it
 * (DISABLED_PATCHES=bulk_analysis) the tap builds alone and the fold is a
 * no-op. */
#if __has_include("audio/mak_waveform.h")
#include "audio/mak_waveform.h"
#include "audio/mak_wave_fold.h"
#define MAK_TAP_WAVEFORM 1
#else
#define MAK_TAP_WAVEFORM 0
#endif

/* Silences the samples that are not finite: a float source can hold NaN
 * or infinities, which would stay in the ring for the reader's FFT and in
 * a bin of the waveform that grows from playback. */
static void tap_scrub(float *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (!isfinite(s[i]))
            s[i] = 0.0f;
    }
}

/* Convert part of a planar / packed PCM aframe into interleaved Float32,
 * writing into `dst` (capacity `dst_cap` floats). Starts at sample
 * `offset` and converts as many whole samples as fit, so a caller loops
 * over a frame larger than its scratch in chunks instead of dropping the
 * tail. Channels past TAP_MAX_CHANNELS are skipped; packed input keeps
 * the source stride. Returns the number of floats written (a multiple of
 * the output channel count), or 0 at the end of the frame or for an
 * unsupported format. Mirrors mak_pcm_tap.c::convert_to_float. */
size_t mak_tap_convert(struct mp_aframe *aframe, int offset,
                             float *dst, size_t dst_cap,
                             int *out_channels, int *out_rate)
{
    int format   = mp_aframe_get_format(aframe);
    if (!af_fmt_is_pcm(format)) return 0;
    int src_ch   = mp_aframe_get_channels(aframe);
    int rate     = mp_aframe_get_rate(aframe);
    int samples  = mp_aframe_get_size(aframe);
    if (src_ch <= 0 || rate <= 0 || samples <= 0) return 0;
    if (offset < 0 || offset >= samples) return 0;
    int channels = src_ch > TAP_MAX_CHANNELS ? TAP_MAX_CHANNELS : src_ch;

    samples -= offset;
    size_t fit = dst_cap / (size_t)channels;
    if (fit == 0) return 0;
    if ((size_t)samples > fit) samples = (int)fit;
    size_t total = (size_t)samples * (size_t)channels;

    uint8_t **data = mp_aframe_get_data_ro(aframe);
    if (!data) return 0;

    *out_channels = channels;
    *out_rate     = rate;

    bool planar = af_fmt_is_planar(format);
    size_t base = planar ? (size_t)offset : (size_t)offset * (size_t)src_ch;

#define MAK_TAP_CONV(T, EXPR)                                              \
    do {                                                                   \
        if (planar) {                                                      \
            T **pl = (T **)data;                                           \
            for (int s = 0; s < samples; s++)                              \
                for (int c = 0; c < channels; c++) {                       \
                    T v = pl[c][base + s];                                 \
                    dst[s * channels + c] = (EXPR);                        \
                }                                                          \
        } else {                                                           \
            const T *pk = (const T *)data[0] + base;                       \
            for (int s = 0; s < samples; s++)                              \
                for (int c = 0; c < channels; c++) {                       \
                    T v = pk[(size_t)s * src_ch + c];                      \
                    dst[s * channels + c] = (EXPR);                        \
                }                                                          \
        }                                                                  \
    } while (0)

    switch (af_fmt_from_planar(format)) {
        case AF_FORMAT_FLOAT:
            if (!planar && channels == src_ch) {
                memcpy(dst, (const float *)data[0] + base,
                       total * sizeof(float));
            } else {
                MAK_TAP_CONV(float, v);
            }
            tap_scrub(dst, total);
            return total;
        case AF_FORMAT_S16:
            MAK_TAP_CONV(int16_t, (float)v * (1.0f / 32768.0f));
            return total;
        case AF_FORMAT_S32:
            MAK_TAP_CONV(int32_t, (float)v * (1.0f / 2147483648.0f));
            return total;
        case AF_FORMAT_S64:
            MAK_TAP_CONV(int64_t, (float)v * 1.0842021724855044e-19f);
            return total;
        case AF_FORMAT_U8:
            MAK_TAP_CONV(uint8_t, ((float)v - 128.0f) * (1.0f / 128.0f));
            return total;
        case AF_FORMAT_DOUBLE:
            MAK_TAP_CONV(double, (float)v);
            tap_scrub(dst, total);
            return total;
        default:
            return 0;
    }
#undef MAK_TAP_CONV
}

/* MAK_TAP_PATCH_V6 ─── pre-DSP waveform fold from the af chain
 * "in" filter (PRE side). Converts + mono-downmixes the SOURCE frame
 * (pre volume / ReplayGain / EQ — those run later on the AO thread)
 * and folds it into the progressive waveform envelope, per-bin by PTS.
 * Only fires for the "in" filter and only while a progressive analysis
 * is active; for every other filter / state it is one strcmp + one
 * atomic load. The scratch is the one of the taps, so the conversion runs
 * under write_lock. A frame larger than the scratch is folded in chunks. */
void mak_waveform_tap_in(struct mak_core *core, const char *name,
                         struct mp_aframe *aframe)
{
#if !MAK_TAP_WAVEFORM
    (void)core;
    (void)name;
    (void)aframe;
#else
    if (!name || !aframe) return;
    if (strcmp(name, "in") != 0) return;
    if (!mak_waveform_wants_frames()) return;
    int gen = mak_waveform_current_gen();
    double pts = mp_aframe_get_pts(aframe);
    struct mak_tap_table *t = mak_tap_table_make(core);
    mp_mutex_lock(&t->write_lock);
    int offset = 0;
    for (;;) {
        int channels = 0, rate = 0;
        size_t produced = mak_tap_convert(aframe, offset, t->scratch,
                                         TAP_SCRATCH_FLOATS,
                                         &channels, &rate);
        if (produced == 0 || channels <= 0 || rate <= 0) break;
        int n = (int)(produced / (size_t)channels);
        if (n <= 0) break;
        mak_downmix_mono(t->scratch, n, channels, t->mono);
        mak_waveform_fold_samples(t->mono, n,
                                  pts + (double)offset / (double)rate,
                                  rate, gen);
        offset += n;
    }
    mp_mutex_unlock(&t->write_lock);
#endif
}
