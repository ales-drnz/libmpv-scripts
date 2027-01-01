// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The seeks of an MP3 and a FLAC (patch_ffmpeg_quick_seek.py) and of an HLS
// stream (patch_ffmpeg_hls_seek.py), and the length of an MP3 with tags at its
// end (patch_ffmpeg_mp3_tail_tags.py), on the patched FFmpeg of
// network_test.sh and the files of seek_fixtures.py. The
// packets of the whole file, read from its start, say which timestamp each
// place has. Then every target gets a demuxer of its own, as a seek right
// after the open: the first packets after it must be those of the whole
// file with the same timestamps, and start at the target or before it (when
// quick at most 15 s, the reach of a seek table).
//   quick    and the seek reads at most 160 KiB: the FLAC
//            parser alone looks ten frames ahead.
//   tail     as quick, and the stream lasts the 120 s of its audio: a large
//            tag at the end is not more audio.
//   length   as same, and the 120 s of tail.
//   last     as same, and close to the end the seek starts at the frame of
//            the target, or at the one before it for the last frame, which
//            may be shorter and so does not tell its own time.
//   same     whatever it reads: what a seek must not trust.
//   place    a file damaged in the middle: after the damage a packet has the
//            timestamp of its place in the track, not of its count.
//   counted  the same file with mak_frame_seek off: as same.
//   list     an HLS playlist: the first packet after a seek is the one at
//            the target, and it and the next ones have the timestamps and
//            the data they have in the whole stream.
// Usage: seek_test <mode> <file>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavformat/avformat.h>
#include <libavutil/adler32.h>
#include <libavutil/opt.h>

#define QUICK_KIB 160
#define SECONDS 120 // of seek_fixtures.py
#define AFTER 8   // packets compared after a seek
#define TAIL 16   // frames at the end that get a seek each

struct source { FILE *f; int64_t size, bytes; };
struct packet { int64_t pts, pos; uint32_t sum; };

static int read_file(void *opaque, uint8_t *buf, int size)
{
    struct source *s = opaque;
    int n = (int)fread(buf, 1, size, s->f);
    s->bytes += n;
    return n > 0 ? n : AVERROR_EOF;
}

static int64_t seek_file(void *opaque, int64_t pos, int whence)
{
    struct source *s = opaque;
    if (whence == AVSEEK_SIZE)
        return s->size;
    return fseeko(s->f, pos, whence & ~AVSEEK_FORCE) < 0 ? AVERROR(EIO) : ftello(s->f);
}

static AVFormatContext *open_input(struct source *s, const char *path)
{
    s->f = fopen(path, "rb");
    if (!s->f)
        return NULL;
    fseeko(s->f, 0, SEEK_END);
    s->size = ftello(s->f);
    fseeko(s->f, 0, SEEK_SET);
    AVFormatContext *fmt = avformat_alloc_context();
    fmt->pb = avio_alloc_context(av_malloc(32768), 32768, 0, s, read_file, NULL, seek_file);
    AVIOContext *pb = fmt->pb;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) {
        av_freep(&pb->buffer);
        avio_context_free(&pb);
        fclose(s->f);
        return NULL;
    }
    avformat_find_stream_info(fmt, NULL);
    return fmt;
}

static void close_input(struct source *s, AVFormatContext *fmt)
{
    AVIOContext *pb = fmt->pb;
    avformat_close_input(&fmt);
    av_freep(&pb->buffer);
    avio_context_free(&pb);
    fclose(s->f);
}

static int next_packet(AVFormatContext *fmt, AVPacket *pkt, struct packet *out)
{
    if (av_read_frame(fmt, pkt) < 0)
        return 0;
    *out = (struct packet){pkt->pts, pkt->pos, av_adler32_update(1, pkt->data, pkt->size)};
    av_packet_unref(pkt);
    return 1;
}

static int by_pos(const void *a, const void *b)
{
    int64_t x = ((const struct packet *)a)->pos, y = ((const struct packet *)b)->pos;
    return (x > y) - (x < y);
}

