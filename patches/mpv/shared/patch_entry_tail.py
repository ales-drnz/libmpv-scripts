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
