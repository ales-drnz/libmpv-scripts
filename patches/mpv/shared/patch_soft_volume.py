# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""The volume on an output of whole numbers, also a low one.

process_plane (audio/out/ao.c) rounds the gain to a 256th for the outputs that
take 8, 16 or 32-bit samples. The volume is cubic: at 12 of 100 the gain is
0.0017, which rounds to 0, so every volume up to 12 is silence, and 13 to 17
all sound the same. An output of floats was right.

The gain is now applied as it is, in double, which holds every 32-bit sample.
At volume 100 the samples still pass untouched, as with any gain that mpv
rounded to 1.

Usage: patch_soft_volume.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_SOFT_VOLUME_PATCH_V1"

EDITS = [
    ("the gain of whole numbers",
     "            ((((int64_t)((d)[n]) - (center)) * (gain) + 128) >> 8) + (center),  \\\n"
     "            (low), (high))\n",
     "            llrint(((d)[n] - (double)(center)) * (gain)) + (center),            \\\n"
     f"            (low), (high)) // {MARKER}\n"),
    ("the gain that changes nothing",
     "    int gi = lrint(256.0 * gain);\n"
     "    if (gi == 256)\n",
     "    if (lrint(256.0 * gain) == 256)\n"),
] + [
    (f"the samples of {bits} bits",
     f"MUL_GAIN_i(({t} *)data, num_samples, gi, ",
     f"MUL_GAIN_i(({t} *)data, num_samples, gain, ")
    for bits, t in ((8, "uint8_t"), (16, "int16_t"), (32, "int32_t"))
]


def apply(p):
    p.edits("audio/out/ao.c", EDITS)


anchor.main(apply, "patch_soft_volume", marker=MARKER)
