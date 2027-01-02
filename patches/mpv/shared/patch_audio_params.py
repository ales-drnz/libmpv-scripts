#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Tell the observers of audio-params when the audio changes format.

Problem
=======

mpv says that `audio-params` changed when the audio chain is made and when the
output is opened again, and its value changes at neither: it is the format of
the first frame, which comes later, or of any frame after. A client learnt it
from the output that was opened next. When the output stays as it is (an effect
or `audio-samplerate` gives it the same rate, or the format changes inside a
file), the observers kept the format of before, until something else of the
audio changed.

Fix
===

The output chain already notes a new format in `reconfig_happened`, which the
video reads and the audio never did. It tells the observers of `audio-params`.

Files patched
=============

    player/audio.c      fill_audio_out_buffers

Test: verify/tests/native/effect_time_test.c, mode told
(DISABLED_PATCHES=audio_params turns it red).

Usage: patch_audio_params.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_AUDIO_PARAMS_PATCH_V1"

ANCHOR = """    if (mpctx->vo_chain && ao_c->track && ao_c->track->dec &&
        mp_decoder_wrapper_get_pts_reset(ao_c->track->dec))
"""


def apply(p):
    p.edits("player/audio.c", [(ANCHOR, f"""    if (ao_c->filter->reconfig_happened) {{ // {MARKER}
        ao_c->filter->reconfig_happened = false;
        mp_notify_property(mpctx, "audio-params");
    }}

""" + ANCHOR)])


anchor.main(apply, "patch_audio_params", marker=MARKER)
