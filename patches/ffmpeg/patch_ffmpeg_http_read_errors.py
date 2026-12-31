#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
The read error http.c gives up on too early: a body cut short whose
reconnect fails goes on reconnecting as reconnect_delay_max allows, and
then ends with EIO.

With reconnect=1 (mpv sets it, with reconnect_delay_max=7) http.c answers a
body shorter than its Content-Length by reconnecting at the offset it
reached: http_read_stream() calls http_seek_internal(), which opens a new
request and, if that fails, goes on with the old connection. But
http_open_cnx() resets the state of the response the old connection carries
(http_connect(): filesize, willclose, chunksize, ...), and the reply to the
failed request leaves its own: a 503 or a 403 (an expired signed URL) with
Content-Length: 0 sets filesize to 0. Up to FFmpeg 9.0.2 the old connection
was then read as a body that has nothing left, and the file ended as if it
were complete. From 9.0.3 the loop returns the error of the failed request,
but it reads is_premature from the state of that reply: the cut is no longer
premature, and the loop stops at the first failed reconnect instead of
trying again. A reconnect that fails before a reply (no network) keeps
filesize, so the same cut retries and ends with EIO.

The same happens to a chunked body from a server that says Accept-Ranges
(a transcode or a live stream of a media server): the reconnect asks for a
range, and the failed reply leaves filesize 0 and chunksize unset.

The patch saves that state with the old buffer, and puts it back with it
when the new request fails, if the old response announced its size or was
chunked and had not reached its last chunk, with a warning in the log: then
the cut body stays short whatever the failed reply said, the loop tries
again as reconnect_delay_max allows, and returns AVERROR(EIO), which mpv
reports as a read error (patch_read_error.py). A user seek whose request
fails goes on with the old connection, which the restored state reads as it
was.

A response of unknown size (no Content-Length, not chunked) ends where its
connection closes, and no cut can be told from its end. That stays as
upstream has it; putting the state back there would retry a complete body
for seconds and end it with EIO. The same holds for a chunked body read
with multiple_requests, which keeps its connection after the last chunk
(chunkend): it is complete, and its state is not put back either.

Earlier versions of this patch also made a chunked body cut before its last
chunk end with EIO, and a chunked body read to its last chunk end with
AVERROR_EOF. FFmpeg 9.0.3 does both in http_buf_read() and
http_read_stream(), and those hunks are no longer here.

Applied with patch_ffmpeg_segment_skips.py under the read_error toggle,
the FFmpeg side of patch_read_error.py: with the toggle off the build keeps
upstream's http.c.

V4 (libmpv-r30) keeps the error of the failed request. Once the retries
are spent the loop answered EIO whatever the server said, and mpv could
not tell a file gone (404), a signed URL that expired (403) or a server
that is down (503) from a network that went away. The loop now returns the
HTTP error of the last failed request (AVERROR_HTTP_*), and EIO as before
for any other error. And it tells the Retry-After of the last reply: the
option mak_retry_after (read only, exported), the seconds it asked for, 0
when it asked for none. http.c read it into retry_after for its own
reconnects of an open, and never cleared it; a header read now clears it,
so it is that of the last reply. The open uses it as before.

V5 (libmpv-r30) makes the reconnect of a read wait the Retry-After, as the
open does (respect_retry_after, on by default): the delay before the next
reconnect is at least the seconds the last reply asked for. One past
reconnect_delay_max ends the reads at once with the HTTP error, so mpv
holds the entry and the client waits it out, instead of the reconnect
asking again after 1 and 3 seconds. A Retry-After past INT_MAX (a hostile
or broken server) is taken as past the limit: copied into the int delay as
the open does, it turned negative and slept for it as unsigned, and the
read hung. The open keeps upstream's copy, which it reaches only with
reconnect_on_http_error, which mpv and the kit leave unset.

V6 (libmpv-r30) takes the close of a body of unknown size, from a server
with Range support, for a cut: the read resumes where
it stopped, and a resume refused with 416 is the end of the body. 9.0.3
took that close for the end, so a transcode or a stream that hides its
size and lost the network ended there, with no read error to recover. This
is a choice of this patch: n9.1 did the same, and FFmpeg took it back in
19aaa5e6f0 (release/9.1), where such a close is the end again. A
server without Range support (a live radio) cannot be asked to resume:
its close stays the end, as upstream has it. A complete body of
unknown size costs one request more at its end, the 416. And a resume
answered with Content-Range "bytes A-B/*" keeps the size unknown: 9.0.3
read the "*" as 0 and ended the resume before its first byte (9.1 fixed
it in faab9c8e56).

