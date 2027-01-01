// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// source_gone_test <mode> <fixtures> <tmpdir>: a server that no longer has
// what it was serving (patch_network_hold.py V4 over
// patch_ffmpeg_segment_skips.py V5). hls.m3u8 (5 segments, 4 s) or d.mpd
// from slow_http.py on $HTTP_PORT (run.sh), which refuses what its deny
// option says, then short.flac, local. network-hold yes, but in off. Each
// mode ends with "dash" for the DASH one, some with "adts" or "mp3" for HLS of
// raw audio.
//   once      one refusal (404): asked again, all of it plays, no hold.
//   skip      the third segment refused for good: held, demuxer-read-cause
//             gone, nothing before it lost, no END_FILE. demuxer-read-retry
//             asks for the same one again: gone again. demuxer-read-skip
//             reads on after it to the end (eof, no read error), and
//             demuxer-skipped-segments counts it once.
//   next      two in a row refused: gone at the first, and
//             after the skip gone again at the second with one request for
//             it, the cache still ending at the first: a client can open the
//             file again there. That comes so soon that a busy client may get
//             no change of network-held or of the cause: demuxer-read-retry no
//             and the cause still gone say so. One more skip passes it.
//   near      the second and the fourth refused: the skip of the fourth, whose
//             seek starts before the second, asks for neither again.
//             segment_gone_test has it for DASH too.
//   samples   start=1.5 and the fourth refused (the third for
//             DASH and MP3), a retry and then the skip, to a
//             file: every sample once and in order, but for that segment.
//   samplesfirst  start=2.5 with the first segment refused, as a client opens
//             the file again there: what the list has after 2.5 s plays.
//   jump      the same for jump.m3u8, whose timestamps go back half way, with
//             the segment before its last one refused.
//   soon      the second segment refused, with a second of sound before it:
//             gone while that still plays, so a skip at once leaves no hold
//             and no silence. Asked for again only as long as that lasts.
//   start     skip on a file opened at the refused place (start=2.3), where
//             nothing was read yet: the skip reads on from there.
//   first     the first segment refused while the file opens, on_load_fail
//             leaves the URL: one more open, which skips it with no wait. The file starts where the list does.
//   newurl    the same, and on_load_fail sets another URL: that one plays,
//             with nothing skipped.
//   dead      every segment refused: two opens and no third, END_FILE error
//             with mak_open_cause 2, never read as a playlist of files
//             (playlist-count stays 2), and short.flac loads. The
//             requests stay few, however many segments the list has.
//   back      the server goes away, held (network), and comes back without
//             the segment (400): the retry gets the refusal, the cause
//             changes to gone and is notified, and the wait goes on. A skip
//             refused before that is accepted now.
//   backfile  the same for n.flac, whose refusal (404) comes at once, before
//             the player sees the wait end: the new cause is notified even
//             if network-held never changes.
//   seek, stop, quit  each of them while the reading waits between two
//             requests of a refused segment: done well before the last.
//   off       network-hold no: skipped at once and counted, as before.
//   list      a playlist of two local files (.m3u) still loads as one.
//   manifest  the manifest itself gets the 404: the content, one open,
//             short.flac loads.
//   growing   the list of a server that is still converting the track (an
//             EVENT playlist, a dynamic manifest), refused while it plays:
//             held, gone, all of what it listed plays, and no skip. Once the
//             list is back a retry plays the rest.
//   growing503 the same when the server only fails: held, server. What was in
//             the list at the open is not the whole file, so its last second
//             is no end.
//   growingpage the same with a web page in its place: held, blocked.
//   liveinit  the init section of a live list, refused: held, gone, no skip,
//             and it plays on once that is back.
//   login, loginurl  n.flac cut, then 401 to every resume, without and with
//             a user and password in the URL: held, demuxer-read-cause
//             blocked, not the network.
//   file410   n.flac cut, then 410 to every resume: held, gone.
// The FFmpeg of the host has neither the options nor the codes, so run.sh
// runs most of it with FFMPEG_PREFIX alone.
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "playback_test.h"

