#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks the network side of the FFmpeg patches at runtime: the SMB
# protocol, the embedded CA bundle and the read errors. It downloads FFmpeg
# and libsmb2, checks them against scripts/shared/_sources.sha256, and
# builds with AddressSanitizer libsmb2 (without Kerberos, like the release
# builds) and a minimal FFmpeg: the file, tcp, udp, tls (system OpenSSL),
# http and libsmb2 protocols, the aac, wav, hls, mpegts, dash (libxml2), mov, mp3
# and flac demuxers, the aac and flac decoders and alimiter, with patch_ffmpeg_libsmb2.py,
# patch_ffmpeg_embed_cacert.py, patch_ffmpeg_advanced_editlist.py,
# patch_ffmpeg_http_read_errors.py, patch_ffmpeg_segment_skips.py,
# patch_ffmpeg_hls_seek.py, patch_ffmpeg_hls_keepalive.py, patch_ffmpeg_tls_extra_ca.py,
# patch_ffmpeg_open_errors.py, patch_ffmpeg_dash_threads.py,
# patch_ffmpeg_flac_tail.py and patch_ffmpeg_alimiter_drain.py applied.
# native/run.sh links libmpv with it too (FFMPEG_PREFIX=<work dir>/ffprefix),
# for the tests of the player that need these patches.
# Then it runs, each mode in its own process:
#   - smb_url_test: the URL handling of libsmb2.c, password and percent
#     decoding (F85, F86);
#   - tls_roots_test: the embedded roots load only with verification on,
#     against openssl s_server (F90), and ca_extra_file trusts the server
#     on top of them, where ca_file replaces them;
#   - smb_client_test: opens, reads and stops against impacket's server
#     (smb_server.py, one per mode, stopped with SIGSTOP), and a TCP connect
#     slowed by slow_connect.py (F83, F84, F85);
#   - open_errors_test: a refused certificate and a name that did not
#     resolve get codes of their own, and http does not open again on them
#     (patch_ffmpeg_open_errors.py), against openssl s_server;
#   - read_errors_test: an HTTP body cut short ends with EIO when the
#     reconnect gets an error reply or a chunked stream stops before its
#     last chunk (with Accept-Ranges too, its resume refused), and the HLS
#     and DASH demuxers count the segments they lose, against
#     native/slow_http.py (one per mode);
#   - segment_gone_test: a segment the server refuses is asked for a few
#     times, then the reading stops before it until the client reads it again
#     or skips it, against native/slow_http.py (one per mode);
#   - hls_keepalive_test: an HLS playlist read through an AVIOContext of
#     the caller, as mpv reads it, gets its segments on one connection with
#     the default io_open (two when the next one is fetched ahead), and on
#     one connection each, without an abort,
#     with an io_open whose AVIOContexts have no URLContext; the
#     connections are counted in the log of keepalive_http.py;
#   - editlist_test: the AAC priming of a fragmented MP4 is skipped once in
#     a file, and the DASH demuxer, which opens the mov demuxer again at
#     every segment, cuts nothing at the boundaries;
#   - dash_threads_test: two threads open DASH manifests at once, with the
#     libxml2 of the system (patch_ffmpeg_dash_threads.py);
#   - seek_test: a seek in an MP3 of constant bit rate and in a FLAC with a
#     seek table reads little, and the packets after it have the timestamps
#     of the whole file, in those and in the files of seek_fixtures.py that
#     lie about themselves (patch_ffmpeg_quick_seek.py), a seek in the last
#     frames of a FLAC starts at the one of the target
#     (patch_ffmpeg_flac_tail.py), and a seek in an HLS stream of MPEG-TS or
#     fMP4 starts at the target (patch_ffmpeg_hls_seek.py).
# A mode passes when its process exits 0: it printed RESULT PASS and
# AddressSanitizer and LeakSanitizer found nothing. open-hang and pause-read
# wait about 35 s each and run in the background meanwhile. The logs stay
# in <work dir>/runs.
#
# Needs gcc, make, cmake, ninja, pkg-config, git, curl, python3, openssl,
# the OpenSSL and libxml2 development files, and the ffmpeg command with the
# aac encoder and the hls and dash muxers (the fixtures of
# read_errors_test). The smb_client_test modes need impacket for the python
# in SMB_PYTHON (default python3), e.g. a venv with pip install
# impacket==0.13.1.
#
# The work dir is wiped first; --reuse keeps the downloads and builds, and
# applies the patches again and runs make, to rerun after editing a patch
# or a test. Arguments after the work dir pick tests, with an optional list
# of modes: smb_client_test:read-stop,open-stop. Environment: FFMPEG_TARBALL
# names a local copy of the tarball (checked against the same pin), JOBS
# sets the build jobs (default 4), CC and FFMPEG_TOOLCHAIN the compiler
# (default gcc and gcc-asan, or clang and clang-asan), and
# DISABLED_PATCHES=read_error leaves out patch_ffmpeg_http_read_errors.py and
# patch_ffmpeg_segment_skips.py, to see read_errors_test fail without them
# (advanced_editlist the same for editlist_test dash, hls_keepalive for
# hls_keepalive_test custom-pb, open_error for open_errors_test, dash_threads
# for dash_threads_test).
# COVERAGE=1 builds FFmpeg with gcov too (--coverage): the tests add their
# counts to the .gcda files of the build dir, which verify/tests/coverage.sh
# --ffmpeg reads. Use a work dir of its own.
# About two minutes at JOBS=4, half of it building.
#
# Usage: bash verify/tests/network_test.sh [--reuse] <work dir> [test[:mode,...] ...]

set -uo pipefail
# AddressSanitizer must come first in the library list.
unset LD_PRELOAD

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
USAGE="usage: network_test.sh [--reuse] <work dir> [test[:mode,...] ...]"
REUSE=0
if [[ "${1:-}" == "--reuse" ]]; then REUSE=1; shift; fi
WORK="${1:?$USAGE}"; shift
CC="${CC:-gcc}"
TOOLCHAIN="${FFMPEG_TOOLCHAIN:-gcc-asan}"
JOBS="${JOBS:-4}"
SMB_PYTHON="${SMB_PYTHON:-python3}"
WANT_DISABLED="${DISABLED_PATCHES:-}"

# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_helpers.sh"
# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_versions.sh"
# shellcheck source=/dev/null
source "$ROOT/scripts/shared/_audio_only.sh"
# shellcheck source=native/lanes.sh
source "$HERE/native/lanes.sh"
# Only what the caller asked for is left out, not a local Settings override.
DISABLED_PATCHES="$WANT_DISABLED"

