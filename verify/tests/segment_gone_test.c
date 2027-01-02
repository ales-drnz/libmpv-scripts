// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// A segment the server refuses (400, 404 ...) with the mak_network_hold option
// of the HLS and DASH demuxers (patch_ffmpeg_segment_skips.py V5), on the
// patched FFmpeg of network_test.sh, against slow_http.py on <port> with the
// options of each mode. It is asked for four times in all, over 2.5 s; still
// refused, the reading ends with AVERROR_MAK_SOURCE_GONE before it, and the
// client decides: a seek asks for it again, with mak_may_skip it is skipped and
// counted. V4 skipped it at the first refusal (at the fifth with the
// seg_max_retry of mpv_audio_kit, all at once).
//
// Each mode below names its file, what the client does at each stop (s skip, r
// read again, b a seek of the user to the same place, B the same once it has 60
// frames, with no stop, u the server has it from now on, then read again, e a
// seek to the start once it ended) and
// what must come of it. The files last 4 s: 173 packets of AAC, 43 a second.
//   *-again     refused twice, then served: nothing is lost
//   *-gone      refused for good: one stop, and the same again when read again
//   *-back      refused until the client asks for it later: nothing is lost
//   *-skip      skipped as the client asks, with no more requests for it
//   *-next      so is the next one: a second stop, at its first refusal
//   *-nextread  read again there, it is asked for four times as any other,
//               *-nextseek and so is the first after a seek of the user
//   *-nextlast  the next one is the last of the list: skipped with no stop,
//               at its first refusal too
//   *-rest      the last three: the third stops the reading with the error of a
//               file, as it is the rest of the track and not a count rounded up
//   *-apart     two with a good one between them: the second is skipped with no
//               more requests for the first, which the seek back meets again
//   *-apartseek a seek of the user there asks for the first again
//   *-apartback the same seek while the reading goes on after the skip
//   *-behind    the same two, and the reading starts between them: the first,
//               behind what was read, is passed over at its first refusal
//   *-last      the last of the list: skipped with no stop
//   *-first     refused while the demuxer opens: the open fails at once
//   *-firstskip the same, with mak_may_skip: the open skips it with no wait,
//               *-firsttwo and two of them; *-firstboth one of each of two
//               variants; *-firstnone with none there the
//               first one is asked for as any other, *-firstlate and can come
//   hls-dead*   one of two variants is not there, or its init section, or gets
//               a 503: the other plays; -deadonce without mak_may_skip the
//               open fails at once, as it may be the first segment alone;
//               -deadall both; -deadhole no more than holes: the first of one
//               is skipped, the second of the other is no first one;
//               -deadskip the other lacks a segment too, and skips it at
//               the first time the client says so
//   dash-again-end  nothing refused: read to its end, then again from the
//               start after a seek; dash-one-end the same with one fragment
//               and its init section
//   dash-switch-end  two representations, one read to its end, then the other
//               in its place from the start: no request for the first;
//               dash-switch in the middle, where the first is refused now
//   dash-seekonce  a seek into a fragment that gets a 503: one request
//   dash-liveseek  a seek in a live manifest ends when the caller interrupts
//   *-init      the init section, refused twice, then served; *-initgone for
//               good
//   *-lost      an outage first, and the refusal once the server is back
//   *-abort     the caller interrupts the wait (its sub-demuxer gives hls.c the
//               end for it)
//   *-403       not a refusal: as before, one request and that error
//   *-503, *-429  the same on a connection kept open, with seg_max_retry=4:
//               none of the two adds a request (hls.c makes one ahead of its
//               turn and one at it)
//   hls-loop    a redirect to itself: followed once to its limit, 9 requests
//   *-html      a web page in place of the segment, *-htmlinit of the init
//               section: the error of a 403
//   *-label     good audio that the server calls text/html: it plays
//   hls-gap, gaptwo, gapfirst, gaplast, hls-aac-gap  segments the playlist
//               marks with EXT-X-GAP: no request, none counted as lost, the
//               ones after them at their time; hls-gapoff without the option
//   *-off       without mak_network_hold: as upstream, skipped at once
//   hls-400     a 400, and seg_max_retry=4, which does not add to the four
//   hls-ahead   HTTP/1.1, where hls.c asks for the next segment while it reads
//               the one before: that request is one of the four
//   hls-aac-skip  raw audio, which has no time of its own: it goes on at the
//               time of the segment after the one skipped
//   hls-adts-*, hls-mp3-*  the same in ADTS and in MP3, whose segments each
//               begin with a tag and a frame that are no sound; hls-id3-* ADTS
//               with a tag that gives the time of each segment
//   *-firstapart  the first skipped at the open and the third later: every
//               packet is where the list has it, and so after a seek
//               (*-firstseek)
//   hls-adts-cut  the rest of a segment lost to an error that is no network
//   hls-eventlast  the last segment of an EVENT playlist, which may not be
//               ready yet: a stop, not skipped
//   hls-live    a live list: skipped at once
//   *-list*     the list itself, of a server that goes on adding to it (an
//               EVENT playlist, a dynamic manifest), refused while it plays:
//               as a segment, but with the code of a file that is gone (404),
//               and with nothing to skip. -list refused twice, -listgone for
//               good (over one connection), -listback until the client asks
//               again, -listskip mak_may_skip set, -list503 no refusal,
//               -listhtml a web page in its place (the error of a 403), once
//               the client asks again too; dash-listlabel a good manifest that
//               the server calls text/html
//   hls-liveinit  the init section of a live list, which its segments cannot
//               do without: as the list; dash-liveinit the same at the open
//   hls-livelist  the same with a live list, which goes on once it is back
//   hls-listgrown an EVENT playlist that got longer than it was at the open:
//               the seek that reads on from there is no seek past the end
//
// Usage: segment_gone_test <mode> <port>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/adler32.h>
#include <libavutil/macros.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>