V7 (libmpv-r30) tells the Retry-After of an open that failed: the context
goes with the failure, and the option mak_retry_after with it, so http_open()
leaves the seconds as mak_retry_after in the options of the caller, which
avio_open2() hands back. Nothing is left when the reply asked for no wait.

V8 (libmpv-r30) closes two holes of V6. A server may say Accept-Ranges and
ignore the Range of the resume, answering 200 with the body from its start:
nothing can be resumed there, so after a close, which such a body ends with,
the read returns the end of the file at once (V6 asked again until the
retries were spent, and a complete transcode ended with EIO). After any
other error (a reset, a timeout) bytes are missing for certain, and the
error stays. And the state of the old response is put back also for a body
of unknown size from a server with Range support: a 503 with a body left its
own length as the size of the file, and the next resume, past it, was taken
for the end of a file that was cut. The 416 is the end only at or past the
size it tells, when it tells one.

V9 (libmpv-r30) reads the 200 of V8 only in a reply to the resume. With no
reply (the network gone) http_code kept the 200 of the first request, which
a server that hides its size gives also to a range from 0, and the cut file
ended as complete. It is cleared before the resume.

V10 (libmpv-r33) ends a compressed body that zlib refuses (corrupt gzip, raw
deflate) with AVERROR_INVALIDDATA. http.c logged the error of inflate() and
returned 0 bytes, without an end: the caller read again, for ever, and the
open of the file never ended. The bytes decoded before the error are given
first. A read that gives no byte yet (only the header of the gzip came) goes on
with the next bytes.

V11 (libmpv-r34) reads two more compressed bodies whole. A server that answers
with a part of the file at a time (206, a range shorter than the one asked
for) ends each part with EAGAIN; for a plain body http_read_stream() asks for
the next part there, and a compressed one gave EAGAIN to the caller on every
read, for ever. The next part is asked for in the same way, and goes on in the
inflate() of the one before it. And a gzip made of several members (RFC 1952,
2.2) is the audio of all of them: it ended after the first one. What follows a
member and is no other member is ignored, as gzip does. A compressed body
cannot be seeked: a range counts the compressed bytes, and the caller asks for
one of the bytes decoded. A server with Range support had it seekable, and a
seek (WAV and FLAC do one as they start) read the middle of the gzip. And a
seek refused in a body that cannot be seeked leaves the position alone: the
next part was asked for from the offset of that seek.

V12 (libmpv-r38) leaves the 401 and the 407 of a resume to the authentication.
http_connect() compares the offset of the reply with the one asked for, and a
reply without the body has none: 9.0.3 answered EIO, which reads as a network
that went away, and never sent the login of the URL. The check is left out for
those two and for a redirect that is followed, whose next request has its own.
9.0.3 leaves it out for any reply with a Location. This is the condition of
FFmpeg's commit 8e9ce80c62db: the hunk goes away with the FFmpeg that has it.

MARKER-guarded: MAK_HTTP_READ_ERRORS_V12 in every inserted hunk.

Usage:
    python3 patch_ffmpeg_http_read_errors.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402


MARKER = 'MAK_HTTP_READ_ERRORS_V12'

HTTP = 'libavformat/http.c'

SAVE = (
    '    /* we save the old context in case the seek fails */\n'
    '    old_buf_size = s->buf_end - s->buf_ptr;\n'
    '    memcpy(old_buf, s->buf_ptr, old_buf_size);\n'
)

SAVE_NEW = SAVE + (
    '    /* ' + MARKER + ': and the state of the response the old connection\n'
    '     * carries, which http_connect() resets and the reply to a failed\n'
    '     * request overwrites (a Content-Length: 0 made the cut body look\n'
    '     * complete). */\n'
    '    uint64_t old_filesize = s->filesize, old_chunksize = s->chunksize;\n'
    '    uint64_t old_icy_data_read = s->icy_data_read;\n'
    '    int old_willclose = s->willclose, old_end_header = s->end_header;\n'
    '    int old_end_chunked_post = s->end_chunked_post;\n'
    '#if CONFIG_ZLIB\n'
    '    int old_compressed = s->compressed;\n'
    '#endif\n'
)

