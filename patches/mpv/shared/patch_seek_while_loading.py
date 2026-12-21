#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""A seek sent while a file opens is kept for the start of its playback.

cmd_seek() (player/command.c) fails every seek until playback_initialized,
which play_current_file() sets once the file opened, its tracks are chosen
and its outputs start. A file over the network takes that long to open, in
seconds, and a client that seeks in it then (a progress bar moved while a
track loads, the position to resume a track from) has its seek refused and
the playback starts from the beginning: the client can only wait for the
playback to start and seek after it, which plays the start of the file
first.

The core runs commands while a file opens (the hooks, the open thread), and
the start option already queues a seek that play_current_file() makes
before the first sample plays. A seek while a file opens (mpctx->playing
set, no stop asked, the playback not started) is queued the same way, with
no delay flag, and made where start is:
  - absolute, and absolute-percent (the length is known when it is made);
  - relative, counted from the start of the playback: from start when it is
    set, from the beginning of the file when not. Several add up;
  - an absolute seek replaces start;
  - relative-percent, and an absolute time counted from the end, need the
    position or the length now: still refused.
A seek with no file (idle) is refused as before. mpctx->seek is cleared at
the start of each file, before the file is current, so a seek of one file
never reaches the next.

Usage: patch_seek_while_loading.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_SEEK_WHILE_LOADING_PATCH_V1"

SEEK_GATE = (
    "    if (!mpctx->playback_initialized) {\n"
    "        cmd->success = false;\n"
    "        return;\n"
    "    }\n"
    "\n"
    "    mark_seek(mpctx);\n"
)

SEEK_GATE_NEW = (
    "    if (!mpctx->playback_initialized) {\n"
    f"        // {MARKER}: a file that\n"
    "        // opens keeps the seek for the start of its playback, as the start\n"
    "        // option does (play_current_file). Not with no file, or a stop\n"
    "        // asked, nor relative to a position or a length not known yet.\n"
    "        if (!mpctx->playing || mpctx->stop_play || abs == 3 ||\n"
    "            (abs == 2 && v < 0))\n"
    "        {\n"
    "            cmd->success = false;\n"
    "            return;\n"
    "        }\n"
    "        if (abs == 0)\n"
    "            queue_seek(mpctx, MPSEEK_RELATIVE, v, precision, 0);\n"
    "        else if (abs == 1)\n"
    "            queue_seek(mpctx, MPSEEK_FACTOR, v / 100.0, precision, 0);\n"
    "        else\n"
    "            queue_seek(mpctx, MPSEEK_ABSOLUTE, v, precision, 0);\n"
    "        return;\n"
    "    }\n"
    "\n"
    "    mark_seek(mpctx);\n"
)

START_SEEK = (
    "    if (play_start_pts != MP_NOPTS_VALUE) {\n"
    "        queue_seek(mpctx, MPSEEK_ABSOLUTE, play_start_pts, MPSEEK_DEFAULT, 0);\n"
    "        execute_queued_seek(mpctx);\n"
    "    }\n"
)

START_SEEK_NEW = (
    f"    // {MARKER}: the seek sent while\n"
    "    // the file opened (cmd_seek) goes after start: an absolute one replaces\n"
    "    // it, a relative one counts from it. It is made here, as start is,\n"
    "    // before the first sample plays.\n"
    "    struct seek_params mak_user_seek = mpctx->seek;\n"
    "    if (play_start_pts != MP_NOPTS_VALUE) {\n"
    "        queue_seek(mpctx, MPSEEK_ABSOLUTE, play_start_pts, MPSEEK_DEFAULT, 0);\n"
    "        if (mak_user_seek.type)\n"
    "            queue_seek(mpctx, mak_user_seek.type, mak_user_seek.amount,\n"
    "                       mak_user_seek.exact, 0);\n"
    "        execute_queued_seek(mpctx);\n"
    "    } else if (mak_user_seek.type) {\n"
    "        execute_queued_seek(mpctx);\n"
    "    }\n"
)


def apply(p):
    p.edits("player/command.c", [("cmd_seek before playback", SEEK_GATE, SEEK_GATE_NEW)])
    p.edits("player/loadfile.c", [("play_current_file start seek", START_SEEK, START_SEEK_NEW)])


anchor.main(apply, "patch_seek_while_loading", marker=MARKER)
