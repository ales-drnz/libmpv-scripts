#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""One place per core for the state of the patches that analyse the audio.

The samples of the PCM tap, the rings of the filter taps, the waveform and
the loudness scan were variables of the process: with two players, one read
the sound of the other, and its analysis stopped when the other changed file.
This patch gives every core a `struct mak_core`, which those patches keep
their state in (see core_state/mak_core.h).

It hangs from `struct mpv_global`, which mp_create makes once per core and
hands to the audio output and to every filter. Both would otherwise need a
table of the process, searched in the callback of the audio device.

Required, not a toggle, and runs before the patches that use it.

Files touched
=============

    audio/mak_core.h   NEW
    common/global.h    the member of struct mpv_global
    player/main.c      made in mp_create; talloc frees it with mpctx

Usage: patch_core_state.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_CORE_STATE_PATCH_V1'


def apply(p):
    p.new_file('audio/mak_core.h', p.asset('core_state/mak_core.h'))
    p.edits('common/global.h', [
        ('struct mpv_global',
         '    struct demux_packet_pool *packet_pool;\n',
         '    struct demux_packet_pool *packet_pool;\n'
         f'    struct mak_core *mak_core; // {MARKER}\n'),
    ])
    p.edits('player/main.c', [
        ('mp_create',
         '    mpctx->global = talloc_zero(mpctx, struct mpv_global);\n',
         '    mpctx->global = talloc_zero(mpctx, struct mpv_global);\n'
         f'    // {MARKER}\n'
         '    mpctx->global->mak_core = talloc_zero(mpctx->global, struct mak_core);\n'),
        ('main.c includes',
         '#include "common/global.h"\n',
         '#include "common/global.h"\n'
         f'#include "audio/mak_core.h" // {MARKER}\n'),
    ])


anchor.main(apply, 'patch_core_state', marker=MARKER)
