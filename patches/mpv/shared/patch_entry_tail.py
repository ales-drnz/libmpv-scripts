# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Play the end of a file when the next entry starts elsewhere or fails.

Problem
=======

With gapless audio (the default, weak) a file ends for the player while the
output still holds its last samples, about 0.3 s, and the next entry loads
meanwhile. Two steps of that load emptied the output, and those samples were
never heard:

  - the seek to `start` (or the one sent while the file opened,
    patch_seek_while_loading.py), made before the first sample of the entry:
    mp_seek() resets the output, as for a seek within a file;
  - the end of an entry that did not open (a refused connection, a missing
    file): play_current_file() resets the output for every end that is not
    the end of the file.

Fix
===

  - player/playloop.c mp_seek(): the output is reset only once the entry
    plays (in_playloop). Before, all it holds is the entry before.
  - player/loadfile.c play_current_file(): an entry that failed before its
    playback was set up leaves the output alone. idle_loop() drains it, or
    the next entry goes on after it.

While that end plays, the position of the new entry counts from before its
`start`, as the audio of a new entry is `start` less what the output still
holds: a chapter before the right one, and a relative seek from there. So
  - player/playloop.c handle_playback_time(): the position stays at the
    target of that seek until the output reaches it.
An entry without `start` needs nothing: its position stays at 0.

What does not change: a client that leaves the entry (stop, playlist-next,
playlist-play-index) empties the output at once, as before.

Usage: patch_entry_tail.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_ENTRY_TAIL_PATCH_V1"


def apply(p):
    p.edits("player/playloop.c", [(
        "    if (!(seek.flags & MPSEEK_FLAG_NOFLUSH))\n"
        "        clear_audio_output_buffers(mpctx);\n",
        f"    // {MARKER}: before the entry plays, the output holds the\n"
        "    // end of the one before.\n"
        "    if (!(seek.flags & MPSEEK_FLAG_NOFLUSH) && mpctx->in_playloop)\n"
        "        clear_audio_output_buffers(mpctx);\n",
    ), (
        "    /* Use the target time as \"current position\" for further relative\n"
        "     * seeks etc until a new video frame has been decoded */\n"
        "    mpctx->last_seek_pts = seek_pts;\n",
        "    /* Use the target time as \"current position\" for further relative\n"
        "     * seeks etc until a new video frame has been decoded */\n"
        "    mpctx->last_seek_pts = seek_pts;\n"
        f"    // {MARKER}: reset_playback_state() cleared it.\n"
        "    mpctx->mak_before_start = !mpctx->in_playloop && play_dir > 0 &&\n"
        "                              seek_pts != MP_NOPTS_VALUE;\n",
    ), (
        "    mpctx->playback_pts = MP_NOPTS_VALUE;\n",
        "    mpctx->playback_pts = MP_NOPTS_VALUE;\n"
        f"    mpctx->mak_before_start = false; // {MARKER}\n",
    ), (
        "        mpctx->playback_pts = playing_audio_pts(mpctx);\n",
        "        mpctx->playback_pts = playing_audio_pts(mpctx);\n"
        f"        // {MARKER}: the output still plays the entry before.\n"
        "        if (mpctx->mak_before_start && mpctx->playback_pts != MP_NOPTS_VALUE) {\n"
        "            if (mpctx->playback_pts < mpctx->last_seek_pts)\n"
        "                mpctx->playback_pts = mpctx->last_seek_pts;\n"
        "            else\n"
        "                mpctx->mak_before_start = false;\n"
        "        }\n",
    )])
    p.edits("player/core.h", [(
        "    double playback_pts;\n",
        "    double playback_pts;\n"
        f"    // {MARKER}: the entry started with a seek and the output has\n"
        "    // not played up to its target yet.\n"
        "    bool mak_before_start;\n",
    )])
    p.edits("player/loadfile.c", [(
        "    if (mpctx->stop_play != AT_END_OF_FILE)\n"
        "        clear_audio_output_buffers(mpctx);\n",
        f"    // {MARKER}: an entry that failed to open has nothing in the\n"
        "    // output: what is there is the end of the one before.\n"
        "    if (mpctx->stop_play != AT_END_OF_FILE &&\n"
        "        (mpctx->stop_play != PT_ERROR || mpctx->playback_initialized))\n"
        "        clear_audio_output_buffers(mpctx);\n",
    )])


anchor.main(apply, "patch_entry_tail", marker=MARKER)
