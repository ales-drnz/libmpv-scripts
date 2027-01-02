#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Runs the native tests of the mpv patches. It downloads mpv, checks it
# against scripts/shared/_sources.sha256, applies the mpv patches as
# build_libmpv_linux.sh does (apply_mpv_patches_common, then
# patch_optional_audio_libs.py) and builds a debug libmpv with
# AddressSanitizer against the system FFmpeg. Then it runs:
#   - the C tests of this dir, linked with that libmpv, each mode in its own
#     process with the files of fixtures.sh and, for the modes that read
#     over HTTP, slow_http.py at the rate listed in CASES;
#   - the white-box tests, which include one patched source file of the
#     tree (unit), pristine ao_audiotrack.c with its patch (audiotrack) or
#     the ao_tizen.c that its patch adds (tizen, on the headers of
#     tizen_sim/) or the ao_ohaudio.c of its own (ohos, on the headers of
#     ohos_sim/); a tsan test is a unit test built with ThreadSanitizer,
#     which reports its data races;
#   - the tests of the patch scripts in verify/tests/patches, on pristine
#     mpv and FFmpeg (downloaded and checked the same way).
# A mode passes when its process exits 0: it printed RESULT PASS and
# AddressSanitizer and LeakSanitizer found nothing. Each mode has 120 s.
# The logs stay in <work dir>/runs.
#
# Needs gcc, meson, ninja, pkg-config, python3, curl, the ffmpeg command
# with the libopus, libmp3lame and libvorbis encoders, and the FFmpeg
# development files (mpv 0.42 wants libavcodec 60.31.102 or later), git, a
# C++ compiler, and SDL2's for ao=sdl, the pull output of gapless_tail_test
# (its dummy driver). mpv includes the libplacebo headers even with
# libplacebo optional and wants 7.387.0 or later, newer than any distribution
# ships with that FFmpeg: run.sh clones the tag, checks its commit against
# _sources.sha256 and builds it static, with the options of the release
# builds, into the work dir, and libmpv and the tests use that one.
# audiotrack_test needs jni.h from the NDK in ANDROID_NDK_HOME.
#
# The work dir is wiped first; --reuse keeps its downloads, build and
# fixtures, to rerun after editing a test. Arguments after the work dir pick
# tests, with an optional list of modes: prefetch_state_test:fail,stop.
# A mode of OPEN_DEFECTS runs only when it is named that way.
# Environment: MPV_TARBALL and FFMPEG_TARBALL name local copies of the
# tarballs (checked against the same pins), DISABLED_PATCHES leaves patches
# out as the build does (to see a test fail without its fix), JOBS sets the
# build jobs (default 4), CC the compiler of libmpv and the tests (gcc).
# UBSAN=1 also builds libmpv and the tests with the overflow checks of
# UndefinedBehaviorSanitizer (a signed integer overflow, a float out of the
# range of the integer it is cast to), which stop the test; a work dir keeps
# the setting it was built with.
# MEMCHECK=1 builds libmpv and the tests with no sanitizer and runs each mode
# under valgrind memcheck, which reports what AddressSanitizer does not see:
# a read of memory that was never written (a branch, an address or a system
# call that depends on it). memcheck.supp lists the reports of the system
# libraries that are left out. A mode fails with exit 99 on a report and has
# MEMCHECK_TIMEOUT seconds (1200), since valgrind runs it many times slower;
# the tsan tests, the tests of the patch scripts and the modes of
# MEMCHECK_SLOW are skipped. Use a work dir of its own. It needs valgrind
# and the debug symbols of the C library (libc6-dbg), and takes about half
# an hour.
# COVERAGE=1 also builds libmpv with gcov (-Db_coverage=true): each test
# adds its counts to the .gcda files of the build dir, which gcov reads after
# the run (verify/tests/coverage.sh). Use a work dir of its own.
# FFMPEG_PREFIX=<dir> links libmpv with the static FFmpeg of that prefix
# instead of the system's: the ffprefix of a network_test.sh work dir, which has
# the patches of the build. It runs the modes of PATCHED, which need them, or
# the ones named. Use a work dir of its own.
# SHARD=2/4 runs the second of four parts: every fourth mode, from the
# second. --list prints the modes a call would run, and builds nothing.
# LANES=3 runs three modes at a time (1 by default), and after them, one at a
# time, the ones of the tests that time something (lanes.sh). What is printed
# keeps the order of CASES, and each mode its own log.
# --reuse keeps the libmpv of the work dir while the patches and what builds
# them are the ones it was made from, and builds it again when they are not.
# The tests take about two minutes, most of it waiting on playback.
#
# Usage: bash verify/tests/native/run.sh [--reuse] <work dir> [test[:mode,...] ...]
#        bash verify/tests/native/run.sh --list [test[:mode,...] ...]

set -uo pipefail
# AddressSanitizer must come first in the library list.
unset LD_PRELOAD

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
# The leaks LeakSanitizer does not report (libraries the tests load).
export LSAN_OPTIONS="suppressions=$HERE/lsan.supp${LSAN_OPTIONS:+:$LSAN_OPTIONS}"
USAGE="usage: run.sh [--reuse] <work dir> [test[:mode,...] ...]"
REUSE=0 LIST=0
if [[ "${1:-}" == "--reuse" ]]; then REUSE=1; shift; fi
if [[ "${1:-}" == "--list" ]]; then LIST=1; shift; else WORK="${1:?$USAGE}"; shift; fi
SHARD="${SHARD:-1/1}"
if ! [[ "$SHARD" =~ ^([1-9][0-9]?)/([1-9][0-9]?)$ ]] || (( BASH_REMATCH[1] > BASH_REMATCH[2] )); then
  echo "SHARD is $SHARD, not N/M" >&2; exit 1
fi
PART="${BASH_REMATCH[1]}" PARTS="${BASH_REMATCH[2]}" TURN=0
# Whether the next mode is one of this part: called once for each.
my_turn() { (( TURN++ % PARTS == PART - 1 )); }
CC="${CC:-gcc}"; export CC
JOBS="${JOBS:-4}"
LANES="${LANES:-1}"
[[ "$LANES" =~ ^[1-9][0-9]?$ ]] || { echo "LANES is $LANES, not a number from 1" >&2; exit 1; }
WANT_DISABLED="${DISABLED_PATCHES:-}"
# Static libraries: meson asks for what they need too, and the inline assembly
# of FFmpeg links into a shared library with -Bsymbolic alone. SDL2 has no part
# in the tests that run there.
FFMPEG_PREFIX="${FFMPEG_PREFIX:-}" LINK=() SDL=enabled
if [[ -n "$FFMPEG_PREFIX" ]]; then
  FFMPEG_PREFIX="$(cd "$FFMPEG_PREFIX" && pwd)" || exit 1
  export PKG_CONFIG_PATH="$FFMPEG_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
  export PKG_CONFIG="pkg-config --static"
  LINK=(-Wl,-Bsymbolic) SDL=disabled
