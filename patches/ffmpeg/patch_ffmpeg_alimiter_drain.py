#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
Lets alimiter (FFmpeg 9.0.3) give the samples it holds when it is taken
out of a chain that goes on playing.

The filter holds its attack (5 ms by default). With latency=1 it gives
those samples at the end of the stream; without, they are lost there. The
command mak_drain asks for them at the next end of the stream, and answers
"samples/rate": what it holds and its output times do not show (0 with
latency=1, whose times do). Nothing changes for a stream that ends without
the command. patch_filter_drain.py of mpv sends it.

Usage:
    python3 patch_ffmpeg_alimiter_drain.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_ALIMITER_DRAIN_V1'


def apply(p):
    p.edits('libavfilter/af_alimiter.c', [
        (
            'static av_cold void uninit(AVFilterContext *ctx)\n',
            '/* ' + MARKER + ': the samples held come out at the end of the stream. */\n'
            'static int process_command(AVFilterContext *ctx, const char *cmd, const char *arg,\n'
            '                           char *res, int res_len, int flags)\n'
            '{\n'
            '    AudioLimiterContext *s = ctx->priv;\n'
            '    AVFilterLink *inlink = ctx->inputs[0];\n'
            '\n'
            '    if (!strcmp(cmd, "mak_drain")) {\n'
            '        int held = 0;\n'
            '        if (!s->latency && !s->out_pad && s->buffer_size > 0)\n'
            '            held = s->out_pad = s->buffer_size / inlink->ch_layout.nb_channels - 1;\n'
            '        if (res && res_len > 0)\n'
            '            snprintf(res, res_len, "%d/%d", held, inlink->sample_rate);\n'
            '        return 0;\n'
            '    }\n'
            '    return ff_filter_process_command(ctx, cmd, arg, res, res_len, flags);\n'
            '}\n'
            '\n'
            'static av_cold void uninit(AVFilterContext *ctx)\n',
        ),
        (
            '    .process_command = ff_filter_process_command,\n',
            '    .process_command = process_command,\n',
        ),
    ])


anchor.main(apply, 'patch_ffmpeg_alimiter_drain', marker=MARKER)
