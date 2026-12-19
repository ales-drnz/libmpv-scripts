# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Hold the entry on a network error instead of moving to the next one.

Problem
=======

When the connection drops in the middle of a file, mpv plays what it has
read and then ends the file with MPV_END_FILE_REASON_EOF (the read error is
in mak_read_error of END_FILE, patch_read_error.py), and moves to the next
entry: the user loses the rest of the track for a blip of the network.
Worse, the demuxer reached its end at the drop, so the prefetch opens the
next entry right away (playloop.c, `s.eof`), seconds before the cache runs
out, and the gapless change holds the decoder's EOF for it.

When a file fails to open because the host did not answer or the name did
not resolve, mpv moves to the next entry as well, which fails the same way:
offline, a playlist runs through all its entries in a few minutes and ends
idle. A client cannot stop this from outside: the START_FILE of the next
entry comes before any hook it could run, and a stop races its own
commands.

Fix
===

A flag property, network-hold, no by default. With it:

  - A file whose reading stopped on a read error short of its end (more
    than a second before a known duration, any position of a live stream)
    is held where keep-open would park it at the end of the last entry,
    whatever the playlist after it and the keep-open, loop-file and
    gapless options: no END_FILE, no prefetch of the next entry, no loop
    seek, the decoder's EOF not held for a gapless change. The pause is
    not touched: the player waits at the end of what it read, and a seek
    tries the read again (patch_read_error.py) and plays on. The
    read-only property network-held says that it waits.
  - While the cache still plays, demuxer-read-retry (write yes) tries the
    read again from the end of the cache, with no seek of the player and
    no gap: mak_demux_read_retry() seeks the low level demuxer there, as a
    seek of the reader into that range does. Once the audio decoder
    reached the end of what was read (held, or draining into it) it is
    refused: the new packets would not wake the decoder, and the read
    error it clears would end the file where it stopped. A seek does.
  - A file that failed to open for the network, a block or the server
    (mak_open_cause 1, 3 or 4, patch_open_error.py) ends with its END_FILE
    as before; then the player goes idle with the playlist kept and no
    current entry, as after `stop keep-playlist`, instead of opening the
    next entry. playlist-play-index opens it again. Reached by
    playlist-prev, it is held too: upstream goes on back past a file that
    fails, and offline would open every entry before it.

The content (a missing file, a 404, an unknown format) moves on as before,
and so does every error with the flag off.

Needs read_error and open_error, which run before it.

Files patched
=============

    player/core.h                 the flags, mak_network_held_set()
    player/command.c (seam)       network-hold, network-held,
                                  demuxer-read-retry
    player/playloop.c             the hold, the prefetch, loop-file
    player/audio.c                the gapless EOF (with gapless_chain)
    player/loadfile.c             the hold at the open, playlist-prev
    demux/demux.h, demux.c        mak_demux_read_retry()

Usage: patch_network_hold.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_NETWORK_HOLD_PATCH_V1'


# ─── core.h ────────────────────────────────────────────────────────────

CORE_FIELD = '    bool playback_initialized; // playloop can be run/is running\n'

CORE_FIELD_NEW = (
    '    // ' + MARKER + ': network-hold, the client\'s choice; network-held,\n'
    '    // the current file waits at the end of what it read. Core thread.\n'
    '    bool mak_network_hold, mak_network_held;\n'
    + CORE_FIELD
)

CORE_PROTO = 'void mp_wait_events(struct MPContext *mpctx);\n'

CORE_PROTO_NEW = CORE_PROTO + (
    '// ' + MARKER + ': sets network-held and notifies a change.\n'
    'void mak_network_held_set(struct MPContext *mpctx, bool held);\n'
    '// ' + MARKER + ': the current file stopped reading on a read error,\n'
    '// short of its end, with network-hold on: it is to be held.\n'
    'bool mak_network_hold_now(struct MPContext *mpctx);\n'
)


# ─── demux ─────────────────────────────────────────────────────────────

DEMUX_PROTO = (
    'void demux_get_reader_state(struct demuxer *demuxer, struct demux_reader_state *r);\n'
)

DEMUX_PROTO_NEW = DEMUX_PROTO + (
    '// ' + MARKER + ': tries the read again from the end of the cache.\n'
    'bool mak_demux_read_retry(struct demuxer *demuxer);\n'
)

DEMUX_FUNC = (
    'void demux_get_reader_state(struct demuxer *demuxer, struct demux_reader_state *r)\n'
)


# ─── playloop.c ────────────────────────────────────────────────────────