# <test> <modes...>; smb_client_test modes are <mode>[@<timeout in s>].
CASES=(
  "smb_url_test strip decode parse"
  "tls_roots_test verify"
  "smb_client_test open missing refused badname nodata dir sum slow-open read-stop read-stop@60 kill-read@60 open-stop open-stop@60 stress open-hang pause-read close-hang"
  "editlist_test fmp4 dash"
  "dash_threads_test open"
  "seek_test cbr.mp3=quick cbr_48000.mp3=quick cbr_22050.mp3=quick id3.mp3=quick ape.mp3=tail ape_id3v1.mp3=tail ape_vbr.mp3=length cut.mp3 vbr.mp3 no_info.mp3 false_info.mp3 false_info_other.mp3 concat_same.mp3 concat_other.mp3 concat_short.mp3 junk.mp3 free.mp3 damaged.mp3=place damaged.mp3=counted table.flac=quick table_placeholders.flac=quick table_cut.flac no_table.flac=last no_table_odd.flac=last table_samples.flac table_places.flac table_order.flac table_start.flac table_empty.flac hls.m3u8=list f.m3u8=list"
  "hls_keepalive_test custom-pb custom-pb-multiple custom-io"
  "open_errors_test tls https dns dns-reconnect refused denied later dot"
  "read_errors_test http-refused http-gone http-retryafter http-retryafter-huge http-openrefused http-resume http-nolength http-nolength-norange http-nolength-cut http-nolength-norange-cut http-nolength-fakerange http-nolength-fakerange-reset http-nolength-503body http-nolength-outage chunked-ok chunked-between chunked-mid ranged-between ranged-mid ranged-resume ranged-ok ranged-seek gzip-ok gzip-header gzip-bad gzip-raw gzip-mid gzip-members gzip-trailing gzip-ranges gzip-rangedmembers gzip-seek hls-ok hls-404 hls-badchunk hls-cut hls-skip hls-outage hls-fmp4-outage hls-aac-ok hls-aac-outage hls-event hls-live hls-live-fmp4 hls-live-adts hls-live-503 hls-live-403 dash-ok dash-404 dash-cut dash-hold dash-outage"
  "segment_gone_test hls-again hls-gone hls-back hls-skip hls-next hls-nextread hls-nextseek hls-nextlast hls-rest hls-apart hls-apartseek hls-apartback hls-behind hls-last hls-first hls-firstskip hls-firstapart hls-firstseek hls-firsttwo hls-firstboth hls-deadfirst hls-deadlast hls-deadonce hls-deadinit hls-dead503 hls-deadall hls-deadhole hls-deadskip hls-firstnone hls-firstlate hls-400 hls-ahead hls-403 hls-503 hls-429 hls-loop hls-html hls-htmlinit hls-label hls-gap hls-gaptwo hls-gapfirst hls-gaplast hls-aac-gap hls-gapoff hls-off hls-lost hls-abort hls-aac-skip hls-adts-firstapart hls-adts-firstseek hls-adts-apart hls-adts-next hls-adts-cut hls-mp3-firstapart hls-mp3-firstseek hls-mp3-apart hls-mp3-next hls-id3-firstapart hls-id3-firstseek hls-id3-apart hls-id3-next hls-init hls-initgone hls-fmp4-skip hls-fmp4-firstapart hls-fmp4-firstseek hls-eventlast hls-live hls-list hls-listgone hls-listback hls-listskip hls-list503 hls-listhtml hls-liveinit hls-livelist hls-listgrown dash-again dash-again-end dash-one-end dash-switch-end dash-switch dash-seekonce dash-liveseek dash-gone dash-back dash-skip dash-next dash-nextread dash-nextseek dash-nextlast dash-rest dash-apart dash-apartseek dash-apartback dash-behind dash-last dash-first dash-firstskip dash-firstapart dash-firstseek dash-firsttwo dash-firstboth dash-firstnone dash-firstlate dash-403 dash-503 dash-html dash-label dash-off dash-lost dash-abort dash-init dash-initgone dash-list dash-listgone dash-listback dash-list503 dash-listhtml dash-listlabel dash-liveinit"
)
# The modes that mostly wait, started first and in the background.
LONG_MODES=" open-hang pause-read close-hang "

declare -A SEL=()
for a in "$@"; do
  m=""; [[ "$a" == *:* ]] && m="${a#*:}"
  SEL["${a%%:*}"]="${m//,/ }"