fi
# Not the whole of -fsanitize=undefined: upstream mpv is not clean under it,
# and these two are the classes the analysis code can hit on a hostile file.
SAN=()
if [[ "${UBSAN:-0}" == 1 ]]; then
  SAN=(-fsanitize=signed-integer-overflow,float-cast-overflow -fno-sanitize-recover=all)
fi
COVER=() COVER_CC=()
if [[ "${COVERAGE:-0}" == 1 ]]; then
  # The tests that link objects of mpv link the gcov runtime too.
  COVER=(-Db_coverage=true) COVER_CC=(--coverage)
  SAN_TAG="${SAN[*]}${SAN[0]:+ }coverage"
fi
# AddressSanitizer and valgrind do not run together.
MEMCHECK="${MEMCHECK:-0}"
ASAN=(-fsanitize=address) BSAN=address TIME=120 VG=()
if [[ "$MEMCHECK" == 1 ]]; then
  [[ "${UBSAN:-0}" == 1 ]] && { echo "MEMCHECK=1 and UBSAN=1 do not go together" >&2; exit 1; }
  command -v valgrind > /dev/null || { echo "MEMCHECK=1 needs valgrind" >&2; exit 1; }
  ASAN=() BSAN=none TIME="${MEMCHECK_TIMEOUT:-1200}"
  # The ceilings of the waits grow with it (the time rule of mpv_test.h).
  export MAK_TIME_SCALE=10
  SAN_TAG="memcheck"
  # No leak check: LeakSanitizer does that in the default run. The origins
  # name the allocation or the stack frame the unwritten bytes come from.
  # nouserintercepts: a malloc(), calloc() or posix_memalign() that a test
  # defines stays in the way of the libraries' calls (real_alloc.h); without
  # it valgrind sends them straight to its own allocator.
  VG=(valgrind --tool=memcheck --error-exitcode=99 --track-origins=yes --read-var-info=no
      --num-callers=30 --leak-check=no --fair-sched=yes --gen-suppressions=all -q
      --soname-synonyms=somalloc=nouserintercepts
      "--suppressions=$HERE/memcheck.supp")
fi

# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_helpers.sh"
# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_versions.sh"
# shellcheck source=lanes.sh
source "$HERE/lanes.sh"
# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_audio_only.sh"
# Only what the caller asked for is left out, not a local Settings override.
DISABLED_PATCHES="$WANT_DISABLED"