struct mak_end_file { // patch_read_error.py V4, patch_open_error.py
    mpv_end_file_reason reason;
    int error;
    int64_t entry, insert;
    int insert_num, mak_read_error;
    int64_t mak_skipped_segments;
    double mak_duration, mak_position;
    int mak_open_cause, mak_open_error;
};

static struct {
    int loaded, ends, fails; // file-loaded, END_FILE, on_load_fail hooks
    struct mak_end_file end[4];
    int held, released;      // network-held notified, its changes to no
    char cause[16];          // demuxer-read-cause notified
} s;
static mpv_handle *h;
static const char *port, *new_url;

static void pump(int ms)
{
    double until = mt_now() + ms / 1000.0;
    for (;;) {
        double left = until - mt_now();
        mpv_event *e = mpv_wait_event(h, left > 0 ? left : 0);
        mpv_event_property *p = e->data;
        switch (e->event_id) {
        case MPV_EVENT_NONE:
            if (left <= 0)
                return;
            break;
        case MPV_EVENT_FILE_LOADED:
            s.loaded++;
            break;
        case MPV_EVENT_END_FILE:
            if (s.ends < 4)
                s.end[s.ends] = *(struct mak_end_file *)e->data;
            printf("END_FILE: reason %d, mak_read_error %d, skipped %lld, cause %d, at %.3f\n",
                   s.end[s.ends & 3].reason, s.end[s.ends & 3].mak_read_error,
                   (long long)s.end[s.ends & 3].mak_skipped_segments,
                   s.end[s.ends & 3].mak_open_cause, s.end[s.ends & 3].mak_position);
            s.ends++;
            break;
        case MPV_EVENT_HOOK:
            s.fails++;
            if (new_url)
                mpv_set_property_string(h, "stream-open-filename", new_url);
            mpv_hook_continue(h, ((mpv_event_hook *)e->data)->id);
            break;
        case MPV_EVENT_PROPERTY_CHANGE:
            if (!strcmp(p->name, "demuxer-read-cause")) {
                snprintf(s.cause, sizeof s.cause, "%s",
                         p->format == MPV_FORMAT_STRING ? *(char **)p->data : "");
                printf("%.3f cause \"%s\"\n", mt_now(), s.cause);
            } else {
                int held = p->format == MPV_FORMAT_FLAG && *(int *)p->data;
                s.released += s.held && !held;
                s.held = held;
                printf("%.3f held %d\n", mt_now(), held);
            }
            break;
        default:
            break;
        }
    }
}

// The sound written to path (16 bit stereo at 44.1 kHz, ao=pcm) lasts that long,
// within two AAC frames, and no part of it is there twice: it is noise. The
// end of the last frame can be silence, which is no part that plays again.
static void check_samples(const char *path, double seconds)
{
    enum { FRAME = 1024, PART = 16 };
    FILE *f = fopen(path, "rb");
    uint32_t *pcm = malloc(20 * 44100 * sizeof *pcm);
    int64_t len = 0, twice = 0;
    if (f && fseek(f, 44, SEEK_SET) == 0)
        len = fread(pcm, sizeof *pcm, 20 * 44100, f);
    if (f)
        fclose(f);
    for (int64_t n = 0; n + PART <= len; n += FRAME) {
        if (!memcmp(pcm + n, pcm + n + 1, (PART - 1) * sizeof *pcm))
            continue;
        for (int64_t k = n + 1; k + PART <= len; k++) {
            if (pcm[k] == pcm[n] && !memcmp(pcm + k, pcm + n, PART * sizeof *pcm)) {
                if (!twice++)
                    printf("what plays at %.3f plays again at %.3f\n", n / 44100.0, k / 44100.0);
                break;
            }
        }
    }
    free(pcm);
    mt_check(!twice, "nothing plays twice (%lld frames do)", (long long)twice);
    mt_check(fabs(len / 44100.0 - seconds) < 2 * FRAME / 44100.0, "%.3f s of sound (%.3f)",
             seconds, len / 44100.0);
}