done
picked() { (( ${#SEL[@]} == 0 )) || [[ -v "SEL[$1]" ]]; }
# picked_modes <test> <modes...>: the listed modes the selection keeps;
# read-stop picks read-stop@60 too.
picked_modes() {
  local t="$1"; shift
  if (( ${#SEL[@]} == 0 )) || [[ -z "${SEL[$t]}" ]]; then echo "$*"; return; fi
  local m out=()
  for m in "$@"; do
    [[ " ${SEL[$t]} " == *" $m "* || " ${SEL[$t]} " == *" ${m%@*} "* ]] && out+=("$m")
  done
  echo "${out[*]}"
}

(( REUSE )) || rm -rf "$WORK"
mkdir -p "$WORK/logs"
WORK="$(cd "$WORK" && pwd)"
RUNS="$WORK/runs" BIN="$WORK/bin" PREFIX="$WORK/prefix" FFPREFIX="$WORK/ffprefix"
SRC="$WORK/src/ffmpeg-$FFMPEG_VERSION" BLD="$WORK/build/ffmpeg" SHARE="$WORK/share"
rm -rf "$RUNS"; mkdir -p "$RUNS" "$BIN" "$WORK/src"
ASAN=(-fsanitize=address -fno-omit-frame-pointer)
COVER=()
[[ "${COVERAGE:-0}" == 1 ]] && COVER=(--extra-cflags=--coverage --extra-ldflags=--coverage)

# ── Sources ──────────────────────────────────────────────────────────────────
TARBALL="$WORK/src/ffmpeg-$FFMPEG_VERSION.tar.gz"
[[ -s "$TARBALL" || -z "${FFMPEG_TARBALL:-}" ]] || cp "$FFMPEG_TARBALL" "$TARBALL"
download "https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.gz" "$TARBALL" || exit 1
download_git "https://github.com/sahlberg/libsmb2.git" "$WORK/src/libsmb2" "$LIBSMB2_TAG" || exit 1

echo "FFmpeg $FFMPEG_VERSION, libsmb2 $LIBSMB2_VERSION, $("$CC" --version | head -1)," \
  "$(openssl version 2>/dev/null || echo 'no openssl command')"

# ── Builds ───────────────────────────────────────────────────────────────────
if [[ ! -f "$PREFIX/lib/libsmb2.a" ]]; then
  log "Building libsmb2 $LIBSMB2_VERSION with AddressSanitizer"
  rm -rf "$WORK/build/libsmb2"
  cmake -S "$WORK/src/libsmb2" -B "$WORK/build/libsmb2" -GNinja -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_DISABLE_FIND_PACKAGE_LibKrb5=ON -DHAVE_LIBKRB5=0 \
    -DHAVE_GSSAPI_GSSAPI_H=0 -DCMAKE_C_FLAGS="${ASAN[*]} -O1 -g" \
    > "$WORK/logs/libsmb2.log" 2>&1 &&
    ninja -C "$WORK/build/libsmb2" -j"$JOBS" install >> "$WORK/logs/libsmb2.log" 2>&1 || {
    tail -30 "$WORK/logs/libsmb2.log"; die "the libsmb2 build failed"; }
  apply_libsmb2_post_install_fixes "$PREFIX" linux
fi
export PKG_CONFIG_PATH="$FFPREFIX/lib/pkgconfig:$PREFIX/lib/pkgconfig"

if [[ ! -f "$BLD/config.h" ]]; then
  log "Configuring FFmpeg $FFMPEG_VERSION with AddressSanitizer"
  rm -rf "$SRC" "$BLD" "$FFPREFIX" "$WORK/pristine"
  tar -xzf "$TARBALL" -C "$WORK/src" || die "cannot extract $TARBALL"
  mkdir -p "$WORK/pristine" "$BLD"
  for f in tls_openssl.c tls.h rtsp.c rtsp.h http.c hls.c dashdec.c mov.c isom.h tcp.c mp3dec.c flacdec.c; do cp "$SRC/libavformat/$f" "$WORK/pristine/"; done
  for f in error.h error.c; do cp "$SRC/libavutil/$f" "$WORK/pristine/"; done
  cp "$SRC/libavfilter/af_alimiter.c" "$WORK/pristine/"
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_libsmb2.py" "$SRC" "$ROOT/patches/ffmpeg/libsmb2.c" \
    > "$WORK/logs/patch.log" 2>&1 || { cat "$WORK/logs/patch.log"; die "patch_ffmpeg_libsmb2.py failed"; }
  ( cd "$BLD" && "$SRC/configure" --prefix="$FFPREFIX" --cc="$CC" --toolchain="$TOOLCHAIN" \
      --disable-everything --disable-autodetect --disable-programs --disable-doc \
      --disable-avdevice --disable-swscale --disable-x86asm --enable-pic \
      --disable-stripping --optflags=-O1 --enable-network --enable-openssl --enable-libsmb2 --enable-zlib \
      --enable-libxml2 --enable-protocol=file,tcp,udp,tls,http,https,libsmb2 \
      --enable-demuxer=aac,wav,hls,mpegts,dash,mov,mp3,flac --enable-decoder=pcm_s16le,aac,mp3float,flac \
      --enable-parser=aac,mpegaudio,flac --enable-filter=alimiter,aresample \
      "${COVER[@]}"
  ) > "$WORK/logs/configure.log" 2>&1 || { tail -30 "$WORK/logs/configure.log"; die "FFmpeg configure failed"; }
fi
# The patches of the tree under test, every run: libsmb2.c is copied again,
# and the other files are patched again from their pristine copies (cp
# keeps them newer than their objects, so make rebuilds them).
{ python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_libsmb2.py" "$SRC" "$ROOT/patches/ffmpeg/libsmb2.c" &&
  touch "$SRC/libavformat/libsmb2.c" &&
  cp "$WORK/pristine/af_alimiter.c" "$SRC/libavfilter/" &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_alimiter_drain.py" "$SRC" &&
  for f in tls_openssl.c tls.h rtsp.c rtsp.h http.c hls.c dashdec.c mov.c isom.h tcp.c mp3dec.c flacdec.c; do cp "$WORK/pristine/$f" "$SRC/libavformat/$f"; done &&
  for f in error.h error.c; do cp "$WORK/pristine/$f" "$SRC/libavutil/$f"; done &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_embed_cacert.py" "$SRC" &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_quick_seek.py" "$SRC" &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_mp3_tail_tags.py" "$SRC" &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_hls_seek.py" "$SRC" &&
  python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_flac_tail.py" "$SRC" &&
  if patch_on dash_threads; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_dash_threads.py" "$SRC"
  fi &&
  if patch_on tls_extra_ca; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_tls_extra_ca.py" "$SRC"
  fi &&
  if patch_on advanced_editlist; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_advanced_editlist.py" "$SRC"
  fi &&
  if patch_on dash_keepalive; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_dash_keepalive.py" "$SRC"
  fi &&
  if patch_on read_error; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_http_read_errors.py" "$SRC" &&
      python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_segment_skips.py" "$SRC"
  fi &&
  if patch_on hls_keepalive; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_hls_keepalive.py" "$SRC"
  fi &&
  if patch_on open_error; then
    python3 -B "$ROOT/patches/ffmpeg/patch_ffmpeg_open_errors.py" "$SRC"
  fi
} > "$WORK/logs/patch.log" 2>&1 || { cat "$WORK/logs/patch.log"; die "the FFmpeg patches failed"; }
[[ -n "$DISABLED_PATCHES" ]] && echo "disabled patches: $DISABLED_PATCHES"
log "Building FFmpeg"
make -C "$BLD" -j"$JOBS" install > "$WORK/logs/make.log" 2>&1 || {
  grep -B2 -A8 'error' "$WORK/logs/make.log" | head -60; die "the FFmpeg build failed"; }
for c in LIBSMB2_PROTOCOL TLS_PROTOCOL HTTP_PROTOCOL HLS_DEMUXER DASH_DEMUXER; do
  grep -q "CONFIG_$c 1" "$BLD/config_components.h" || die "FFmpeg was built without CONFIG_$c"
done
ok "built $FFPREFIX"

# ── Tests ────────────────────────────────────────────────────────────────────
PASSED=0
FAILED=()
# report <label> <exit code> <log>
report() {
  local res
  res="$(grep -m1 -E '^RESULT' "$3" || echo 'no RESULT')"
  if (( $2 == 0 )); then
    echo "ok   $1: $res"
    PASSED=$((PASSED + 1))
    return
  fi
  (( $2 == 124 )) && res="timed out, $res"
  echo "FAIL $1: exit $2, $res"
  grep -E '^FAIL|ERROR: (Address|Leak)Sanitizer|^SUMMARY|runtime error' "$3" | head -8 | sed 's/^/     /'
  FAILED+=("$1")
}

# For openssl s_server alone, which starts while nothing else does: a port
# that is free now may not be a moment later. Our own servers take port 0 and
# say which one they got (served_port of native/lanes.sh).
free_port() { python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])'; }
# A port that nobody listens on, nor gets by asking for a free one.
CLOSED=1
# wait_line <log> <text>: up to 20 s for a server to print it.
wait_line() {
  local i
  for i in $(seq 200); do
    grep -q "$2" "$1" 2> /dev/null && return 0
    sleep 0.1
  done
  return 1
}
wait_port() {
  local i
  for i in $(seq 200); do
    (exec 3<> "/dev/tcp/127.0.0.1/$1") 2> /dev/null && return 0
    sleep 0.1
  done
  return 1
}
# Every server and proxy, stopped or not, goes at exit.
PIDS="$RUNS/pids"
: > "$PIDS"
cleanup() {
  local p
  while read -r p; do kill -CONT "$p" 2> /dev/null; kill "$p" 2> /dev/null; done < "$PIDS"
  wait 2> /dev/null
}
trap cleanup EXIT

compile() { # compile <test> [flags...]: builds $BIN/<test>, 0 on success
  local t="$1"; shift
  # shellcheck disable=SC2046
  "$CC" -g -O1 "${ASAN[@]}" ${COVER[0]:+--coverage} "$@" "$HERE/$t.c" -o "$BIN/$t" \
    $(pkg-config --static --cflags --libs libavformat libsmb2) -lpthread > "$RUNS/$t.cc.log" 2>&1 && return
  echo "FAIL $t: does not compile"; sed 's/^/     /' "$RUNS/$t.cc.log" | head -20
  FAILED+=("$t (compile)")
  return 1
}

run_url() {
  local smb2="$ROOT/patches/ffmpeg/libsmb2.c" defs=() m r
  # The r17 signatures, to see the cases fail on the old file.
  grep -q '^static char \*strip_password_from_url' "$smb2" && defs+=(-DOLD_STRIP)
  grep -q '^static void percent_decode' "$smb2" && defs+=(-DOLD_DECODE)
  compile smb_url_test -std=c17 -D_GNU_SOURCE -DLIBSMB2_C="\"$smb2\"" "${defs[@]}" \
    -Wno-unused-function -I"$BLD" -I"$SRC" -I"$SRC/libavformat" || return
  for m in "$@"; do
    timeout 120 "$BIN/smb_url_test" "$m" > "$RUNS/smb_url_test-$m.log" 2>&1; r=$?
    report "smb_url_test $m" "$r" "$RUNS/smb_url_test-$m.log"
  done
}

run_tls() {
  local t="$RUNS/tls" port srv r
  compile tls_roots_test -Wl,--wrap=PEM_read_bio_X509 -Wl,--wrap=d2i_X509 -Wl,--wrap=SSL_CTX_set_default_verify_paths || return
  mkdir -p "$t"
  # The test connects to 127.0.0.1: from FFmpeg 8.1.3 tls_openssl.c checks a
  # numeric host against the iPAddress names of the certificate (before, it
  # checked no name for it), so the certificate carries that address.
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 \
    -subj /CN=network-test -addext subjectAltName=IP:127.0.0.1 \
    -keyout "$t/key.pem" -out "$t/cert.pem" > "$t/req.log" 2>&1 || {
    echo "FAIL tls_roots_test: no test certificate"; FAILED+=("tls_roots_test"); return; }
  # A certificate the server does not have, for a ca_file that trusts
  # something else.
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 \
    -subj /CN=other -keyout "$t/other_key.pem" -out "$t/other.pem" >> "$t/req.log" 2>&1 || {
    echo "FAIL tls_roots_test: no second certificate"; FAILED+=("tls_roots_test"); return; }
  port="$(free_port)"
  openssl s_server -accept "127.0.0.1:$port" -cert "$t/cert.pem" -key "$t/key.pem" -quiet \
    > "$t/server.log" 2>&1 &
  srv=$!; echo "$srv" >> "$PIDS"
  wait_port "$port" || echo "openssl s_server did not start on port $port" >> "$t/server.log"
  timeout 120 "$BIN/tls_roots_test" "$port" "$t/cert.pem" "$t/other.pem" \
    "$ROOT/patches/ffmpeg/embed_cacert/cacert.pem" > "$RUNS/tls_roots_test-verify.log" 2>&1; r=$?
  kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null
  report "tls_roots_test verify" "$r" "$RUNS/tls_roots_test-verify.log"
}

run_open_errors() {
  local t="$RUNS/open" port http srv hsrv m r
  compile open_errors_test -Wl,--wrap=connect \
    -I"$BLD" -I"$SRC" -I"$SRC/libavformat" || return
  mkdir -p "$t"
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 \
    -subj /CN=network-test -addext subjectAltName=IP:127.0.0.1,DNS:localhost \
    -keyout "$t/key.pem" -out "$t/cert.pem" > "$t/req.log" 2>&1 &&
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 \
    -subj /CN=other -keyout "$t/other_key.pem" -out "$t/other.pem" >> "$t/req.log" 2>&1 || {
    echo "FAIL open_errors_test: no test certificates"; FAILED+=("open_errors_test"); return; }
  port="$(free_port)"
  openssl s_server -accept "127.0.0.1:$port" -cert "$t/cert.pem" -key "$t/key.pem" -www \
    > "$t/server.log" 2>&1 &
  srv=$!; echo "$srv" >> "$PIDS"
  wait_port "$port" || echo "openssl s_server did not start on port $port" >> "$t/server.log"
  python3 -I "$ROOT/verify/tests/native/slow_http.py" "$t" 0 10000000 s408=s408 s425=s425 \
    > "$t/http.port" 2> "$t/http.log" &
  hsrv=$!; echo "$hsrv" >> "$PIDS"
  http="$(served_port "$t/http.port" "$hsrv")" || echo "slow_http.py did not start" >> "$t/http.log"
  for m in "$@"; do
    timeout 120 "$BIN/open_errors_test" "$m" "$port" "$CLOSED" "$t/other.pem" "$t/cert.pem" "$http" \
      > "$RUNS/open_errors_test-$m.log" 2>&1; r=$?
    report "open_errors_test $m" "$r" "$RUNS/open_errors_test-$m.log"
  done
  kill "$srv" "$hsrv" 2> /dev/null; wait "$srv" "$hsrv" 2> /dev/null
}

# smb_mode <mode>[@<timeout in s>]: one mode against its own server; the
# exit code goes to <log>.rc.
smb_mode() {
  local mode="${1%@*}" tmo="-" log="$RUNS/smb_client_test-$1.log" port srv proxy url file="" lie="" r
  [[ "$1" == *@* ]] && tmo="${1#*@}000000"
  case "$mode" in
    badname) lie=0x7fffffff ;;
    nodata) lie=nodata ;;
  esac
  "$SMB_PYTHON" -I "$HERE/smb_server.py" "$SHARE" ${lie:+"$lie"} > "$log.server" 2>&1 &
  srv=$!; echo "$srv" >> "$PIDS"
  if ! wait_line "$log.server" '^ready'; then
    echo "RESULT FAIL: smb_server.py did not start" > "$log"; echo 1 > "$log.rc"; return
  fi
  port="$(awk '$1 == "ready" { print $2; exit }' "$log.server")"
  url="smb2://u:p@127.0.0.1:$port/SHARE/long.wav"
  case "$mode" in
    open) url="smb2://127.0.0.1:$port/SHARE/a@b.wav" ;;
    missing) url="smb2://u:p@127.0.0.1:$port/SHARE/missing.wav" ;;
    refused) url="smb2://u:p@127.0.0.1:$CLOSED/SHARE/long.wav" ;;
    dir) url="smb2://u:p@127.0.0.1:$port/SHARE/" ;;
    sum) file="$SHARE/long.wav" ;;
    slow-open)
      python3 -I "$HERE/slow_connect.py" "$port" 2.5 > "$log.proxy" 2>&1 &
      proxy=$!; echo "$proxy" >> "$PIDS"
      wait_line "$log.proxy" '^ready' || echo "slow_connect.py did not start" >> "$log.proxy"
      url="smb2://u:p@127.0.0.1:$(awk '$1 == "ready" { print $2; exit }' "$log.proxy")/SHARE/long.wav" ;;
  esac
  SMB_SERVER_PID="$srv" timeout 120 "$BIN/smb_client_test" "$mode" "$url" "$tmo" ${file:+"$file"} > "$log" 2>&1
  r=$?
  kill -CONT "$srv" 2> /dev/null; kill "$srv" ${proxy:-} 2> /dev/null; wait "$srv" ${proxy:-} 2> /dev/null
  if [[ -n "$lie" ]] && ! grep -q '^lied' "$log.server"; then
    echo "RESULT FAIL: smb_server.py told no lie" > "$log"; r=1
  fi
  echo "$r" > "$log.rc"
}

