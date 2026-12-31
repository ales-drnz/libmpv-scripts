# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Tell why a file failed to open: the network, the content, or a block.

Problem
=======

Upstream mpv ends every file that fails to open with
MPV_ERROR_LOADING_FAILED, or MPV_ERROR_UNKNOWN_FORMAT when the stream
opened and no demuxer took it. The code FFmpeg gave is lost on the way:

  - stream/stream_lavf.c open_f(): the AVERROR of avio_open2() becomes
    STREAM_ERROR, and stream_file.c does the same with errno;
  - stream/stream.c stream_create(): drops the result of
    stream_create_with_args() and returns NULL;
  - demux/demux.c demux_open_url(): returns NULL with no code;
  - player/loadfile.c open_demux_thread(): LOADING_FAILED or
    UNKNOWN_FORMAT.

So a host that refused the connection, a name that did not resolve, a
server that did not answer, an HTTP 404, a certificate refused and a
missing local file all reach a client as the same error -13. A player
that should wait for the network on the first three and move on for the
others cannot tell them apart.

Fix
===

  - stream_lavf.c and stream_file.c keep the code in the stream
    (stream->mak_open_error), and stream_create_instance() copies it to
    struct stream_open_args before the stream is freed, with whether the
    stream was FFmpeg's (a network protocol).
  - demux_lavf.c keeps the first error of avformat_open_input() and
    avformat_find_stream_info() in the demuxer_params of the open: the
    probe of an HLS stream whose segments do not open fails there.
  - demux_open_url() creates the stream with stream_create_with_args() (as
    stream_create() did) and, when the stream or the demuxer fails, sets
    params->mak_open_error and params->mak_open_cause. The cause comes
    from mak_open_cause() (open_error/open_cause_insert.c), the one table
    of codes: 1 the network, 2 the content, 3 blocked (HTTP 401 and 403, a
    certificate refused, an HTML page in place of the file), 4 the server
    (HTTP 5xx). A cancel gives 0.
  - open_demux_thread() hands both to the core thread with the result of
    the open, open_demux_reentrant() takes them, and MPV_EVENT_END_FILE
    carries them in mak_open_cause and mak_open_error (the fields of
    patch_read_error.py V4), with MPV_END_FILE_REASON_ERROR only.

  - V3: the Retry-After of the reply that refused the open goes the same
    way, to mak_open_retry_after. http.c leaves it in the options of
    avio_open2() (patch_ffmpeg_http_read_errors.py V9; another FFmpeg
    leaves none), and a read that failed while the demuxers probed has it
    in the stream (patch_read_error.py).

  - V4: an error of the demuxer on a stream that read well is the content,
    whatever its code: a demuxer gives EPERM or EIO for a file it cannot
    parse, and the table took those for a login refused or the network.
    The demuxers that read from the network by themselves (HLS, DASH, RTSP:
    params->mak_open_nested) keep the table, where a format or a codec
    FFmpeg does not have (AVERROR_PATCHWELCOME, AVERROR_BUG,
    AVERROR_DECODER_NOT_FOUND, AVERROR_STREAM_NOT_FOUND) is the content too.

  - V6: redirects without end are the server (4), and a segment that the
    server goes on refusing is the content (AVERROR_MAK_REDIRECTS and
    AVERROR_MAK_SOURCE_GONE of patch_ffmpeg_open_errors.py V4).

What does not change: the error and reason of END_FILE, the playlist
advance (patch_network_hold.py holds it on a cause of the network when a
client asks), the log.

Limits. A failed source of a timeline (EDL, CUE with files of their own)
fails the timeline with no cause, and so do external files and chapters.
A read error while a demuxer probes reaches it as an end of the stream:
V2 takes the read error of the stream in its place, and the end of a reply
before its status line as the network (both were the content in V1).

Files patched
=============

    stream/stream.h               stream->mak_open_error, the results in
                                  struct stream_open_args
    stream/stream.c               the copy before the stream is freed
    stream/stream_lavf.c          the AVERROR of avio_open2()
    stream/stream_file.c          the errno of open()
    demux/demux.h                 the results in struct demuxer_params
    demux/demux.c                 demux_open_url(), the table
    demux/demux_lavf.c            avformat_open_input(),
                                  avformat_find_stream_info()
    player/core.h                 the result of the open thread
    player/loadfile.c             the open thread, END_FILE

Usage: patch_open_error.py <mpv source dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_OPEN_ERROR_PATCH_V6'


# ─── stream ────────────────────────────────────────────────────────────

STREAM_FIELD = '    bool is_directory : 1; // directory on the filesystem\n'

STREAM_FIELD_NEW = STREAM_FIELD + (
    '    // ' + MARKER + ': the error code a failed open returned (an\n'
    '    // AVERROR, a negative errno), copied to stream_open_args.\n'
    '    int mak_open_error;\n'
)