WAIT_EVENTS = (
    '// Wait until mp_wakeup_core() is called, since the last time\n'
    '// mp_wait_events() was called.\n'
)

WAIT_EVENTS_NEW = (
    'void mak_network_held_set(struct MPContext *mpctx, bool held)\n'
    '{\n'
    '    if (mpctx->mak_network_held == held)\n'
    '        return;\n'
    '    mpctx->mak_network_held = held;\n'
    '    mp_notify_property(mpctx, "network-held");\n'
    '}\n'
    '\n'
    '/* ' + MARKER + ' ─── a read error is the end of the file when it\n'
    ' * comes within the last second of a known duration (a server that\n'
    ' * closed a few bytes early): that one ends as before. A live stream,\n'
    ' * with no duration, is held at any position. */\n'
    'bool mak_network_hold_now(struct MPContext *mpctx)\n'
    '{\n'
    '    if (!mpctx->mak_network_hold || !mpctx->demuxer)\n'
    '        return false;\n'
    '    struct demux_reader_state s;\n'
    '    demux_get_reader_state(mpctx->demuxer, &s);\n'
    '    if (!s.mak_read_error)\n'
    '        return false;\n'
    '    double len = get_time_length(mpctx);\n'
    '    double pos = get_current_time(mpctx);\n'
    '    return !(len > 0 && pos != MP_NOPTS_VALUE && pos >= len - 1.0);\n'
    '}\n'
    '\n'
    + WAIT_EVENTS
)

RESET_STATE = (
    '    mpctx->hrseek_active = false;\n'
    '    mpctx->hrseek_lastframe = false;\n'
    '    mpctx->hrseek_backstep = false;\n'
    '    mpctx->current_seek = (struct seek_params){0};\n'
)

RESET_STATE_NEW = (
    '    mak_network_held_set(mpctx, false); // ' + MARKER + ': a seek, a file\n'
    + RESET_STATE
)

PREFETCH = (
    '    if (s.eof && !busy)\n'
    '        prefetch_next(mpctx);\n'
)

PREFETCH_NEW = (
    '    // ' + MARKER + ': not after a read error the file is to be held\n'
    '    // on: the next entry may never come.\n'
    '    if (s.eof && !busy && !(mpctx->mak_network_hold && s.mak_read_error))\n'
    '        prefetch_next(mpctx);\n'
)

LOOP_FILE = (
    'static void handle_loop_file(struct MPContext *mpctx)\n'
    '{\n'
    '    if (mpctx->stop_play != AT_END_OF_FILE)\n'
    '        return;\n'
)

LOOP_FILE_NEW = LOOP_FILE + (
    '\n'
    '    // ' + MARKER + ': held, not looped (handle_keep_open).\n'
    '    if (mak_network_hold_now(mpctx))\n'
    '        return;\n'
)

KEEP_OPEN = (
    'static void handle_keep_open(struct MPContext *mpctx)\n'
    '{\n'
    '    struct MPOpts *opts = mpctx->opts;\n'
)

KEEP_OPEN_NEW = KEEP_OPEN + (
    '    // ' + MARKER + ': a file that stopped on a read error waits at the\n'
    '    // end of what it read, the pause untouched; a seek reads again.\n'
    '    if (mpctx->stop_play == AT_END_OF_FILE && mak_network_hold_now(mpctx)) {\n'
    '        if (!mpctx->mak_network_held)\n'
    '            MP_WARN(mpctx, "Read error: holding the file until it reads again.\\n");\n'
    '        mpctx->stop_play = KEEP_PLAYING;\n'
    '        mak_network_held_set(mpctx, true);\n'
    '        return;\n'
    '    }\n'
)


# ─── audio.c (gapless_chain) ───────────────────────────────────────────

GAPLESS_EOF = (
    '        mpctx->stop_play == KEEP_PLAYING &&\n'
    '        mp_next_file(mpctx, +1, false, false);\n'
)

GAPLESS_EOF_NEW = (
    '        mpctx->stop_play == KEEP_PLAYING &&\n'
    '        !mak_network_hold_now(mpctx) && // ' + MARKER + '\n'
    '        mp_next_file(mpctx, +1, false, false);\n'
)


# ─── loadfile.c ────────────────────────────────────────────────────────

NEXT_ENTRY = (
    '        struct playlist_entry *new_entry = NULL;\n'
    '        if (mpctx->stop_play == PT_NEXT_ENTRY || mpctx->stop_play == PT_ERROR ||\n'
)

