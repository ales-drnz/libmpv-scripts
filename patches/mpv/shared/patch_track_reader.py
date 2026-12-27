#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Reads the samples of the track that plays, exactly, at any position.

Three asynchronous commands, mak-track-open, mak-track-read and
mak-track-close, described in track_reader/track_command_insert.c. The
reader behind them is audio/mak_reader.c, whose header says what sample N is
and which formats are read with a seek. It opens the source as the analysis
does, with the functions of patch_bulk_analysis.py, which must run first:
this patch is part of it, without a switch of its own.

A player holds two readers at most. The end of the file closes them: a read
in progress stops at its next packet, and answers "closed".

Files touched
=============

    audio/mak_reader.h/.c             NEW
    player/mak_property_headers.inc   the includes
    player/mak_property_getters.inc   the commands' functions
    player/command.c                  the entries of mp_cmds[]
    player/loadfile.c                 closes the readers with the file
    meson.build                       the new source

Usage: patch_track_reader.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_TRACK_READER_PATCH_V1'

COMMANDS = f"""const struct mp_cmd_def mp_cmds[] = {{
    /* {MARKER} */
    {{ "mak-track-open", cmd_mak_track_open,
        {{ {{"exact", OPT_BOOL(v.b), .defval = &(const bool){{true}}}} }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-read", cmd_mak_track_read,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"first", OPT_INT64(v.i64), M_RANGE(0, INT64_MAX / 4)}},
            {{"count", OPT_INT64(v.i64), M_RANGE(1, INT32_MAX)}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-close", cmd_mak_track_close, {{ {{"id", OPT_INT64(v.i64)}} }} }},

"""

CLOSE = '    mak_scan_file_closed(mpctx->global, mpctx->demuxer);\n'


def apply(p):
    for name in ('mak_reader.h', 'mak_reader.c'):
        p.new_file(f'audio/{name}', p.asset(f'track_reader/{name}'))
    seam.headers(p, (
        f'/* {MARKER} */\n'
        '#include "audio/mak_reader.h"\n'
        '#include "audio/mak_scan_internal.h"\n'
        '#include "misc/node.h"\n'))
    seam.getters(p, p.asset('track_reader/track_command_insert.c'))
    p.edits('player/command.c', [
        ('mp_cmds', 'const struct mp_cmd_def mp_cmds[] = {\n', COMMANDS),
    ])
    p.edits('player/loadfile.c', [
        ('includes', '#include "audio/mak_scan.h"\n',
         f'#include "audio/mak_scan.h"\n#include "audio/mak_reader.h" // {MARKER}\n'),
        ('file close', CLOSE,
         CLOSE + '    mak_readers_close(mpctx->global);\n'),
    ])
    p.edits('meson.build', [
        ('source list', "    'audio/mak_scan.c',\n",
         f"    # {MARKER}\n    'audio/mak_reader.c',\n    'audio/mak_scan.c',\n"),
    ])


anchor.main(apply, 'patch_track_reader', marker=MARKER)