run_smb() {
  local m bg=() fg=()
  if ! "$SMB_PYTHON" -I -c 'import impacket' 2> /dev/null; then
    echo "FAIL smb_client_test: no impacket for $SMB_PYTHON (set SMB_PYTHON to a python with impacket)"
    FAILED+=("smb_client_test (impacket)")
    return
  fi
  compile smb_client_test || return
  mkdir -p "$SHARE"
  python3 - "$SHARE/long.wav" <<'PY' || { echo "FAIL smb_client_test: no fixture"; FAILED+=("smb_client_test"); return; }
import random, sys, wave
# 60 s of stereo 16 bit noise at 48 kHz, the same bytes on every run.
w = wave.open(sys.argv[1], 'wb')
w.setnchannels(2)
w.setsampwidth(2)
w.setframerate(48000)
w.writeframes(random.Random(1).randbytes(60 * 48000 * 4))
w.close()
PY
  cp "$SHARE/long.wav" "$SHARE/a@b.wav"
  for m in "$@"; do
    if [[ "$LONG_MODES" == *" ${m%@*} "* ]]; then bg+=("$m"); smb_mode "$m" & else fg+=("$m"); fi
  done
  for m in "${fg[@]}"; do smb_mode "$m"; smb_report "$m"; done
  wait
  for m in "${bg[@]}"; do smb_report "$m"; done
}