NEXT_ENTRY_NEW = (
    '        struct playlist_entry *new_entry = NULL;\n'
    '        mak_network_held_set(mpctx, false);\n'
    '        // ' + MARKER + ': a file that failed to open for the network, a\n'
    '        // block or the server (patch_open_error.py) is held: idle with\n'
    '        // the playlist kept and no current entry, as after stop\n'
    '        // keep-playlist, instead of the next entry.\n'
    '        bool mak_held = mpctx->mak_network_hold &&\n'
    '            mpctx->stop_play == PT_ERROR &&\n'
    '            (mpctx->mak_open_cause == 1 || mpctx->mak_open_cause == 3 ||\n'
    '             mpctx->mak_open_cause == 4);\n'
    '        if (mak_held) {\n'
    '            MP_WARN(mpctx, "Holding the playlist: the file failed to open "\n'
    '                    "for the network.\\n");\n'
    '        } else\n'
    '        if (mpctx->stop_play == PT_NEXT_ENTRY || mpctx->stop_play == PT_ERROR ||\n'
)

PREV_CONTINUE = (
    '            playlist_prev_continue = mpctx->playing->playlist_prev_attempt &&\n'
    '                                     nothing_played;\n'
)

PREV_CONTINUE_NEW = (
    '            // ' + MARKER + ': not back past a file held for the network,\n'
    '            // a block or the server (mp_play_files).\n'
    '            playlist_prev_continue = mpctx->playing->playlist_prev_attempt &&\n'
    '                                     nothing_played &&\n'
    '                                     !(mpctx->mak_network_hold &&\n'
    '                                       mpctx->stop_play == PT_ERROR &&\n'
    '                                       (mpctx->mak_open_cause == 1 ||\n'
    '                                        mpctx->mak_open_cause == 3 ||\n'
    '                                        mpctx->mak_open_cause == 4));\n'
)

COMPLETED = (
    '        if (!new_entry)\n'
    '            mpctx->playlist->playlist_completed = true;\n'
)

COMPLETED_NEW = (
    '        if (!new_entry && !mak_held) // ' + MARKER + '\n'
    '            mpctx->playlist->playlist_completed = true;\n'
)


# ─── properties ────────────────────────────────────────────────────────

COMMAND_TABLE = (
    '    /* ' + MARKER + ' */\n'
    '    {"network-hold", mp_property_network_hold},\n'
    '    {"network-held", mp_property_network_held},\n'
    '    {"demuxer-read-retry", mp_property_demuxer_read_retry},\n'
)


def apply(p):
    for rel, marker in (('player/loadfile.c', 'MAK_READ_ERROR_PATCH_V4'),
                        ('player/loadfile.c', 'MAK_OPEN_ERROR_PATCH_V1')):
        if not p.marked(rel, marker):
            p.fail(f'{rel} has no {marker}: read_error and open_error run first')
            return
    p.edits('player/core.h', [
        ('MPContext flags', CORE_FIELD, CORE_FIELD_NEW),
        ('prototypes', CORE_PROTO, CORE_PROTO_NEW),
    ])
    p.edits('demux/demux.h', [('demux_get_reader_state proto', DEMUX_PROTO, DEMUX_PROTO_NEW)])
    p.edits('demux/demux.c', [
        ('mak_demux_read_retry', DEMUX_FUNC,
         p.asset('network_hold/demux_read_retry_insert.c').lstrip('\n') + '\n' + DEMUX_FUNC),
    ])
    p.edits('player/playloop.c', [
        ('helpers', WAIT_EVENTS, WAIT_EVENTS_NEW),
        ('reset_playback_state', RESET_STATE, RESET_STATE_NEW),
        ('prefetch on eof', PREFETCH, PREFETCH_NEW),
        ('handle_loop_file', LOOP_FILE, LOOP_FILE_NEW),
        ('handle_keep_open', KEEP_OPEN, KEEP_OPEN_NEW),
    ])
    if p.marked('player/audio.c', 'MAK_GAPLESS_CHAIN_PATCH_V1'):
        p.edits('player/audio.c', [('gapless EOF hold', GAPLESS_EOF, GAPLESS_EOF_NEW)])
    p.edits('player/loadfile.c', [
        ('play_current_file playlist-prev', PREV_CONTINUE, PREV_CONTINUE_NEW),
        ('mp_play_files next entry', NEXT_ENTRY, NEXT_ENTRY_NEW),
        ('mp_play_files completed', COMPLETED, COMPLETED_NEW),
    ])
    seam.getters(p, p.asset('network_hold/network_hold_command_insert.c'))
    seam.table(p, COMMAND_TABLE)


anchor.main(apply, 'patch_network_hold', marker=MARKER)
