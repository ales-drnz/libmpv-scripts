# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Upstream FFmpeg fixes for the graph filters of the release, not in 9.0.3.

The release adds amovie, afir, headphone, asplit and amix for the
convolution and headphone effects of mpv_audio_kit. FFmpeg master fixed
these after 9.0.3, and no release has the fixes yet; each hunk here is the
upstream one, with a comment that names its commit. Drop the script when
the pinned FFmpeg has them all (9.2, or a 9.0.x that backports them).

af_headphone.c
  9acd76886c  require stereo on every HRIR input: the format query set the
              stereo layout on the first HRIR input once per input, leaking
              it and leaving the others free (LeakSanitizer on every
              hrir=stereo graph, verify/tests/graph_corners.tsv)
  139484ae00  do not use more HRIR channel pairs than mapped channels
  f0d7b80f68  let av_calloc() check the size of the time domain IRs
  3e27ca2722  split the history window at the ring boundary: the time
              domain path read the wrong input samples at the wrap
  e2549a8ff9  do not delay time domain stereo HRIRs shorter than the longest
  c17a43ea98  clear the FFT input before each stereo HRIR
src_movie.c
  887f4aeb04  check the frame allocated in get_buffer()
  45e287a718  check av_frame_copy_props() in get_buffer()
  1e76b881da  check the cloned frame before passing it on
  d142181e65  forward errors while draining the decoder
af_amix.c
  90c61d9ba9  preserve next_pts while waiting for the first input's EOF
              (the af_amix.c hunk; its FATE test is not part of the build)

The afir fixes of the same months (cd4fc473be, 7994f210f9, a681001244) are
in 9.0.3 already.

Test: verify/tests/filter_bounds_test.sh --sweep verify/tests/graph_corners.tsv
(the headphone lines fail with LeakSanitizer without it).

Usage: patch_ffmpeg_graph_filters.py <ffmpeg source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_GRAPH_FILTERS_PATCH_V1"


