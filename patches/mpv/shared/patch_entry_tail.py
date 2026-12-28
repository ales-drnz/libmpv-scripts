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
    playback was set up leaves the output alone, and the next entry goes on
    after it.
  - player/playloop.c idle_loop(): with no next entry, that end plays while
    the idle core goes on. uninit_audio_out() would wait for it, and with it
    every command and read of the client, for as long as the output buffer.
    A stop, a pause, a new file and a quit cut it at once.

While that end plays, the position of the new entry counts from before its
`start`, as the audio of a new entry is `start` less what the output still
holds: a chapter before the right one, and a relative seek from there. So
  - player/playloop.c handle_playback_time(): the position stays at the
    target of that seek until the output reaches it.
An entry without `start` needs nothing: its position stays at 0.

A loop (`ab-loop-a`, `loop-file`) is the same: handle_loop_file() seeks back
without emptying the output, which still plays the end of the pass before.
time-pos counted back from A by what the output held, 0.3 to 0.4 s before A
at each turn. The position now stays at A until the output reaches it.

What does not change: a client that leaves the entry (stop, playlist-next,
playlist-play-index) empties the output at once, as before, and the end of a
last entry that played is drained by idle_loop() before it goes idle.

Usage: patch_entry_tail.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_ENTRY_TAIL_PATCH_V2"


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
        "    mpctx->mak_before_start = play_dir > 0 && seek_pts != MP_NOPTS_VALUE &&\n"
        "        (!mpctx->in_playloop || (seek.flags & MPSEEK_FLAG_NOFLUSH));\n",
    ), (
        "    mpctx->playback_pts = MP_NOPTS_VALUE;\n",
        "    mpctx->playback_pts = MP_NOPTS_VALUE;\n"
        f"    mpctx->mak_before_start = false; // {MARKER}\n",
    ), (
        "        mpctx->playback_pts = playing_audio_pts(mpctx);\n",
        "        mpctx->playback_pts = playing_audio_pts(mpctx);\n"
        f"        // {MARKER}: the output still plays what came before the seek.\n"
        "        if (mpctx->mak_before_start && mpctx->playback_pts != MP_NOPTS_VALUE) {\n"
        "            if (mpctx->playback_pts < mpctx->last_seek_pts)\n"
        "                mpctx->playback_pts = mpctx->last_seek_pts;\n"
        "            else\n"
        "                mpctx->mak_before_start = false;\n"
        "        }\n",
    ), (
        "void idle_loop(struct MPContext *mpctx)\n"
        "{\n",
        f"// {MARKER}: whether the output still plays the end of a file after an\n"
        "// entry that did not open. The deadline is the one of ao_drain(), for an\n"
        "// output that never says it is done.\n"
        "static bool mak_tail_plays(struct MPContext *mpctx, int64_t *deadline)\n"
        "{\n"
        "    // An untimed output says nothing at its end: ao_drain() knows it.\n"
        "    if (!mpctx->mak_failed_tail || !mpctx->ao || ao_untimed(mpctx->ao) ||\n"
        "        get_internal_paused(mpctx))\n"
        "        return false;\n"
        "    if (!ao_is_playing(mpctx->ao)) {\n"
        "        if (!ao_has_queued_audio(mpctx->ao))\n"
        "            return false;\n"
        "        ao_start(mpctx->ao); // it ran dry, or never started\n"
        "        *deadline = 0;\n"
        "    }\n"
        "    int64_t now = mp_time_ns();\n"
        "    if (!*deadline) {\n"
        "        double left = MPMAX(ao_get_delay(mpctx->ao), 0) + 0.25;\n"
        "        *deadline = mp_time_ns_add(now, left);\n"
        "    }\n"
        "    if (now >= *deadline)\n"
        "        return false;\n"
        "    mp_set_timeout(mpctx, MP_TIME_NS_TO_S(*deadline - now));\n"
        "    return true;\n"
        "}\n"
        "\n"
        "void idle_loop(struct MPContext *mpctx)\n"
        "{\n"
        "    int64_t mak_deadline = 0;\n"
        "    bool mak_tail = false;\n",
    ), (
        "            uninit_audio_out(mpctx);\n"
        "            handle_force_window(mpctx, true);\n",
        f"            // {MARKER}\n"
        "            mak_tail = mak_tail_plays(mpctx, &mak_deadline);\n"
        "            if (!mak_tail)\n"
        "                uninit_audio_out(mpctx);\n"
        "            handle_force_window(mpctx, true);\n",
    ), (
        "            need_reinit = false;\n"
        "        }\n"
        "        mp_idle(mpctx);\n"
        "    }\n",
        "            need_reinit = false;\n"
        "        }\n"
        "        mp_idle(mpctx);\n"
        f"        // {MARKER}\n"
        "        if (mak_tail && mpctx->stop_play == PT_STOP &&\n"
        "            !mak_tail_plays(mpctx, &mak_deadline))\n"
        "        {\n"
        "            mak_tail = false;\n"
        "            clear_audio_output_buffers(mpctx);\n"
        "            uninit_audio_out(mpctx);\n"
        "        }\n"
        "    }\n"
        "    // The client went on, or quits: the rest of that end goes.\n"
        "    if (mak_tail)\n"
        "        clear_audio_output_buffers(mpctx);\n"
        "    mpctx->mak_failed_tail = false;\n",
    )])
    p.edits("player/command.c", [(
        "    if (mpctx->stop_play != PT_QUIT)\n"
        "        mpctx->stop_play = PT_STOP;\n"
        "    mp_wakeup_core(mpctx);\n",
        f"    // {MARKER}: idle already, with the end of a file in the output.\n"
        "    if (mpctx->mak_failed_tail)\n"
        "        clear_audio_output_buffers(mpctx);\n"
        "    if (mpctx->stop_play != PT_QUIT)\n"
        "        mpctx->stop_play = PT_STOP;\n"
        "    mp_wakeup_core(mpctx);\n",
    )])
    p.edits("player/core.h", [(
        "    double playback_pts;\n",
        "    double playback_pts;\n"
        f"    // {MARKER}: an entry started with a seek, or a loop went back,\n"
        "    // and the output has not played up to its target yet.\n"
        "    bool mak_before_start;\n"
        "    // The last entry did not open, so the output was left alone.\n"
        "    bool mak_failed_tail;\n",
    )])
    p.edits("player/loadfile.c", [(
        "    if (mpctx->stop_play != AT_END_OF_FILE)\n"
        "        clear_audio_output_buffers(mpctx);\n",
        f"    // {MARKER}: an entry that failed to open has nothing in the\n"
        "    // output: what is there is the end of the one before.\n"
        "    mpctx->mak_failed_tail = mpctx->stop_play == PT_ERROR &&\n"
        "                             !mpctx->playback_initialized;\n"
        "    if (mpctx->stop_play != AT_END_OF_FILE && !mpctx->mak_failed_tail)\n"
        "        clear_audio_output_buffers(mpctx);\n",
    )])


anchor.main(apply, "patch_entry_tail", marker=MARKER)
