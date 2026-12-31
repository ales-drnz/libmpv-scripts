#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Makes FFmpeg audio filters (9.0.3) refuse values that read or
write out of their buffers, or leak, instead of running with them.

mpv_audio_kit checks the typed effects before they reach mpv, but a
RawAudioEffect, a live af-command or an `af` set by hand go straight to
the filter. Each edit below turns an accepted value that misbehaves into
the error the filter already gives for other bad input:

  - af_compand.c: attacks and decays with no number in either list
    matched at 0 and copied channel -1 into every channel.
  - af_aiir.c: zeros or poles of modulus 0 (or infinitely far) left the
    outmost pole or the nearest zero at -1, and the next loop read the
    coefficients at index -2 and -1.
  - af_chorus.c: NaN, a negative delay or depth, or a speed with less
    than one sample per period moved the modulation index out of the
    delay line.
  - af_mcompand.c: an empty attack or decay rate ran av_strtok out of
    items and handed NULL to sscanf; a NaN crossover frequency passed its
    range check.
  - af_anequalizer.c: a NaN frequency passed the range check and a band
    that is not finite turned the audio to NaN. It is ignored like a band
    out of range, and refused by the change command.
  - af_dynaudnorm.c, af_adrc.c: every command reparsed the curve or the
    transfer expression over the old one without freeing it. The new
    expression replaces the old one only when it parses.
  - af_crossfeed.c: with a block_size, the last block of a stream comes
    short (ff_inlink_consume_samples hands over what is left at the end),
    and the filter read a whole block of it. The missing samples are
    silence, and the output keeps the length of the input.

V2 adds three more (libmpv-r33):

  - af_adrc.c, af_apsyclip.c: the last block of a stream comes short, as in
    crossfeed, and the filter read a whole block of it. The missing samples
    are silence.
  - af_vibrato.c: the delay line came from av_malloc, so the first 5 ms of
    the output were what the memory held.

V3 adds one (libmpv-r34):

  - af_arnndn.c: the last block of a stream comes short, as above, and the
    filter read a whole block of it. The missing samples are silence.

V4 adds two (libmpv-r38):

  - af_biquads.c: a filter that starts with a frequency of 0, or above half
    the sample rate, is bypassed and allocates nothing. The next command
    cleared the bypass even when it left the frequency out of range, and
    the next frame read a NULL cache. It now stays bypassed until its
    values are valid, and then starts as a new filter does.
  - af_dynaudnorm.c: a curve set by a command on a filter without one, and
    that does not parse, left the text without its expression, and the next
    frame evaluated NULL.

Fixes of earlier versions of this patch that are upstream are no longer
here. From FFmpeg 8.1.3: the range checks of af_aecho.c are written so
that NaN fails them, and af_pan.c refuses an input channel id from
MAX_CHANNELS up (UNK, UNSD and AMBIn, from 0x200) before it indexes its
arrays. From 9.0.3: aeval.c clamps a negative or NaN channel, af_chorus.c
compares the list counts with || and refuses a speed above the sample
rate, and af_adelay.c checks the size of a new delay before it grows the
buffer.

Every hunk carries MARKER, a file that already has it is left alone, and
the files are written only once every anchor has matched exactly once, so
a changed FFmpeg layout stops the build with the tree as it was.

Usage:
    python3 patch_ffmpeg_filter_bounds.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402


MARKER = 'MAK_FILTER_BOUNDS_V4'