# read_errors_mode <mode>: one mode against its own slow_http.py.
read_errors_mode() {
  local m="$1" log="$RUNS/read_errors_test-$1.log" port srv r opts=()
  case "$m" in
    http-refused) opts=(233287) ;;
    http-gone) opts=(233287 refuse=404) ;;
    http-retryafter) opts=(233287 refuse=503 retryafter=9) ;;
    http-retryafter-huge) opts=(233287 refuse=503 retryafter=4294967295) ;;
    http-openrefused) opts=(s503=data.bin retryafter=9) ;;
    http-resume) opts=(233287 resume) ;;
    http-nolength) opts=(nolength) ;;
    http-nolength-norange) opts=(nolength norange) ;;
    http-nolength-cut) opts=(233287 nolength resume) ;;
    http-nolength-norange-cut) opts=(233287 nolength norange) ;;
    http-nolength-fakerange) opts=(nolength fakerange) ;;
    http-nolength-fakerange-reset) opts=(233287 nolength fakerange reset) ;;
    http-nolength-503body) opts=(233287 nolength resume refuseonce=19) ;;
    http-nolength-outage) opts=(233287 nolength outage) ;;
    chunked-ok) opts=(chunked) ;;
    chunked-between) opts=(233287 chunked between) ;;
    chunked-mid) opts=(233287 chunked close) ;;
    ranged-between) opts=(233287 chunked between ranges) ;;
    ranged-mid) opts=(233287 chunked ranges) ;;
    ranged-resume) opts=(233287 chunked ranges resume) ;;
    ranged-ok|ranged-seek) opts=(chunked ranges) ;;
    gzip-seek) opts=(gzip=ranges) ;;
    gzip-*) opts=("gzip=${m#gzip-}") ;;
    hls-404) opts=(missing=seg2.ts) ;;
    hls-badchunk) opts=(badchunk=seg2.ts) ;;
    hls-cut|hls-skip) opts=(cutfile=seg2.ts) ;;
    hls-outage) opts=(outagefrom=seg2.ts) ;;
    hls-fmp4-outage) opts=(outagefrom=f2.m4s) ;;
    hls-aac-outage) opts=(outagefrom=a2.aac) ;;
    hls-live) opts=(live=live.m3u8 outageat=4 outagefor=3) ;;
    hls-live-fmp4) opts=(live=livef.m3u8 outageat=4 outagefor=3) ;;
    hls-live-adts) opts=(live=livea.m3u8 outageat=4 outagefor=3) ;;
    hls-live-503) opts=(live=live.m3u8 outageat=4 outagefor=2 outagecode=503 outageonly=.ts) ;;
    hls-live-403) opts=(live=live.m3u8 outageat=4 outagefor=2 outagecode=403 outageonly=.m3u8) ;;
    dash-404) opts=(missing=chunk3.m4s) ;;
    dash-cut|dash-hold) opts=(cutfile=chunk3.m4s) ;;
    dash-outage) opts=(outagefrom=chunk3.m4s) ;;
  esac
  python3 -I "$ROOT/verify/tests/native/slow_http.py" "$WORK/errors" 0 10000000 "${opts[@]}" \
    > "$log.port" 2> "$log.http" &
  srv=$!; echo "$srv" >> "$PIDS"
  port="$(served_port "$log.port" "$srv")" || echo "slow_http.py did not start" >> "$log.http"
  timeout 120 "$BIN/read_errors_test" "$m" "$port" "$WORK/errors/data.bin" > "$log" 2>&1; r=$?
  kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null
  # A live chunked stream is read with one request: no reconnect starts it
  # again.
  if [[ "$m" == chunked-* ]] && (( $(grep -c '^GET' "$log.http") != 1 )); then
    echo "FAIL one request to the live stream ($(grep -c '^GET' "$log.http"))" >> "$log"; r=1
  fi
  echo "$r" > "$log.rc"
}

