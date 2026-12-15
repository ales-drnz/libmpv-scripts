# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Keep the audio filters and their state across a gapless file change.

Upstream mpv makes a new audio filter chain for every file. With gapless
audio only the output survives the change: the decoder's EOF goes through
the filters of the old file, which drain and are freed with their chain and
with the filter root of the file, and the next file starts new ones with no
history. Every filter with state then starts over at the change: a biquad
(equalizer, lowpass) begins from zero, a limiter from no gain reduction, a
convolution (afir) from an empty history, and the signal steps at the join
of two tracks that were cut from one recording (a live album, a classical
work): a click. With no filter the join is exact.

===== The change =====

While a gapless change is coming (gapless audio on, an output open, audio
only, a next playlist entry, no loop-file or A-B loop, playback going on),
the player sets mak_hold_eof on the chain. f_output_chain then keeps the
decoder's EOF out of the user filters: they keep their state and the
samples they hold back (a look-ahead, a convolution's tail). Once the
filters ask for more input, what they could give is out, and the chain
reports EOF on its output, so the file ends on time.

When the file ended (not on a skip, a stop or an error), ao_chain_uninit
keeps such a chain, with the output still open, in mak_kept_chain instead
of freeing it, and play_current_file keeps the
filter root that owns it. The next file's reinit_audio_chain_src takes the
kept chain in place of a new one and hands it the open output (a kept chain
knows its format and does not ask for one). Its filters see the next file's
first samples right after the last ones of the file before, as in one file:
the output of the two files is the output of the two joined, sample for
sample, including the samples held back at the change.

mp_filter_reset() skips the kept chain (mak_keep_state) until the next
file's first frame goes in: the reset of reset_playback_state at the start
of a file would clear the state it is kept for. A seek after that resets it
as usual.

A chain nobody takes is freed when the output closes (uninit_audio_out), when
the next audio chain is made without it, and the filter root at the
player's end (mp_destroy). Without user filters, without gapless audio,
on the last entry, with loop-file or with video, nothing changes: the EOF
goes through the filters, which drain as upstream.

A format change at the join (another sample rate) reaches the kept chain
as a format change in a file: the filters drain and start again on the new
format, as upstream does at such a join.

Files patched
=============

    filters/filter.h          struct mp_filter: mak_keep_state
    filters/filter.c          mp_filter_reset: skip a filter that has it
    filters/f_output_chain.h  struct mp_output_chain: mak_hold_eof,
                              mak_eof_held
    filters/f_output_chain.c  output_chain_process: hold the EOF, report the
                              output EOF; output_chain_reset clears the hold
    player/core.h             struct MPContext: mak_kept_chain
    player/audio.c            fill_audio_out_buffers sets mak_hold_eof;
                              ao_chain_uninit keeps the chain;
                              reinit_audio_chain_src takes it;
                              uninit_audio_out frees one left over
    player/loadfile.c         play_current_file keeps the filter root of a
                              kept chain and reuses it for the next file
    player/main.c             mp_destroy frees a root kept past the last
                              file

Test: verify/tests/native/gapless_chain_test.c (DISABLED_PATCHES=
gapless_chain turns it red).

Usage: patch_gapless_chain.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "_lib"))
import anchor  # noqa: E402

MARKER = "MAK_GAPLESS_CHAIN_PATCH_V1"