// The mode list, on one demuxer: a seek of the player keeps it too.
static int seek_list(const char *path)
{
    AVFormatContext *fmt = NULL;
    AVPacket *pkt = av_packet_alloc();
    struct packet whole[2048], p;
    int count = 0, fails = 0;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0 || avformat_find_stream_info(fmt, NULL) < 0 ||
        av_seek_frame(fmt, 0, fmt->streams[0]->start_time, AVSEEK_FLAG_BACKWARD) < 0) {
        printf("RESULT FAIL: %s does not open\n", path);
        return 1;
    }
    while (count < 2048 && next_packet(fmt, pkt, &p))
        whole[count++] = p;
    for (int t = 0; t < count; t += 3) {
        // Just after the packet before, and right at this one.
        int64_t ts = t % 2 ? whole[t - 1].pts + 1 : whole[t].pts;
        int ret = av_seek_frame(fmt, 0, ts, AVSEEK_FLAG_BACKWARD), n = t;
        while (ret >= 0 && n < count && n < t + 20 && next_packet(fmt, pkt, &p) && p.pts == whole[n].pts &&
               p.sum == whole[n].sum)
            n++;
        if (n < count && n < t + 20) {
            printf("FAIL the seek to packet %d: pts %"PRId64" in place of %"PRId64" after %d\n", t, p.pts,
                   whole[n].pts, n - t);
            fails++;
        }
    }
    printf("RESULT %s: %d packets, %d failures\n", fails || count < 100 ? "FAIL" : "PASS", count, fails);
    avformat_close_input(&fmt);
    av_packet_free(&pkt);
    return fails || count < 100;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    const char *mode = argv[1];
    int tail = !strcmp(mode, "tail");
    int quick = tail || !strcmp(mode, "quick"), place = !strcmp(mode, "place"), exact = !strcmp(mode, "last");
    av_log_set_level(AV_LOG_QUIET);
    if (!strcmp(mode, "list"))
        return seek_list(argv[2]);

    struct source src = {0};
    AVPacket *pkt = av_packet_alloc();
    AVFormatContext *fmt = open_input(&src, argv[2]);
    struct packet *whole = NULL, p;
    int count = 0, cap = 0, fails = 0;
    while (fmt && next_packet(fmt, pkt, &p)) {
        if (count == cap)
            whole = realloc(whole, (cap = cap * 2 + 1024) * sizeof(*whole));
        whole[count++] = p;
    }
    // Free bit rate has no frames FFmpeg can tell: it must only not crash.
    if (count < 100) {
        printf("RESULT PASS: %d packets\n", count);
        if (fmt)
            close_input(&src, fmt);
        goto end;
    }
    AVRational tb = fmt->streams[0]->time_base;
    int64_t frame = whole[1].pts - whole[0].pts;
    double last = whole[count - 1].pts * av_q2d(tb);
    if (tail || !strcmp(mode, "length")) {
        double length = fmt->streams[0]->duration * av_q2d(tb);
        if (length < SECONDS - 0.05 || length > SECONDS + 0.05) {
            printf("FAIL the stream lasts %.3f s, not %d\n", length, SECONDS);
            fails++;
        }
    }
    close_input(&src, fmt);

    int64_t most = 0;
    for (int i = 0; i < 60 + TAIL; i++) {
        // From the first frame to the last one, never on a boundary only, and
        // then the middle of each of the last ones: a parser that looks ahead
        // has less to go by there.
        double target = i ? last * i / 60 + 0.0071 * (i % 5) : 0;
        int64_t early = exact && i >= 60 ? (i == 59 + TAIL ? 2 : 1) * frame : INT64_MAX;
        if (i >= 60)
            target = last + (i - 60 - TAIL + 1.5) * frame * av_q2d(tb);
        int64_t ts = (int64_t)(target / av_q2d(tb));
        fmt = open_input(&src, argv[2]);
        if (!fmt)
            break;
        if (!strcmp(mode, "counted"))
            av_opt_set_int(fmt, "mak_frame_seek", 0, AV_OPT_SEARCH_CHILDREN);
        src.bytes = 0;
        int ret = av_seek_frame(fmt, 0, ts, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            printf("FAIL %.3f s: the seek says %s\n", target, av_err2str(ret));
            fails++;
        }
        for (int n = 0; ret >= 0 && n < AFTER && next_packet(fmt, pkt, &p); n++) {
            struct packet *w = bsearch(&p, whole, count, sizeof(p), by_pos);
            int64_t off = w ? p.pts - w->pts : INT64_MAX;
            int right = off == 0;
            // Frames lost to the damage (4 s): the place in the track is ahead.
            if (place && target > last / 2)
                right = off >= 0 && off % frame == 0 && off < 200 * frame && (off > 0 || target < last / 2 + 8);
            if (!w || !right || w->sum != p.sum) {
                printf("FAIL %.3f s, packet %d: pts %"PRId64" at %"PRId64", %s\n", target, n, p.pts, p.pos,
                       w ? "another in the whole file" : "no packet of the whole file");
                fails++;
                break;
            }
            double before = (ts - p.pts) * av_q2d(tb);
            if (!n && (before < 0 || (quick && before > 15.1) || ts - p.pts >= early)) {
                printf("FAIL %.3f s: starts %.3f s before\n", target, before);
                fails++;
            }
            if (!n && src.bytes > most)
                most = src.bytes;
        }
        close_input(&src, fmt);
    }
    if (quick && most > QUICK_KIB * 1024) {
        printf("FAIL a seek reads %"PRId64" KiB\n", most / 1024);
        fails++;
    }
    printf("RESULT %s: %d packets, at most %"PRId64" KiB for a seek, %d failures\n", fails ? "FAIL" : "PASS",
           count, most / 1024, fails);
end:
    free(whole);
    av_packet_free(&pkt);
    return fails != 0;
}