# <kind> <test> <fixtures> <HTTP bytes per second[:cut[:option,...]]> <modes...>
#   lib: linked with libmpv; unit: includes a patched source file;
#   audiotrack: includes pristine ao_audiotrack.c with its patch.
#   tizen: includes ao_tizen.c, added to pristine mpv by its patch.
#   ohos: includes ao_ohaudio.c, added to pristine mpv by its patch.
#   tsan: a unit test built with ThreadSanitizer instead of AddressSanitizer.
#   fixtures: a dir of fixtures.sh, "-" for none; HTTP "-": no server.
#   The cut and the options go to slow_http.py, which lists them.
CASES=(
  "lib prefetch_hook_test prefetch - stall transition rewrite props clear stop destroy noclient repeat"
  "lib prefetch_guard_test prefetch - two"
  "lib prefetch_params_test prefetch - differ only-b same none hint hintdiffer"
  "lib prefetch_start_test prefetch 38400 seek both end"
  "lib prefetch_start_test prefetch 38400::norange noseek late far leave"
  "lib prefetch_state_test prefetch - fail stop failstop hookfail"
  "lib prefetch_state_test prefetch 2000 httpstop"
  "lib prefetch_queue_test prefetch - insert remove last back failed keep held reopen"
  "lib prefetch_queue_test prefetch 2000 opening reopening"
  "lib analysis_channels_test analysis - opus16 opus16wave opus16loud sm smloud ms"
  "lib analysis_channels_test analysis 4000000 opus16http opus16httpwave"
  "lib analysis_track_test analysis - mka1 mka2 m4a2 ext"
  "lib analysis_track_test analysis 1000000 http2 httpseek"
  "lib analysis_fd_test analysis - fd fdclose reuse late lateoff two nine pipe"
  "lib fd_offset_test playback - two"
  "lib analysis_close_test analysis 600000 stop feedstop readystop loudoff loudkeep probe"
  "lib analysis_worker_test analysis - fail"
  "lib analysis_drc_test analysis - file option"
  "lib analysis_drc_test analysis 2000000 http"
  "lib track_reader_test hostile - changed"
  "lib track_reader_test reader - wav flac mp3 mp3low mp3mp4 alac wavpack tta aac aaccut ac3 opus vorbis wma flacmka mp3cat oggcat flacms mp3joint broken brokenbare inexact inexactcat inexactcut commands stop destroy core two measure measureaac measurecat bins binsaac entry entrygone"
  "lib track_reader_test reader 40000000:0:key entryhttp entrylist"
  "unit track_levels_test - - chunks full quiet empty"
  "lib track_reader_test reader 40000000 http inexactnet"
  "lib track_reader_test reader 400000 inexactfile"
  "lib track_reader_test reader 60000 cancel loading"
  "lib track_cache_test download 100000 hlsaac hlsmp3 hlsfmp4 dashaac dashopus hlsaway hlsjump nexthls nexthlsdrop nexthlsstart wavehls wavedash"
  "lib track_cache_test download 400000::wait=hlsflac0.m4s:70000 hlsnear"
  "lib track_cache_test download 400000::wait=hlsflac0.m4s:160000 hlsover"
  "lib track_cache_test download 100000::page=hlsaac5.ts hlspage"
  "lib track_cache_test download 100000::chunked hint nexthint nextradio"
  "lib track_cache_test download 400000 hlsflac"
  "lib track_cache_test download 200000::missing=hlsaac5.ts wavelost"
  "lib track_cache_test download 100000::restarted hlsrestart"
  "lib track_cache_test download 600000 flac wavpack alac measure bins far away awaymeasure back idle dropped stop next nextdrop nextstart"
  "lib track_cache_test download 200000 aac faststart adts opus vorbis measureaac backaac nextaac"
  "lib track_cache_test download 100000 mp3"
  "lib track_cache_test download 600000::norange norange gone slides idlewait"
  "lib track_cache_test download 200000::norange norangeaac norangeadts"
  "lib track_cache_test download 600000:900000:resume drop"
  "lib live_samples_test download 250000::chunked mp3 adts opus latemp3 lateadts slipmp3 slipadts seekadts measure changed"
  "lib live_samples_test download 2000000::chunked flac lateflac"
  "lib live_samples_test download 400000::live=livejump.m3u8 jump"
  "lib two_cores_test analysis - tap filter flags scan stop close"
  "lib analysis_reload_test analysis - same loop other loudon track ext fd rewrite hookurl hookrewrite"
  "lib duration_estimated_test analysis - est aac exact none observe"
  "lib source_live_test analysis - none file"
  "lib source_live_test analysis 60000::chunked radio hinted observe"
  "lib source_live_test analysis 600000::norange length"
  "lib source_live_test readerror 2000000 vod"
  "lib source_live_test readerror 2000000::live=hls.m3u8 air"
  "lib source_live_test readerror 2000000::restarted event"
  "lib analysis_oom_test analysis - start"
  "lib analysis_exit_test analysis - exit"
  "lib analysis_hostile_test analysis - loudpart longloud rate nan"
  "lib analysis_midchange_test hostile - flac flacwave flacloud"
  "lib analysis_midchange_test hostile 2000000 http"
  "lib analysis_declared_test hostile - short long longwav huge"
  "lib analysis_declared_test hostile 2000000 shorthttp longhttp hugehttp"
  "lib analysis_start_test analysis - ts late ogg oggshort"
  "lib analysis_start_test analysis 2000000 http"
  "lib analysis_tail_test analysis 2000000 over"
  "lib analysis_tail_test analysis 2000000:400000 overcut"
  "lib analysis_end_test hostile - under underflac tail tagged"
  "lib analysis_end_test hostile 2000000 underhttp underflachttp understarthttp underflacstarthttp tailhttp tailstarthttp taggedstarthttp drainwma drainopus"
  "lib analysis_end_test hostile 2000000::nolength unsized"
  "lib analysis_radio_test analysis 60000::chunked late latehint lateloud"
  "lib analysis_radio_test analysis 2000000::chunked cached"
  "lib analysis_feed_test analysis 600000 grow ahead hyst"
  "lib analysis_hint_test analysis 60000::chunked exact short long none full nocache forced forcednone huge"
  "lib analysis_hint_test analysis 60000:165000:chunked cut"
  "lib analysis_hint_test analysis 600000 range"
  "lib analysis_hint_test analysis 600000::norange known estimate"
  "lib loudness_ebu_test ebu - tone gate surround rate peak lra"
  "lib loudness_ebu_test ebu 20000000 tonehttp gatehttp surroundhttp ratehttp peakhttp lrahttp"
  "unit loudness_lock_test - - run"
  "unit webio_log_test - - run"
  "unit wave_fold_test - - tail far roll"
  "unit wave_roll_test - - evict lead cap stale"
  "unit feed_queue_test - - cutlate cutstop stop eof"
  "lib ao_close_test prefetch - play pause eof direct silence stop nogapless"
  "audiotrack audiotrack_test - - underrun silence dead pause seek ac3 eac3"
  "tizen ao_tizen_test - - play pause seek underrun delay race seekrace seeklag refuse fast slow dead noresume short busy clock format"
  "ohos ao_ohaudio_test - - play pause seek seekrace delay resume keep route fast slow interrupt stop shared error dead nostart release clock stale format"
  "lib pcm_tap_test playback - ch up rate idle"
  "lib gapless_tail_test playback - paused pausednext park gyes last idle nogapless realtime pull tap start failed failedstop failedpause failedload failedquit skip startpos"
  "lib gapless_chain_test playback - none lowpass equalizer alimiter afir two fail prefetch dynaudnorm last rate stop timepos"
  "lib gapless_range_test playback - none lowpass equalizer alimiter afir two superequalizer skipped ahead past prefetch fail short block round last endset endback endclear speed abloop loopfile keepopen seek timepos fadeout fadein enable rate fadecut added"
  "lib exclusive_output_test playback - property observe"
  "lib soft_volume_test playback - u8 s16 s24 full clip"
  "lib position_test playback - pause resume abloop loopfile speed speedpitch"
  "lib effect_time_test playback - rate24 rate96 tempo05 tempo2 chain kit graph speed plain command change next exact after branches tap told"
  "lib start_preroll_test playback - mp3 low adts opus flac m4a seek echo cue playing playing-echo cached"
  "lib af_switch_test playback - control off offlatency onlatency change format preset apad aecho"
  "lib keep_open_park_test playback - pause park nopause stop unload afterend seekend position"
  "unit pcm_tap_idle_test - - idle slow pause quiet busy alloc nan"
  "unit tap_ring_test - - grow free flip rearm race nan stale"
  "tsan tap_tsan_test - - rearm race"
  "unit pull_pause_tail_test - - hold mid reset"
  "lib pcm_loop_test playback - file late ab next abnext off afdrop"
  "lib end_wakeup_test readerror - end length"
  "lib chapter_list_test playback - meta index observe kit same"
  "lib playlist_no_current_test playback - prev next playing"
  "lib seek_while_loading_test playback - abs rel percent start startabs relpct none idle"
  "lib af_command_args_test playback - prop seek track extern reload next keep rollback order fail labels bridge gprop gseek gtrack gnext gkeep gforget gpending"
  "lib read_error_test readerror 2000000:233000:drop cutlist"
  "lib read_error_test readerror 2000000:233000:down cutpark"
  "lib read_error_test readerror 2000000:233000:norange norange"
  "lib read_error_test readerror 2000000 whole vbr"
  "lib read_error_test readerror 2000000:233000:resume resume"
  "lib read_error_test readerror 2000000:311000:drop seekback"
  "lib read_error_test readerror 2000000:311000:outage retry retryback retrynocache retrybacknocache"
  "lib read_error_test readerror 2000000:43500:outage retrymp3"
  "lib read_error_test readerror 2000000:307000:outage retrymka retrybackmka"
  "lib read_error_test readerror 2000000:30750:outage retrywebm retrybackwebm retrycues retrybackcues"
  "lib read_error_test readerror - times"
  "lib read_error_test readerror 2000000::missing=seg2.ts hls"
  "lib open_error_test readerror - refused dns missing notaudio corrupt denied"
  "lib open_error_test readerror 2000000::outagefrom=closed.flac closed"
  "lib open_error_test readerror 2000000:3000:outage probecut"
  "lib network_hold_test readerror 2000000:311000:outage,s404=s404.flac hold retry loop content off adopt unhold analysis"
  "lib network_hold_test readerror 2000000:311000:outage,hang slowretry"
  "lib network_hold_test readerror - demuxerr segments"
  "lib network_hold_test readerror 2000000 demuxerrhttp"
  "lib network_hold_test readerror - open prev unresolved"
  "lib network_hold_test readerror 2000000::s403=s403.flac,s500=s500.flac prevblocked prevserver"
  "lib network_hold_test readerror 400000:800001:cutfrom=300000,drop joined"
  "lib network_hold_test readerror 300000::seekfail seekfail"
  "lib network_hold_test readerror 100000::seekfail seekmp4"
  "lib network_hold_test readerror 2000000:40000:outage,nolength live"
  "lib network_hold_test readerror 2000000:40000:outage gapless"
  "lib network_hold_test readerror 2000000:311000:refuse=404 gone"
  "lib network_hold_test readerror 2000000:311000:refuse=400 gone400"
  "lib network_hold_test readerror 2000000:311000:refuse=416 refused"
  "lib network_hold_test readerror 2000000:311000:refuse=403 blocked"
  "lib network_hold_test readerror 2000000:311000:refuse=503,retryafter=9 busy"
  "lib source_gone_test readerror 2000000::deny=404:seg2.ts,denytimes=1 once"
  "lib source_gone_test readerror 2000000::deny=404:chunk3.m4s,denytimes=1 oncedash"
  "lib source_gone_test readerror 2000000::deny=404:seg2.ts skip start seek stop quit off"
  "lib source_gone_test readerror 2000000::deny=404:chunk3.m4s skipdash samplesdash startdash seekdash stopdash quitdash offdash"
  "lib source_gone_test readerror 2000000::deny=404:seg[23].ts next"
  "lib source_gone_test readerror 2000000::deny=404:chunk[23].m4s nextdash"
  "lib source_gone_test readerror 2000000::deny=404:seg[13].ts near"
  "lib source_gone_test readerror 2000000::deny=404:seg1.ts soon"
  "lib source_gone_test readerror 2000000::deny=404:chunk2.m4s soondash"
  "lib source_gone_test readerror 2000000::deny=404:seg3.ts samples"
  "lib source_gone_test readerror 2000000::deny=404:adts3.aac samplesadts"
  "lib source_gone_test readerror 2000000::deny=404:mp32.mp3 samplesmp3"
  "lib source_gone_test readerror 2000000::deny=404:adts0.aac samplesfirstadts firstadts"
  "lib source_gone_test readerror 2000000::deny=404:mp30.mp3 samplesfirstmp3 firstmp3"
  "lib source_gone_test readerror 2000000::deny=404:jump2.ts jump"
  "lib source_gone_test readerror 2000000::deny=404:seg0.ts first samplesfirst newurl"
  "lib source_gone_test readerror 2000000::deny=404:chunk1.m4s firstdash samplesfirstdash newurldash"
  "lib source_gone_test readerror 2000000::deny=404:seg.* dead"
  "lib source_gone_test readerror 2000000::deny=404:chunk.* deaddash"
  "lib source_gone_test readerror 2000000::outagefrom=seg2.ts,deny=400:seg2.ts,denyup back"
  "lib source_gone_test readerror 2000000::outagefrom=chunk3.m4s,deny=400:chunk3.m4s,denyup backdash"
  "lib source_gone_test readerror 2000000::deny=404:hls.m3u8 manifest"
  "lib source_gone_test readerror 2000000::deny=404:d.mpd manifestdash"
  "lib source_gone_test readerror 2000000 list"
  "lib source_gone_test readerror 2000000::restarted,deny=404:event.m3u8,denyafter=1 growing"
  "lib source_gone_test readerror 2000000::restarted,deny=503:event.m3u8,denyafter=1 growing503"
  "lib source_gone_test readerror 2000000::restarted,deny=page:event.m3u8,denyafter=1 growingpage"
  "lib source_gone_test readerror 2000000::restarted,deny=page:dyn.mpd,denyafter=3 growingpagedash"
  "lib source_gone_test readerror 2000000::live=livef.m3u8,deny=404:linit.mp4,denyafter=3 liveinit"
  "lib source_gone_test readerror 2000000::restarted,deny=404:dyn.mpd,denyafter=3 growingdash"
  "lib source_gone_test readerror 2000000:311000:refuse=401 login loginurl"
  "lib source_gone_test readerror 2000000:311000:refuse=410 file410"
  "lib source_gone_test readerror 2000000:311000:outage,deny=404:n.flac,denyup backfile"
  "lib analysis_gone_test readerror 2000000::deny=404:seg2.ts gone late off"
  "lib analysis_gone_test readerror 2000000::deny=404:chunk3.m4s gonedash latedash offdash"
  "lib analysis_gone_test readerror 2000000::deny=404:adts2.aac goneadts offadts"
  "lib analysis_gone_test readerror 2000000::deny=404:mp32.mp3 gonemp3 offmp3"
  "lib analysis_gone_test readerror 2000000 gap gapadts"
  "lib analysis_gone_test readerror 2000000::deny=404:seg0.ts first"
  "lib analysis_gone_test readerror 2000000::deny=404:adts0.aac firstadts"
  "lib analysis_gone_test readerror 2000000::deny=404:mp30.mp3 firstmp3"
  "lib analysis_gone_test readerror 2000000::deny=404:chunk1.m4s firstdash"
  "lib analysis_gone_test readerror 2000000::deny=404:seg2.ts,denytimes=4 back"
  "lib analysis_gone_test readerror 2000000::deny=404:chunk3.m4s,denytimes=4 backdash"
  "lib analysis_gone_test readerror 2000000::deny=403:seg2.ts,denytimes=1 blocked paused"
  "lib analysis_gone_test readerror 2000000::deny=403:chunk3.m4s,denytimes=1 blockeddash pauseddash"
  "lib analysis_gone_test readerror 2000000:311000:refuse=410 file"
  "lib analysis_gone_test readerror 2000000:311000:refuse=403 file403 next"
  "lib analysis_gone_test readerror 2000000:311000:refuse=503 file503"
  "lib analysis_gone_test readerror 2000000:311000:outage filedown"
  "lib analysis_gone_test readerror 2000000:311000:outage,resume filepause fileplay"
  "lib analysis_gone_test readerror 2000000:311000:outage,norange oncepause oncenext"
  "lib open_error_test readerror 2000000::s429=s429.flac,s404=s404.flac,s401=s401.flac,s403=s403.flac,s500=s500.flac,s503=s503.flac,page=page.flac s429 s404 s401 s403 page s500 s503 corrupthttp nostreams unsupported"
)
# <test> <mode> <reason>: modes that fail on a defect of the patches still
# open. They are left out, as skipped with the reason, unless the mode is
# named on the command line (wave_roll_test:stale). A fix of the defect
# removes the row.
OPEN_DEFECTS=()
# The libmpv here links the system FFmpeg. FFmpeg 9.1 (libavformat 63.16)
# times the first page of a Vorbis Ogg stream from zero when its granules
# start later: gaplate.ogg reads 0 to 1 s then jumps to 101 s, and the
# waveform stops at 346 of 2000 bins. The build pins 9.0.3, which reads it
# right, and FFmpeg master reads it right again (ogg/demuxer/vorbis.c).
if [[ "$(pkg-config --modversion libavformat 2>/dev/null)" == 63.16.* ]]; then
  OPEN_DEFECTS+=("analysis_start_test ogg the system FFmpeg 9.1 times the first Vorbis page of gaplate.ogg from zero")