// The body of the reply to GET path, as a number.
static int get(const char *path)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0), len = 0, n;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(port))};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    char buf[1024];
    if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof a) == 0) {
        n = snprintf(buf, sizeof buf, "GET %s HTTP/1.0\r\n\r\n", path);
        if (write(fd, buf, n) == n)
            while (len < (int)sizeof buf - 1 &&
                   (n = read(fd, buf + len, sizeof buf - 1 - len)) > 0)
                len += n;
    }
    close(fd);
    buf[len] = 0;
    char *body = strstr(buf, "\r\n\r\n");
    return body ? atoi(body + 4) : -1;
}

static int asked(const char *name)
{
    char path[64];
    snprintf(path, sizeof path, "/asked/%s", name);
    return get(path);
}

static int64_t number(const char *name)
{
    int64_t v = -1;
    mpv_get_property(h, name, MPV_FORMAT_INT64, &v);
    return v;
}

static int again(const char *how) // demuxer-read-retry or demuxer-read-skip
{
    int r = mpv_set_property_string(h, how, "yes");
    printf("%.3f %s: %s\n", mt_now(), how, mpv_error_string(r));
    return r;
}

// Whether the attempt in course ended at a refusal, as a client reads it.
static int refused_again(void)
{
    int trying = 1;
    mpv_get_property(h, "demuxer-read-retry", MPV_FORMAT_FLAG, &trying);
    char *cause = mpv_get_property_string(h, "demuxer-read-cause");
    int gone = !trying && cause && !strcmp(cause, "gone");
    mpv_free(cause);
    return gone;
}

static void check_held(const char *cause)
{
    mt_wait_until(20, (s.held && !strcmp(s.cause, cause)) || s.ends, pump(20));
    mt_check(s.held && !s.ends && !strcmp(s.cause, cause), "held, the cause is %s (%d, \"%s\", %d END_FILE)",
             cause, s.held, s.cause, s.ends);
}

// The first entry plays to the end of its 4 s with that many segments lost.
static void check_end(int skipped)
{
    mt_wait_until(20, s.ends, pump(20));
    mt_check(s.ends && s.end[0].reason == MPV_END_FILE_REASON_EOF && !s.end[0].mak_read_error &&
             s.end[0].mak_position > 3.4 && s.end[0].mak_position < 4.1,
             "to the end: eof, no read error (at %.3f)", s.end[0].mak_position);
    mt_check(s.end[0].mak_skipped_segments == skipped, "%d segments skipped (%lld)", skipped,
             (long long)s.end[0].mak_skipped_segments);
}