# The state goes back with the old connection, in the block that puts it
# back when there was one (the soft seek of a short seek drains it and
# keeps no old one: with no connection http_buf_read() answers EIO).
RESTORE = (
    '            s->hd      = old_hd;\n'
    '            s->off     = old_off;\n'
    '        }\n'
)

RESTORE_NEW = (
    '            s->hd      = old_hd;\n'
    '            s->off     = old_off;\n'
    '            /* ' + MARKER + ': a body of known size, one of unknown\n'
    '             * size that can be resumed, or chunked and before its last\n'
    '             * chunk, can be cut short. */\n'
    '            if (old_filesize != UINT64_MAX || !h->is_streamed ||\n'
    '                (old_chunksize != UINT64_MAX && !s->chunkend)) {\n'
    '                av_log(h, AV_LOG_WARNING,\n'
    '                       "New request failed, the old connection goes on at %"PRIu64"\\n",\n'
    '                       old_off);\n'
    '                s->filesize         = old_filesize;\n'
    '                s->chunksize        = old_chunksize;\n'
    '                s->icy_data_read    = old_icy_data_read;\n'
    '                s->willclose        = old_willclose;\n'
    '                s->end_header       = old_end_header;\n'
    '                s->end_chunked_post = old_end_chunked_post;\n'
    '#if CONFIG_ZLIB\n'
    '                s->compressed       = old_compressed;\n'
    '#endif\n'
    '            }\n'
    '        }\n'
)


OPTION = (
    '    { "respect_retry_after", "respect the Retry-After header when retrying connections", OFFSET(respect_retry_after), AV_OPT_TYPE_BOOL, { .i64 = 1 }, 0, 1, D },\n'
)

OPTION_NEW = OPTION + (
    '    /* ' + MARKER + ': the Retry-After of the last reply, for the client\n'
    '     * that tries again after the reconnects (0 when it asked for none). */\n'
    '    { "mak_retry_after", "seconds the Retry-After of the last reply asked for", OFFSET(retry_after), AV_OPT_TYPE_UINT, { .i64 = 0 }, 0, UINT_MAX, D | AV_OPT_FLAG_EXPORT | AV_OPT_FLAG_READONLY },\n'
)

# FFmpeg 8e9ce80c62db.
OFFSET_CHECK = (
    '    if (s->new_location)\n'
    '        s->off = off;\n'
)

OFFSET_CHECK_NEW = (
    '    /* ' + MARKER + ': redirects and authentication challenges are answered\n'
    '     * with another request, whose reply is checked instead. */\n'
    '    if ((s->new_location &&\n'
    '         (s->http_code == 301 || s->http_code == 302 || s->http_code == 303 ||\n'
    '          s->http_code == 307 || s->http_code == 308)) ||\n'
    '        s->http_code == 401 || s->http_code == 407)\n'
    '        s->off = off;\n'
)

HEADER = (
    '    av_freep(&s->new_location);\n'
    '    s->expires = 0;\n'
)

HEADER_NEW = HEADER + (
    '    s->retry_after = 0; /* ' + MARKER + ': that of this reply */\n'
)

READ_LOOP = (
    '            reconnect_delay_total > s->reconnect_delay_total_max)\n'
    '            return AVERROR(EIO);\n'
)

READ_DELAY = (
    '            else\n'
    '                break;\n'
    '        }\n'
    '\n'
    '        if (reconnect_delay > s->reconnect_delay_max || (s->reconnect_max_retries >= 0 && conn_attempts > s->reconnect_max_retries) ||\n'
)

READ_DELAY_NEW = (
    '            else\n'
    '                break;\n'
    '        }\n'
    '\n'
    '        /* ' + MARKER + ': the wait the last reply asked for\n'
    '         * (Retry-After), as the open respects it. */\n'
    '        if (s->respect_retry_after && s->retry_after > (unsigned)reconnect_delay)\n'
    '            /* past reconnect_delay_max it ends the reads: kept as int, a\n'
    '             * Retry-After past INT_MAX would turn negative and sleep */\n'
    '            reconnect_delay = s->retry_after > (unsigned)s->reconnect_delay_max ?\n'
    '                              s->reconnect_delay_max + 1 : (int)s->retry_after;\n'
    '        if (reconnect_delay > s->reconnect_delay_max || (s->reconnect_max_retries >= 0 && conn_attempts > s->reconnect_max_retries) ||\n'
)