ARGS_END = (
    '    void *special_arg;          // specific to impl., use only with sinfo\n'
    '};\n'
)

ARGS_END_NEW = (
    '    void *special_arg;          // specific to impl., use only with sinfo\n'
    '    // ' + MARKER + ': results of a failed open, set by\n'
    '    // stream_create_instance(): the code of the implementation that\n'
    '    // failed, and whether it was FFmpeg (a network protocol).\n'
    '    int mak_open_error;\n'
    '    bool mak_open_net;\n'
    '    // The seconds its Retry-After asked for, 0 for none.\n'
    '    unsigned mak_open_retry_after;\n'
    '};\n'
)

INSTANCE_FAIL = (
    '    if (r != STREAM_OK) {\n'
    '        talloc_free(s);\n'
)

INSTANCE_FAIL_NEW = (
    '    if (r != STREAM_OK) {\n'
    '        // ' + MARKER + ': the code goes with the stream.\n'
    '        args->mak_open_error = s->mak_open_error;\n'
    '        args->mak_open_net = !strcmp(sinfo->name, "ffmpeg");\n'
    '        args->mak_open_retry_after = s->mak_retry_after;\n'
    '        talloc_free(s);\n'
)

LAVF_OPEN = (
    '    int err = avio_open2(&avio, filename, flags, &cb, &dict);\n'
    '    if (err < 0) {\n'
)

LAVF_OPEN_NEW = LAVF_OPEN + (
    '        // ' + MARKER + ': a cancel (AVERROR_EXIT) is no failure.\n'
    '        stream->mak_open_error = err != AVERROR_EXIT ? err : 0;\n'
    '        // http.c leaves the Retry-After of its reply in the options.\n'
    '        AVDictionaryEntry *after = av_dict_get(dict, "mak_retry_after", NULL, 0);\n'
    '        long long secs = after ? strtoll(after->value, NULL, 10) : 0;\n'
    '        stream->mak_retry_after = secs > 0 && secs < UINT_MAX ? secs : 0;\n'
)

FILE_OPEN = (
    '        if (p->fd < 0) {\n'
    '            MP_ERR(stream, "Cannot open file \'%s\': %s\\n",\n'
)

FILE_OPEN_NEW = (
    '        if (p->fd < 0) {\n'
    '            stream->mak_open_error = -errno; // ' + MARKER + '\n'
    '            MP_ERR(stream, "Cannot open file \'%s\': %s\\n",\n'
)


# ─── demux ─────────────────────────────────────────────────────────────

PARAMS_RESULT = (
    '    // result\n'
    '    bool demuxer_failed;\n'
)

PARAMS_RESULT_NEW = PARAMS_RESULT + (
    '    // ' + MARKER + ': why demux_open_url() failed. mak_open_error,\n'
    '    // the code (an AVERROR, a negative errno, 0 for none);\n'
    '    // mak_open_cause, 1 the network, 2 the content, 3 blocked, 4 the\n'
    '    // server, 0 for none or a cancel (mak_open_cause()).\n'
    '    int mak_open_error;\n'
    '    int mak_open_cause;\n'
    '    // The seconds the server asked to wait (Retry-After), 0 for none.\n'
    '    unsigned mak_open_retry_after;\n'
    '    // The error is of a demuxer that reads from the network by itself.\n'
    '    bool mak_open_nested;\n'
)

# The code of patch_ffmpeg_open_errors.py that the player and the demuxer look
# for by name. Another FFmpeg never returns it.
DEMUX_INCLUDE = '#include "stheader.h"\n'

DEMUX_INCLUDE_NEW = DEMUX_INCLUDE + (
    '\n'
    '// ' + MARKER + ': a segment the server refuses for good (HLS, DASH).\n'
    '#include <libavutil/error.h>\n'
    '#ifndef AVERROR_MAK_SOURCE_GONE\n'
    '#define AVERROR_MAK_SOURCE_GONE FFERRTAG(0xF8, \'G\', \'N\', \'E\')\n'
    '#endif\n'
)

OPEN_URL_DOC = (
    '// Convenience function: open the stream, enable the cache (according to params\n'
)

OPEN_URL_CREATE = (
    '    struct stream *s = params->external_stream;\n'
    '    if (!s) {\n'
    '        s = stream_create(url, STREAM_READ | params->stream_flags,\n'
    '                          priv_cancel, global);\n'
)