#ifndef AVERROR_MAK_SOURCE_GONE
#define AVERROR_MAK_SOURCE_GONE FFERRTAG(0xF8, 'G', 'N', 'E')
#endif
#ifndef AVERROR_MAK_REDIRECTS
#define AVERROR_MAK_REDIRECTS FFERRTAG(0xF8, 'R', 'D', 'R')
#endif
#define GONE AVERROR_MAK_SOURCE_GONE

enum { HOLD = 1, MAY_SKIP = 2, RETRIES = 4, ABORT = 8,
       MIDDLE = 32,   // a seek to 2.1 s once it is open
       NO_END = 16,   // the test ends the reading, at the frames expected
       TIMES = 64,    // every packet, one read again too, has the time it has
                      // with nothing refused
       NO_TAIL = 256 };  // the last second is not there

static const struct mode {
    const char *name, *url;
    int flags;
    const char *does;    // at each stop
    int stops, err;      // how many, and the error of each
    int end;             // what the reading, or the open, ends with
    int skipped, packets;
    const char *file;    // the requests for it
    int asked;
    double waits;        // the seconds they take at least
} modes[] = {
    {"hls-again", "hls.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "seg2.ts", 3, 1.5},
    {"hls-gone", "hls.m3u8", HOLD, "r", 2, GONE, GONE, 0, 86, "seg2.ts", 8, 5},
    {"hls-back", "hls.m3u8", HOLD, "ru", 2, GONE, AVERROR_EOF, 0, 173, "seg2.ts", 9, 5},
    {"hls-skip", "hls.m3u8", HOLD, "s", 1, GONE, AVERROR_EOF, 1, 130, "seg2.ts", 4, 2.5},
    {"hls-next", "hls.m3u8", HOLD, "ss", 2, GONE, AVERROR_EOF, 2, 87, "seg2.ts", 1, 2.5},
    {"hls-nextread", "hls.m3u8", HOLD, "sr", 3, GONE, GONE, 1, 43, "seg2.ts", 5, 5},
    {"hls-nextseek", "hls.m3u8", HOLD, "sb", 3, GONE, GONE, 1, 43, "seg1.ts", 8, 5},
    {"hls-nextlast", "hls.m3u8", HOLD | NO_TAIL, "s", 1, GONE, AVERROR_EOF, 2, 129, "seg4.ts", 1, 2.5},
    {"hls-rest", "hls.m3u8", HOLD, "ss", 3, 0, AVERROR_HTTP_NOT_FOUND, 2, 86, "seg4.ts", 1, 2.5},
    {"hls-apart", "hls.m3u8", HOLD, "ss", 2, GONE, AVERROR_EOF, 2, 87, "seg1.ts", 4, 5},
    {"hls-apartseek", "hls.m3u8", HOLD, "sb", 3, GONE, GONE, 1, 87, "seg1.ts", 8, 7.5},
    {"hls-apartback", "hls.m3u8", HOLD, "sB", 2, GONE, GONE, 1, 60, "seg1.ts", 8, 5},
    {"hls-behind", "hls.m3u8", HOLD | MIDDLE, "s", 1, GONE, AVERROR_EOF, 1, 44, "seg1.ts", 1, 2.5},
    {"hls-last", "hls.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 1, 172, "seg4.ts", 4, 2.5},
    {"hls-first", "hls.m3u8", HOLD, "", 0, 0, GONE, -1, 0, "seg0.ts", 1, 0},
    {"hls-firstskip", "hls.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 1, 130, "seg0.ts", 1, 0},
    {"hls-firsttwo", "hls.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 2, 87, "seg1.ts", 1, 0},
    {"hls-firstboth", "both.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 2, 130, "seg0.ts", 2, 0},
    {"hls-deadfirst", "mixed.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 0, 173, "f0.m4s", 4, 2.5},
    {"hls-deadlast", "mixed.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 0, 173, "seg0.ts", 1, 0},
    {"hls-deadonce", "mixed.m3u8", HOLD, "", 0, 0, GONE, -1, 0, "f0.m4s", 1, 0},
    {"hls-deadinit", "mixed.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 0, 173, "finit.mp4", 4, 2.5},
    {"hls-dead503", "mixed.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "seg0.ts", 1, 0},
    {"hls-deadall", "mixed.m3u8", HOLD, "", 0, 0, AVERROR_HTTP_SERVER_ERROR, -1, 0, "seg0.ts", 1, 0},
    {"hls-deadhole", "tinies.m3u8", HOLD | MAY_SKIP, "", 1, GONE, GONE, 1, 4, "tiny1.ts", 4, 2.5},
    {"hls-deadskip", "mixed.m3u8", HOLD | MAY_SKIP, "s", 1, GONE, AVERROR_EOF, 1, 130, "seg2.ts", 4, 5},
    {"hls-firstnone", "hls.m3u8", HOLD | MAY_SKIP, "", 0, 0, GONE, -1, 0, "seg0.ts", 4, 2.5},
    {"hls-firstlate", "hls.m3u8", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 0, 173, "seg0.ts", 2, 0.5},
    {"hls-400", "hls.m3u8", HOLD | RETRIES, "s", 1, GONE, AVERROR_EOF, 1, 130, "seg2.ts", 4, 2.5},
    {"hls-ahead", "hls.m3u8", HOLD, "s", 1, GONE, AVERROR_EOF, 1, 130, "seg2.ts", 4, 2},
    {"hls-403", "hls.m3u8", HOLD, "", 1, AVERROR_HTTP_FORBIDDEN, AVERROR_HTTP_FORBIDDEN, 0, 86, "seg2.ts", 1, 0},
    {"hls-503", "hls.m3u8", HOLD | RETRIES, "", 1, AVERROR_HTTP_SERVER_ERROR, AVERROR_HTTP_SERVER_ERROR, 0, 86, "seg2.ts", 2, 0},
    {"hls-429", "hls.m3u8", HOLD | RETRIES, "", 1, AVERROR_HTTP_TOO_MANY_REQUESTS,
        AVERROR_HTTP_TOO_MANY_REQUESTS, 0, 86, "seg2.ts", 2, 0},
    {"hls-loop", "hls.m3u8", HOLD | RETRIES, "", 1, AVERROR_MAK_REDIRECTS, AVERROR_MAK_REDIRECTS, 0, 86, "seg2.ts", 9, 0},
    {"hls-html", "hls.m3u8", HOLD | RETRIES, "", 1, AVERROR_HTTP_FORBIDDEN, AVERROR_HTTP_FORBIDDEN, 0, 86, "seg2.ts", 1, 0},
    {"hls-htmlinit", "f.m3u8", HOLD, "", 0, 0, AVERROR_HTTP_FORBIDDEN, -1, 0, "finit.mp4", 1, 0},
    {"hls-label", "hls.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "seg2.ts", 1, 0},
    {"hls-gap", "gap.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 130, "seg2.ts", 0, 0},
    {"hls-gaptwo", "gaptwo.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 87, "seg2.ts", 0, 0},
    {"hls-gapfirst", "gapfirst.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 130, "seg0.ts", 0, 0},
    {"hls-gaplast", "gaplast.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 172, "seg4.ts", 0, 0},
    {"hls-aac-gap", "gapaac.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 130, "a2.aac", 0, 0},
    {"hls-gapoff", "gap.m3u8", 0, "", 0, 0, AVERROR_EOF, 1, 130, "seg2.ts", 1, 0},
    {"hls-off", "hls.m3u8", 0, "", 0, 0, AVERROR_EOF, 1, 130, "seg2.ts", 1, 0},
    {"hls-lost", "hls.m3u8", HOLD, "us", 2, 0, AVERROR_EOF, 1, 130, "seg2.ts", 5, 2.5},
    {"hls-abort", "hls.m3u8", HOLD | ABORT, "", 0, 0, AVERROR_EOF, 0, 86, "seg2.ts", 1, 0.2},
    {"hls-aac-skip", "a.m3u8", HOLD, "s", 1, GONE, AVERROR_EOF, 1, 130, "a2.aac", 4, 2.5},
    {"hls-init", "f.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "finit.mp4", 3, 1.5},
    {"hls-initgone", "f.m3u8", HOLD, "", 0, 0, GONE, -1, 0, "finit.mp4", 4, 2.5},
    {"hls-fmp4-skip", "f.m3u8", HOLD, "s", 1, GONE, AVERROR_EOF, 1, 130, "f2.m4s", 4, 2.5},
    {"hls-eventlast", "event.m3u8", HOLD, "", 1, GONE, GONE, 0, 215, "l5.ts", 4, 2.5},
    {"hls-list", "event.m3u8", HOLD, "", 0, 0, AVERROR_EOF, 0, 345, "event.m3u8", 4, 2.5},
    {"hls-listgone", "event.m3u8", HOLD, "r", 2, AVERROR_HTTP_NOT_FOUND, AVERROR_HTTP_NOT_FOUND, 0, 258, "event.m3u8", 9, 6},
    {"hls-listback", "event.m3u8", HOLD, "ru", 2, AVERROR_HTTP_NOT_FOUND, AVERROR_EOF, 0, 345, "event.m3u8", 10, 6},
    {"hls-listskip", "event.m3u8", HOLD, "s", 2, AVERROR_HTTP_NOT_FOUND, AVERROR_HTTP_NOT_FOUND, 0, 258, "event.m3u8", 9, 6},
    {"hls-list503", "event.m3u8", HOLD, "", 1, AVERROR_HTTP_SERVER_ERROR, AVERROR_HTTP_SERVER_ERROR, 0, 258, "event.m3u8", 2, 1},
    {"hls-listhtml", "event.m3u8", HOLD, "ru", 2, AVERROR_HTTP_FORBIDDEN, AVERROR_EOF, 0, 345, "event.m3u8", 4, 1},
    {"dash-again", "d.mpd", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "chunk3.m4s", 3, 1.5},
    {"dash-again-end", "d.mpd", HOLD, "e", 0, 0, AVERROR_EOF, 0, 346, "chunk3.m4s", 2, 0},
    {"dash-one-end", "one.mpd", HOLD, "e", 0, 0, AVERROR_EOF, 0, 346, "one_1.m4s", 2, 0},
    {"dash-gone", "d.mpd", HOLD, "r", 2, GONE, GONE, 0, 86, "chunk3.m4s", 8, 5},
    {"dash-back", "d.mpd", HOLD, "ru", 2, GONE, AVERROR_EOF, 0, 173, "chunk3.m4s", 9, 5},
    {"dash-skip", "d.mpd", HOLD, "s", 1, GONE, AVERROR_EOF, 1, 130, "chunk3.m4s", 4, 2.5},
    {"dash-next", "d.mpd", HOLD, "ss", 2, GONE, AVERROR_EOF, 2, 88, "chunk3.m4s", 1, 2.5},
    {"dash-nextread", "d.mpd", HOLD, "sr", 3, GONE, GONE, 1, 43, "chunk3.m4s", 5, 5},
    {"dash-nextseek", "d.mpd", HOLD, "sb", 3, GONE, GONE, 1, 43, "chunk2.m4s", 8, 5},
    {"dash-nextlast", "d.mpd", HOLD | NO_TAIL, "s", 1, GONE, AVERROR_EOF, 2, 129, "chunk5.m4s", 1, 2.5},
    {"dash-rest", "d.mpd", HOLD, "ss", 3, 0, AVERROR_HTTP_NOT_FOUND, 2, 86, "chunk5.m4s", 1, 2.5},
    {"dash-apart", "d.mpd", HOLD, "ss", 2, GONE, AVERROR_EOF, 2, 87, "chunk2.m4s", 4, 5},
    {"dash-apartseek", "d.mpd", HOLD, "sb", 3, GONE, GONE, 1, 87, "chunk2.m4s", 8, 7.5},
    {"dash-apartback", "d.mpd", HOLD, "sB", 2, GONE, GONE, 1, 60, "chunk2.m4s", 8, 5},
    {"dash-behind", "d.mpd", HOLD | MIDDLE, "s", 1, GONE, AVERROR_EOF, 1, 44, "chunk2.m4s", 1, 2.5},
    {"dash-last", "d.mpd", HOLD, "", 0, 0, AVERROR_EOF, 1, 173, "chunk5.m4s", 4, 2.5},
    {"dash-first", "d.mpd", HOLD, "", 0, 0, GONE, -1, 0, "chunk1.m4s", 1, 0},
    {"dash-firstskip", "d.mpd", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 1, 130, "chunk1.m4s", 1, 0},
    {"dash-firsttwo", "d.mpd", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 2, 87, "chunk2.m4s", 1, 0},
    {"dash-firstboth", "two.mpd", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 2, 130, "two1_1.m4s", 1, 0},
    {"dash-firstnone", "d.mpd", HOLD | MAY_SKIP, "", 0, 0, GONE, -1, 0, "chunk1.m4s", 4, 2.5},
    {"dash-firstlate", "d.mpd", HOLD | MAY_SKIP, "", 0, 0, AVERROR_EOF, 0, 173, "chunk1.m4s", 2, 0.5},
    {"dash-403", "d.mpd", HOLD, "", 1, AVERROR_HTTP_FORBIDDEN, AVERROR_HTTP_FORBIDDEN, 0, 86, "chunk3.m4s", 1, 0},
    {"dash-503", "d.mpd", HOLD, "", 1, AVERROR_HTTP_SERVER_ERROR, AVERROR_HTTP_SERVER_ERROR, 0, 86, "chunk3.m4s", 1, 0},
    {"dash-html", "d.mpd", HOLD, "", 1, AVERROR_HTTP_FORBIDDEN, AVERROR_HTTP_FORBIDDEN, 0, 86, "chunk3.m4s", 1, 0},
    {"dash-label", "d.mpd", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "chunk3.m4s", 1, 0},
    {"dash-off", "d.mpd", 0, "", 0, 0, AVERROR_EOF, 1, 130, "chunk3.m4s", 1, 0},
    {"dash-lost", "d.mpd", HOLD, "us", 2, 0, AVERROR_EOF, 1, 130, "chunk3.m4s", 5, 2.5},
    {"dash-abort", "d.mpd", HOLD | ABORT, "", 0, 0, AVERROR_EXIT, 0, 86, "chunk3.m4s", 1, 0.2},
    {"dash-init", "d.mpd", HOLD, "", 0, 0, AVERROR_EOF, 0, 173, "init.m4s", 3, 1.5},
    {"dash-initgone", "d.mpd", HOLD, "", 0, 0, GONE, -1, 0, "init.m4s", 4, 2.5},
    // A dynamic manifest cannot seek: the next read asks again.
    {"dash-list", "dyn.mpd", HOLD | NO_END, "", 0, 0, AVERROR_EOF, 0, 170, "dyn.mpd", 7, 1.5},
    {"dash-listgone", "dyn.mpd", HOLD, "", 1, AVERROR_HTTP_NOT_FOUND, AVERROR_HTTP_NOT_FOUND, 0, 86, "dyn.mpd", 11, 5},
    {"dash-listback", "dyn.mpd", HOLD | NO_END, "u", 1, AVERROR_HTTP_NOT_FOUND, AVERROR_EOF, 0, 170, "dyn.mpd", 13, 5},
    {"dash-list503", "dyn.mpd", HOLD, "", 1, AVERROR_HTTP_SERVER_ERROR, AVERROR_HTTP_SERVER_ERROR, 0, 86, "dyn.mpd", 5, 0},
    {"dash-listhtml", "dyn.mpd", HOLD | NO_END, "u", 1, AVERROR_HTTP_FORBIDDEN, AVERROR_EOF, 0, 170, "dyn.mpd", 7, 0},
    {"dash-liveinit", "dyn.mpd", HOLD, "", 0, 0, AVERROR_HTTP_NOT_FOUND, -1, 0, "init.m4s", 4, 2.5},
    {"dash-listlabel", "dyn.mpd", HOLD | NO_END, "", 0, 0, AVERROR_EOF, 0, 170, "dyn.mpd", 5, 0},
    {"hls-firstapart", "hls.m3u8", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 87, "seg0.ts", 1, 2.5},
    {"hls-firstseek", "hls.m3u8", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 82, "seg0.ts", 1, 0},
    {"hls-fmp4-firstapart", "f.m3u8", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 87, "f0.m4s", 1, 2.5},
    {"hls-fmp4-firstseek", "f.m3u8", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 82, "f0.m4s", 1, 0},
    {"hls-adts-firstapart", "r.m3u8", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 87, "r0.aac", 1, 2.5},
    {"hls-adts-firstseek", "r.m3u8", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 87, "r0.aac", 1, 0},
    {"hls-adts-apart", "r.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 87, "r1.aac", 4, 5},
    {"hls-adts-next", "r.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 87, "r2.aac", 1, 2.5},
    {"hls-mp3-firstapart", "m.m3u8", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 76, "m0.mp3", 1, 2.5},
    {"hls-mp3-firstseek", "m.m3u8", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 73, "m0.mp3", 1, 0},
    {"hls-mp3-apart", "m.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 76, "m1.mp3", 4, 5},
    {"hls-mp3-next", "m.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 76, "m2.mp3", 1, 2.5},
    {"hls-id3-firstapart", "i.m3u8", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 87, "i0.aac", 1, 2.5},
    {"hls-id3-firstseek", "i.m3u8", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 82, "i0.aac", 1, 0},
    {"hls-id3-apart", "i.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 87, "i1.aac", 4, 5},
    {"hls-id3-next", "i.m3u8", HOLD | TIMES, "ss", 2, GONE, AVERROR_EOF, 2, 87, "i2.aac", 1, 2.5},
    {"dash-firstapart", "d.mpd", HOLD | MAY_SKIP | TIMES, "s", 1, GONE, AVERROR_EOF, 2, 87, "chunk1.m4s", 1, 2.5},
    {"dash-firstseek", "d.mpd", HOLD | MAY_SKIP | MIDDLE | TIMES, "", 0, 0, AVERROR_EOF, 1, 87, "chunk1.m4s", 1, 0},
    {"hls-adts-cut", "r.m3u8", HOLD | TIMES, "", 0, 0, AVERROR_EOF, 1, 152, "r1.aac", 1, 0},
    {0},
};

static int fails;
#define CHECK(ok, ...) do { \
    int ok_ = (ok); \
    printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); \
    fflush(stdout); \
    fails += !ok_; \
} while (0)

static const char *port;

// The body of a request to the server, as a number.
static int ask(const char *path)
{
    char url[128];
    unsigned char buf[32] = "";
    AVIOContext *io = NULL;
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port, path);
    if (avio_open2(&io, url, AVIO_FLAG_READ, NULL, NULL) < 0)
        return -1;
    avio_read(io, buf, sizeof buf - 1);
    avio_closep(&io);
    return atoi((char *)buf);
}

static int asked(const char *file)
{
    char path[64];
    snprintf(path, sizeof path, "asked/%s", file);
    return ask(path);
}

// Interrupts from 200 ms after the first request for the refused segment.
static const char *abort_file;
static int64_t abort_at, abort_seen;
static int interrupt(void *ctx)
{
    static int inside;
    if (!abort_file || inside)
        return 0;
    if (!abort_at) {
        inside = 1;
        if (asked(abort_file) > 0)
            abort_at = av_gettime_relative() + 200000;
        inside = 0;
        return 0;
    }
    if (av_gettime_relative() < abort_at)
        return 0;
    if (!abort_seen)
        abort_seen = av_gettime_relative();
    return 1;
}

static double end_time = -1;

// The packets read: what is in them, and their time from the start of the file.
static struct packets {
    struct { uint32_t sum; int size; double at; } p[2000];
    int n;
} got, whole;

static void keep(struct packets *all, const AVFormatContext *fc, const AVPacket *pkt, int64_t t)
{
    if (all->n >= FF_ARRAY_ELEMS(all->p))
        return;
    all->p[all->n].sum = av_adler32_update(1, pkt->data, pkt->size);
    all->p[all->n].size = pkt->size;
    all->p[all->n++].at = (t - (fc->start_time == AV_NOPTS_VALUE ? 0 : fc->start_time)) / 1e6;
}

// The list tells where a segment starts: what was read is where it is in the
// file with nothing refused. To a frame for d.mpd, which has every fragment at
// 1 s, and for hls.m3u8: libavformat does not know how long the first packet of
// MPEG-TS lasts, and has those up to the next timestamp early by as much.
static void check_times(const char *name)
{
    AVFormatContext *fc = NULL;
    AVPacket *pkt = av_packet_alloc();
    char url[128];
    int found = 0, wrong = 0, back = 0;
    double worst = 0, most = strcmp(name, "d.mpd") && strcmp(name, "hls.m3u8") ? 0.002 : 0.027;

    ask("up");
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port, name);
    if (avformat_open_input(&fc, url, NULL, NULL) >= 0 && avformat_find_stream_info(fc, NULL) >= 0) {
        for (; av_read_frame(fc, pkt) >= 0; av_packet_unref(pkt))
            keep(&whole, fc, pkt, av_rescale_q(pkt->pts, fc->streams[pkt->stream_index]->time_base,
                                               AV_TIME_BASE_Q));
    }
    for (int i = 0; i < got.n; i++) {
        double off = INFINITY;
        for (int k = 0; k < whole.n; k++) {
            if (whole.p[k].sum == got.p[i].sum && whole.p[k].size == got.p[i].size &&
                fabs(got.p[i].at - whole.p[k].at) < fabs(off))
                off = got.p[i].at - whole.p[k].at;
        }
        if (isinf(off))
            continue;
        found++;
        if (fabs(off) > most && !wrong++)
            printf("the packet at %.3f s is %+.3f s from its place\n", got.p[i].at, off);
        if (fabs(off) > fabs(worst))
            worst = off;
    }
    CHECK(got.n && found >= got.n - 1, "%d of %d packets are of the file", found, got.n);
    CHECK(!wrong, "each at its time (%d are not, by %+.3f s at most)", wrong, worst);
    for (int k = 1; k < whole.n; k++)
        back += whole.p[k].at < whole.p[k - 1].at;
    CHECK(whole.n && whole.p[0].at < 0.05 && !back, "the whole file starts at 0 (%.3f s) and never "
          "goes back (%d times)", whole.p[0].at, back);
    av_packet_free(&pkt);
    avformat_close_input(&fc);
}

// Demuxes the file of m; returns what ended the open or the reading.
static int demux(const struct mode *m, int *packets, int *stops, int64_t *skipped)
{
    AVFormatContext *fc = avformat_alloc_context();
    AVDictionary *opts = NULL;
    char url[128];

    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port, m->url);
    if (m->flags & HOLD)
        av_dict_set(&opts, "mak_network_hold", "1", 0);
    if (m->flags & MAY_SKIP)
        av_dict_set(&opts, "mak_may_skip", "1", 0);
    if (m->flags & RETRIES)
        av_dict_set(&opts, "seg_max_retry", "4", 0);
    if (m->flags & ABORT) {
        abort_file = m->file;
        fc->interrupt_callback.callback = interrupt;
    }
    *packets = *stops = 0;
    *skipped = -1;
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    if (r >= 0 && (r = avformat_find_stream_info(fc, NULL)) < 0)
        avformat_close_input(&fc);
    if (r < 0)
        return r;
    av_opt_set_int(fc, "mak_may_skip", 0, AV_OPT_SEARCH_CHILDREN);

    if (m->flags & MIDDLE) {
        int64_t at = 2100000 + (fc->start_time == AV_NOPTS_VALUE ? 0 : fc->start_time);
        avformat_seek_file(fc, -1, INT64_MIN, at, at, 0);
    }

    AVPacket *pkt = av_packet_alloc();
    int64_t last = AV_NOPTS_VALUE;
    const char *does = m->does;
    for (;;) {
        int back = *does == 'B' && *packets >= 60;
        r = back || (m->flags & NO_END && *packets >= m->packets) ? AVERROR_EOF : av_read_frame(fc, pkt);
        if (r == AVERROR_EOF && *does == 'e') {
            does++;
            last = AV_NOPTS_VALUE;
            avformat_seek_file(fc, -1, INT64_MIN, 0, 0, 0);
            continue;
        }
        if (r < 0) {
            if ((r == AVERROR_EOF && !back) || r == AVERROR_EXIT)
                break;
            printf("stopped at %.3f s: %s\n", last / 1e6, av_err2str(r));
            if (!back) {
                (*stops)++;
                if (m->err)
                    CHECK(r == m->err, "the reading stops with that error");
                int again = av_read_frame(fc, pkt);
                CHECK(again == r, "and a read with no seek gives it again (%s)", av_err2str(again));
            }
            if (!*does)
                break;
            if (*does == 'u')
                ask("up");
            // As mpv, from a second before the end of what it has.
            int64_t ts = last == AV_NOPTS_VALUE ? 0 : FFMAX(last - 1000000, 0);
            av_opt_set_int(fc, "mak_read_on", *does != 'b' && !back, AV_OPT_SEARCH_CHILDREN);
            av_opt_set_int(fc, "mak_may_skip", *does++ == 's', AV_OPT_SEARCH_CHILDREN);
            r = avformat_seek_file(fc, -1, INT64_MIN, ts, ts, 0);
            av_opt_set_int(fc, "mak_may_skip", 0, AV_OPT_SEARCH_CHILDREN);
            if (r < 0)
                printf("the seek failed: %s\n", av_err2str(r));
            continue;
        }
        int64_t t = pkt->pts == AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        t = av_rescale_q(t, fc->streams[pkt->stream_index]->time_base, AV_TIME_BASE_Q);
        if (m->flags & TIMES)
            keep(&got, fc, pkt, t);
        // The packets the seek reads again count once.
        if (last == AV_NOPTS_VALUE || t > last + 1000) {
            // An MPEG-TS packet holds several frames.
            (*packets) += pkt->duration ? (int)(pkt->duration *
                av_q2d(fc->streams[pkt->stream_index]->time_base) * 44100 / 1024 + 0.5) : 1;
            last = t;
        }
        av_packet_unref(pkt);
    }
    end_time = (last - (fc->start_time == AV_NOPTS_VALUE ? 0 : fc->start_time)) / 1e6;
    av_packet_free(&pkt);
    av_opt_get_int(fc, "skipped_segments", AV_OPT_SEARCH_CHILDREN, skipped);
    avformat_close_input(&fc);
    return r;
}

// A live list with a refused segment: no wait, no stop.
static void live(void)
{
    AVFormatContext *fc = NULL;
    AVDictionary *opts = NULL;
    char url[128];
    int64_t skipped = -1;
    snprintf(url, sizeof url, "http://127.0.0.1:%s/live.m3u8", port);
    av_dict_set(&opts, "mak_network_hold", "1", 0);
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    AVPacket *pkt = av_packet_alloc();
    double at = -1;
    int64_t t0 = av_gettime_relative();
    // The muxer starts its clock at 1.4 s; l7.ts lasts to 9.4 s.
    while (r >= 0 && at < 10 && av_gettime_relative() - t0 < 15000000) {
        r = av_read_frame(fc, pkt);
        if (r >= 0)
            at = pkt->pts * av_q2d(fc->streams[pkt->stream_index]->time_base);
        av_packet_unref(pkt);
    }
    CHECK(r >= 0 && at >= 10, "the live list goes on past it (%.1f s, %s)", at,
          r < 0 ? av_err2str(r) : "read");
    av_opt_get_int(fc, "skipped_segments", AV_OPT_SEARCH_CHILDREN, &skipped);
    CHECK(skipped == 1, "skipped_segments 1 (%d)", (int)skipped);
    CHECK(asked("l7.ts") == 1, "one request for it (%d)", asked("l7.ts"));
    av_packet_free(&pkt);
    avformat_close_input(&fc);
}

// A live list, or its init section, refused for a while: it stops there, and
// goes on from where it was once that is back.
static void livelist(const char *list, int seek)
{
    AVFormatContext *fc = NULL;
    AVDictionary *opts = NULL;
    char url[128];
    int stops = 0, other = 0;
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port, list);
    av_dict_set(&opts, "mak_network_hold", "1", 0);
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    AVPacket *pkt = av_packet_alloc();
    double at = -1, before = -1, after = -1;
    int64_t t0 = av_gettime_relative();
    while (fc && (after < 0 || at < after + 1) && r != AVERROR_EOF &&
           av_gettime_relative() - t0 < 20000000) {
        r = av_read_frame(fc, pkt);
        if (r >= 0) {
            at = pkt->pts * av_q2d(fc->streams[pkt->stream_index]->time_base);
            if (stops && after < 0)
                after = at;
        } else {
            other += r != AVERROR_HTTP_NOT_FOUND;
            if (!stops++) {
                before = at;
                ask("up");
            }
            if (seek && avformat_seek_file(fc, -1, INT64_MIN, (before - 1) * 1000000, INT64_MAX, 0) < 0)
                other++;
        }
        av_packet_unref(pkt);
    }
    CHECK(stops >= 1 && !other, "stopped by the refusal alone (%d, %d others)", stops, other);
    CHECK(at >= after + 1 && after > 0, "it goes on once the list is back (%.1f s)", at);
    CHECK(after <= before + 0.1, "with nothing missing (%.2f s, then %.2f s)", before, after);
    av_packet_free(&pkt);
    avformat_close_input(&fc);
}

// The seek of mpv (demux_seek_lavf): a failed one again in the other direction.
static int mpv_seek(AVFormatContext *fc, double at)
{
    int64_t ts = at * AV_TIME_BASE + (fc->start_time == AV_NOPTS_VALUE ? 0 : fc->start_time);
    int r = av_seek_frame(fc, -1, ts, AVSEEK_FLAG_BACKWARD);
    return r < 0 ? av_seek_frame(fc, -1, ts, 0) : r;
}

static AVFormatContext *open_dash(const char *name)
{
    AVFormatContext *fc = NULL;
    AVDictionary *opts = NULL;
    char url[128];
    snprintf(url, sizeof url, "http://127.0.0.1:%s/%s", port, name);
    av_dict_set(&opts, "mak_network_hold", "1", 0);
    int r = avformat_open_input(&fc, url, NULL, &opts);
    av_dict_free(&opts);
    if (r < 0 || avformat_find_stream_info(fc, NULL) < 0) {
        CHECK(0, "%s opens", name);
        avformat_close_input(&fc);
    }
    return fc;
}

// The time of the packet, from the start of the file.
static double packet_time(const AVFormatContext *fc, const AVPacket *pkt)
{
    return pkt->pts * av_q2d(fc->streams[pkt->stream_index]->time_base) -
           (fc->start_time == AV_NOPTS_VALUE ? 0 : fc->start_time / 1e6);
}

// As mpv switches from track 1 to track 0: the discards, then a seek.
static void switched(int to_end)
{
    AVFormatContext *fc = open_dash("two.mpd");
    AVPacket *pkt = av_packet_alloc();
    int r, n[2] = {0}, had, now;
    double at = -1, first = -1;
    if (!fc)
        return;
    fc->streams[0]->discard = AVDISCARD_ALL;
    while ((r = av_read_frame(fc, pkt)) >= 0 && (to_end || at < 2.5)) {
        if (pkt->stream_index == 1)
            at = packet_time(fc, pkt);
        av_packet_unref(pkt);
    }
    av_packet_unref(pkt);
    CHECK(to_end ? r == AVERROR_EOF && at > 3.8 : at >= 2.5, "track 1 is read (%.2f s)", at);
    had = asked("two1_3.m4s");
    fc->streams[1]->discard = AVDISCARD_ALL;
    fc->streams[0]->discard = AVDISCARD_DEFAULT;
    r = mpv_seek(fc, to_end ? 0 : 2.1);
    CHECK(r >= 0, "the seek of the switch (%s)", r < 0 ? av_err2str(r) : "done");
    while ((r = av_read_frame(fc, pkt)) >= 0) {
        n[pkt->stream_index]++;
        at = packet_time(fc, pkt);
        if (first < 0)
            first = at;
        av_packet_unref(pkt);
    }
    CHECK(r == AVERROR_EOF && at > 3.8, "track 0 plays to its end (%.2f s, %s)", at, av_err2str(r));
    CHECK(first <= (to_end ? 0.1 : 2.1), "from where the switch was (%.2f s)", first);
    CHECK(n[0] && !n[1], "track 0 alone (%d packets, %d of track 1)", n[0], n[1]);
    now = asked("two1_3.m4s");
    CHECK(had >= 1 && now == had, "no more requests for track 1 (%d, then %d)", had, now);
    av_packet_free(&pkt);
    avformat_close_input(&fc);
}

static void seek_once(void)
{
    AVFormatContext *fc = open_dash("d.mpd");
    AVPacket *pkt = av_packet_alloc();
    if (!fc)
        return;
    mpv_seek(fc, 2.3);
    int r = av_read_frame(fc, pkt), n = asked("chunk3.m4s");
    CHECK(r == AVERROR_HTTP_SERVER_ERROR, "the read gives the error (%s)", av_err2str(r));
    CHECK(n == 1, "one request for it (%d)", n);
    av_packet_free(&pkt);
    avformat_close_input(&fc);
}

static int64_t quit_at;
static int quit(void *ctx)
{
    return quit_at && av_gettime_relative() > quit_at;
}

// libavformat seeks there by reading on, until an error. The caller interrupts
// from the start: between two packets, where no request is under way to fail.
static void live_seek(void)
{
    AVFormatContext *fc = avformat_alloc_context();
    char url[128];
    fc->interrupt_callback.callback = quit;
    snprintf(url, sizeof url, "http://127.0.0.1:%s/dyn.mpd", port);
    if (avformat_open_input(&fc, url, NULL, NULL) < 0) {
        CHECK(0, "dyn.mpd opens");
        return;
    }
    avformat_find_stream_info(fc, NULL);
    alarm(15);  // the seek never came back
    quit_at = av_gettime_relative() - 1;
    int r = mpv_seek(fc, 100);
    double late = (av_gettime_relative() - quit_at) / 1e6;
    CHECK(r < 0 && late < 1, "the seek ends with the interrupt (%.2f s after, %d)", late, r);
    avformat_close_input(&fc);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: segment_gone_test <mode> <port>\n");
        return 2;
    }
    port = argv[2];
    av_log_set_level(AV_LOG_WARNING);
    const struct mode *m = modes;
    while (m->name && strcmp(m->name, argv[1]))
        m++;
    if (!strcmp(argv[1], "hls-live")) {
        live();
    } else if (!strcmp(argv[1], "hls-livelist")) {
        livelist("live.m3u8", 0);
    } else if (!strcmp(argv[1], "hls-listgrown")) {
        livelist("live.m3u8", 1);
    } else if (!strcmp(argv[1], "hls-liveinit")) {
        livelist("livef.m3u8", 0);
    } else if (!strncmp(argv[1], "dash-switch", 11)) {
        switched(!strcmp(argv[1], "dash-switch-end"));
    } else if (!strcmp(argv[1], "dash-seekonce")) {
        seek_once();
    } else if (!strcmp(argv[1], "dash-liveseek")) {
        live_seek();
    } else if (!m->name) {
        fprintf(stderr, "no mode %s\n", argv[1]);
        return 2;
    } else {
        int packets, stops;
        int64_t skipped, t0 = av_gettime_relative();
        int r = demux(m, &packets, &stops, &skipped);
        int64_t t1 = av_gettime_relative();
        double took = (t1 - t0) / 1e6;
        int n = asked(m->file);
        CHECK(r == m->end, "it ends with %s (%s)", av_err2str(m->end), av_err2str(r));
        CHECK(stops == m->stops, "%d stops (%d)", m->stops, stops);
        CHECK(skipped == m->skipped, "skipped_segments %d (%d)", m->skipped, (int)skipped);
        CHECK(abs(packets - m->packets) <= 5, "%d frames (%d)", m->packets, packets);
        CHECK(n == m->asked, "%d requests for %s (%d)", m->asked, m->file, n);
        CHECK(took >= m->waits && took < m->waits + 1.5, "about %.1f s of waits (%.2f s)",
              m->waits, took);
        if (m->flags & ABORT)
            CHECK(abort_seen && t1 - abort_seen < 200000, "it ends at once (%.3f s)",
                  (t1 - abort_seen) / 1e6);
        if (r == AVERROR_EOF && !(m->flags & NO_TAIL) && packets >= 130 && packets <= 180)
            CHECK(end_time > 3.8 && end_time < 4.2, "the last frame is at 4 s (%.3f s)", end_time);
        if (m->flags & TIMES)
            check_times(m->url);
    }
    printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
    return fails != 0;
}