READ_LOOP_NEW = (
    '            reconnect_delay_total > s->reconnect_delay_total_max)\n'
    '            /* ' + MARKER + ': the HTTP error of the last failed request\n'
    '             * (a file gone, a URL that expired, a server down), EIO for\n'
    '             * the rest as before. */\n'
    '            return mak_http_error(read_ret) ? read_ret : AVERROR(EIO);\n'
)

RANGE_STAR = (
    '        if ((slash = strchr(p, \'/\')) && strlen(slash) > 0)\n'
    '            s->filesize_from_content_range = strtoull(slash + 1, NULL, 10);\n'
)

RANGE_STAR_NEW = (
    '        /* ' + MARKER + ': "bytes A-B/*" tells no complete size; strtoull\n'
    '         * read it as 0, and the resume took itself for the end */\n'
    '        if ((slash = strchr(p, \'/\')) && strlen(slash) > 0 && slash[1] != \'*\')\n'
    '            s->filesize_from_content_range = strtoull(slash + 1, NULL, 10);\n'
)

OPEN_FAIL = (
    'bail_out:\n'
    '    if (ret < 0) {\n'
    '        av_dict_free(&s->chained_options);\n'
)

OPEN_FAIL_NEW = (
    'bail_out:\n'
    '    if (ret < 0) {\n'
    '        /* ' + MARKER + ': the wait the reply asked for, which goes with\n'
    '         * this context otherwise */\n'
    '        if (options && s->retry_after > 0)\n'
    '            av_dict_set_int(options, "mak_retry_after", s->retry_after, 0);\n'
    '        av_dict_free(&s->chained_options);\n'
)

# Whether the last read of a body of unknown size ended with a close.
CONTEXT = (
    '    uint64_t filesize_from_content_range;\n'
)

CONTEXT_NEW = CONTEXT + (
    '    int mak_closed; /* ' + MARKER + ': the last read of the body of unknown\n'
    '                     * size ended with a close, not with an error */\n'
    '    int mak_next_part; /* ' + MARKER + ': the request is for the next part of a\n'
    '                        * compressed body, which goes on in inflate_stream */\n'
    '    int mak_next_member; /* ' + MARKER + ': inflate_stream is at what follows\n'
    '                          * a gzip member */\n'
)

BUF_START = (
    'static int http_buf_read(URLContext *h, uint8_t *buf, int size)\n'
    '{\n'
    '    HTTPContext *s = h->priv_data;\n'
    '    int len;\n'
    '\n'
)

BUF_START_NEW = BUF_START + (
    '    s->mak_closed = 0; /* ' + MARKER + ' */\n'
)

BUF_END = (
    '            (!s->willclose || s->chunksize == UINT64_MAX) &&\n'
    '            target_end != UINT64_MAX && s->off < target_end) {\n'
)

BUF_END_NEW = (
    '            (!s->willclose || s->chunksize == UINT64_MAX) &&\n'
    '            /* ' + MARKER + ': a body of unknown size from a server\n'
    '             * with Range support is cut, not ended, by a close */\n'
    '            (target_end != UINT64_MAX || !h->is_streamed) && s->off < target_end) {\n'
    '            s->mak_closed = target_end == UINT64_MAX;\n'
)

SEEK_FAIL = (
    '        if (seek_ret < 0) {\n'
    '            if (seek_ret == AVERROR_EXIT || seek_ret == AVERROR(EAGAIN))\n'
    '                return (int)seek_ret;\n'
)

SEEK_FAIL_NEW = SEEK_FAIL + (
    '            /* ' + MARKER + ': the resume of a body of unknown size refused\n'
    '             * with 416 starts past its end: the body is complete. */\n'
    '            if (seek_ret == AVERROR_HTTP_OTHER_4XX && mak_unsized && mak_past_end(s, target))\n'
    '                return AVERROR_EOF;\n'
    '            /* ' + MARKER + ': the server ignores Range, and the body ended\n'
    '             * with a close: that was its end. */\n'
    '            if (mak_unsized && s->mak_closed && s->http_code == 200)\n'
    '                return AVERROR_EOF;\n'
)

MORE_OPEN = (
    '            s->initial_requests = 0; /* continue streaming uninterrupted from now on */\n'
    '            read_ret = http_open_cnx(h, &options);\n'
    '            av_dict_free(&options);\n'
)