EDITS = {
    'libavfilter/af_compand.c': [(
        '    for (i = nb_decays; i < channels; i++) {\n',
        '    /* ' + MARKER + ': with no number in either list the counts\n'
        '     * match at 0, and the loop below would copy channel -1. */\n'
        '    if (nb_decays < 1) {\n'
        '        av_log(ctx, AV_LOG_ERROR,\n'
        '                "At least one attack and one decay must be set.\\n");\n'
        '        uninit(ctx);\n'
        '        return AVERROR(EINVAL);\n'
        '    }\n'
        '\n'
        '    for (i = nb_decays; i < channels; i++) {\n',
    )],
    'libavfilter/af_aiir.c': [(
        '                if (mag > max_mag) {\n'
        '                    max_mag = mag;\n'
        '                    outmost_pole.a = i;\n'
        '                }\n'
        '            }\n'
        '\n',
        '                if (mag > max_mag) {\n'
        '                    max_mag = mag;\n'
        '                    outmost_pole.a = i;\n'
        '                }\n'
        '            }\n'
        '\n'
        '            /* ' + MARKER + ': the loop below indexes with it. */\n'
        '            if (outmost_pole.a < 0)\n'
        '                return AVERROR(EINVAL);\n'
        '\n',
    ), (
        '                if (distance < min_distance) {\n'
        '                    min_distance = distance;\n'
        '                    nearest_zero.a = i;\n'
        '                }\n'
        '            }\n'
        '\n',
        '                if (distance < min_distance) {\n'
        '                    min_distance = distance;\n'
        '                    nearest_zero.a = i;\n'
        '                }\n'
        '            }\n'
        '\n'
        '            /* ' + MARKER + ': the loop below indexes with it. */\n'
        '            if (nearest_zero.a < 0)\n'
        '                return AVERROR(EINVAL);\n'
        '\n',
    )],
    'libavfilter/af_chorus.c': [(
        '    s->channels = outlink->ch_layout.nb_channels;\n'
        '\n'
        '    for (n = 0; n < s->num_chorus; n++) {\n',
        '    s->channels = outlink->ch_layout.nb_channels;\n'
        '\n'
        '    /* ' + MARKER + ': NaN, a negative delay or depth, or a speed\n'
        '     * that leaves less than one sample per period moves the\n'
        '     * modulation index out of the delay line. */\n'
        '    for (n = 0; n < s->num_chorus; n++) {\n'
        '        double samples = ((double)s->delays[n] + s->depths[n]) * outlink->sample_rate / 1000.0;\n'
        '        double length  = outlink->sample_rate / (double)s->speeds[n];\n'
        '\n'
        '        if (!(s->delays[n] >= 0 && s->depths[n] >= 0 && samples < INT_MAX &&\n'
        '              length >= 1 && length < INT_MAX / sizeof(int32_t) &&\n'
        '              isfinite(s->decays[n]))) {\n'
        '            av_log(ctx, AV_LOG_ERROR,\n'
        '                   "Invalid delay, decay, speed or depth for voice %d.\\n", n + 1);\n'
        '            return AVERROR(EINVAL);\n'
        '        }\n'
        '    }\n'
        '\n'
        '    for (n = 0; n < s->num_chorus; n++) {\n',
    )],
    'libavfilter/af_mcompand.c': [(
        '            p3 = NULL;\n'
        '            sscanf(tstr3, "%lf", &s->bands[i].attack_rate[k]);\n'
        '            tstr3 = av_strtok(p3, ",", &saveptr3);\n'
        '            sscanf(tstr3, "%lf", &s->bands[i].decay_rate[k]);\n',
        '            p3 = NULL;\n'
        '            /* ' + MARKER + ': av_strtok skips empty items, so a\n'
        '             * list with one runs out before the count says. */\n'
        '            if (!tstr3) {\n'
        '                av_log(ctx, AV_LOG_ERROR, "attack rate %d is empty\\n", k + 1);\n'
        '                return AVERROR(EINVAL);\n'
        '            }\n'
        '            sscanf(tstr3, "%lf", &s->bands[i].attack_rate[k]);\n'
        '            tstr3 = av_strtok(p3, ",", &saveptr3);\n'
        '            if (!tstr3) {\n'
        '                av_log(ctx, AV_LOG_ERROR, "decay rate %d is empty\\n", k + 1);\n'
        '                return AVERROR(EINVAL);\n'
        '            }\n'
        '            sscanf(tstr3, "%lf", &s->bands[i].decay_rate[k]);\n',
    ), (
        '        if (s->bands[i].topfreq < 0 || s->bands[i].topfreq >= outlink->sample_rate / 2.0) {\n',
        '        /* ' + MARKER + ': written so that NaN fails it. */\n'
        '        if (!(s->bands[i].topfreq >= 0 && s->bands[i].topfreq < outlink->sample_rate / 2.0)) {\n',
    )],
    'libavfilter/af_anequalizer.c': [(
        '        if (s->filters[s->nb_filters].freq < 0 ||\n'
        '            s->filters[s->nb_filters].freq > inlink->sample_rate / 2.0)\n'
        '            s->filters[s->nb_filters].ignore = 1;\n',
        '        /* ' + MARKER + ': NaN fails the range too, and a band\n'
        '         * that is not finite turns the audio to NaN. */\n'
        '        if (!(s->filters[s->nb_filters].freq >= 0 &&\n'
        '              s->filters[s->nb_filters].freq <= inlink->sample_rate / 2.0) ||\n'
        '            !isfinite(s->filters[s->nb_filters].width) ||\n'
        '            !isfinite(s->filters[s->nb_filters].gain))\n'
        '            s->filters[s->nb_filters].ignore = 1;\n',
    ), (
        '        if (freq < 0 || freq > inlink->sample_rate / 2.0)\n'
        '            return AVERROR(EINVAL);\n',
        '        /* ' + MARKER + ': as in config_input. */\n'
        '        if (!(freq >= 0 && freq <= inlink->sample_rate / 2.0) ||\n'
        '            !isfinite(width) || !isfinite(gain))\n'
        '            return AVERROR(EINVAL);\n',
    )],
    'libavfilter/af_biquads.c': [(
        '    s->bypass = (((w0 > M_PI || w0 <= 0.) && reset) || (s->width <= 0.)) && (s->filter_type != biquad);\n'
        '    if (s->bypass) {\n'
        '        av_log(ctx, AV_LOG_WARNING, "Invalid frequency and/or width!\\n");\n'
        '        return 0;\n'
        '    }\n',
        '    /* ' + MARKER + ': a bypassed filter may have no cache yet. A\n'
        '     * command leaves it bypassed while its values are out of range,\n'
        '     * and prepares everything once they are not. */\n'
        '    const int was_bypassed = s->bypass;\n'
        '    s->bypass = (((w0 > M_PI || w0 <= 0.) && (reset || was_bypassed)) || (s->width <= 0.)) && (s->filter_type != biquad);\n'
        '    if (s->bypass) {\n'
        '        av_log(ctx, AV_LOG_WARNING, "Invalid frequency and/or width!\\n");\n'
        '        return 0;\n'
        '    }\n'
        '    if (was_bypassed)\n'
        '        reset = 1;\n',
    )],
    'libavfilter/af_dynaudnorm.c': [(
        '    if (s->expr_str) {\n'
        '        double var_values[VAR_VARS_NB];\n',
        '    /* ' + MARKER + ': a command that does not parse leaves the\n'
        '     * text without an expression. */\n'
        '    if (s->expr) {\n'
        '        double var_values[VAR_VARS_NB];\n',
    ), (
        '    if (s->expr_str) {\n'
        '        ret = av_expr_parse(&s->expr, s->expr_str, var_names, NULL, NULL,\n'
        '                            NULL, NULL, 0, ctx);\n'
        '        if (ret < 0)\n'
        '            return ret;\n'
        '    }\n'
        '    return 0;\n',
        '    if (s->expr_str) {\n'
        '        /* ' + MARKER + ': the old expression is freed, not leaked,\n'
        '         * and kept when the new one does not parse. */\n'
        '        AVExpr *expr = NULL;\n'
        '\n'
        '        ret = av_expr_parse(&expr, s->expr_str, var_names, NULL, NULL,\n'
        '                            NULL, NULL, 0, ctx);\n'
        '        if (ret < 0)\n'
        '            return ret;\n'
        '        av_expr_free(s->expr);\n'
        '        s->expr = expr;\n'
        '    }\n'
        '    return 0;\n',
    )],
    'libavfilter/af_adrc.c': [(
        '    if (ret >= 0 && strcmp(old_expr_str, s->expr_str)) {\n'
        '        ret = av_expr_parse(&s->expr, s->expr_str, var_names, NULL, NULL,\n'
        '                            NULL, NULL, 0, ctx);\n'
        '    }\n',
        '    if (ret >= 0 && strcmp(old_expr_str, s->expr_str)) {\n'
        '        /* ' + MARKER + ': the old expression is freed, not leaked,\n'
        '         * and kept when the new one does not parse. */\n'
        '        AVExpr *expr = NULL;\n'
        '\n'
        '        ret = av_expr_parse(&expr, s->expr_str, var_names, NULL, NULL,\n'
        '                            NULL, NULL, 0, ctx);\n'
        '        if (ret >= 0) {\n'
        '            av_expr_free(s->expr);\n'
        '            s->expr = expr;\n'
        '        }\n'
        '    }\n',
    ), (
        '    memcpy(in_buffer, src, sizeof(*in_buffer) * s->overlap);\n',
        '    /* ' + MARKER + ': the last block of a stream comes short;\n'
        '     * what it lacks is silence. */\n'
        '    const int nb_in = FFMIN(in->nb_samples, s->overlap);\n'
        '    memcpy(in_buffer, src, sizeof(*in_buffer) * nb_in);\n'
        '    memset(in_buffer + nb_in, 0, sizeof(*in_buffer) * (s->overlap - nb_in));\n',
    )],
    'libavfilter/af_apsyclip.c': [(
        '    for (int n = 0; n < s->overlap; n++)\n'
        '        in_buffer[n] = src[n] * s->level_in;\n',
        '    /* ' + MARKER + ': the last block of a stream comes short;\n'
        '     * what it lacks is silence. */\n'
        '    const int nb_in = FFMIN(in->nb_samples, s->overlap);\n'
        '\n'
        '    for (int n = 0; n < nb_in; n++)\n'
        '        in_buffer[n] = src[n] * s->level_in;\n'
        '    for (int n = nb_in; n < s->overlap; n++)\n'
        '        in_buffer[n] = 0.f;\n',
    )],
    'libavfilter/af_arnndn.c': [(
        '    ThreadData td;\n'
        '\n'
        '    out = ff_get_audio_buffer(outlink, FRAME_SIZE);\n'
        '    if (!out) {\n'
        '        av_frame_free(&in);\n'
        '        return AVERROR(ENOMEM);\n'
        '    }\n'
        '    av_frame_copy_props(out, in);\n',
        '    ThreadData td;\n'
        '\n'
        '    /* ' + MARKER + ': the last block of a stream comes short;\n'
        '     * what it lacks is silence. */\n'
        '    if (in->nb_samples < FRAME_SIZE) {\n'
        '        AVFrame *full = ff_get_audio_buffer(outlink, FRAME_SIZE);\n'
        '        if (!full) {\n'
        '            av_frame_free(&in);\n'
        '            return AVERROR(ENOMEM);\n'
        '        }\n'
        '        av_frame_copy_props(full, in);\n'
        '        av_samples_copy(full->extended_data, in->extended_data, 0, 0,\n'
        '                        in->nb_samples, full->ch_layout.nb_channels, full->format);\n'
        '        av_samples_set_silence(full->extended_data, in->nb_samples,\n'
        '                               FRAME_SIZE - in->nb_samples,\n'
        '                               full->ch_layout.nb_channels, full->format);\n'
        '        av_frame_free(&in);\n'
        '        in = full;\n'
        '    }\n'
        '\n'
        '    out = ff_get_audio_buffer(outlink, FRAME_SIZE);\n'
        '    if (!out) {\n'
        '        av_frame_free(&in);\n'
        '        return AVERROR(ENOMEM);\n'
        '    }\n'
        '    av_frame_copy_props(out, in);\n',
    )],
    'libavfilter/af_vibrato.c': [(
        '        s->buf[c] = av_malloc_array(s->buf_size, sizeof(*s->buf[c]));\n',
        '        /* ' + MARKER + ': the delay line starts silent. */\n'
        '        s->buf[c] = av_calloc(s->buf_size, sizeof(*s->buf[c]));\n',
    )],
    'libavfilter/af_crossfeed.c': [(
        '        double *msrc = s->mid;\n'
        '        double w1 = s->w1;\n'
        '        double w2 = s->w2;\n'
        '\n'
        '        for (int n = 0; n < out->nb_samples; n++, src += 2) {\n'
        '            mdst[n] = (src[0] + src[1]) * level_in * .5;\n'
        '            sdst[n] = (src[0] - src[1]) * level_in * .5;\n'
        '        }\n',
        '        double *msrc = s->mid;\n'
        '        double w1 = s->w1;\n'
        '        double w2 = s->w2;\n'
        '        /* ' + MARKER + ': the last block of a stream comes short;\n'
        '         * what it lacks is silence. */\n'
        '        const int nb_in = FFMIN(in->nb_samples, out->nb_samples);\n'
        '\n'
        '        for (int n = 0; n < nb_in; n++, src += 2) {\n'
        '            mdst[n] = (src[0] + src[1]) * level_in * .5;\n'
        '            sdst[n] = (src[0] - src[1]) * level_in * .5;\n'
        '        }\n'
        '        for (int n = nb_in; n < out->nb_samples; n++)\n'
        '            mdst[n] = sdst[n] = 0.;\n',
    ), (
        '        src = (const double *)in->data[0];\n'
        '        ssrc = s->side[1];\n'
        '        for (int n = 0; n < out->nb_samples; n++, src += 2, dst += 2) {\n'
        '            if (ctx->is_disabled) {\n'
        '                dst[0] = src[0];\n'
        '                dst[1] = src[1];\n'
        '            } else {\n',
        '        src = (const double *)in->data[0];\n'
        '        ssrc = s->side[1];\n'
        '        for (int n = 0; n < out->nb_samples; n++, dst += 2) {\n'
        '            /* ' + MARKER + ': as above, src only within the input. */\n'
        '            if (ctx->is_disabled) {\n'
        '                dst[0] = n < nb_in ? src[2 * n] : 0.;\n'
        '                dst[1] = n < nb_in ? src[2 * n + 1] : 0.;\n'
        '            } else {\n',
    )],
}


def apply(p):
    # A missing or repeated anchor means the FFmpeg layout changed: a partial
    # patch would leave the filter as unsafe as before, so no file is written.
    for rel, edits in EDITS.items():
        p.edits(rel, edits)


anchor.main(apply, 'patch_ffmpeg_filter_bounds', marker=MARKER,
            usage='<ffmpeg_src_dir>')
