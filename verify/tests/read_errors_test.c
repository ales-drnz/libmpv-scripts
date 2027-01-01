// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The read errors FFmpeg reports to mpv (patch_read_error.py), on the
// patched FFmpeg of network_test.sh, against slow_http.py on <port>, which
// serves the files of network_test.sh with the options of each mode.
//   http-refused  data.bin (466574 bytes) cut at half, the resume answered
//                 503 with Content-Length 0. With reconnect=1 and
//                 reconnect_delay_max=1 (mpv uses 7) the reads end after
//                 the retries with the error of the last refused resume,
//                 the 503 (patch_ffmpeg_http_read_errors.py; V3 gave EIO);
//                 upstream 9.0.3 ends them at the first refused resume with
//                 its error, without the retries (9.0.2: AVERROR_EOF, as a
//                 complete file).
//   http-gone     the same cut, every request after it answered 404: the
//                 reads end with the 404 after the retries, so mpv tells a
//                 file gone from a network that went away (V3: EIO).
//   http-retryafter  the same cut, every request after it answered 503
//                 with Retry-After: 9: the reads end with the 503, and the
//                 mak_retry_after option of http.c reads 9 (V4; upstream
//                 has no option). The reconnect waits the Retry-After, as
//                 the open does: 9 s is past reconnect_delay_max, so the
//                 reads end at the first refused resume, with no wait of
//                 1 s first (V5; V4 retried after 1 s, upstream 9.0.3
//                 ends at once, for any 503).
//   http-retryafter-huge  the same with Retry-After: 4294967295, which an
//                 int holds as a negative delay: past reconnect_delay_max,
//                 the reads end at once with the 503 (V6; V5 and the open
//                 of upstream slept for that negative delay, as unsigned).
//   http-openrefused  the open answered 503 with Retry-After: 9: it fails
//                 with the 503, and the options of avio_open2() come back
//                 with mak_retry_after 9 (V7; with no context left, a
//                 client had no way to know the wait).
//   http-resume   the same cut, the resume served: every byte, then
//                 AVERROR_EOF (control).
//   http-nolength the whole file without Content-Length, so its end is the
//                 close, from a server with Range support: every byte, then
//                 AVERROR_EOF (9.0.2 took the close for a cut, reconnected
//                 past the end and got 416, with the same end). The patch
//                 leaves a body of unknown size alone, or it would retry it
//                 and end it with EIO.
//   http-nolength-cut  the same body cut at half, the resume served (206,
//                 Content-Range bytes A-B/*): every byte, then AVERROR_EOF.
//                 The close of a body of unknown size from a server with
//                 Range support is a cut, as FFmpeg 9.1 has it: the read
//                 resumes there, and the 416 past the end is its end (V6;
//                 9.0.3 took the cut for the end, with 233287 bytes).
//   http-nolength-norange-cut  the same cut from a server without Range
//                 support: 233287 bytes, then AVERROR_EOF. No resume can
//                 be asked of it, and its close stays the end (V6 leaves
//                 it as 9.0.3 has it).
//   http-nolength-norange  the same from a server without Range support:
//                 every byte, then AVERROR_EOF (9.0.2 ended even the whole
//                 body with EIO). An end of unknown place cannot be told
//                 from a cut: the known limit, also upstream.
//   http-nolength-fakerange  the whole file without Content-Length from a
//                 server that says Accept-Ranges and ignores Range: the
//                 resume at the close is answered 200 from the start, which
//                 cannot resume: every byte, then AVERROR_EOF at once, with
//                 one resume (V8; V7 asked again until the retries were
//                 spent and ended the complete file with EIO).
//   http-nolength-fakerange-reset  the same server resets the connection at
//                 half: bytes are missing for certain, so the reads end with
//                 an error, not with AVERROR_EOF.
//   http-nolength-503body  http-nolength-cut with the first resume refused by
//                 a 503 with a body: every byte (V8; V7 took the length of
//                 that body for the size of the file, and the next resume
//                 past it for its end: a cut file ended as complete).
//   http-nolength-outage  the body of http-nolength-cut, answered 200, with no
//                 reply to any resume (the network is gone): the bytes up to
//                 the cut and an error (V9; V8 read the 200 of the first
//                 request as the reply of the resume, and the cut file ended
//                 as complete).
//   chunked-ok    data.bin as a live chunked stream (no Range support),
//                 closed by its last chunk: every byte, then AVERROR_EOF.
//   chunked-between  the same stream closed between two chunks, at the
//                 last boundary before 233287: EIO with the 14 chunks read
//                 (upstream too from 9.0.3; 9.0.2 gave AVERROR_EOF,
//                 http_get_line() at the close).
//   chunked-mid   closed at 233287 inside a chunk, with Connection: close:
//                 EIO (upstream too from 9.0.3; 9.0.2 gave an empty read,
//                 AVERROR_EOF, no log).
//                 In the three the bytes are those sent once: no reconnect
//                 starts the stream again (reconnect_streamed is off), and
//                 network_test.sh checks that the server got one request.
//   ranged-between, ranged-mid  the cuts of chunked-between and chunked-mid
//                 from a chunked stream that says Accept-Ranges: bytes, so
//                 http.c resumes it with a range, and the resume answered 503
//                 with Content-Length 0: the 503 after the retries, as for a
//                 body of known size (V3: EIO; upstream: the error of the
//                 first refused resume, the state of the 503 kept).
//   ranged-resume the mid cut with the resume served (206, chunked): every
//                 byte, then AVERROR_EOF (control).
//   ranged-ok     the whole stream with Accept-Ranges, read with
//                 multiple_requests=1: the last chunk keeps the connection,
//                 and the read after it ends with AVERROR_EOF on the one
//                 request, not EIO after retries (9.0.2 took it for
//                 premature and its resume at the end got 416).
//   ranged-seek   the same stream without a cut: after 20000 bytes a seek
//                 to 400000 gets 503 and the reading goes on on the old
//                 connection, which must still be read as chunked: every
//                 byte, the chunk sizes not taken for data (upstream: the
//                 503 left chunksize unset).
//                 Every http, chunked and ranged mode checks the bytes read
//                 against data.bin.
//   gzip-ok       data.bin sent as gzip: every byte, then AVERROR_EOF.
//   gzip-header   the same, its first 10 bytes sent alone: they give no
//                 data yet, and the read goes on with the next ones.
//   gzip-bad, gzip-raw  gzip data that is invalid from its start, and deflate
//                 with no header: AVERROR_INVALIDDATA with no byte (V10;
//                 upstream gives 0 bytes on every read, without an end).
//   gzip-mid      gzip data that is invalid from half of the file on: the
//                 bytes up to there, then AVERROR_INVALIDDATA (V10).
//   gzip-members  data.bin as three gzip members, one after the other: every
//                 byte (V11; upstream stops after the first one).
//   gzip-trailing zeros after the gzip: every byte, then AVERROR_EOF.
//   gzip-ranges   a server that gives 64 KiB of the gzip a request: every
//                 byte (V11; upstream returns EAGAIN for ever at the end of
//                 the first range). gzip-rangedmembers: both.
//   gzip-seek     gzip-ranges with a seek back after 300000 bytes: refused,
//                 and the reading goes on to the last byte (V11; upstream
//                 asked for that offset of the compressed data).
//   hls-ok        hls.m3u8 (4 s of AAC in 1 s segments) to its end: the
//                 skipped_segments option of the demuxer reads 0
//                 (patch_ffmpeg_segment_skips.py; upstream has no option).
//   hls-404       seg2.ts answers 404: skipped_segments 1, and the packets
//                 of the segments after it are read.
//   hls-badchunk  seg2.ts is sent chunked and says an invalid chunk size at
//                 half: its reading ends on EINVAL, an error that is not the
//                 network's, so the rest of seg2 is lost and counted:
//                 skipped_segments 1, and the packets of the segments after
//                 it are read.
//                 The modes that hold set the mak_network_hold option of the
//                 demuxer (patch_ffmpeg_segment_skips.py V3), as mpv does
//                 with network-hold.
//   hls-cut       seg2.ts stops at half on every request: with the hold the
//                 reading ends there with the error, not skipped,
//                 skipped_segments 0, the packets of seg0 and seg1 read.
//                 Upstream skips it and reads on to the end.
//   hls-skip      the same without the hold: skipped_segments 1, and the
//                 packets of the segments after it are read (V2 held here
//                 too, so a client without network-hold lost the rest).
//   hls-outage    every request from seg2.ts on gets no reply until /up:
//                 the reading ends with the error, skipped_segments 0; so
//                 does a seek to the last packet read, still down, not with
//                 AVERROR_EOF; after /up the same seek reads on to the end,
//                 with no packet missing. V1 skips seg2, seg3 and seg4.
//   hls-fmp4-outage  the same with fragmented MP4 segments: the seek asks
//                 for the init section again (V2 ended with AVERROR_EOF when
//                 that failed, as at the end of the file).
//   hls-aac-ok, hls-aac-outage  ADTS segments with no ID3 timestamp: their
//                 clock counts from the first packet read, so a seek starts
//                 it at the segment it reads, and no packet is missing (V2
//                 counted from zero and dropped the packets as before the
//                 target).
//   hls-event     a playlist of type EVENT with six segments and no end, a
//                 transcode under way: the first packet is that of the first
//                 segment (upstream starts at the third from the end).
//   hls-live      a live playlist with a segment more every second, no reply
//                 for 3 s: the read fails, no AVERROR_EOF, and the reads
//                 after it go on from the segment that failed, with no hole
//                 (V2: the reload of the playlist that failed ended the
//                 stream). hls-live-fmp4 the same with an init section,
//                 hls-live-adts with raw audio, whose clock the client
//                 counts: each attempt of several goes on from it (r38 in
//                 preparation began again at 0 after the second one).
//   hls-live-503  its segments get 503 for 2 s: the same.
//   hls-live-403  its playlist gets 403 for 2 s: the same, with the 403.
//   dash-ok, dash-404, dash-cut  the same with d.mpd, whose third fragment
//                 is chunk3.m4s.
//   dash-hold, dash-outage  as hls-cut and hls-outage: with the hold a
//                 fragment lost to the network ends the reading with the
//                 error, and a seek reads it again (V2 skipped it, and every
//                 fragment after it, and ended with AVERROR_EOF).
//
// Usage: read_errors_test <mode> <port> [data.bin]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/time.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok)
        fails++;
}