OPEN_URL_CREATE_NEW = (
    '    struct stream *s = params->external_stream;\n'
    '    // ' + MARKER + ': as stream_create(), keeping the code of a\n'
    '    // failed open.\n'
    '    params->mak_open_error = 0;\n'
    '    params->mak_open_cause = 0;\n'
    '    params->mak_open_retry_after = 0;\n'
    '    params->mak_open_nested = false;\n'
    '    struct stream_open_args mak_args = {\n'
    '        .global = global,\n'
    '        .cancel = priv_cancel,\n'
    '        .url = url,\n'
    '        .flags = STREAM_READ | params->stream_flags,\n'
    '    };\n'
    '    if (!s) {\n'
    '        stream_create_with_args(&mak_args, &s);\n'
)

OPEN_URL_NO_STREAM = (
    '    if (!s) {\n'
    '        talloc_free(priv_cancel);\n'
    '        return NULL;\n'
    '    }\n'
    '    struct demuxer *d = demux_open(s, priv_cancel, params, global);\n'
)

OPEN_URL_NO_STREAM_NEW = (
    '    if (!s) {\n'
    '        mak_open_failed(params, NULL, mak_args.mak_open_error,\n'
    '                        mak_args.mak_open_net, priv_cancel); // ' + MARKER + '\n'
    '        if (params->mak_open_cause)\n'
    '            params->mak_open_retry_after = mak_args.mak_open_retry_after;\n'
    '        talloc_free(priv_cancel);\n'
    '        return NULL;\n'
    '    }\n'
    '    struct demuxer *d = demux_open(s, priv_cancel, params, global);\n'
)

OPEN_URL_NO_DEMUXER = (
    '    } else {\n'
    '        params->demuxer_failed = true;\n'
)

OPEN_URL_NO_DEMUXER_NEW = (
    '    } else {\n'
    '        params->demuxer_failed = true;\n'
    '        mak_open_failed(params, s, 0, true, priv_cancel); // ' + MARKER + '\n'
)

LAVF_INPUT = (
    '    if (avformat_open_input(&avfc, priv->filename, priv->avif, &dopts) < 0) {\n'
    '        MP_ERR(demuxer, "avformat_open_input() failed\\n");\n'
)

LAVF_INPUT_NEW = (
    '    // ' + MARKER + ': the first error of the open goes to\n'
    '    // demux_open_url(), which classifies it (a cancel is none).\n'
    '    int mak_r = avformat_open_input(&avfc, priv->filename, priv->avif, &dopts);\n'
    '    if (mak_r < 0) {\n'
    '        if (demuxer->params && !demuxer->params->mak_open_error &&\n'
    '            mak_r != AVERROR_EXIT)\n'
    '        {\n'
    '            demuxer->params->mak_open_error = mak_r;\n'
    '            demuxer->params->mak_open_nested =\n'
    '                (priv->avif_flags & AVFMT_NOFILE) || priv->format_hack.nested_network;\n'
    '        }\n'
    '        MP_ERR(demuxer, "avformat_open_input() failed\\n");\n'
)

LAVF_INFO = (
    '        if (r < 0) {\n'
    '            MP_ERR(demuxer, "av_find_stream_info() failed\\n");\n'
)

LAVF_INFO_NEW = (
    '        if (r < 0) {\n'
    '            // ' + MARKER + '\n'
    '            if (demuxer->params && !demuxer->params->mak_open_error &&\n'
    '                r != AVERROR_EXIT)\n'
    '            {\n'
    '                demuxer->params->mak_open_error = r;\n'
    '                demuxer->params->mak_open_nested =\n'
    '                    (priv->avif_flags & AVFMT_NOFILE) || priv->format_hack.nested_network;\n'
    '            }\n'
    '            MP_ERR(demuxer, "av_find_stream_info() failed\\n");\n'
)


# ─── player ────────────────────────────────────────────────────────────

CORE_RESULT = (
    '    struct demuxer *open_res_demuxer;\n'
    '    int open_res_error;\n'
)

CORE_RESULT_NEW = CORE_RESULT + (
    '    // ' + MARKER + ': why the open failed (demuxer_params), owned by\n'
    '    // open_thread as the two above.\n'
    '    int open_res_mak_cause, open_res_mak_error;\n'
    '    unsigned open_res_mak_retry_after;\n'
)

CORE_FIELD = '    bool playback_initialized; // playloop can be run/is running\n'

CORE_FIELD_NEW = (
    '    // ' + MARKER + ': why the open of the current file failed, for\n'
    '    // MPV_EVENT_END_FILE; core thread.\n'
    '    int mak_open_cause, mak_open_error;\n'
    '    unsigned mak_open_retry_after;\n'
    + CORE_FIELD
)

THREAD_RESULT = '    mpctx->open_res_demuxer = demux;\n'

THREAD_RESULT_NEW = THREAD_RESULT + (
    '    // ' + MARKER + ': stored before open_done, as the result.\n'
    '    mpctx->open_res_mak_cause = demux ? 0 : p.mak_open_cause;\n'
    '    mpctx->open_res_mak_error = demux ? 0 : p.mak_open_error;\n'
    '    mpctx->open_res_mak_retry_after = demux ? 0 : p.mak_open_retry_after;\n'
)