fi
# <test> <modes...>: the modes that need the FFmpeg of the build, skipped on the
# system's unless named, and the ones a run with FFMPEG_PREFIX picks. One with
# a + runs on both.
PATCHED=(
  # A refused segment or list: patch_ffmpeg_segment_skips.py and
  # patch_ffmpeg_open_errors.py.
  "source_gone_test once oncedash skip skipdash next nextdash near soon soondash samples samplesdash samplesadts samplesmp3 samplesfirst samplesfirstdash samplesfirstadts samplesfirstmp3 jump start startdash first firstdash firstadts firstmp3 newurl newurldash dead deaddash back backdash seek seekdash stop stopdash quit quitdash off offdash growing growingdash growing503 growingpage growingpagedash liveinit login loginurl file410 +manifest +manifestdash +list +backfile"
  "analysis_gone_test gone gonedash goneadts gonemp3 late latedash off offdash offadts offmp3 gap gapadts first firstdash firstadts firstmp3 back backdash blocked blockeddash paused pauseddash file file403 file503 +filedown +filepause +fileplay +oncepause next +oncenext"
  # An EVENT playlist that a server still adds to says so: mak_growing.
  "source_live_test event"
  # It goes on from a second before the end of the cache, before the start of
  # the file: FFmpeg 6.1 (Ubuntu 24.04) refuses that seek, and reads on from
  # where it was.
  "track_cache_test hlsnear"
  # alimiter gives what it holds without latency=1:
  # patch_ffmpeg_alimiter_drain.py.
  "af_switch_test off"
)
lavf="$(pkg-config --modversion libavformat 2>/dev/null || echo 0)"
# older <version>: the system FFmpeg has an older libavformat, or this is the
# run on the FFmpeg of the build.
older() { [[ -n "$FFMPEG_PREFIX" || "$(printf '%s\n' "$lavf" "$1" | sort -V | head -1)" != "$1" ]]; }
# A live AAC cut and read again needs the http.c and the ADTS demuxer of
# FFmpeg 9.1 (libavformat 63.16), which the build has through
# patch_ffmpeg_http_read_errors.py V6 and its own 9.0.3: 6.1 (Ubuntu 24.04)
# finds the ADTS frame at the cut corrupt again once the read goes on, and the
# file is held for good.
older 63.16 && PATCHED+=("network_hold_test live")
# MPEG-TS packets with no program in them: avformat_find_stream_info() of an
# FFmpeg older than 9.0 does not fail on them, so there is no error to carry.
older 63.1 && PATCHED+=("open_error_test nostreams")
# <test> <mode> <reason>: modes that MEMCHECK=1 leaves out, as skipped with
# the reason, unless the mode is named on the command line: a mode that
# valgrind cannot run at all. A check of a real-time pace is left out by
# the test itself (mt_real_time of mpv_test.h), and its mode runs.
MEMCHECK_SLOW=()
# <test> <arguments>: {mpv} pristine mpv, {ffmpeg} pristine FFmpeg, {src}
# and {build} the patched tree and its build. The work dir comes last.
PATCH_TESTS=(
  "prefetch_patch_test {mpv}"
  "property_seam_patch_test {mpv}"
  "scan_before_loaded_patch_test {mpv}"
  "end_file_layout_test {src}"
  "read_error_guard_test {src}"
  "ios_audio_stubs_patch_test {mpv}"
  "audiotrack_patch_test {mpv} {src} {build}"
  "apply_order_test {mpv}"
  "libsmb2_patch_test {ffmpeg}"
  "embed_cacert_patch_test {ffmpeg}"
  "filter_bounds_anchor_test {ffmpeg}"
  "winsock_poll_patch_test {ffmpeg}"
  "hls_keepalive_patch_test {ffmpeg}"
  "advanced_editlist_patch_test {ffmpeg}"
  "dash_keepalive_patch_test {ffmpeg}"
  "webio_patch_test {ffmpeg}"
  "ffmpeg_size_patch_test {ffmpeg}"
  "read_error_patch_test {ffmpeg}"
  "anchor_corrupt_test {mpv} {ffmpeg}"
)
AUDIOTRACK_PATCH="$ROOT/patches/mpv/android/patch_audiotrack.py"
TIZEN_PATCH="$ROOT/patches/mpv/tizen/patch_ao_tizen.py"
OHOS_PATCH="$ROOT/patches/mpv/ohos/patch_ao_ohaudio.py"