// The file the server sends, to compare the bytes read with; NULL without.
static unsigned char *data;
static int64_t data_size;
// The first offset where the bytes read differ from data, -1 for none.
static int64_t first_bad = -1;

static void load_data(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    data_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc(data_size);
    if (fread(data, 1, data_size, f) != (size_t)data_size) {
        free(data);
        data = NULL;
    }
    fclose(f);
}

static void compare(int64_t pos, const unsigned char *buf, int n)
{
    for (int i = 0; data && first_bad < 0 && i < n; i++) {
        if (pos + i >= data_size || buf[i] != data[pos + i])
            first_bad = pos + i;
    }
}

// Reads url with avio to its end; *bytes gets the bytes read, the result
// is the code that ended the reading. With seek_to > 0, after seek_at
// bytes it seeks there and goes on from where the seek leaves it.
// *retry_after gets the mak_retry_after option of http.c once the reading
// ended, -1 when there is none, and *open_after the one the open left in
// its options.
static int read_all(const char *url, int multiple_requests, int64_t seek_at, int64_t seek_to,
                    int64_t *bytes, int64_t *retry_after, int64_t *open_after)
{
    AVIOContext *io = NULL;
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "reconnect", "1", 0);
    av_dict_set(&opts, "reconnect_delay_max", "1", 0);
    if (multiple_requests)
        av_dict_set(&opts, "multiple_requests", "1", 0);
    int r = avio_open2(&io, url, AVIO_FLAG_READ, NULL, &opts);
    AVDictionaryEntry *after = av_dict_get(opts, "mak_retry_after", NULL, 0);
    *open_after = after ? strtoll(after->value, NULL, 10) : -1;
    av_dict_free(&opts);
    *bytes = 0;
    *retry_after = -1;
    if (r < 0)
        return r;
    unsigned char buf[16384];
    // A reading that gives nothing 1000 times has no end.
    for (int empty = 0; empty < 1000;) {
        int64_t pos = avio_tell(io);
        int want = sizeof buf;
        if (seek_to > 0 && pos < seek_at && seek_at - pos < want)
            want = seek_at - pos;
        r = avio_read_partial(io, buf, want);
        if (r < 0)
            break;
        empty = r ? 0 : empty + 1;
        compare(pos, buf, r);
        *bytes += r;
        if (seek_to > 0 && pos + r == seek_at) {
            int64_t sr = avio_seek(io, seek_to, SEEK_SET);
            printf("seek to %lld: %s, at %lld\n", (long long)seek_to,
                   sr < 0 ? av_err2str((int)sr) : "done", (long long)avio_tell(io));
        }
    }
    if (av_opt_get_int(io, "mak_retry_after", AV_OPT_SEARCH_CHILDREN, retry_after) < 0)
        *retry_after = -1;
    avio_closep(&io);
    return r;
}

