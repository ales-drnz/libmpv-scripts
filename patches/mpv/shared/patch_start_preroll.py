#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Start an entry on the right samples.

With `start` the demuxer seeks to the packet that holds that time. A lossy
decoder needs the packets before it: an MP3 frame overlaps the one before and
may keep its data in earlier frames, and AAC in ADTS and Opus overlap too. The
first samples heard were wrong: some 60 ms of an MP3 at 128 kbit/s, 0.4 s at
8 kbit/s.

A seek made before the playback starts (`start`, or one sent while the file
opened) now asks the demuxer for a point 0.5 s earlier, as a frame step does,
and not before the start of the file; the audio up to the target is decoded
and thrown away, as it already was from the packet to the target, before the
filters up to the frame that holds the target (patch_gapless_range.py). A seek
during the playback is not touched.

Test: verify/tests/native/start_preroll_test.c.

Usage: patch_start_preroll.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_START_PREROLL_PATCH_V1"


def apply(p):
    p.edits("player/playloop.c", [
        (
            "        if (hr_seek_very_exact)\n"
            "            hr_seek_offset = MPMAX(hr_seek_offset, 0.5); // arbitrary\n",
            f"        // {MARKER}: a lossy decoder needs the packets before the\n"
            "        // first one heard.\n"
            "        bool mak_preroll = !mpctx->in_playloop && play_dir > 0;\n"
            "        if (hr_seek_very_exact || mak_preroll)\n"
            "            hr_seek_offset = MPMAX(hr_seek_offset, 0.5); // arbitrary\n",
        ),
        (
            "        demux_pts -= hr_seek_offset * play_dir;\n",
            "        demux_pts -= hr_seek_offset * play_dir;\n"
            f"        if (mak_preroll) // {MARKER}\n"
            "            demux_pts = MPMAX(demux_pts, MPMIN(seek_pts, get_start_time(mpctx, 1)));\n",
        ),
    ])


anchor.main(apply, "patch_start_preroll", marker=MARKER)