# errors_fixtures <test>: the files of read_errors_test and segment_gone_test,
# and the playlists of seek_test.
errors_fixtures() {
  local d="$WORK/errors"
  if [[ ! -f "$d/livef.m3u8" ]]; then
    rm -rf "$d"; mkdir -p "$d"
    {
      python3 -c 'import random, sys; open(sys.argv[1], "wb").write(random.Random(1).randbytes(466574))' \
        "$d/data.bin" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
        -ac 2 -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod \
        -hls_segment_filename "$d/seg%d.ts" "$d/hls.m3u8" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
        -ac 2 -c:a aac -b:a 128k -f dash -seg_duration 1 -use_template 1 -use_timeline 0 \
        -init_seg_name init.m4s -media_seg_name 'chunk$Number$.m4s' "$d/d.mpd" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
        -ac 2 -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod -hls_segment_type fmp4 \
        -hls_fmp4_init_filename finit.mp4 -hls_segment_filename "$d/f%d.m4s" "$d/f.m3u8" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
        -ac 2 -c:a aac -b:a 128k -f segment -segment_time 1 -segment_format adts \
        -segment_list "$d/a.m3u8" -segment_list_type m3u8 "$d/a%d.aac" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=40" \
        -ac 2 -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod \
        -hls_segment_filename "$d/l%d.ts" "$d/live.m3u8" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=40" \
        -ac 2 -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod -hls_segment_type fmp4 \
        -hls_fmp4_init_filename linit.mp4 -hls_segment_filename "$d/lf%d.m4s" "$d/livef.m3u8"
    } > "$WORK/logs/errors_fixtures.log" 2>&1 || {
      tail -5 "$WORK/logs/errors_fixtures.log"; echo "FAIL $1: no fixtures"
      FAILED+=("$1 (fixtures)"); return 1; }
  fi
  # The live one in ADTS, with no tag that gives its time.
  if [[ ! -f "$d/livea.m3u8" ]]; then
    ffmpeg -nostdin -loglevel error -y -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=40" \
      -ac 2 -c:a aac -b:a 128k -f segment -segment_time 1 -segment_format adts \
      -segment_list "$d/livea.m3u8" -segment_list_type m3u8 "$d/la%d.aac" ||
      { FAILED+=("$1 (fixtures)"); return 1; }
  fi
  # Noise, where no two frames are the same, as raw audio: r.m3u8 in ADTS,
  # m.m3u8 in MP3, whose segments each begin with a tag and an Info frame, and
  # i.m3u8 in ADTS with the tag that Apple asks for.
  if [[ ! -f "$d/i.m3u8" ]]; then
    local noise=(ffmpeg -nostdin -loglevel error -y -f lavfi
      -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=4:seed=1" -ac 2 -b:a 128k
      -f segment -segment_time 1 -segment_list_type m3u8)
    "${noise[@]}" -c:a aac -segment_format adts -segment_list "$d/r.m3u8" "$d/r%d.aac" &&
      "${noise[@]}" -c:a libmp3lame -segment_format mp3 -segment_list "$d/m.m3u8" "$d/m%d.mp3" &&
      python3 -I "$HERE/id3_segments.py" "$d/r.m3u8" "$d/i" || { FAILED+=("$1 (fixtures)"); return 1; }
  fi
  # Segments that the playlist says are not there (EXT-X-GAP).
  local g name of
  for g in "gap hls 2" "gaptwo hls 1 2" "gapfirst hls 0" "gaplast hls 4" "gapaac a 2"; do
    read -r name of g <<< "$g"
    [[ -f "$d/$name.m3u8" ]] || awk -v list="$g" '
      BEGIN { split(list, a, " "); for (i in a) gap[a[i]] }
      /^#EXTINF/ { if (n++ in gap) print "#EXT-X-GAP" } { print }' "$d/$of.m3u8" > "$d/$name.m3u8"
  done
  # Two variants: a playlist named twice would be one.
  [[ -f "$d/both.m3u8" ]] || {
    cp "$d/hls.m3u8" "$d/hls2.m3u8"
    printf '%s\n' '#EXTM3U' '#EXT-X-STREAM-INF:BANDWIDTH=140000' hls.m3u8 \
      '#EXT-X-STREAM-INF:BANDWIDTH=150000' hls2.m3u8 > "$d/both.m3u8"
  }
  [[ -f "$d/mixed.m3u8" ]] || printf '%s\n' '#EXTM3U' '#EXT-X-STREAM-INF:BANDWIDTH=140000' f.m3u8 \
    '#EXT-X-STREAM-INF:BANDWIDTH=150000' hls.m3u8 > "$d/mixed.m3u8"
  # Segments so short that the open reads more than one, and the same ones in
  # files of other names.
  [[ -f "$d/tinies.m3u8" ]] || {
    ffmpeg -nostdin -loglevel error -y -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
      -ac 2 -c:a aac -b:a 128k -f hls -hls_time 0.1 -hls_playlist_type vod \
      -hls_segment_filename "$d/tiny%d.ts" "$d/tiny.m3u8" || { FAILED+=("$1 (fixtures)"); return 1; }
    for g in "$d"/tiny*.ts; do cp "$g" "${g/tiny/twin}"; done
    sed 's/^tiny/twin/' "$d/tiny.m3u8" > "$d/twin.m3u8"
    printf '%s\n' '#EXTM3U' '#EXT-X-STREAM-INF:BANDWIDTH=140000' twin.m3u8 \
      '#EXT-X-STREAM-INF:BANDWIDTH=150000' tiny.m3u8 > "$d/tinies.m3u8"
  }
  # A transcode under way: six segments so far, and no end.
  [[ -f "$d/event.m3u8" ]] || { sed -n '1,/^l5\.ts/p' "$d/live.m3u8" | sed 's/PLAYLIST-TYPE:VOD/PLAYLIST-TYPE:EVENT/' > "$d/event.m3u8"; }
  # The same once it is done, with two more, for the restarted option.
  [[ -f "$d/event.b.m3u8" ]] || { sed -n '1,/^l7\.ts/p' "$d/live.m3u8"; echo '#EXT-X-ENDLIST'; } > "$d/event.b.m3u8"
  # Two representations, and one fragment with an init section of its own.
  [[ -f "$d/one.mpd" ]] || {
    ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
      -map 0 -map 0 -ac 2 -c:a aac -b:a:0 64k -b:a:1 128k -f dash -seg_duration 1 -use_template 1 \
      -use_timeline 0 -adaptation_sets "id=0,streams=0 id=1,streams=1" \
      -init_seg_name 'twoi$RepresentationID$.m4s' \
      -media_seg_name 'two$RepresentationID$_$Number$.m4s' "$d/two.mpd" &&
    ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
      -ac 2 -c:a aac -b:a 128k -f dash -seg_duration 10 -use_template 0 -use_timeline 0 \
      -init_seg_name onei.m4s -media_seg_name 'one_$Number$.m4s' "$d/one.mpd" &&
    sed -i 's/ startNumber="1"//' "$d/one.mpd"  # dashdec.c counts a list from 0
  } || { echo "FAIL $1: no DASH fixtures"; FAILED+=("$1 (fixtures)"); return 1; }
  # And in DASH: four fragments so far, then five.
  local list='<SegmentTimeline><S t="0" d="1000000" r="3"/></SegmentTimeline>'
  [[ -f "$d/dyn.b.mpd" ]] || {
    sed -e 's/ duration="1000000"//' -e "s|</SegmentTemplate>|$list&|" -e '/mediaPresentationDuration/d' \
      -e 's/type="static"/type="dynamic" availabilityStartTime="2026-01-01T00:00:00Z" minimumUpdatePeriod="PT1S"/' \
      "$d/d.mpd" > "$d/dyn.mpd"
    sed 's/r="3"/r="4"/' "$d/dyn.mpd" > "$d/dyn.b.mpd"
  }
}

