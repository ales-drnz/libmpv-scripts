#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
A seek close to the end of a FLAC (FFmpeg 9.0.3, flac_parser.c).

A FLAC without a seek table is searched by halves: flac_read_timestamp()
starts the parser somewhere inside a frame and takes the first whole frame
that it finds. The parser hands out what is before that frame as junk, and
the frame itself with the next call, but only while ten headers wait in its
buffer. In the last ten frames of a file there are fewer. The next call then
took the frame for one that was already out and dropped it, and gave the one
after it, or nothing when it was the last.

The search so missed every other frame there. It began a seek up to two
frames early, and where only one frame followed the seek failed ("Operation
not permitted"), which ended the file: the player went on to the next one,
even in pause.

At the end of the file the frame after the junk comes out as anywhere else.
The last frame alone still has no timestamp, since its block size may be
another one: a seek into it starts one frame before.

Usage:
    python3 patch_ffmpeg_flac_tail.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_FLAC_TAIL_V1'


def apply(p):
    p.edits('libavcodec/flac_parser.c', [(
        '    if (fpc->best_header_valid && fpc->nb_headers_buffered >= FLAC_MIN_HEADERS)\n',
        '    /* ' + MARKER + ': no more headers come at the end of the file */\n'
        '    if (fpc->best_header_valid &&\n'
        '        (fpc->end_padded || fpc->nb_headers_buffered >= FLAC_MIN_HEADERS))\n',
    )])


anchor.main(apply, 'patch_ffmpeg_flac_tail', marker=MARKER)