# Test selection: test name -> its modes ("" for all).
declare -A SEL=()
for a in "$@"; do
  m=""; [[ "$a" == *:* ]] && m="${a#*:}"
  SEL["${a%%:*}"]="${m//,/ }"
done
if [[ -n "$FFMPEG_PREFIX" ]] && (( ! ${#SEL[@]} )); then
  for p in "${PATCHED[@]}"; do m="${p#* }"; SEL["${p%% *}"]="${m//+/}"; done
fi
picked() { (( ${#SEL[@]} == 0 )) || [[ -v "SEL[$1]" ]]; }
# picked_modes <test> <modes...>: the listed modes the selection keeps.
picked_modes() {
  local t="$1"; shift
  if (( ${#SEL[@]} == 0 )) || [[ -z "${SEL[$t]}" ]]; then echo "$*"; return; fi
  local m out=()
  for m in "$@"; do [[ " ${SEL[$t]} " == *" $m "* ]] && out+=("$m"); done
  echo "${out[*]}"
}

# left_out <test> <mode>: prints the reason and returns 0 when the mode
# is in OPEN_DEFECTS, in PATCHED without a + on the system FFmpeg, or in MEMCHECK_SLOW in a MEMCHECK=1 run, and the
# command line does not name it.
left_out() {
  local d dt dm why
  [[ " ${SEL[$1]:-} " == *" $2 "* ]] && return 1
  if [[ "$MEMCHECK" == 1 ]]; then
    for d in "${MEMCHECK_SLOW[@]}"; do
      read -r dt dm why <<< "$d"
      if [[ "$dt" == "$1" && "$dm" == "$2" ]]; then echo "too slow under valgrind, $why"; return 0; fi
    done
  fi
  for d in "${OPEN_DEFECTS[@]}"; do
    read -r dt dm why <<< "$d"
    if [[ "$dt" == "$1" && "$dm" == "$2" ]]; then echo "open defect, $why"; return 0; fi
  done
  for d in "${PATCHED[@]}"; do
    if [[ -z "$FFMPEG_PREFIX" && "${d%% *}" == "$1" && " $d " == *" $2 "* ]]; then
      echo "it needs the patched FFmpeg, and runs with FFMPEG_PREFIX"; return 0
    fi
  done
  return 1
}

if (( LIST )); then
  for c in "${CASES[@]}"; do
    read -r kind t fx http listed <<< "$c"
    picked "$t" || continue
    # shellcheck disable=SC2086
    for m in $(picked_modes "$t" $listed); do my_turn && echo "$t $m"; done
  done
  for p in "${PATCH_TESTS[@]}"; do
    picked "${p%% *}" && my_turn && echo "${p%% *}"
  done
  exit 0
fi

NEED_BUILD=0 NEED_FX=0 NEED_FFMPEG=0
for c in "${CASES[@]}"; do
  read -r kind t fx _ <<< "$c"
  picked "$t" || continue
  NEED_BUILD=1
  [[ "$fx" != "-" ]] && NEED_FX=1
done
for p in "${PATCH_TESTS[@]}"; do
  picked "${p%% *}" || continue
  [[ "$p" == *"{build}"* ]] && NEED_BUILD=1
  [[ "$p" == *"{ffmpeg}"* ]] && NEED_FFMPEG=1
done
[[ "$MEMCHECK" == 1 ]] && NEED_FFMPEG=0

(( REUSE )) || rm -rf "$WORK"
mkdir -p "$WORK/logs"
WORK="$(cd "$WORK" && pwd)"
RUNS="$WORK/runs" BIN="$WORK/bin" FX="$WORK/fixtures"
SRC="$WORK/src" BLD="$WORK/build"
rm -rf "$RUNS"; mkdir -p "$RUNS" "$BIN"
# What libmpv is made from: the patches, the scripts that apply them and the
# ones left out.
recipe() {
  { (cd "$ROOT" && find patches scripts/shared -type f ! -name '*.pyc' -print0 | LC_ALL=C sort -z | xargs -0 sha256sum)
    [[ -z "$FFMPEG_PREFIX" ]] || sha256sum "$FFMPEG_PREFIX"/lib/*.a
    echo "$DISABLED_PATCHES"; } | sha256sum | cut -d' ' -f1
}
if [[ -f "$BLD/libmpv.so" && "$(cat "$WORK/recipe" 2> /dev/null)" != "$(recipe)" ]]; then
  echo "The patches changed since $WORK was built: libmpv is built again."
  rm -f "$BLD/libmpv.so"
fi
if [[ -f "$BLD/libmpv.so" && "$(cat "$WORK/san" 2> /dev/null)" != "${SAN_TAG:-${SAN[*]}}" ]]; then
  die "$WORK was built with other sanitizers (UBSAN, MEMCHECK): run without --reuse"
fi

# fetch <url> <local copy or ""> <dest dir> [path...]: the tarball, checked
# against its pin, extracted to <dest dir> (only the given paths of its top
# dir when there are some).
fetch() {
  local url="$1" copy="$2" dest="$3"; shift 3
  local tarball top p members=()
  tarball="$dest.tar.gz"
  [[ -s "$tarball" || -z "$copy" ]] || cp "$copy" "$tarball"
  download "$url" "$tarball" || exit 1
  [[ -d "$dest" ]] && return
  top="$(tar -tzf "$tarball" | head -1)"; top="${top%%/*}"
  for p in "$@"; do members+=("$top/$p"); done
  rm -rf "$dest.tmp"; mkdir -p "$dest.tmp"
  tar -xzf "$tarball" --strip-components=1 -C "$dest.tmp" "${members[@]}" || die "cannot extract $tarball"
  mv "$dest.tmp" "$dest"
}

fetch "https://github.com/mpv-player/mpv/archive/refs/tags/v${MPV_VERSION}.tar.gz" \
  "${MPV_TARBALL:-}" "$WORK/mpv"
if (( NEED_FFMPEG )); then
  fetch "https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.gz" "${FFMPEG_TARBALL:-}" \
    "$WORK/ffmpeg" configure libavcodec libavformat libavfilter libavutil
fi

echo "mpv $MPV_VERSION, libavcodec $(pkg-config --modversion libavcodec 2>/dev/null || echo '?')," \
  "$("$CC" --version | head -1), meson $(meson --version 2>/dev/null || echo '?')"
[[ -n "$DISABLED_PATCHES" ]] && echo "disabled patches: $DISABLED_PATCHES"

# libplacebo, static, with the options of cross_build_libplacebo and its
# automatic dependencies off, so that what the host has installed does not
# change it. Kept by --reuse. A system libplacebo stays out: its pkg-config
# file comes after this one, and the tests take its headers from here.
LP_VERSION="${LIBPLACEBO_VERSION:-7.387.0}"
LP_SRC="$WORK/libplacebo" LP_PREFIX="$WORK/libplacebo-prefix"
build_libplacebo() {
  [[ "$(cat "$LP_PREFIX/version" 2> /dev/null)" == "$LP_VERSION" ]] && return 0
  log "Building libplacebo $LP_VERSION"
  rm -rf "$LP_PREFIX" "$WORK/libplacebo-build"
  ( set -e
    download_git "https://code.videolan.org/videolan/libplacebo.git" "$LP_SRC" "v$LP_VERSION"
    git -C "$LP_SRC" submodule update --init --recursive
    meson setup "$WORK/libplacebo-build" "$LP_SRC" --prefix="$LP_PREFIX" --libdir=lib \
      --buildtype=release --default-library=static -Dvulkan=disabled -Dshaderc=disabled \
      -Dglslang=disabled -Dopengl=disabled -Dd3d11=disabled -Ddemos=false -Dtests=false \
      -Dlcms=disabled -Dlibdovi=disabled -Dunwind=disabled -Dxxhash=disabled
    ninja -C "$WORK/libplacebo-build" -j"$JOBS" install
  ) > "$WORK/logs/libplacebo.log" 2>&1
  (( $? == 0 )) || { tail -30 "$WORK/logs/libplacebo.log"; die "the libplacebo build failed"; }
  echo "$LP_VERSION" > "$LP_PREFIX/version"
}
if (( NEED_BUILD )); then
  build_libplacebo
  export PKG_CONFIG_PATH="$LP_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
  echo "libplacebo $(pkg-config --modversion libplacebo)"
fi

if (( NEED_BUILD )) && [[ ! -f "$BLD/libmpv.so" || $REUSE == 0 ]]; then
  log "Patching and building mpv $MPV_VERSION with ${ASAN[0]:+AddressSanitizer}${VG[0]:+no sanitizer, for valgrind}"
  rm -rf "$SRC" "$BLD"
  cp -a "$WORK/mpv" "$SRC"
  # Not on the left of ||: bash ignores set -e there, also inside the
  # subshell, and a failed patch would let the build go on without it.
  ( set -e
    apply_mpv_patches_common "$SRC"
    python3 "$ROOT/patches/mpv/linux/patch_optional_audio_libs.py" "$SRC"
  ) > "$WORK/logs/apply.log" 2>&1
  (( $? == 0 )) || { tail -20 "$WORK/logs/apply.log"; die "the mpv patches failed"; }
  ( cd "$SRC" && meson setup "$BLD" -Dbuildtype=debug -Doptimization=1 -Dauto_features=disabled \
      -Dgpl=false -Dlibmpv=true -Dcplayer=false -Dbuild-date=false -Dtests=false -Dgl=disabled \
      -Dplain-gl=disabled -Drubberband=disabled -Dzlib=enabled -Dsdl2-audio="$SDL" -Db_sanitize="$BSAN" -Db_lundef=false \
      "${COVER[@]}" \
      ${SAN[0]:+-Dc_args="${SAN[*]}"} ${SAN[0]:+-Dc_link_args="${SAN[*]}"} ${LINK[0]:+-Dc_link_args="${SAN[*]} ${LINK[*]}"}
  ) > "$WORK/logs/setup.log" 2>&1 || { tail -30 "$WORK/logs/setup.log"; die "meson setup failed"; }
  ninja -C "$BLD" -j"$JOBS" > "$WORK/logs/ninja.log" 2>&1 || {
    grep -B2 -A8 'error' "$WORK/logs/ninja.log" | head -60; die "the mpv build failed"; }
  echo "${SAN_TAG:-${SAN[*]}}" > "$WORK/san"
  recipe > "$WORK/recipe"
  # The licence check of Verify on every library of a Build, which a name in
  # a patch turned red in all sixteen.
  rubberband_code < <(strings "$BLD/libmpv.so") &&
    die "the patched libmpv names rubberband, which Verify refuses in the LGPL build"
  ok "built $BLD/libmpv.so"
fi
if (( NEED_FX )); then
  bash "$HERE/fixtures.sh" "$FX" > "$WORK/logs/fixtures.log" 2>&1 || {
    tail -20 "$WORK/logs/fixtures.log"; die "the fixtures failed"; }
fi

TA=()
compile() { # compile <kind> <test>: builds $BIN/<test>, 0 on success
  local kind="$1" t="$2" log="$RUNS/$2.cc.log"
  case "$kind" in
    lib)
      # The FFmpeg headers for read_error_test, which stands in for an
      # libavutil function.
      # shellcheck disable=SC2046
      "$CC" -g -O1 "${ASAN[@]}" "${SAN[@]}" "${COVER_CC[@]}" -I"$SRC/include" $(pkg-config --cflags libavutil) \
        "$HERE/$t.c" -o "$BIN/$t" -L"$BLD" -lmpv -Wl,-rpath,"$BLD" -ldl -lpthread -lm > "$log" 2>&1 ;;
    unit)
      # shellcheck disable=SC2046
      "$CC" -g -O1 -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 "${ASAN[@]}" "${SAN[@]}" "${COVER_CC[@]}" \
        -I"$SRC" -I"$SRC/include" -I"$BLD" $(pkg-config --cflags libavcodec libswresample libavutil libplacebo) \
        "$HERE/$t.c" "${TA[@]}" -o "$BIN/$t" \
        $(pkg-config --libs libavcodec libswresample libavutil) -lpthread -lm > "$log" 2>&1 ;;
    tsan)
      # talloc from its sources: the objects of the build carry
      # AddressSanitizer, which does not link with ThreadSanitizer.
      # shellcheck disable=SC2046
      "$CC" -g -O1 -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -fsanitize=thread \
        -I"$SRC" -I"$SRC/include" -I"$BLD" $(pkg-config --cflags libavcodec libswresample libavutil libplacebo) \
        "$HERE/$t.c" "$SRC"/ta/ta.c "$SRC"/ta/ta_talloc.c "$SRC"/ta/ta_utils.c -o "$BIN/$t" \
        $(pkg-config --libs libavcodec libswresample libavutil) -lpthread -lm > "$log" 2>&1 ;;
    audiotrack)
      local o="$WORK/audiotrack" ndk="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
      local jni="$ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/jni.h"
      [[ -n "$ndk" && -f "$jni" ]] || { echo "no jni.h: set ANDROID_NDK_HOME to an NDK" > "$log"; return 1; }
      rm -rf "$o"; mkdir -p "$o/audio/out" "$o/jni"
      ln -s "$jni" "$o/jni/jni.h"
      cp "$SRC"/audio/out/*.h "$o/audio/out/"
      # The patch also edits buffer.c (the paused delay); the test builds the
      # driver only, but the patch wants both files to apply.
      cp "$WORK/mpv/audio/out/ao_audiotrack.c" "$WORK/mpv/audio/out/buffer.c" "$o/audio/out/"
      python3 -B "$AUDIOTRACK_PATCH" "$o" > "$log" 2>&1 || return 1
      # shellcheck disable=SC2046
      "$CC" -g -O1 -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 "${ASAN[@]}" "${SAN[@]}" "${COVER_CC[@]}" \
        -Wall -Wno-unused-function -I"$o" -I"$SRC" -I"$SRC/include" -I"$BLD" $(pkg-config --cflags libplacebo) -idirafter "$o/jni" \
        "$HERE/$t.c" "${TA[@]}" -o "$BIN/$t" -lpthread -lm >> "$log" 2>&1 ;;
    tizen)
      # The patch adds ao_tizen.c and edits ao.c and the meson files, so it
      # runs on copies of those; tizen_sim/ stands in for the Tizen headers.
      local o="$WORK/tizen"
      rm -rf "$o"; mkdir -p "$o/audio/out"
      cp "$SRC"/audio/out/*.h "$o/audio/out/"
      cp "$WORK/mpv/audio/out/ao.c" "$o/audio/out/"
      cp "$WORK/mpv/meson.build" "$WORK/mpv/meson.options" "$o/"
      python3 -B "$TIZEN_PATCH" "$o" > "$log" 2>&1 || return 1
      # shellcheck disable=SC2046
      "$CC" -g -O1 -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 "${ASAN[@]}" "${SAN[@]}" "${COVER_CC[@]}" \
        -Wall -Wno-unused-function -I"$o" -I"$SRC" -I"$SRC/include" -I"$BLD" $(pkg-config --cflags libplacebo) -I"$HERE/tizen_sim" \
        "$HERE/$t.c" "${TA[@]}" -o "$BIN/$t" -lpthread -lm >> "$log" 2>&1 ;;
    ohos)
      # As tizen: the patch runs on copies of ao.c and the meson files, and
      # ohos_sim/ stands in for the OHAudio headers of the native SDK.
      local o="$WORK/ohos"
      rm -rf "$o"; mkdir -p "$o/audio/out"
      cp "$SRC"/audio/out/*.h "$o/audio/out/"
      cp "$WORK/mpv/audio/out/ao.c" "$o/audio/out/"
      cp "$WORK/mpv/meson.build" "$WORK/mpv/meson.options" "$o/"
      python3 -B "$OHOS_PATCH" "$o" > "$log" 2>&1 || return 1
      # shellcheck disable=SC2046
      "$CC" -g -O1 -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 "${ASAN[@]}" "${SAN[@]}" "${COVER_CC[@]}" \
        -Wall -Wno-unused-function -I"$o" -I"$SRC" -I"$SRC/include" -I"$BLD" $(pkg-config --cflags libplacebo) -I"$HERE/ohos_sim" \
        "$HERE/$t.c" "${TA[@]}" -o "$BIN/$t" -lpthread -lm >> "$log" 2>&1 ;;
  esac
}

if (( NEED_BUILD )); then
  TA=("$BLD"/libmpv.so.*.p/ta_ta*.c.o)
fi
# Every test is compiled first, so that no compiler runs beside a mode.
tests=() queue=()
for c in "${CASES[@]}"; do
  read -r kind t fx http listed <<< "$c"
  picked "$t" || continue
  # shellcheck disable=SC2086
  read -r -a modes <<< "$(picked_modes "$t" $listed)"
  mine=()
  for m in "${modes[@]}"; do my_turn && mine+=("$m"); done
  modes=("${mine[@]}")
  (( ${#modes[@]} )) || continue
  if [[ "$kind" == tsan && "$MEMCHECK" == 1 ]]; then
    skip "$t: built with ThreadSanitizer, not run under valgrind"
    continue
  fi
  [[ " ${tests[*]} " == *" $kind $t "* ]] || tests+=("$kind $t")
  for m in "${modes[@]}"; do
    if why="$(left_out "$t" "$m")"; then skip "$t $m: $why"; else queue+=("$t $m $fx $http"); fi
  done
done
declare -A BUILT=()
tell_compile() { # <kind test> <exit code>
  local t="${1#* }"
  BUILT[$t]=1
  (( $2 == 0 )) && return
  BUILT[$t]=0
  echo "FAIL $t: does not compile"; sed 's/^/     /' "$RUNS/$t.cc.log" | head -20
  FAILED+=("$t (compile)")
}
in_lanes "$JOBS" compile tell_compile "${tests[@]}"
modes=()
for m in "${queue[@]}"; do [[ "${BUILT[${m%% *}]}" == 1 ]] && modes+=("$m"); done
run_modes "${modes[@]}"

run_patch_test() { # <test> <arguments...>
  local t="$1"; shift
  timeout 600 bash "$ROOT/verify/tests/patches/$t.sh" "$@" "$RUNS/$t" > "$RUNS/$t.log" 2>&1
}
tell_patch_test() { # <test arguments> <exit code> <seconds>
  local t="${1%% *}"
  if (( $2 == 0 )); then
    echo "ok   $t: $(tail -1 "$RUNS/$t.log") ($3 s)"
    PASSED=$((PASSED + 1))
  else
    echo "FAIL $t: exit $2, $(tail -1 "$RUNS/$t.log")"
    grep -E '^FAIL' "$RUNS/$t.log" | head -8 | sed 's/^/     /'
    FAILED+=("$t")
  fi
}
queue=()
for p in "${PATCH_TESTS[@]}"; do
  t="${p%% *}"
  picked "$t" || continue
  my_turn || continue
  if [[ "$MEMCHECK" == 1 ]]; then skip "$t: a test of the patch scripts, nothing for valgrind"; continue; fi
  p="${p//\{mpv\}/$WORK/mpv}"; p="${p//\{ffmpeg\}/$WORK/ffmpeg}"
  p="${p//\{src\}/$SRC}"; queue+=("${p//\{build\}/$BLD}")
done
in_lanes "$LANES" run_patch_test tell_patch_test "${queue[@]}"

echo "$PASSED passed, ${#FAILED[@]} failed, $SKIPPED skipped"
if (( ${#FAILED[@]} )); then
  printf 'failed: %s\n' "${FAILED[@]}"
  exit 1
fi
(( PASSED + SKIPPED > 0 )) || { echo "no test picked"; exit 1; }