run_read_errors() {
  local m bg=()
  compile read_errors_test && errors_fixtures read_errors_test || return
  # The live modes play for 12 s each and mostly wait: all at once. The
  # others two at a time, so those that measure a time are not delayed.
  local live=() n=0
  for m in "$@"; do [[ "$m" == hls-live* ]] && { read_errors_mode "$m" & live+=("$!"); }; done
  for m in "$@"; do
    [[ "$m" == hls-live* ]] && continue
    read_errors_mode "$m" & bg+=("$!")
    n=$((n + 1))
    if (( n % 2 == 0 )); then wait "${bg[@]}"; bg=(); fi
  done
  (( ${#bg[@]} + ${#live[@]} )) && wait "${bg[@]}" "${live[@]}"
  for m in "$@"; do
    report "read_errors_test $m" "$(cat "$RUNS/read_errors_test-$m.log.rc" 2> /dev/null || echo 1)" \
      "$RUNS/read_errors_test-$m.log"
  done
}

# segment_gone_opts <mode>: what slow_http.py refuses.
segment_gone_opts() {
  local seg="seg%s\.ts" n=2
  case "$1" in
    dash-*) seg="chunk%s\.m4s" n=3 ;;
    hls-aac-*) seg="a%s\.aac" ;;
    hls-adts-*) seg="r%s\.aac" ;;
    hls-mp3-*) seg="m%s\.mp3" ;;
    hls-id3-*) seg="i%s\.aac" ;;
    hls-fmp4-*) seg="f%s\.m4s" ;;
  esac
  # shellcheck disable=SC2059
  local two; two="$(printf "$seg" "$n")"
  # The pattern of two or more segments, counted from the first one.
  # shellcheck disable=SC2059
  some() { local i; for i; do printf "|$seg" "$((i + n - 2))"; done; }
  case "$1" in
    *-again-end|*-one-end|*-switch-end|*-liveseek) echo "" ;;
    *-switch) echo 'deny=404:two1_3\.m4s denyafter=1' ;;
    *-seekonce) echo "deny=503:$two" ;;
    *-again) echo "deny=404:$two denytimes=2" ;;
    *-firstapart) echo "deny=404:$(some 0 2)" ;;
    *-nextlast) echo "deny=404:$(some 3 4)" ;;
    *-rest) echo "deny=404:$(some 2 3 4)" ;;
    *-next*) echo "deny=404:$(some 1 2)" ;;
    *-apart*|*-behind) echo "deny=404:$(some 1 3)" ;;
    hls-adts-cut) echo 'badchunk=r1.aac' ;;
    hls-last) echo 'deny=404:seg4\.ts' ;;
    dash-last) echo 'deny=404:chunk5\.m4s' ;;
    dash-firstboth) echo 'deny=404:two[01]_1\.m4s' ;;
    hls-deadlast) echo 'deny=404:seg[0-9]\.ts' ;;
    hls-deadinit) echo 'deny=404:finit\.mp4' ;;
    hls-dead503) echo 'deny=503:seg[0-9]\.ts' ;;
    hls-deadall) echo 'deny=503:(seg|f)[0-9]\..*' ;;
    hls-deadhole) echo 'deny=404:(twin0|tiny1)\.ts' ;;
    hls-deadskip) echo 'deny=404:(f[0-9]\.m4s|seg2\.ts)' ;;
    hls-dead*) echo 'deny=404:f[0-9]\.m4s' ;;
    *-firsttwo) echo "deny=404:$(some 0 1)" ;;
    *-firstnone) echo "deny=404:$(some 0 1 2 3 4)" ;;
    *-firstlate) echo "deny=404:$(some 0 1 2 3 4) denytimes=1" ;;
    *-first*) echo "deny=404:$(some 0)" ;;
    hls-400) echo "deny=400:$two" ;;
    hls-ahead) echo "deny=404:$two http11" ;;
    *-403) echo "deny=403:$two" ;;
    *-503) echo "deny=503:$two http11" ;;
    *-429) echo "deny=429:$two http11" ;;
    *-loop) echo "loop=${two/\\/}" ;;
    *-html) echo "page=${two/\\/}" ;;
    hls-htmlinit) echo 'page=finit.mp4' ;;
    hls-label) echo 'html=seg.*' ;;
    dash-label) echo 'html=.*m4s' ;;
    hls-gaptwo) echo 'deny=404:seg[12]\.ts' ;;
    hls-gapfirst) echo 'deny=404:seg0\.ts' ;;
    hls-gaplast) echo 'deny=404:seg4\.ts' ;;
    *-lost) echo "deny=404:$two denyup outagefrom=${two/\\/}" ;;
    hls-init) echo 'deny=404:finit\.mp4 denytimes=2' ;;
    dash-init) echo 'deny=404:init\.m4s denytimes=2' ;;
    hls-initgone) echo 'deny=404:finit\.mp4' ;;
    dash-initgone) echo 'deny=404:init\.m4s' ;;
    hls-eventlast) echo 'deny=404:l5\.ts' ;;
    hls-live) echo 'deny=404:l7\.ts live=live.m3u8' ;;
    hls-list) echo 'restarted deny=404:event\.m3u8 denyafter=1 denytimes=3' ;;
    hls-listgone) echo 'deny=400:event\.m3u8 denyafter=1 http11' ;;
    hls-list503) echo 'deny=503:event\.m3u8 denyafter=1 http11' ;;
    hls-listback|hls-listskip) echo 'restarted deny=410:event\.m3u8 denyafter=1' ;;
    hls-listhtml) echo 'restarted deny=page:event\.m3u8 denyafter=1 http11' ;;
    hls-liveinit) echo 'live=livef.m3u8 deny=404:linit\.mp4 denyafter=3' ;;
    hls-livelist) echo 'live=live.m3u8 outageat=4 outagefor=4 outagecode=404 outageonly=.m3u8' ;;
    hls-listgrown) echo 'live=live.m3u8 event outageat=4 outagefor=4 outagecode=404 outageonly=.m3u8' ;;
    dash-list) echo 'restarted deny=404:dyn\.mpd denyafter=3 denytimes=5' ;;
    dash-list503) echo 'deny=503:dyn\.mpd denyafter=3' ;;
    dash-listhtml) echo 'restarted deny=page:dyn\.mpd denyafter=3' ;;
    dash-liveinit) echo 'deny=404:init\.m4s' ;;
    dash-listlabel) echo 'restarted html=.*mpd' ;;
    dash-list*) echo 'restarted deny=404:dyn\.mpd denyafter=3' ;;
    *) echo "deny=404:$two" ;;
  esac
}

# segment_gone_mode <mode>: one mode against its own slow_http.py.
segment_gone_mode() {
  local log="$RUNS/segment_gone_test-$1.log" port srv r opts=()
  read -r -a opts <<< "$(segment_gone_opts "$1")"
  python3 -I "$ROOT/verify/tests/native/slow_http.py" "$WORK/errors" 0 10000000 "${opts[@]}" \
    > "$log.port" 2> "$log.http" &
  srv=$!; echo "$srv" >> "$PIDS"
  port="$(served_port "$log.port" "$srv")" || echo "slow_http.py did not start" >> "$log.http"
  timeout 120 "$BIN/segment_gone_test" "$1" "$port" > "$log" 2>&1; r=$?
  kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null
  echo "$r" > "$log.rc"
}