REENTRANT_START = (
    'static void open_demux_reentrant(struct MPContext *mpctx)\n'
    '{\n'
    '    char *url = mpctx->stream_open_filename;\n'
)

REENTRANT_START_NEW = REENTRANT_START + (
    '    mpctx->mak_open_cause = mpctx->mak_open_error = 0; // ' + MARKER + '\n'
    '    mpctx->mak_open_retry_after = 0;\n'
)

REENTRANT_RESULT = (
    '    } else {\n'
    '        mpctx->error_playing = mpctx->open_res_error;\n'
    '    }\n'
)

REENTRANT_RESULT_NEW = (
    '    } else {\n'
    '        mpctx->error_playing = mpctx->open_res_error;\n'
    '        mpctx->mak_open_cause = mpctx->open_res_mak_cause; // ' + MARKER + '\n'
    '        mpctx->mak_open_error = mpctx->open_res_mak_error;\n'
    '        mpctx->mak_open_retry_after = mpctx->open_res_mak_retry_after;\n'
    '    }\n'
)

PLAY_START = (
    '    mpctx->error_playing = MPV_ERROR_LOADING_FAILED;\n'
    '    mpctx->filename = NULL;\n'
)

PLAY_START_NEW = PLAY_START + (
    '    mpctx->mak_open_cause = mpctx->mak_open_error = 0; // ' + MARKER + '\n'
    '    mpctx->mak_open_retry_after = 0;\n'
)

END_EVENT_ERROR = (
    '            end_event.error = mpctx->error_playing;\n'
    '            end_event.reason = MPV_END_FILE_REASON_ERROR;\n'
)

END_EVENT_ERROR_NEW = END_EVENT_ERROR + (
    '            // ' + MARKER + ': why, when the open failed.\n'
    '            end_event.mak_open_cause = mpctx->mak_open_cause;\n'
    '            end_event.mak_open_error = mpctx->mak_open_error;\n'
    '            end_event.mak_open_retry_after = mpctx->mak_open_retry_after;\n'
)


def apply(p):
    p.edits('stream/stream.h', [
        ('struct stream is_directory', STREAM_FIELD, STREAM_FIELD_NEW),
        ('struct stream_open_args end', ARGS_END, ARGS_END_NEW),
    ])
    p.edits('stream/stream.c', [
        ('stream_create_instance failure', INSTANCE_FAIL, INSTANCE_FAIL_NEW),
    ])
    p.edits('stream/stream_lavf.c', [('open_f avio_open2', LAVF_OPEN, LAVF_OPEN_NEW)])
    p.edits('stream/stream_file.c', [('open_f open', FILE_OPEN, FILE_OPEN_NEW)])
    p.edits('demux/demux.h', [
        ('includes', DEMUX_INCLUDE, DEMUX_INCLUDE_NEW),
        ('struct demuxer_params result', PARAMS_RESULT, PARAMS_RESULT_NEW),
    ])
    p.edits('demux/demux.c', [
        ('demux_open_url table', OPEN_URL_DOC,
         p.asset('open_error/open_cause_insert.c') + OPEN_URL_DOC),
        ('demux_open_url create', OPEN_URL_CREATE, OPEN_URL_CREATE_NEW),
        ('demux_open_url no stream', OPEN_URL_NO_STREAM, OPEN_URL_NO_STREAM_NEW),
        ('demux_open_url no demuxer', OPEN_URL_NO_DEMUXER, OPEN_URL_NO_DEMUXER_NEW),
    ])
    p.edits('demux/demux_lavf.c', [
        ('avformat_open_input', LAVF_INPUT, LAVF_INPUT_NEW),
        ('avformat_find_stream_info', LAVF_INFO, LAVF_INFO_NEW),
    ])
    p.edits('player/core.h', [
        ('open thread result', CORE_RESULT, CORE_RESULT_NEW),
        ('playback_initialized', CORE_FIELD, CORE_FIELD_NEW),
    ])
    p.edits('player/loadfile.c', [
        ('open_demux_thread result', THREAD_RESULT, THREAD_RESULT_NEW),
        ('open_demux_reentrant start', REENTRANT_START, REENTRANT_START_NEW),
        ('open_demux_reentrant result', REENTRANT_RESULT, REENTRANT_RESULT_NEW),
        ('play_current_file start', PLAY_START, PLAY_START_NEW),
        ('play_current_file END_FILE error', END_EVENT_ERROR, END_EVENT_ERROR_NEW),
    ])


anchor.main(apply, 'patch_open_error', marker=MARKER)
