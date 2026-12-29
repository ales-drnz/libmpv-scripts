#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Reads the samples of a track, exactly, at any position, and measures it.

The asynchronous commands mak-track-*, described in
track_reader/track_command_insert.c, for the track that plays or any entry
of the playlist. The reader behind them is audio/mak_reader.c, whose header
says what sample N is and which formats are read with a seek; what it
measures is in audio/mak_levels.h. It opens the source as the analysis
does, with the functions of patch_bulk_analysis.py, which must run first:
this patch is part of it, without a switch of its own.

The end of the file closes the readers of its entry: a read in progress stops
at its next packet, and answers "closed".

An entry that does not play yet is opened with its own options over those of
the player. During playback the player's hold those of the file that plays,
so mak_config_copy_base, in m_config_frontend.c, copies them with the values
they had before it.

Files touched
=============

    audio/mak_reader.h/.c             NEW
    audio/mak_source.h/.c             NEW
    audio/mak_levels.h/.c             NEW
    options/m_config_frontend.h/.c    mak_config_copy_base
    player/mak_property_headers.inc   the includes
    player/mak_property_getters.inc   the commands' functions
    player/command.c                  the entries of mp_cmds[]
    player/loadfile.c                 closes the readers with the file
    player/main.c                     and all of them with the core
    meson.build                       the new sources

Usage: patch_track_reader.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_TRACK_READER_PATCH_V3'

# After the first command: the comparison with the release before splits the
# list at its commas, and the first one starts it.
IGNORE = '    { "ignore", cmd_ignore, .is_ignore = true, .is_noisy = true, },\n'

COMMANDS = f"""
    /* {MARKER} */
    {{ "mak-track-open", cmd_mak_track_open,
        {{
            {{"exact", OPT_BOOL(v.b), .defval = &(const bool){{true}}}},
            {{"entry", OPT_INT64(v.i64), .defval = &(const int64_t){{0}}}},
            {{"url", OPT_STRING(v.s), OPTDEF_STR("")}},
        }},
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
    {{ "mak-track-bins", cmd_mak_track_bins,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"first", OPT_INT64(v.i64), M_RANGE(0, INT64_MAX / 4)}},
            {{"per_bin", OPT_INT64(v.i64), M_RANGE(1, INT32_MAX)}},
            {{"bins", OPT_INT64(v.i64), M_RANGE(1, 1 << 24)}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-measure", cmd_mak_track_measure,
        {{
            {{"id", OPT_INT64(v.i64)}},
            {{"until", OPT_INT64(v.i64), .defval = &(const int64_t){{INT64_MAX}}}},
            {{"loudness", OPT_BOOL(v.b), .defval = &(const bool){{false}}}},
        }},
        .spawn_thread = true,
        .can_abort = true,
    }},
    {{ "mak-track-close", cmd_mak_track_close, {{ {{"id", OPT_INT64(v.i64)}} }} }},
"""

CONFIG_H = 'void m_config_restore_backups(struct m_config *config);\n'

CONFIG_DECLARATION = f"""
// {MARKER}: sets every option of [dst] to the value it has in [src] outside
// of a file, before the per-file options. Both are of mp_opt_root.
void mak_config_copy_base(struct m_config *dst, struct m_config *src);
"""

CONFIG_C = 'void m_config_restore_backups(struct m_config *config)\n'

CONFIG_DEFINITION = f"""// {MARKER}
static void mak_copy_value(struct m_config *dst, struct m_config *src,
                           struct m_config_option *co, void *value)
{{
    struct m_config_option *to = &dst->opts[co - src->opts];
    if (co->data && to->data && !m_option_equal(co->opt, to->data, value))
        m_config_set_option_raw(dst, to, value, 0);
}}

void mak_config_copy_base(struct m_config *dst, struct m_config *src)
{{
    mp_assert(dst->num_opts == src->num_opts);
    for (int n = 0; n < src->num_opts; n++)
        mak_copy_value(dst, src, &src->opts[n], src->opts[n].data);
    for (struct m_opt_backup *bc = src->backup_opts; bc; bc = bc->next)
        mak_copy_value(dst, src, bc->co, bc->backup);
}}

"""

RELEASE = '    mak_scan_core_release(mpctx->global->mak_core);'

CLOSE = '    mak_scan_file_closed(mpctx->global, mpctx->demuxer);\n'


def apply(p):
    for name in ('mak_reader.h', 'mak_reader.c', 'mak_source.h',
                 'mak_source.c', 'mak_levels.h', 'mak_levels.c'):
        p.new_file(f'audio/{name}', p.asset(f'track_reader/{name}'))
    seam.headers(p, (
        f'/* {MARKER} */\n'
        '#include "audio/mak_reader.h"\n'
        '#include "audio/mak_scan_internal.h"\n'
        '#include "misc/node.h"\n'))
    seam.getters(p, p.asset('track_reader/track_command_insert.c'))
    p.edits('player/command.c', [
        ('mp_cmds', IGNORE, IGNORE + COMMANDS),
    ])
    p.edits('player/loadfile.c', [
        ('includes', '#include "audio/mak_scan.h"\n',
         f'#include "audio/mak_scan.h"\n#include "audio/mak_reader.h" // {MARKER}\n'),
        ('file close', CLOSE,
         CLOSE + '    if (mpctx->playing)\n'
         '        mak_readers_close(mpctx->global, mpctx->playing->id);\n'),
    ])
    p.edits('player/main.c', [
        ('includes', '#include "audio/mak_core.h" // MAK_CORE_STATE_PATCH_V1\n',
         '#include "audio/mak_core.h" // MAK_CORE_STATE_PATCH_V1\n'
         f'#include "audio/mak_reader.h" // {MARKER}\n'),
        ('mp_destroy', RELEASE,
         '    mak_readers_close(mpctx->global, 0);\n' + RELEASE),
    ])
    p.edits('options/m_config_frontend.h', [
        ('declaration', CONFIG_H, CONFIG_H + CONFIG_DECLARATION),
    ])
    p.edits('options/m_config_frontend.c', [
        ('definition', CONFIG_C, CONFIG_DEFINITION + CONFIG_C),
    ])
    p.edits('meson.build', [
        ('source list', "    'audio/mak_scan.c',\n",
         f"    # {MARKER}\n    'audio/mak_levels.c',\n    'audio/mak_reader.c',\n    'audio/mak_source.c',\n    'audio/mak_scan.c',\n"),
    ])


anchor.main(apply, 'patch_track_reader', marker=MARKER)