MORE_OPEN_NEW = (
    '            s->initial_requests = 0; /* continue streaming uninterrupted from now on */\n'
    '            /* ' + MARKER + ': the size before the request, which its reply sets */\n'
    '            mak_unsized = s->filesize == UINT64_MAX;\n'
    '            read_ret = http_open_cnx(h, &options);\n'
    '            av_dict_free(&options);\n'
    '            /* ' + MARKER + ': the rest of a body of unknown size refused\n'
    '             * with 416 starts past its end: the body is complete. */\n'
    '            if (read_ret == AVERROR_HTTP_OTHER_4XX && mak_unsized && mak_past_end(s, target))\n'
    '                return AVERROR_EOF;\n'
)

SEEK_CALL = '        seek_ret = http_seek_internal(h, target, SEEK_SET, 1);\n'

SEEK_CALL_NEW = (
    '        /* ' + MARKER + ': the size before the resume, which its reply sets,\n'
    '         * and no status but that of its reply */\n'
    '        mak_unsized = s->filesize == UINT64_MAX;\n'
    '        s->http_code = 0;\n'
) + SEEK_CALL

READ_VARS = (
    '    int64_t seek_ret;\n'
    '    int reconnect_delay = 0;\n'
    '    int reconnect_delay_total = 0;\n'
    '    int conn_attempts = 1;\n'
)

READ_VARS_NEW = READ_VARS + (
    '    int mak_unsized = 0; /* ' + MARKER + ' */\n'
)

READ_STREAM = 'static int http_read_stream(URLContext *h, uint8_t *buf, int size)\n'

READ_STREAM_NEW = (
    '/* ' + MARKER + ': whether err is the status of an HTTP reply. */\n'
    'static int mak_http_error(int err)\n'
    '{\n'
    '    return err == AVERROR_HTTP_BAD_REQUEST || err == AVERROR_HTTP_UNAUTHORIZED ||\n'
    '           err == AVERROR_HTTP_FORBIDDEN || err == AVERROR_HTTP_NOT_FOUND ||\n'
    '           err == AVERROR_HTTP_TOO_MANY_REQUESTS || err == AVERROR_HTTP_OTHER_4XX ||\n'
    '#ifdef AVERROR_MAK_HTTP_LATER\n'
    '           err == AVERROR_MAK_HTTP_LATER ||\n'
    '           err == AVERROR_MAK_REDIRECTS ||\n'
    '#endif\n'
    '           err == AVERROR_HTTP_SERVER_ERROR;\n'
    '}\n'
    '\n'
    '/* ' + MARKER + ': whether the last reply is a 416 for off at or past the\n'
    ' * end of the file, whose size it may tell. */\n'
    'static int mak_past_end(HTTPContext *s, uint64_t off)\n'
    '{\n'
    '    return s->http_code == 416 &&\n'
    '           (s->filesize_from_content_range == UINT64_MAX ||\n'
    '            off >= s->filesize_from_content_range);\n'
    '}\n'
    '\n'
) + READ_STREAM


INFLATE_READ = (
    '    if (s->inflate_stream.avail_in == 0) {\n'
    '        int read = http_buf_read(h, s->inflate_buffer, DECOMPRESS_BUF_SIZE);\n'
)

INFLATE_READ_NEW = (
    'mak_more: /* ' + MARKER + ' */\n'
) + INFLATE_READ + (
    '        /* ' + MARKER + ': the end of the part of the body that the server\n'
    '         * gave: ask for the next one, as http_read_stream() does. */\n'
    '        if (read == AVERROR(EAGAIN)) {\n'
    '            AVDictionary *options = NULL;\n'
    '            if (s->willclose)\n'
    '                ffurl_closep(&s->hd);\n'
    '            s->initial_requests = 0;\n'
    '            s->mak_next_part = 1;\n'
    '            read = http_open_cnx(h, &options);\n'
    '            s->mak_next_part = 0;\n'
    '            av_dict_free(&options);\n'
    '            if (read >= 0) {\n'
    '                s->compressed = 1;\n'
    '                goto mak_more;\n'
    '            }\n'
    '        }\n'
)

SEEKABLE = (
    '    if (h->is_streamed)\n'
    '        s->initial_requests = 0; /* unable to use partial requests */\n'
)

SEEKABLE_NEW = (
    '#if CONFIG_ZLIB\n'
    '    if (s->compressed) /* ' + MARKER + ' */\n'
    '        h->is_streamed = 1;\n'
    '#endif\n'
) + SEEKABLE