// Demuxes url to its end; *packets gets the packets, *skipped the
// skipped_segments of the demuxer (-1 when it has none).
// up: the URL that ends the outage of the server, or NULL. With it, the
// error that ends the reading is kept in *first, a seek to the last packet
// read is tried with the server still down, and what ends the reading after
// it kept in *again; then /up is asked, and the same seek goes on to the
// end. *after counts the packets past the last one read before the outage.
static int demux_all(const char *url, const char *up, int hold, int *packets, int64_t *skipped,
                     int *first, int *again, int *after)
{
    AVFormatContext *fc = NULL;
    AVDictionary *opts = NULL;
    if (hold)
        av_dict_set(&opts, "mak_network_hold", "1", 0);
    *packets = 0;
    *skipped = -1;
    *first = *again = 0;
    *after = 0;
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    if (r < 0)
        return r;
    // Raw audio has timestamps once the duration of its packets is known;
    // mpv looks for the stream info as well.
    if (strstr(url, "a.m3u8") && (r = avformat_find_stream_info(fc, NULL)) < 0) {
        avformat_close_input(&fc);
        return r;
    }
    AVPacket *pkt = av_packet_alloc();
    int64_t last = AV_NOPTS_VALUE;
    int seeked = 0;
    for (;;) {
        r = av_read_frame(fc, pkt);
        if (r < 0 && r != AVERROR_EOF && up && !seeked) {
            *first = r;
            seeked = 1;
            int64_t down = last == AV_NOPTS_VALUE ? 0 : last;
            avformat_seek_file(fc, -1, INT64_MIN, down, down, 0);
            while ((*again = av_read_frame(fc, pkt)) >= 0)
                av_packet_unref(pkt);
            AVIOContext *io = NULL;
            if (avio_open2(&io, up, AVIO_FLAG_READ, NULL, NULL) >= 0)
                avio_closep(&io);
            int64_t ts = last == AV_NOPTS_VALUE ? 0 : last;
            r = avformat_seek_file(fc, -1, INT64_MIN, ts, ts, 0);
            printf("the reading ended with %s, /up, seek to %.3f s: %s\n", av_err2str(*first),
                   ts / (double)AV_TIME_BASE, r < 0 ? av_err2str(r) : "ok");
            if (r < 0)
                break;
            continue;
        }
        if (r < 0)
            break;
        AVStream *st = fc->streams[pkt->stream_index];
        int64_t t = pkt->pts == AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        if (t != AV_NOPTS_VALUE)
            t = av_rescale_q(t, st->time_base, AV_TIME_BASE_Q);
        // The packets the seek reads again count once.
        if (!seeked || t == AV_NOPTS_VALUE || t > last + 1000) {
            (*packets)++;
            *after += seeked;
            if (t != AV_NOPTS_VALUE)
                last = t;
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    int64_t n = 0;
    if (av_opt_get_int(fc, "skipped_segments", AV_OPT_SEARCH_CHILDREN, &n) >= 0)
        *skipped = n;
    avformat_close_input(&fc);
    return r;
}

// Demuxes the live url for secs seconds, reading again after an error; the
// errors are counted in *errors, the last kept in *err, the holes of more
// than half a segment in *holes (an MPEG-TS packet holds several frames of
// AAC). *secs_read gets the seconds from the first packet to the last.
// Returns the code that ended the reading, 0 when the time did.
static int demux_live(const char *url, double secs, double *secs_read, int *errors, int *err,
                      int *holes, int64_t *skipped)
{
    AVFormatContext *fc = NULL;
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "mak_network_hold", "1", 0);
    *errors = *err = *holes = 0;
    *secs_read = 0;
    *skipped = -1;
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    if (r < 0)
        return r;
    AVPacket *pkt = av_packet_alloc();
    // As mpv does: raw audio has no duration, and so no clock, without.
    r = avformat_find_stream_info(fc, NULL);
    int64_t start = AV_NOPTS_VALUE, last = AV_NOPTS_VALUE;
    int64_t end = av_gettime_relative() + (int64_t)(secs * 1e6);
    while (av_gettime_relative() < end) {
        r = av_read_frame(fc, pkt);
        if (r == AVERROR_EOF)
            break;
        if (r < 0) {
            printf("read error at %.3f s: %s\n", last / 1e6, av_err2str(r));
            (*errors)++;
            *err = r;
            r = 0;
            av_usleep(400000);
            // As mpv tries again. A live playlist refuses the seek, but the
            // clocks of the streams start over.
            av_seek_frame(fc, -1, last == AV_NOPTS_VALUE ? 0 : last, AVSEEK_FLAG_BACKWARD);
            continue;
        }
        r = 0;
        int64_t t = av_rescale_q(pkt->pts == AV_NOPTS_VALUE ? pkt->dts : pkt->pts,
                                 fc->streams[pkt->stream_index]->time_base, AV_TIME_BASE_Q);
        av_packet_unref(pkt);
        if (last != AV_NOPTS_VALUE && t <= last)
            continue; // read again
        if (last != AV_NOPTS_VALUE && t - last > 500000) {
            printf("hole of %.3f s at %.3f s\n", (t - last) / 1e6, last / 1e6);
            (*holes)++;
        }
        if (start == AV_NOPTS_VALUE)
            start = t;
        last = t;
        *secs_read = (last - start) / 1e6;
    }
    av_packet_free(&pkt);
    av_opt_get_int(fc, "skipped_segments", AV_OPT_SEARCH_CHILDREN, skipped);
    avformat_close_input(&fc);
    return r;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: read_errors_test <mode> <port> [data.bin]\n");
        return 2;
    }
    if (argc > 3)
        load_data(argv[3]);
    const char *mode = argv[1];
    char url[128], msg[256];
    av_log_set_level(AV_LOG_WARNING);

    if (!strncmp(mode, "http-", 5) || !strncmp(mode, "chunked-", 8) ||
        !strncmp(mode, "ranged-", 7) || !strncmp(mode, "gzip-", 5)) {
        int64_t bytes, retry_after, open_after;
        int seek = !strcmp(mode, "ranged-seek"), back = !strcmp(mode, "gzip-seek");
        snprintf(url, sizeof url, "http://127.0.0.1:%s/data.bin", argv[2]);
        int64_t t0 = av_gettime_relative();
        int r = read_all(url, !strcmp(mode, "ranged-ok"), seek ? 20000 : back ? 300000 : 0,
                         seek ? 400000 : back ? 100 : 0,
                         &bytes, &retry_after, &open_after);
        double took = (av_gettime_relative() - t0) / 1e6;
        printf("read %lld bytes, ended with %s\n", (long long)bytes, av_err2str(r));
        if (!strcmp(mode, "http-openrefused")) {
            snprintf(msg, sizeof msg, "the open fails with the 503 (%s)", av_err2str(r));
            check(r == AVERROR_HTTP_SERVER_ERROR && bytes == 0, msg);
            snprintf(msg, sizeof msg, "the options of the open have mak_retry_after 9 (%lld)",
                     (long long)open_after);
            check(open_after == 9, msg);
            printf(fails ? "RESULT FAIL\n" : "RESULT PASS\n");
            return fails != 0;
        }
        snprintf(msg, sizeof msg, "an open that works leaves no mak_retry_after (%lld)",
                 (long long)open_after);
        check(open_after == -1, msg);
        snprintf(msg, sizeof msg, "the bytes read are those of data.bin (first wrong: %lld)",
                 (long long)first_bad);
        check(data && first_bad < 0, msg);
        int huge = !strcmp(mode, "http-retryafter-huge");
        if (!strcmp(mode, "http-refused") || !strcmp(mode, "http-retryafter") || huge) {
            snprintf(msg, sizeof msg, "the cut body ends with the 503 of the refused resume, "
                     "not as a complete file (%s)", av_err2str(r));
            check(r == AVERROR_HTTP_SERVER_ERROR, msg);
            check(bytes == 233287, "the bytes up to the cut");
            int64_t want = huge ? 4294967295LL : strcmp(mode, "http-retryafter") ? 0 : 9;
            snprintf(msg, sizeof msg, "mak_retry_after is %lld (%lld)", (long long)want,
                     (long long)retry_after);
            check(retry_after == want, msg);
            if (want) {
                snprintf(msg, sizeof msg, "no reconnect sooner than the Retry-After: "
                         "the reads end at once (%.2f s)", took);
                check(took < 0.5, msg);
            } else {
                snprintf(msg, sizeof msg, "with no Retry-After the reconnect waits its "
                         "1 s first (%.2f s)", took);
                check(took >= 0.9, msg);
            }
        } else if (!strcmp(mode, "gzip-bad") || !strcmp(mode, "gzip-raw") ||
                   !strcmp(mode, "gzip-mid")) {
            int64_t want = strcmp(mode, "gzip-mid") ? 0 : 233287;
            snprintf(msg, sizeof msg, "the invalid data ends the reading (%s)",
                     r < 0 ? av_err2str(r) : "no end");
            check(r == AVERROR_INVALIDDATA, msg);
            snprintf(msg, sizeof msg, "the bytes before it (%lld of %lld)", (long long)bytes,
                     (long long)want);
            check(bytes == want, msg);
        } else if (!strcmp(mode, "http-gone")) {
            snprintf(msg, sizeof msg, "the cut body ends with the 404 of the file gone (%s)",
                     av_err2str(r));
            check(r == AVERROR_HTTP_NOT_FOUND, msg);
            check(bytes == 233287, "the bytes up to the cut");
        } else if (!strcmp(mode, "chunked-between") || !strcmp(mode, "chunked-mid") ||
                   !strcmp(mode, "ranged-between") || !strcmp(mode, "ranged-mid")) {
            int64_t want = strstr(mode, "-mid") ? 233287 : 14 * 16384;
            // A ranged stream resumes, and its resume is refused with 503.
            int ranged = !strncmp(mode, "ranged-", 7);
            snprintf(msg, sizeof msg, "the chunked stream cut short ends with %s (%s)",
                     ranged ? "the 503 of the resume" : "EIO", av_err2str(r));
            check(r == (ranged ? AVERROR_HTTP_SERVER_ERROR : AVERROR(EIO)), msg);
            snprintf(msg, sizeof msg, "the bytes sent once, up to the cut (%lld of %lld)",
                     (long long)bytes, (long long)want);
            check(bytes == want, msg);
        } else if (!strcmp(mode, "http-nolength-fakerange-reset")) {
            snprintf(msg, sizeof msg, "the body reset by the server ends with an error (%s)",
                     av_err2str(r));
            check(r < 0 && r != AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "the bytes up to the reset (%lld)", (long long)bytes);
            check(bytes == 233287, msg);
        } else if (!strcmp(mode, "http-nolength-outage")) {
            snprintf(msg, sizeof msg, "the cut body ends with an error, not as a complete file (%s)",
                     av_err2str(r));
            check(r < 0 && r != AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "the bytes up to the cut (%lld)", (long long)bytes);
            check(bytes == 233287, msg);
        } else if (!strcmp(mode, "http-nolength-norange-cut")) {
            snprintf(msg, sizeof msg, "the body ends with AVERROR_EOF (%s)", av_err2str(r));
            check(r == AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "the bytes up to the cut, no resume (%lld)",
                     (long long)bytes);
            check(bytes == 233287, msg);
        } else {
            snprintf(msg, sizeof msg, "the body ends with AVERROR_EOF (%s)", av_err2str(r));
            check(r == AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "every byte (%lld)", (long long)bytes);
            check(bytes == 466574, msg);
            if (!strcmp(mode, "http-nolength-fakerange")) {
                snprintf(msg, sizeof msg, "the end is told at once (%.2f s)", took);
                check(took < 0.9, msg);
            }
        }
    } else if (!strcmp(mode, "hls-event")) {
        snprintf(url, sizeof url, "http://127.0.0.1:%s/event.m3u8", argv[2]);
        AVFormatContext *s = NULL;
        AVPacket *pkt = av_packet_alloc();
        int r = avformat_open_input(&s, url, NULL, NULL);
        if (r >= 0)
            r = av_read_frame(s, pkt);
        // The muxer starts its clock at 1.4 s.
        double at = r < 0 ? -1 : pkt->pts * av_q2d(s->streams[pkt->stream_index]->time_base);
        snprintf(msg, sizeof msg, "it begins at its first segment (%.3f s, %s)", at,
                 r < 0 ? av_err2str(r) : "read");
        check(r >= 0 && at < 1.9, msg);
        av_packet_free(&pkt);
        avformat_close_input(&s);
    } else if (!strncmp(mode, "hls-live", 8)) {
        int errors, err, holes;
        double secs;
        int64_t skipped;
        snprintf(url, sizeof url, "http://127.0.0.1:%s/live%s.m3u8", argv[2],
                 strstr(mode, "fmp4") ? "f" : strstr(mode, "adts") ? "a" : "");
        int r = demux_live(url, 12, &secs, &errors, &err, &holes, &skipped);
        printf("%.1f s, %d errors, %d holes, skipped_segments %lld, ended with %s\n", secs,
               errors, holes, (long long)skipped, r ? av_err2str(r) : "the time");
        check(r == 0, "the live stream does not end");
        snprintf(msg, sizeof msg, "the outage is a read error (%d, %s)", errors, av_err2str(err));
        check(errors > 0 && (!strstr(mode, "403") || err == AVERROR_HTTP_FORBIDDEN), msg);
        // 6 s in the first playlist and one more every second.
        snprintf(msg, sizeof msg, "the reading goes on after it (%.1f s)", secs);
        check(secs > 12, msg);
        snprintf(msg, sizeof msg, "nothing is lost (%d holes)", holes);
        check(holes == 0 && skipped == 0, msg);
    } else {
        int hls = !strncmp(mode, "hls-", 4);
        const char *what = strrchr(mode, '-') + 1;
        int packets, first, again, after;
        int64_t skipped;
        char up[128];
        snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", argv[2], !hls ? "d.mpd" :
                 strstr(mode, "fmp4") ? "f.m3u8" : strstr(mode, "aac") ? "a.m3u8" : "hls.m3u8");
        snprintf(up, sizeof up, "http://127.0.0.1:%s/up", argv[2]);
        int outage = !strcmp(what, "outage");
        int hold = outage || !strcmp(mode, "hls-cut") || !strcmp(mode, "dash-hold");
        int r = demux_all(url, outage ? up : NULL, hold, &packets, &skipped, &first, &again, &after);
        printf("%d packets, skipped_segments %lld, ended with %s\n", packets,
               (long long)skipped, av_err2str(r));
        if (hold && !outage) {
            snprintf(msg, sizeof msg, "the reading ends with the error of seg2 (%s)",
                     av_err2str(r));
            check(r < 0 && r != AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "skipped_segments 0 (%lld)", (long long)skipped);
            check(skipped == 0, msg);
            // About 43 AAC packets a second: seg0 and seg1, and part of seg2.
            snprintf(msg, sizeof msg, "the packets of seg0 and seg1 (%d)", packets);
            check(packets > 60 && packets < 130, msg);
            printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
            return fails ? 1 : 0;
        }
        if (outage) {
            snprintf(msg, sizeof msg, "the reading ends with the error of seg2 (%s)",
                     av_err2str(first));
            check(first < 0 && first != AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "a seek still down ends with the error too (%s)",
                     av_err2str(again));
            check(again < 0 && again != AVERROR_EOF, msg);
            snprintf(msg, sizeof msg, "after /up and the seek, seg2 to seg4 (%d packets)", after);
            check(after > 70, msg);
            // 4 s of AAC at 44100 Hz: 173 packets and the priming.
            snprintf(msg, sizeof msg, "no packet is missing (%d)", packets);
            check(packets >= 172, msg);
            snprintf(msg, sizeof msg, "skipped_segments 0 (%lld)", (long long)skipped);
            check(skipped == 0, msg);
            check(r == AVERROR_EOF, "then the stream ends with AVERROR_EOF");
            printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
            return fails ? 1 : 0;
        }
        check(r == AVERROR_EOF, "the stream ends with AVERROR_EOF");
        snprintf(msg, sizeof msg, "skipped_segments %d (%lld)", strcmp(what, "ok") ? 1 : 0,
                 (long long)skipped);
        check(skipped == (strcmp(what, "ok") ? 1 : 0), msg);
        // About 43 AAC packets a second: the segments after the lost one play.
        snprintf(msg, sizeof msg, "the packets after the lost segment are read (%d)", packets);
        check(packets > (strcmp(what, "ok") ? 110 : 160), msg);
    }

    printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
    return fails ? 1 : 0;
}
