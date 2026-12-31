# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Keep the position where it is when the speed changes.

playing_audio_pts (player/audio.c) takes from the timestamp of the last audio
written what the output still has to play, times the speed. The speed is the
one of now, and what the output holds, up to half a second, was made at the
one before: from 1x to 2x the position goes back by as much as that, and comes
right as the output plays on. The sound has no jump.

This patch keeps the speed of what was written, as the frames say it, one
entry for each change, and walks back through them.

Usage: patch_position_speed.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_POSITION_SPEED_PATCH_V1"

CORE = "    double last_out_pts;\n"

CORE_NEW = CORE + f"""    // {MARKER}: what was written, a run of audio of one speed after
    // the other: how long the output plays it, and the pts it ends at. The
    // last of [mak_runs] ones is at (mak_runs - 1) % MAK_SPEED_RUNS.
    struct mak_speed_run {{
        double speed, secs, end;
    }} mak_run[MAK_SPEED_RUNS];
    int64_t mak_runs;
"""

STRUCT = "struct ao_chain {\n"

RESET = ("static void ao_chain_reset_state(struct ao_chain *ao_c)\n{\n"
         "    ao_c->last_out_pts = MP_NOPTS_VALUE;\n")

WRITE = "        ao_c->last_out_pts = mp_aframe_end_pts(af);\n"

READ = "    return pts - mpctx->audio_speed * ao_get_delay(mpctx->ao);\n"

READ_NEW = f"""    // {MARKER}
    struct ao_chain *ao_c = mpctx->ao_chain;
    double delay = ao_get_delay(mpctx->ao);
    if (!ao_c->mak_runs)
        return pts - mpctx->audio_speed * delay;
    int64_t n = ao_c->mak_runs - 1;
    int64_t oldest = MPMAX(0, ao_c->mak_runs - MAK_SPEED_RUNS);
    for (; n > oldest && delay > ao_c->mak_run[n % MAK_SPEED_RUNS].secs; n--)
        delay -= ao_c->mak_run[n % MAK_SPEED_RUNS].secs;
    struct mak_speed_run *run = &ao_c->mak_run[n % MAK_SPEED_RUNS];
    return run->end - run->speed * delay;
"""

FUNCTION = "static void ao_process(struct mp_filter *f)\n{\n"

FUNCTION_NEW = f"""// {MARKER}: [af] goes to the output, and ends at last_out_pts.
static void mak_add_run(struct ao_chain *ao_c, struct mp_aframe *af)
{{
    if (ao_c->last_out_pts == MP_NOPTS_VALUE) {{
        ao_c->mak_runs = 0;
        return;
    }}
    double secs = mp_aframe_get_size(af) / (double)mp_aframe_get_rate(af);
    double speed = mp_aframe_get_speed(af);
    struct mak_speed_run *run =
        &ao_c->mak_run[(ao_c->mak_runs + MAK_SPEED_RUNS - 1) % MAK_SPEED_RUNS];
    if (!ao_c->mak_runs || fabs(run->speed - speed) > 1e-6) {{
        run = &ao_c->mak_run[ao_c->mak_runs++ % MAK_SPEED_RUNS];
        *run = (struct mak_speed_run){{.speed = speed}};
    }}
    run->secs += secs;
    run->end = ao_c->last_out_pts;
}}

""" + FUNCTION


def apply(p):
    p.edits("player/core.h", [
        (STRUCT, "// " + MARKER + "\n#define MAK_SPEED_RUNS 64\n" + STRUCT),
        (CORE, CORE_NEW),
    ])
    p.edits("player/audio.c", [
        (RESET, RESET + f"    ao_c->mak_runs = 0; // {MARKER}\n"),
        (FUNCTION, FUNCTION_NEW),
        (WRITE, WRITE + f"        mak_add_run(ao_c, af); // {MARKER}\n"),
        (READ, READ_NEW),
    ])


anchor.main(apply, "patch_position_speed", marker=MARKER)
