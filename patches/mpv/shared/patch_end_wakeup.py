# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Wake the player up when the audio reaches `end`.

ao_process (player/audio.c) passes the audio from the filters to the queue of
the output. When the filters report the end of the file it sets out_eof and
wakes the player, which starts the output even with the queue not full, or
goes on to the next file. When the playback range ends first (`end`,
`length`, a chapter), it sets out_eof and wakes nobody: the player goes on at
its next event, the cache update every 0.25 s while the demuxer reads. With the
demuxer idle too there may be none, and the file never starts (seen with a slow
filter on one core).

This patch adds the missing wake-up.

Usage: patch_end_wakeup.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_END_WAKEUP_PATCH_V1"


def apply(p):
    p.edits("player/audio.c", [(
        "                    ao_c->out_eof = true;\n"
        "                    mp_pin_in_write(ao_c->queue_filter->pins[0], MP_EOF_FRAME);\n",
        "                    ao_c->out_eof = true;\n"
        f"                    mp_wakeup_core(mpctx); /* {MARKER} */\n"
        "                    mp_pin_in_write(ao_c->queue_filter->pins[0], MP_EOF_FRAME);\n",
    )])


anchor.main(apply, "patch_end_wakeup", marker=MARKER)