# The modes mostly wait: four at a time.
run_segment_gone() {
  local m bg=()
  compile segment_gone_test && errors_fixtures segment_gone_test || return
  for m in "$@"; do
    segment_gone_mode "$m" & bg+=("$!")
    if (( ${#bg[@]} == 4 )); then wait "${bg[@]}"; bg=(); fi
  done
  (( ${#bg[@]} )) && wait "${bg[@]}"
  for m in "$@"; do
    report "segment_gone_test $m" "$(cat "$RUNS/segment_gone_test-$m.log.rc" 2> /dev/null || echo 1)" \
      "$RUNS/segment_gone_test-$m.log"
  done
}

# editlist_fixtures <test>: the files of editlist_test and dash_threads_test.
editlist_fixtures() {
  local d="$WORK/editlist"
  if [[ ! -f "$d/e.mpd" ]]; then
    rm -rf "$d"; mkdir -p "$d"
    {
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=1000:sample_rate=48000:duration=4" \
        -ac 1 -c:a aac -b:a 128k -movflags frag_keyframe+empty_moov+delay_moov "$d/e.m4a" &&
      ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=1000:sample_rate=48000:duration=4" \
        -ac 1 -c:a aac -b:a 128k -f dash -seg_duration 1 -use_template 1 -use_timeline 0 \
        -init_seg_name init.m4s -media_seg_name 'chunk$Number$.m4s' "$d/e.mpd"
    } > "$WORK/logs/editlist_fixtures.log" 2>&1 || {
      tail -5 "$WORK/logs/editlist_fixtures.log"; echo "FAIL $1: no fixtures"
      FAILED+=("$1 (fixtures)"); return 1; }
  fi
}

run_dash_threads() {
  local log="$RUNS/dash_threads_test-open.log" r
  # shellcheck disable=SC2046
  compile dash_threads_test $(pkg-config --cflags libxml-2.0) && editlist_fixtures dash_threads_test || return
  mkdir -p "$RUNS/manifest" && cp "$WORK/editlist/e.mpd" "$RUNS/manifest/"
  timeout 120 "$BIN/dash_threads_test" "$RUNS/manifest/e.mpd" 3000 > "$log" 2>&1; r=$?
  report "dash_threads_test open, $(grep -m1 '^libxml2' "$log")" "$r" "$log"
}

run_editlist() {
  local d="$WORK/editlist" m f r log
  compile editlist_test && editlist_fixtures editlist_test || return
  for m in "$@"; do
    case "$m" in fmp4) f="$d/e.m4a" ;; dash) f="$d/e.mpd" ;; esac
    log="$RUNS/editlist_test-$m.log"
    timeout 120 "$BIN/editlist_test" "$m" "$f" > "$log" 2>&1; r=$?
    report "editlist_test $m" "$r" "$log"
  done
}

run_seek() {
  local d="$WORK/seek" m mode f log r
  compile seek_test && errors_fixtures seek_test || return
  if [[ ! -f "$d/table_cut.flac" ]]; then
    rm -rf "$d"; mkdir -p "$d"
    python3 -I "$HERE/seek_fixtures.py" "$d" > "$WORK/logs/seek_fixtures.log" 2>&1 || {
      tail -5 "$WORK/logs/seek_fixtures.log"; echo "FAIL seek_test: no fixtures"
      FAILED+=("seek_test (fixtures)"); return; }
  fi
  for m in "$@"; do
    mode=same; [[ "$m" == *=* ]] && mode="${m#*=}"
    f="$d/${m%=*}"; [[ "$mode" == list ]] && f="$WORK/errors/${m%=*}"
    log="$RUNS/seek_test-$m.log"
    timeout 300 "$BIN/seek_test" "$mode" "$f" > "$log" 2>&1; r=$?
    report "seek_test $m" "$r" "$log"
  done
}

# hls_keepalive_mode <mode>: one mode against its own keepalive_http.py; the
# segments must come on one connection (custom-pb), on two with the next
# fetched ahead (custom-pb-multiple), or on one each (custom-io).
hls_keepalive_mode() {
  local m="$1" log="$RUNS/hls_keepalive_test-$1.log" port srv r n conns
  python3 -I "$HERE/keepalive_http.py" "$WORK/keepalive" 0 > "$log.port" 2> "$log.http" &
  srv=$!; echo "$srv" >> "$PIDS"
  port="$(served_port "$log.port" "$srv")" || echo "keepalive_http.py did not start" >> "$log.http"
  timeout 120 "$BIN/hls_keepalive_test" "$m" "$port" > "$log" 2>&1; r=$?
  kill "$srv" 2> /dev/null; wait "$srv" 2> /dev/null
  n="$(grep -c '^GET /seg[0-9]*\.ts ' "$log.http")"
  conns="$(grep '^GET /seg[0-9]*\.ts ' "$log.http" | sed 's/.*conn=//' | sort -u | wc -l)"
  echo "$n segment requests on $conns connection(s)" >> "$log"
  if (( n < 4 )); then
    echo "FAIL every segment is requested ($n)" >> "$log"; r=1
  elif [[ "$m" == custom-pb ]] && (( conns != 1 )); then
    echo "FAIL the segments come on one connection ($conns for $n)" >> "$log"; r=1
  elif [[ "$m" == custom-pb-multiple ]] && (( conns != 2 )); then
    echo "FAIL the segments come on two connections ($conns for $n)" >> "$log"; r=1
  elif [[ "$m" == custom-io ]] && (( conns != n )); then
    echo "FAIL each segment comes on a new connection ($conns for $n)" >> "$log"; r=1
  fi
  report "hls_keepalive_test $m" "$r" "$log"
}

run_hls_keepalive() {
  local d="$WORK/keepalive" m
  compile hls_keepalive_test || return
  if [[ ! -f "$d/hls.m3u8" ]]; then
    rm -rf "$d"; mkdir -p "$d"
    ffmpeg -nostdin -loglevel error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=4" \
      -ac 2 -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod \
      -hls_segment_filename "$d/seg%d.ts" "$d/hls.m3u8" > "$WORK/logs/keepalive_fixtures.log" 2>&1 || {
      tail -5 "$WORK/logs/keepalive_fixtures.log"; echo "FAIL hls_keepalive_test: no fixtures"
      FAILED+=("hls_keepalive_test (fixtures)"); return; }
  fi
  for m in "$@"; do hls_keepalive_mode "$m"; done
}

smb_report() {
  local m="$1" label="smb_client_test ${1%@*}" log="$RUNS/smb_client_test-$1.log"
  [[ "$m" == *@* ]] && label+=" (timeout ${m#*@} s)"
  report "$label" "$(cat "$log.rc" 2> /dev/null || echo 1)" "$log"
}

for c in "${CASES[@]}"; do
  read -r t listed <<< "$c"
  picked "$t" || continue
  # shellcheck disable=SC2086
  read -r -a modes <<< "$(picked_modes "$t" $listed)"
  (( ${#modes[@]} )) || continue
  case "$t" in
    smb_url_test) run_url "${modes[@]}" ;;
    tls_roots_test) run_tls ;;
    open_errors_test) run_open_errors "${modes[@]}" ;;
    smb_client_test) run_smb "${modes[@]}" ;;
    read_errors_test) run_read_errors "${modes[@]}" ;;
    segment_gone_test) run_segment_gone "${modes[@]}" ;;
    editlist_test) run_editlist "${modes[@]}" ;;
    dash_threads_test) run_dash_threads ;;
    seek_test) run_seek "${modes[@]}" ;;
    hls_keepalive_test) run_hls_keepalive "${modes[@]}" ;;
  esac
done

echo "$PASSED passed, ${#FAILED[@]} failed"
if (( ${#FAILED[@]} )); then
  printf 'failed: %s\n' "${FAILED[@]}"
  exit 1
fi
(( PASSED > 0 )) || { echo "no test picked"; exit 1; }