SEEK_REFUSED = (
    '    s->off = off;\n'
    '\n'
    '    if (s->off && h->is_streamed)\n'
    '        return AVERROR(ENOSYS);\n'
)

SEEK_REFUSED_NEW = (
    '    if (off && h->is_streamed) /* ' + MARKER + ': before off is set */\n'
    '        return AVERROR(ENOSYS);\n'
    '    s->off = off;\n'
)

INFLATE_INIT = (
    '        s->compressed = 1;\n'
    '        inflateEnd(&s->inflate_stream);\n'
)

INFLATE_INIT_NEW = (
    '        s->compressed = 1;\n'
    '        if (s->mak_next_part) /* ' + MARKER + ' */\n'
    '            return 0;\n'
    '        s->mak_next_member = 0;\n'
    '        inflateEnd(&s->inflate_stream);\n'
)

INFLATE_END = (
    '               ret, s->inflate_stream.msg);\n'
    '\n'
    '    return size - s->inflate_stream.avail_out;\n'
)

INFLATE_END_NEW = (
    '               ret, s->inflate_stream.msg);\n'
    '\n'
    '    /* ' + MARKER + ': a read that gives nothing is the end of the\n'
    '     * compressed data, an error, or needs more of it. */\n'
    '    if (size > 0 && s->inflate_stream.avail_out == size) {\n'
    '        /* the magic of a member is refused: no other member follows */\n'
    '        if (ret == Z_DATA_ERROR && s->mak_next_member && s->inflate_stream.total_in <= 2)\n'
    '            return AVERROR_EOF;\n'
    '        if (ret == Z_STREAM_END) {\n'
    '            if (inflateReset(&s->inflate_stream) != Z_OK)\n'
    '                return AVERROR_EOF;\n'
    '            s->mak_next_member = 1;\n'
    '            goto mak_more;\n'
    '        }\n'
    '        if ((ret != Z_OK && ret != Z_BUF_ERROR) || s->inflate_stream.avail_in)\n'
    '            return AVERROR_INVALIDDATA;\n'
    '        goto mak_more;\n'
    '    }\n'
    '    return size - s->inflate_stream.avail_out;\n'
)


def apply(p):
    p.edits(HTTP, [
        ('http_buf_read_compressed reads on', INFLATE_READ, INFLATE_READ_NEW),
        ('http_read_header, no seek in a compressed body', SEEKABLE, SEEKABLE_NEW),
        ('http_seek_internal refuses', SEEK_REFUSED, SEEK_REFUSED_NEW),
        ('parse_content_encoding goes on', INFLATE_INIT, INFLATE_INIT_NEW),
        ('http_buf_read_compressed ends', INFLATE_END, INFLATE_END_NEW),
        ('options mak_retry_after', OPTION, OPTION_NEW),
        ('http_read_header clears retry_after', HEADER, HEADER_NEW),
        ('http_connect offset', OFFSET_CHECK, OFFSET_CHECK_NEW),
        ('http_open leaves the Retry-After', OPEN_FAIL, OPEN_FAIL_NEW),
        ('the helper of the read loop', READ_STREAM, READ_STREAM_NEW),
        ('parse_content_range keeps an unknown size', RANGE_STAR, RANGE_STAR_NEW),
        ('HTTPContext', CONTEXT, CONTEXT_NEW),
        ('http_buf_read', BUF_START, BUF_START_NEW),
        ('http_buf_read takes a close of unknown size for a cut', BUF_END, BUF_END_NEW),
        ('http_read_stream keeps the size before the resume', READ_VARS, READ_VARS_NEW),
        ('http_read_stream ends at the 416 of the rest of a body', MORE_OPEN, MORE_OPEN_NEW),
        ('http_read_stream reads the size before the resume', SEEK_CALL, SEEK_CALL_NEW),
        ('http_read_stream ends at the 416 of a body of unknown size', SEEK_FAIL, SEEK_FAIL_NEW),
        ('http_read_stream waits the Retry-After', READ_DELAY, READ_DELAY_NEW),
        ('http_read_stream retries spent', READ_LOOP, READ_LOOP_NEW),
        ('http_seek_internal saves the old context', SAVE, SAVE_NEW),
        ('http_seek_internal failed request', RESTORE, RESTORE_NEW),
    ])


anchor.main(apply, 'patch_ffmpeg_http_read_errors', marker=MARKER,
            usage='<ffmpeg_src_dir>')