def apply(p):
    p.edits("filters/filter.h", [(
        "    struct mp_log *log;\n"
        "    struct demux_packet_pool *packet_pool;\n",
        "    struct mp_log *log;\n"
        "    struct demux_packet_pool *packet_pool;\n"
        "\n"
        f"    // {MARKER}: mp_filter_reset() leaves this filter and its\n"
        "    // children alone: an audio chain kept for the next file of a\n"
        "    // gapless change, until that file's first frame goes in.\n"
        "    bool mak_keep_state;\n",
    )])

    p.edits("filters/filter.c", [(
        "void mp_filter_reset(struct mp_filter *filter)\n"
        "{\n"
        "    if (!filter)\n"
        "        return;\n",
        "void mp_filter_reset(struct mp_filter *filter)\n"
        "{\n"
        f"    if (!filter || filter->mak_keep_state) /* {MARKER} */\n"
        "        return;\n",
    )])

    p.edits("filters/f_output_chain.h", [(
        "    bool ao_needs_update;\n};\n",
        "    bool ao_needs_update;\n"
        "\n"
        f"    // {MARKER}: set by the player while a gapless file change is\n"
        "    // coming. An input EOF then stays out of the filters, which keep\n"
        "    // their state and the samples they hold back, and the chain\n"
        "    // reports EOF on its output once the filters ask for more input.\n"
        "    // mak_eof_held says it did.\n"
        "    bool mak_hold_eof;\n"
        "    bool mak_eof_held;\n"
        "};\n",
    )])

    p.edits("filters/f_output_chain.c", [
        (
            "    if (mp_pin_can_transfer_data(p->filters_in, f->ppins[0])) {\n"
            "        struct mp_frame frame = mp_pin_out_read(f->ppins[0]);\n"
            "\n"
            "        if (frame.type == MP_FRAME_EOF)\n"
            "            MP_VERBOSE(p, \"filter input EOF\\n\");\n",
            f"    if (!p->public.mak_eof_held && /* {MARKER} */\n"
            "        mp_pin_can_transfer_data(p->filters_in, f->ppins[0])) {\n"
            "        struct mp_frame frame = mp_pin_out_read(f->ppins[0]);\n"
            "\n"
            "        if (frame.type == MP_FRAME_EOF)\n"
            "            MP_VERBOSE(p, \"filter input EOF\\n\");\n"
            "\n"
            f"        // {MARKER}: the next file's first frame: resets apply\n"
            "        // again. An EOF before a gapless change stays out of the\n"
            "        // user filters.\n"
            "        if (frame.type == MP_FRAME_AUDIO)\n"
            "            f->mak_keep_state = false;\n"
            "        if (frame.type == MP_FRAME_EOF && p->public.mak_hold_eof &&\n"
            "            p->num_user_filters > 0)\n"
            "        {\n"
            "            MP_VERBOSE(p, \"holding the input EOF for a gapless change\\n\");\n"
            "            p->public.mak_eof_held = true;\n"
            "            mp_filter_internal_mark_progress(f);\n"
            "            goto mak_output;\n"
            "        }\n",
        ),
        (
            "    if (mp_pin_can_transfer_data(f->ppins[1], p->filters_out)) {\n"
            "        struct mp_frame frame = mp_pin_out_read(p->filters_out);\n"
            "\n"
            "        p->public.got_output_eof = frame.type == MP_FRAME_EOF;\n"
            "        if (p->public.got_output_eof)\n"
            "            MP_VERBOSE(p, \"filter output EOF\\n\");\n"
            "\n"
            "        mp_pin_in_write(f->ppins[1], frame);\n"
            "    }\n"
            "}\n",
            f"mak_output: /* {MARKER} */\n"
            "    if (mp_pin_can_transfer_data(f->ppins[1], p->filters_out)) {\n"
            "        struct mp_frame frame = mp_pin_out_read(p->filters_out);\n"
            "\n"
            "        p->public.got_output_eof = frame.type == MP_FRAME_EOF;\n"
            "        if (p->public.got_output_eof)\n"
            "            MP_VERBOSE(p, \"filter output EOF\\n\");\n"
            "\n"
            "        mp_pin_in_write(f->ppins[1], frame);\n"
            "    }\n"
            "\n"
            f"    // {MARKER}: the filters want input that will come from the\n"
            "    // next file: what they could give is out, so the file ends.\n"
            "    if (p->public.mak_eof_held && !p->public.got_output_eof &&\n"
            "        mp_pin_in_needs_data(f->ppins[1]) &&\n"
            "        mp_pin_in_needs_data(p->filters_in))\n"
            "    {\n"
            "        MP_VERBOSE(p, \"filter output EOF, filters kept for the next file\\n\");\n"
            "        p->public.got_output_eof = true;\n"
            "        mp_pin_in_write(f->ppins[1], MP_EOF_FRAME);\n"
            "    }\n"
            "}\n",
        ),
        (
            "    p->public.got_output_eof = false;\n}\n",
            "    p->public.got_output_eof = false;\n"
            f"    p->public.mak_eof_held = false; /* {MARKER} */\n"
            "}\n",
        ),
    ])

    p.edits("player/core.h", [(
        "    struct ao_chain *ao_chain;\n",
        "    struct ao_chain *ao_chain;\n"
        f"    // {MARKER}: the filter chain of the file that ended, kept with\n"
        "    // its state for the next file of a gapless change.\n"
        "    struct mp_output_chain *mak_kept_chain;\n",
    )])

    p.edits("player/audio.c", [
        (
            "void uninit_audio_out(struct MPContext *mpctx)\n"
            "{\n"
            "    struct ao_chain *ao_c = mpctx->ao_chain;\n",
            "void uninit_audio_out(struct MPContext *mpctx)\n"
            "{\n"
            f"    // {MARKER}: no gapless change without the output.\n"
            "    if (mpctx->mak_kept_chain) {\n"
            "        talloc_free(mpctx->mak_kept_chain->f);\n"
            "        mpctx->mak_kept_chain = NULL;\n"
            "    }\n"
            "    struct ao_chain *ao_c = mpctx->ao_chain;\n",
        ),
        (
            "    if (ao_c->filter_src)\n"
            "        mp_pin_disconnect(ao_c->filter_src);\n"
            "\n"
            "    talloc_free(ao_c->filter->f);\n"
            "    talloc_free(ao_c->ao_filter);\n"
            "    talloc_free(ao_c);\n"
            "}\n",
            "    if (ao_c->filter_src)\n"
            "        mp_pin_disconnect(ao_c->filter_src);\n"
            "\n"
            f"    // {MARKER}: a chain that held its input EOF for a gapless\n"
            "    // change and reported its output EOF goes on with the next file,\n"
            "    // if the file ended: after a skip, the samples it holds back\n"
            "    // must not play at the start of the next one.\n"
            "    struct MPContext *mpctx = ao_c->mpctx;\n"
            "    struct mp_output_chain *chain = ao_c->filter;\n"
            "    if (chain->mak_eof_held && chain->got_output_eof && mpctx->ao &&\n"
            "        mpctx->stop_play == AT_END_OF_FILE && !mpctx->mak_kept_chain)\n"
            "    {\n"
            "        mp_pin_disconnect(chain->f->pins[0]);\n"
            "        mp_pin_disconnect(chain->f->pins[1]);\n"
            "        chain->f->mak_keep_state = true;\n"
            "        mpctx->mak_kept_chain = chain;\n"
            "        MP_VERBOSE(mpctx, \"keeping the audio filters for the next file\\n\");\n"
            "    } else {\n"
            "        talloc_free(chain->f);\n"
            "    }\n"
            "    talloc_free(ao_c->ao_filter);\n"
            "    talloc_free(ao_c);\n"
            "}\n",
        ),
        (
            "    ao_c->filter =\n"
            "        mp_output_chain_create(mpctx->filter_root, MP_OUTPUT_CHAIN_AUDIO);\n",
            f"    // {MARKER}: the chain of the previous file, if it was kept.\n"
            "    bool mak_kept = false;\n"
            "    if (mpctx->mak_kept_chain && track && mpctx->ao) {\n"
            "        ao_c->filter = mpctx->mak_kept_chain;\n"
            "        mpctx->mak_kept_chain = NULL;\n"
            "        ao_c->filter->mak_eof_held = false;\n"
            "        ao_c->filter->got_output_eof = false;\n"
            "        mak_kept = true;\n"
            "        MP_VERBOSE(mpctx, \"audio filters kept from the previous file\\n\");\n"
            "    } else {\n"
            "        if (mpctx->mak_kept_chain) {\n"
            "            talloc_free(mpctx->mak_kept_chain->f);\n"
            "            mpctx->mak_kept_chain = NULL;\n"
            "        }\n"
            "        ao_c->filter =\n"
            "            mp_output_chain_create(mpctx->filter_root, MP_OUTPUT_CHAIN_AUDIO);\n"
            "    }\n",
        ),
        (
            "    reset_audio_state(mpctx);\n"
            "\n"
            "    if (recreate_audio_filters(mpctx) < 0)\n"
            "        goto init_error;\n"
            "\n"
            "    if (mpctx->ao)\n"
            "        audio_update_volume(mpctx);\n",
            "    reset_audio_state(mpctx);\n"
            "\n"
            "    if (recreate_audio_filters(mpctx) < 0)\n"
            "        goto init_error;\n"
            "\n"
            f"    // {MARKER}: a kept chain knows its output format already and\n"
            "    // will not ask for the output: give it the one that is playing.\n"
            "    if (mak_kept && !ao_c->filter->ao_needs_update)\n"
            "        ao_chain_set_ao(ao_c, mpctx->ao);\n"
            "\n"
            "    if (mpctx->ao)\n"
            "        audio_update_volume(mpctx);\n",
        ),
        (
            "    struct ao_chain *ao_c = mpctx->ao_chain;\n"
            "    if (!ao_c)\n"
            "        return;\n"
            "\n"
            "    if (ao_c->filter->failed_output_conversion) {",
            "    struct ao_chain *ao_c = mpctx->ao_chain;\n"
            "    if (!ao_c)\n"
            "        return;\n"
            "\n"
            f"    // {MARKER}: hold the decoder's EOF out of the filters when\n"
            "    // the next file follows gapless on the same output.\n"
            "    ao_c->filter->mak_hold_eof =\n"
            "        opts->gapless_audio && mpctx->ao && ao_c->track &&\n"
            "        !mpctx->vo_chain && !opts->loop_file &&\n"
            "        opts->ab_loop[0] == MP_NOPTS_VALUE &&\n"
            "        opts->ab_loop[1] == MP_NOPTS_VALUE &&\n"
            "        mpctx->stop_play == KEEP_PLAYING &&\n"
            "        mp_next_file(mpctx, +1, false, false);\n"
            "\n"
            "    if (ao_c->filter->failed_output_conversion) {",
        ),
    ])

    p.edits("player/loadfile.c", [
        (
            "    mpctx->filter_root = mp_filter_create_root(mpctx->global);\n"
            "    mp_filter_graph_set_wakeup_cb(mpctx->filter_root, mp_wakeup_core_cb, mpctx);\n"
            "    mp_filter_graph_set_max_run_time(mpctx->filter_root, 0.1);\n",
            f"    // {MARKER}: the root of the previous file stays while it\n"
            "    // holds the audio filters kept for this one.\n"
            "    if (!mpctx->filter_root) {\n"
            "        mpctx->filter_root = mp_filter_create_root(mpctx->global);\n"
            "        mp_filter_graph_set_wakeup_cb(mpctx->filter_root, mp_wakeup_core_cb, mpctx);\n"
            "        mp_filter_graph_set_max_run_time(mpctx->filter_root, 0.1);\n"
            "    }\n",
        ),
        (
            "    TA_FREEP(&mpctx->filter_root);\n"
            "    talloc_free(mpctx->filtered_tags);",
            f"    // {MARKER}: keep the root of the audio filters kept for the\n"
            "    // next file; it goes with them.\n"
            "    if (!mpctx->mak_kept_chain)\n"
            "        TA_FREEP(&mpctx->filter_root);\n"
            "    talloc_free(mpctx->filtered_tags);",
        ),
    ])

    p.edits("player/main.c", [(
        "    uninit_audio_out(mpctx);\n"
        "    uninit_video_out(mpctx);\n",
        "    uninit_audio_out(mpctx);\n"
        "    uninit_video_out(mpctx);\n"
        f"    // {MARKER}: the root a kept chain held past the last file.\n"
        "    TA_FREEP(&mpctx->filter_root);\n",
    )])


anchor.main(apply, "patch_gapless_chain", marker=MARKER)