def apply(p):
    p.edits("libavfilter/af_headphone.c", [
        # 9acd76886c avfilter/af_headphone: require stereo on every HRIR input
        ("9acd76886c", (
            '            return ret;\n'
            '    } else {\n'
            '        for (i = 1; i <= s->nb_hrir_inputs; i++) {\n'
            '            ret = ff_channel_layouts_ref(stereo_layout, &cfg_in[1]->channel_layouts);\n'
            '            if (ret)\n'
            '                return ret;\n'
            '        }\n'
        ), (
            '            return ret;\n'
            '    } else {\n'
            '        for (i = 1; i <= s->nb_hrir_inputs; i++) {\n'
            '            /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 9acd76886c */\n'
            '            ret = ff_channel_layouts_ref(stereo_layout, &cfg_in[i]->channel_layouts);\n'
            '            if (ret)\n'
            '                return ret;\n'
            '        }\n'
        )),
        # 139484ae00 avfilter/af_headphone: do not use more HRIR channel pairs than mapped channels
        ("139484ae00", (
            '        } else {\n'
            '            int I, N = ctx->inputs[1]->ch_layout.nb_channels;\n'
            '\n'
            '            for (k = 0; k < N / 2; k++) {\n'
            '                int idx = av_channel_layout_index_from_channel(&inlink->ch_layout,\n'
            '                                                              s->mapping[k]);\n'
            '                if (idx < 0)\n'
        ), (
            '        } else {\n'
            '            int I, N = ctx->inputs[1]->ch_layout.nb_channels;\n'
            '\n'
            '            /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 139484ae00 */\n'
            '            for (k = 0; k < FFMIN(N / 2, s->nb_irs); k++) {\n'
            '                int idx = av_channel_layout_index_from_channel(&inlink->ch_layout,\n'
            '                                                              s->mapping[k]);\n'
            '                if (idx < 0)\n'
        )),
        # f0d7b80f68 avfilter/af_headphone: let av_calloc() check the size of the time domain IRs
        ("f0d7b80f68", (
            '        s->temp_src[0] = av_calloc(s->air_len, sizeof(float));\n'
            '        s->temp_src[1] = av_calloc(s->air_len, sizeof(float));\n'
            '\n'
            '        s->data_ir[0] = av_calloc(nb_hrir_channels * s->air_len, sizeof(*s->data_ir[0]));\n'
            '        s->data_ir[1] = av_calloc(nb_hrir_channels * s->air_len, sizeof(*s->data_ir[1]));\n'
            '        if (!s->data_ir[0] || !s->data_ir[1] || !s->temp_src[0] || !s->temp_src[1]) {\n'
            '            ret = AVERROR(ENOMEM);\n'
            '            goto fail;\n'
        ), (
            '        s->temp_src[0] = av_calloc(s->air_len, sizeof(float));\n'
            '        s->temp_src[1] = av_calloc(s->air_len, sizeof(float));\n'
            '\n'
            '        /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg f0d7b80f68 */\n'
            '        s->data_ir[0] = av_calloc(nb_hrir_channels, s->air_len * sizeof(*s->data_ir[0]));\n'
            '        s->data_ir[1] = av_calloc(nb_hrir_channels, s->air_len * sizeof(*s->data_ir[1]));\n'
            '        if (!s->data_ir[0] || !s->data_ir[1] || !s->temp_src[0] || !s->temp_src[1]) {\n'
            '            ret = AVERROR(ENOMEM);\n'
            '            goto fail;\n'
        )),
        # 3e27ca2722 avfilter/af_headphone: split the history window at the ring boundary
        ("3e27ca2722", (
            '\n'
            '            read = (wr - (ir_len - 1)) & modulo;\n'
            '\n'
            '            if (read + ir_len < buffer_length) {\n'
            '                memcpy(temp_src, bptr + read, ir_len * sizeof(*temp_src));\n'
            '            } else {\n'
            '                int len = FFMIN(air_len - (read % ir_len), buffer_length - read);\n'
            '\n'
            '                memcpy(temp_src, bptr + read, len * sizeof(*temp_src));\n'
            '                memcpy(temp_src + len, bptr, (air_len - len) * sizeof(*temp_src));\n'
            '            }\n'
            '\n'
            '            dst[0] += s->scalarproduct_float(cur_ir, temp_src, FFALIGN(ir_len, 32));\n'
        ), (
            '\n'
            '            read = (wr - (ir_len - 1)) & modulo;\n'
            '\n'
            '            /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 3e27ca2722 */\n'
            '            if (read + ir_len <= buffer_length) {\n'
            '                memcpy(temp_src, bptr + read, ir_len * sizeof(*temp_src));\n'
            '            } else {\n'
            '                int len = buffer_length - read;\n'
            '\n'
            '                memcpy(temp_src, bptr + read, len * sizeof(*temp_src));\n'
            '                memcpy(temp_src + len, bptr, (ir_len - len) * sizeof(*temp_src));\n'
            '            }\n'
            '\n'
            '            dst[0] += s->scalarproduct_float(cur_ir, temp_src, FFALIGN(ir_len, 32));\n'
        )),
        # e2549a8ff9 avfilter/af_headphone: do not delay time domain stereo HRIRs shorter than the longest
        ("e2549a8ff9", (
            '\n'
            '            s->hrir_map[i] = idx;\n'
            '            if (s->type == TIME_DOMAIN) {\n'
            '                float *data_ir_l = s->data_ir[0] + idx * s->air_len;\n'
            '                float *data_ir_r = s->data_ir[1] + idx * s->air_len;\n'
            '\n'
            '                for (j = 0; j < len; j++) {\n'
            '                    data_ir_l[j] = ptr[len * 2 - j * 2 - 2] * gain_lin;\n'
        ), (
            '\n'
            '            s->hrir_map[i] = idx;\n'
            '            if (s->type == TIME_DOMAIN) {\n'
            '                /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg e2549a8ff9 */\n'
            '                float *data_ir_l = s->data_ir[0] + idx * s->air_len + ir_len - len;\n'
            '                float *data_ir_r = s->data_ir[1] + idx * s->air_len + ir_len - len;\n'
            '\n'
            '                for (j = 0; j < len; j++) {\n'
            '                    data_ir_l[j] = ptr[len * 2 - j * 2 - 2] * gain_lin;\n'
        )),
        # c17a43ea98 avfilter/af_headphone: clear the FFT input before each stereo HRIR
        ("c17a43ea98", (
            '                AVComplexFloat *fft_in_l = s->in_fft[0];\n'
            '                AVComplexFloat *fft_in_r = s->in_fft[1];\n'
            '\n'
            '                for (j = 0; j < len; j++) {\n'
            '                    fft_in_l[j].re = ptr[j * 2    ] * gain_lin;\n'
            '                    fft_in_r[j].re = ptr[j * 2 + 1] * gain_lin;\n'
        ), (
            '                AVComplexFloat *fft_in_l = s->in_fft[0];\n'
            '                AVComplexFloat *fft_in_r = s->in_fft[1];\n'
            '\n'
            '                /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg c17a43ea98 */\n'
            '                memset(fft_in_l, 0, n_fft * sizeof(*fft_in_l));\n'
            '                memset(fft_in_r, 0, n_fft * sizeof(*fft_in_r));\n'
            '                for (j = 0; j < len; j++) {\n'
            '                    fft_in_l[j].re = ptr[j * 2    ] * gain_lin;\n'
            '                    fft_in_r[j].re = ptr[j * 2 + 1] * gain_lin;\n'
        )),
    ])

    p.edits("libavfilter/src_movie.c", [
        # 887f4aeb04 avfilter/src_movie: check the frame allocated in get_buffer()
        ("887f4aeb04", (
            '    default:\n'
            '        return -1;\n'
            '    }\n'
            '\n'
            '    av_frame_copy_props(new, frame);\n'
            '    av_frame_unref(frame);\n'
        ), (
            '    default:\n'
            '        return -1;\n'
            '    }\n'
            '    /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 887f4aeb04 */\n'
            '    if (!new)\n'
            '        return AVERROR(ENOMEM);\n'
            '\n'
            '    av_frame_copy_props(new, frame);\n'
            '    av_frame_unref(frame);\n'
        )),
        # 45e287a718 avfilter/src_movie: check av_frame_copy_props() in get_buffer()
        ("45e287a718", (
            '    if (!new)\n'
            '        return AVERROR(ENOMEM);\n'
            '\n'
            '    av_frame_copy_props(new, frame);\n'
            '    av_frame_unref(frame);\n'
            '    av_frame_move_ref(frame, new);\n'
            '    av_frame_free(&new);\n'
        ), (
            '    if (!new)\n'
            '        return AVERROR(ENOMEM);\n'
            '\n'
            '    /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 45e287a718 */\n'
            '    int ret = av_frame_copy_props(new, frame);\n'
            '    if (ret < 0) {\n'
            '        av_frame_free(&new);\n'
            '        return ret;\n'
            '    }\n'
            '    av_frame_unref(frame);\n'
            '    av_frame_move_ref(frame, new);\n'
            '    av_frame_free(&new);\n'
        )),
        # 1e76b881da avfilter/src_movie: check the cloned frame before passing it on
        ("1e76b881da", (
            '            }\n'
            '            st->last_pts = frame->pts;\n'
            '        }\n'
            '        ret = ff_filter_frame(outlink, av_frame_clone(frame));\n'
            '        if (ret < 0)\n'
            '            return ret;\n'
            '        if (ret == 0)\n'
        ), (
            '            }\n'
            '            st->last_pts = frame->pts;\n'
            '        }\n'
            '        /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 1e76b881da */\n'
            '        AVFrame *out = av_frame_clone(frame);\n'
            '        if (!out)\n'
            '            return AVERROR(ENOMEM);\n'
            '        ret = ff_filter_frame(outlink, out);\n'
            '        if (ret < 0)\n'
            '            return ret;\n'
            '        if (ret == 0)\n'
        )),
        # d142181e65 avfilter/src_movie: forward errors while draining the decoder
        ("d142181e65", (
            '        for (int i = 0; i < ctx->nb_outputs; i++) {\n'
            '            if (!movie->st[i].eof) {\n'
            '                ret = decode_packet(ctx, i);\n'
            '                if (ret <= 0)\n'
            '                    movie->st[i].eof = 1;\n'
            '            }\n'
            '            nb_eofs += movie->st[i].eof == 1;\n'
        ), (
            '        for (int i = 0; i < ctx->nb_outputs; i++) {\n'
            '            if (!movie->st[i].eof) {\n'
            '                ret = decode_packet(ctx, i);\n'
            '                /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg d142181e65 */\n'
            '                if (ret < 0)\n'
            '                    return ret;\n'
            '                if (ret == 0)\n'
            '                    movie->st[i].eof = 1;\n'
            '            }\n'
            '            nb_eofs += movie->st[i].eof == 1;\n'
        )),
    ])

    p.edits("libavfilter/af_amix.c", [
        # 90c61d9ba9 avfilter/af_amix: preserve next_pts while waiting for the first input's EOF
        ("90c61d9ba9", (
            '            }\n'
            '        }\n'
            '\n'
            '        s->next_pts = frame_list_next_pts(s->frame_list);\n'
            '    } else {\n'
            '        /* first input closed: use the available samples */\n'
            '        nb_samples = INT_MAX;\n'
        ), (
            '            }\n'
            '        }\n'
            '\n'
            '        /* MAK_GRAPH_FILTERS_PATCH_V1: FFmpeg 90c61d9ba9 */\n'
            '        /* Preserve the next timestamp if input 0 has no queued frames\n'
            '         * but its EOF has not been acknowledged yet. */\n'
            '        if (s->frame_list->nb_frames)\n'
            '            s->next_pts = frame_list_next_pts(s->frame_list);\n'
            '    } else {\n'
            '        /* first input closed: use the available samples */\n'
            '        nb_samples = INT_MAX;\n'
        )),
    ])

anchor.main(apply, "patch_ffmpeg_graph_filters", marker=MARKER)