int main(int argc, char **argv)
{
    if (argc < 4 || !(port = getenv("HTTP_PORT")))
        return 2;
    char mode[32], url[1100], local[1100], other[128], pcm[1100];
    snprintf(mode, sizeof mode, "%s", argv[1]);
    const struct mt_list *kind = mt_list(mode);
    int dash = !strcmp(kind->suffix, "dash"), mp3 = !strcmp(kind->suffix, "mp3");
    // The encoder of MP3 fills its last frames up.
    double padding = mp3 ? 0.049 : 0;
#define M(name) (!strcmp(mode, name))
    const char *file = M("login") || M("loginurl") || M("file410") || M("backfile") ? "n.flac"
                     : M("liveinit") ? "livef.m3u8"
                     : M("jump") ? "jump.m3u8"
                     : !strncmp(mode, "growing", 7) ? (dash ? "dyn.mpd" : "event.m3u8")
                     : kind->list;
    // The refused segment (the third one), and the first one.
    char seg[32], first[32];
    snprintf(seg, sizeof seg, kind->segment, kind->from + 2);
    snprintf(first, sizeof first, kind->segment, kind->from);
    snprintf(url, sizeof url, "http://%s127.0.0.1:%s/%s", M("loginurl") ? "me:word@" : "", port, file);
    snprintf(local, sizeof local, "%s/short.flac", argv[2]);

    h = pb_create();
    mpv_set_option_string(h, "idle", "yes");
    mpv_set_option_string(h, "stream-lavf-o", "reconnect=0");
    if (M("start"))
        mpv_set_option_string(h, "start", "2.3");
    if (M("samples") || M("samplesfirst") || M("jump")) {
        snprintf(pcm, sizeof pcm, "%s/out.wav", argv[3]);
        mpv_set_option_string(h, "ao", "pcm");
        mpv_set_option_string(h, "ao-pcm-file", pcm);
        mpv_set_option_string(h, "audio-format", "s16");
        mpv_set_option_string(h, "start", M("jump") ? "0" : M("samples") ? "1.5" : "2.5");
    }
    if (mpv_initialize(h) < 0)
        return 1;
    mt_check(mpv_set_property_string(h, "network-hold", M("off") ? "no" : "yes") >= 0,
             "network-hold can be set");
    mpv_observe_property(h, 1, "demuxer-read-cause", MPV_FORMAT_STRING);
    mpv_observe_property(h, 2, "network-held", MPV_FORMAT_FLAG);
    mpv_hook_add(h, 0, "on_load_fail", 0);
    if (M("newurl")) {
        snprintf(other, sizeof other, "http://127.0.0.1:%s/n.flac", port);
        new_url = other;
    }

    if (M("list")) {
        char path[1200];
        snprintf(path, sizeof path, "%s/list.m3u", argv[3]);
        FILE *f = fopen(path, "w");
        fprintf(f, "#EXTM3U\n#EXTINF:1,one\n%s\n#EXTINF:1,two\n%s\n", local, local);
        fclose(f);
        mt_cmd(h, "loadfile", path, NULL, NULL);
        mt_wait_until(10, s.loaded >= 2, pump(20));
        mt_check(number("playlist-count") == 2 && s.loaded == 2, "two entries, both play (%lld, %d)",
                 (long long)number("playlist-count"), s.loaded);
        mpv_terminate_destroy(h);
        return mt_result();
    }

    mt_cmd(h, "loadfile", url, NULL, NULL);
    if (!M("samples") && !M("samplesfirst") && !M("jump"))
        mt_cmd(h, "loadfile", local, "append", NULL);

    if (M("once")) {
        check_end(0);
        mt_check(asked(seg) == 2, "%s asked for twice (%d)", seg, asked(seg));
        mt_check(!s.released && !s.fails, "never held, one open");
    } else if (M("skip") || M("start")) {
        check_held("gone");
        int before = asked(seg);
        // The search of the start opens it on its own first.
        mt_check(M("start") ? before >= 1 && before <= 8 : before >= 2 && before <= 4,
                 "%s asked for a few times (%d)", seg, before);
        // What the output has of it still plays when the hold is told.
        double at = -1;
        mt_wait_until(M("start") ? 0.2 : 1, at > 1.8, (pump(50), mt_double(h, "time-pos", &at)));
        mt_check(M("start") || at > 1.8, "all before it played (%.3f)", at);
        if (M("skip")) {
            mt_check(again("demuxer-read-retry") >= 0, "a retry is accepted");
            mt_wait_until(10, asked(seg) > before, pump(50));
            pump(500);
            mt_check(s.held && !s.ends, "gone again after it");
            mt_check(asked(seg) == before + 1, "asked for once more with nothing left to play (%d)",
                     asked(seg));
            before = asked(seg);
        }
        mt_check(again("demuxer-read-skip") >= 0, "the skip is accepted");
        check_end(1);
        mt_check(s.released == 1 + M("skip"), "released by each (%d)", s.released);
        mt_check(asked(seg) == before, "not asked for by the skip (%d)", asked(seg));
    } else if (M("next")) {
        check_held("gone");
        double first_hole = -1, hole = -1;
        mt_double(h, "demuxer-cache-time", &first_hole);
        mt_check(again("demuxer-read-skip") >= 0, "the skip is accepted");
        const char *after = dash ? "chunk3.m4s" : "seg3.ts";
        if (dash)
            snprintf(seg, sizeof seg, "chunk2.m4s");
        int before = asked(seg);
        mt_wait_until(10, refused_again(), usleep(20000));
        mt_check(refused_again() && asked(after) == 1, "refused again, the second one (%d)", asked(after));
        check_held("gone");
        pump(1000);
        mt_check(asked(after) == 1, "one request for the second one (%d)", asked(after));
        mt_double(h, "demuxer-cache-time", &hole);
        mt_check(first_hole > 0.9 && first_hole < 2.1 && fabs(hole - first_hole) < 0.001,
                 "the cache ends at the first one (%.3f, %.3f)", first_hole, hole);
        mt_check(before >= 1 && before <= 4 && asked(seg) == before,
                 "the first one not asked for again (%d, then %d)", before, asked(seg));
        mt_check(again("demuxer-read-skip") >= 0, "the next skip is accepted");
        mt_wait_until(20, s.ends, pump(20));
        mt_check(s.ends && !s.end[0].mak_read_error && s.end[0].mak_skipped_segments == 2,
                 "to the end, 2 segments skipped (%lld)", (long long)s.end[0].mak_skipped_segments);
    } else if (M("soon")) {
        const char *second = dash ? "chunk2.m4s" : "seg1.ts";
        mt_wait_until(10, !strcmp(s.cause, "gone") || s.ends, pump(5));
        double at = -1;
        mt_double(h, "time-pos", &at);
        mt_check(!strcmp(s.cause, "gone") && !s.held, "gone before the hold (at %.3f)", at);
        mt_check(again("demuxer-read-skip") >= 0, "the skip is accepted");
        check_end(1);
        mt_check(!s.held && !s.released, "never held");
        mt_check(asked(second) >= 1 && asked(second) < 4, "asked for while there was time (%d)",
                 asked(second));
    } else if (M("near")) {
        const char *second = "seg1.ts", *fourth = "seg3.ts";
        check_held("gone");
        int before = asked(second);
        mt_check(again("demuxer-read-skip") >= 0, "the skip is accepted");
        mt_wait_until(10, asked(fourth) >= 1, pump(50));
        pump(500);
        check_held("gone");
        int then = asked(fourth);
        mt_check(again("demuxer-read-skip") >= 0, "the next skip is accepted");
        check_end(2);
        mt_check(asked(second) == before && before <= 4 && asked(fourth) == then && then <= 4,
                 "neither asked for again (%d, %d)", asked(second), asked(fourth));
    } else if (M("samples") || M("jump")) {
        if (M("jump"))
            snprintf(seg, sizeof seg, "jump2.ts");
        else if (!dash && !mp3)
            snprintf(seg, sizeof seg, kind->segment, 3);
        check_held("gone");
        int before = asked(seg);
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        mt_wait_until(10, asked(seg) > before, pump(50));
        pump(500);
        check_held("gone");
        mt_check(again("demuxer-read-skip") >= 0, "the skip is accepted");
        mt_wait_until(20, s.ends, pump(20));
        mt_check(s.ends && !s.end[0].mak_read_error && s.end[0].mak_skipped_segments == 1,
                 "to the end, 1 segment skipped (%lld)", (long long)s.end[0].mak_skipped_segments);
        mpv_terminate_destroy(h); // which writes the rest of the file
        check_samples(pcm, M("jump") ? 6.0 : 1.5 + padding);
        return mt_result();
    } else if (M("samplesfirst")) {
        mt_wait_until(20, s.ends, pump(20));
        mt_check(s.ends && !s.end[0].mak_read_error && s.end[0].mak_skipped_segments == 1,
                 "to the end, 1 segment skipped (%lld)", (long long)s.end[0].mak_skipped_segments);
        mpv_terminate_destroy(h);
        check_samples(pcm, 1.5 + padding);
        return mt_result();
    } else if (M("first")) {
        check_end(1);
        mt_check(s.fails == 1, "one failed open (%d)", s.fails);
        mt_check(asked(first) == 2, "%s asked for once by each open (%d)",
                 first, asked(first));
    } else if (M("newurl")) {
        check_end(0);
        mt_check(s.fails == 1 && asked("n.flac") >= 1, "one failed open, then the new URL (%d)", s.fails);
        mt_check(asked(first) == 1, "%s asked for once (%d)", first, asked(first));
    } else if (M("dead")) {
        double t0 = mt_now();
        mt_wait_until(30, s.loaded, pump(20));
        double took = mt_now() - t0;
        mt_check(s.ends == 1 && s.end[0].reason == MPV_END_FILE_REASON_ERROR &&
                 s.end[0].mak_open_cause == 2, "END_FILE error, the content (%d)", s.end[0].mak_open_cause);
        mt_check(s.fails == 1, "two opens (%d failed before the hook)", s.fails);
        mt_check(number("playlist-count") == 2, "the queue is the same (%lld)",
                 (long long)number("playlist-count"));
        int all = 0;
        for (int n = 0; n < 6; n++) {
            char name[32];
            snprintf(name, sizeof name, dash ? "chunk%d.m4s" : "seg%d.ts", n);
            all += asked(name);
        }
        mt_check(all <= 12, "at most 12 requests for segments (%d)", all);
        mt_check(took < 9, "in less than 9 s (%.1f)", took);
    } else if (M("back")) {
        check_held("network");
        mt_check(again("demuxer-read-skip") < 0, "no skip for the network");
        get("/up");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        check_held("gone");
        mt_check(again("demuxer-read-skip") >= 0, "now the skip is accepted");
        check_end(1);
    } else if (M("backfile")) {
        check_held("network");
        get("/up");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        check_held("gone");
        mt_check(again("demuxer-read-skip") < 0, "no skip for a file");
    } else if (M("seek") || M("stop") || M("quit")) {
        mt_wait_until(10, asked(seg) >= 2, pump(10));
        mt_check(!s.held && !s.ends, "between two requests");
        double t0 = mt_now();
        if (M("seek")) {
            mt_cmd(h, "seek", "0", "absolute+exact", NULL);
            pb_restarted(h);
        } else if (M("stop")) {
            mt_cmd(h, "stop", NULL, NULL, NULL);
            mt_wait_until(10, s.ends, pump(5));
        } else {
            mpv_terminate_destroy(h);
        }
        double took = mt_now() - t0;
        mt_check(took < 0.4 * mt_slow(), "%s done in %.3f s", mode, took);
        if (M("quit"))
            return mt_result();
    } else if (M("off")) {
        mt_wait_until(5, number("demuxer-skipped-segments") == 1, pump(20));
        mt_check(again("demuxer-read-skip") < 0, "no skip to choose");
        check_end(1);
        mt_check(!s.released && !s.held, "never held");
    } else if (M("manifest")) {
        mt_wait_until(10, s.loaded, pump(20));
        mt_check(s.end[0].reason == MPV_END_FILE_REASON_ERROR && s.end[0].mak_open_cause == 2,
                 "END_FILE error, the content (%d)", s.end[0].mak_open_cause);
        mt_check(asked(file) == 1, "asked for once (%d)", asked(file));
    } else if (M("liveinit")) {
        double at = -1, then = -1;
        check_held("gone");
        mt_double(h, "time-pos", &at);
        mt_check(again("demuxer-read-skip") < 0, "no skip for an init section");
        get("/up");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        mt_wait_until(20, mt_double(h, "time-pos", &then) >= 0 && then > at + 2, pump(20));
        mt_check(then > at + 2 && !s.ends, "it plays on (%.3f, then %.3f)", at, then);
    } else if (!strncmp(mode, "growing", 7)) {
        check_held(M("growing") ? "gone" : M("growingpage") ? "blocked" : "server");
        double at = -1, then = -1;
        // A dynamic manifest is asked for before each fragment.
        double listed = dash ? 0.8 : 2.8;
        mt_wait_until(10, mt_double(h, "time-pos", &at) >= 0 && at > listed, pump(20));
        mt_check(at > listed, "what it had plays (%.3f)", at);
        mt_check(again("demuxer-read-skip") < 0, "no skip for a list");
        get("/up");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        if (dash) {
            mt_wait_until(20, mt_double(h, "time-pos", &then) >= 0 && then > 3.8, pump(20));
            mt_check(then > 3.8 && !s.ends, "the rest plays (%.3f)", then);
        } else {
            check_end(0);
        }
        mt_check(number("demuxer-skipped-segments") <= 0, "nothing skipped");
    } else if (M("login") || M("loginurl") || M("file410")) {
        check_held("network");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        check_held(M("file410") ? "gone" : "blocked");
        mt_check(again("demuxer-read-skip") < 0, "no skip for a file");
        get("/up");
        mt_check(again("demuxer-read-retry") >= 0, "the retry is accepted");
        check_end(0);
    } else {
        mt_check(0, "a mode of this test (%s)", mode);
    }
    mpv_terminate_destroy(h);
    return mt_result();
}
