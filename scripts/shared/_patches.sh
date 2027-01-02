# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# The application of the FFmpeg and mpv patch scripts every platform shares,
# each one behind its toggle (patch_on), and the libsmb2 fixes. Sourced by
# _audio_only.sh, part of it.

# ── ffmpeg patch application (14 scripts, identical on every platform) ──────
# Six are always applied and seven are toggles, of which read_error runs
# two scripts. The web build runs one more after them, patch_ffmpeg_webio.py
# (build_libmpv_web.sh).
# Usage: apply_ffmpeg_patches <ffmpeg_source_dir>
# Requires SCRIPT_DIR to be set to the directory containing this file.
apply_ffmpeg_patches() {
  local ffmpeg_dir="$1"

  # Keep codec long-names alive under --enable-small (CONFIG_SMALL NULLs every
  # AVCodecDescriptor.long_name, which mpv surfaces as the `audio-codec`
  # property). Un-wraps ONLY the .long_name rows in libavcodec/codec_desc.c
  # (~8 KB of strings) so the descriptive codec name survives, while every other
  # --enable-small saving (≈2.8 MB of code/tables) stays intact. Idempotent;
  # no-op when --enable-small is off. Structural fidelity fix — not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_codec_longnames.py" "$ffmpeg_dir"

  # Audio filters refuse values that read or write out of their buffers, and
  # live commands stop leaking expressions (chorus, aecho, pan, mcompand,
  # compand, aiir, aeval, anequalizer, adelay, dynaudnorm, adrc). The typed
  # effects of mpv_audio_kit are checked in Dart, a raw af string is not.
  # Every anchor checked before writing, MARKER-guarded. Safety fix, not
  # user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_filter_bounds.py" "$ffmpeg_dir"

  # alimiter gives the samples it holds when mpv takes it out of a chain that
  # goes on (filter_drain), not only with latency=1. Defect fix, not
  # user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_alimiter_drain.py" "$ffmpeg_dir"

  # A seek in an MP3 of constant bit rate or in a FLAC with a seek table goes
  # where the file says the target is, after checking that it is there,
  # instead of reading or searching the whole file. Not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_quick_seek.py" "$ffmpeg_dir"

  # The length of an MP3 with a large APE or ID3v1 tag at its end: the tag no
  # longer counts as audio. Defect fix, not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_mp3_tail_tags.py" "$ffmpeg_dir"

  # The upstream fixes of the graph filters (headphone, amovie, amix) that
  # FFmpeg 9.0.3 lacks: a leak and wrong samples in headphone, unchecked
  # allocations in amovie, lost timestamps in amix. Each hunk names its
  # FFmpeg commit; drop it when the pinned FFmpeg has them. Defect fix, not
  # user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_graph_filters.py" "$ffmpeg_dir"

  # A refused connect fails at once on Windows: ff_poll(), FFmpeg's poll()
  # over select() where there is no poll.h, waits for a failed connect in the
  # exception set too, where Winsock reports it, instead of until the network
  # timeout (http:// and smb2://). Builds only with winsock2.h. Defect fix,
  # not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_winsock_poll.py" "$ffmpeg_dir"

  # FFmpeg 9.0's HLS demuxer keeps http_persistent and the http_multiple
  # autodetection when s->pb (the playlist, mpv's own stream) has no
  # URLContext, and opens a new connection for a segment AVIOContext
  # without one instead of asserting. Defect fix, not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_hls_keepalive.py" "$ffmpeg_dir"

  # A seek in an HLS stream of MPEG-TS with AAC goes to its target instead of
  # the start of the segment, and the packets after it have their timestamps.
  # Defect fix, not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_hls_seek.py" "$ffmpeg_dir"

  # A DASH manifest no longer frees the parser that other threads use, which
  # crashed two players. Defect fix, not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_dash_threads.py" "$ffmpeg_dir"

  # A seek close to the end of a FLAC without a seek table no longer fails,
  # which ended the file. Defect fix, not user-gated.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_flac_tail.py" "$ffmpeg_dir"

  # libsmb2 patch (toggleable): copies libavformat/libsmb2.c and edits
  # configure, Makefile and protocols.c. Idempotent, and every platform
  # extracts a fresh FFmpeg tree, so it runs on every build. When the user
  # disables it, ffmpeg_common_args also omits --enable-libsmb2.
  if patch_on libsmb2; then
    log "Patching FFmpeg for libsmb2 support..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_libsmb2.py" \
      "$ffmpeg_dir" "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/libsmb2.c"
    record_patch libsmb2
  else
    warn "Skipping disabled patch: libsmb2"
  fi

  # advanced_editlist patch: idempotent (MARKER-guarded), safe on every build.
  if patch_on advanced_editlist; then
    log "Patching FFmpeg mov demuxer: AAC priming of fragmented MP4, none cut at DASH segments..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_advanced_editlist.py" "$ffmpeg_dir"
    record_patch advanced_editlist
  else
    warn "Skipping disabled patch: advanced_editlist"
  fi

  # DASH demuxer keep-alive patch: idempotent, MARKER-guarded.
  if patch_on dash_keepalive; then
    log "Patching FFmpeg DASH demuxer for HTTP keep-alive..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_dash_keepalive.py" "$ffmpeg_dir"
    record_patch dash_keepalive
  else
    warn "Skipping disabled patch: dash_keepalive"
  fi

  # The FFmpeg side of read_error, one toggle with the mpv side: http.c ends
  # a body cut short with EIO after the reconnects, even when one of them
  # gets an error reply (a chunked body without its last chunk is EIO
  # upstream from FFmpeg 9.0.3), and the
  # HLS and DASH demuxers count the segments they lose in the read-only
  # skipped_segments option mpv reads, or with mak_network_hold (set by
  # network_hold) return their error and read them again, a segment the
  # server refuses after a few requests. After dash_keepalive, whose anchors in
  # dashdec.c it leaves alone.
  if patch_on read_error; then
    log "Patching FFmpeg http, HLS and DASH to report read errors..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_http_read_errors.py" "$ffmpeg_dir"
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_segment_skips.py" "$ffmpeg_dir"
    record_patch read_error
  else
    warn "Skipping disabled patch: read_error (FFmpeg side)"
  fi

  # The FFmpeg side of open_error, one toggle with the mpv side: a refused
  # certificate and a name that did not resolve get codes of their own
  # (EIO upstream), and http does not open again on them.
  if patch_on open_error; then
    log "Patching FFmpeg to tell a refused certificate and an unknown host..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_open_errors.py" "$ffmpeg_dir"
    record_patch open_error
  else
    warn "Skipping disabled patch: open_error (FFmpeg side)"
  fi

  # Embedded CA bundle: compile the Mozilla root store into the OpenSSL TLS
  # backend so HTTPS verification works with no on-device cert file (sandboxed
  # macOS, iOS, Android). Text edits MARKER-guarded; the .c/.h are rewritten
  # each run so a refreshed cacert.pem propagates.
  if patch_on embed_cacert; then
    log "Patching FFmpeg to embed the CA root bundle into OpenSSL..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_embed_cacert.py" "$ffmpeg_dir"
    record_patch embed_cacert
  else
    warn "Skipping disabled patch: embed_cacert"
  fi

  # TLS option ca_extra_file: certificates trusted on top of the roots in
  # use (embedded or not), where ca_file replaces them. Reached through
  # stream-lavf-o.
  if patch_on tls_extra_ca; then
    log "Patching FFmpeg's OpenSSL backend with ca_extra_file..."
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_tls_extra_ca.py" "$ffmpeg_dir"
    record_patch tls_extra_ca
  else
    warn "Skipping disabled patch: tls_extra_ca"
  fi

  # Code no audio-only build reaches, and tables built at first use. Last:
  # it reads the sources the others leave. Always applied.
  log "Patching FFmpeg to leave out what an audio build does not reach..."
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/ffmpeg/patch_ffmpeg_size.py" "$ffmpeg_dir"
}

# ── mpv patch application (the shared mpv patch set, every platform) ────────
# Usage: apply_mpv_patches_common <mpv_source_dir>
# Platform-specific mpv patches (patch_utils_mac, patch_ios_*,
# patch_windows_deps) stay inline in the per-platform script.
# _mpv_patch <id> <script.py> <args...> — apply a shared mpv patch unless the
# user disabled <id> in Settings ▸ Patches, and record it. Required patches
# don't go through this gate (they're applied unconditionally).
_mpv_patch() {
  local id="$1" script="$2"; shift 2
  if patch_on "$id"; then
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/$script" "$@"
    record_patch "$id"
  else
    warn "Skipping disabled patch: $id"
  fi
}

apply_mpv_patches_common() {
  local mpv_dir="$1"
  # Stamp the release into mpv's version (see LIBMPV_RELEASE). A tarball has no
  # git history, so mpv's version.h falls back to this file: "v0.41.0+r25".
  printf '%s+%s\n' "$MPV_VERSION" "$LIBMPV_RELEASE" > "$mpv_dir/MPV_VERSION"
  # Build infrastructure (libplacebo + libass made required:false) — never gated.
  # MUST run before strip_libass and strip_mpv_dead, which both assume this form.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_optional_deps.py" "$mpv_dir/meson.build"
  # The property seam of player/command.c, never gated either. Every patch
  # below that adds a property writes its headers, getters and table entries
  # to the three files it creates, not to command.c, so it MUST run first.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_property_seam.py" "$mpv_dir"
  # The state each core keeps for the analysis patches (the PCM tap, the
  # filter taps, the waveform and the loudness), never gated either. Before
  # them.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_core_state.py" "$mpv_dir"
  # No env:// protocol and no env property (mpv 0.42.0): in a library inside
  # an app neither a playlist nor a property expansion may read the
  # environment of the process. Required, not a toggle, after the seam.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_strip_env.py" "$mpv_dir"

  # ── Size-reduction patches (toggleable from Settings ▸ Patches) ──────────────
  # Each strips a subsystem the audio-only consumer (vid=no, vo=null, sid=no,
  # cover-art-as-bytes) never reaches. They default ON (smaller binary); the
  # user restores a feature by disabling the corresponding strip in the TUI,
  # which lists the patch in DISABLED_PATCHES so patch_on returns false here.

  # strip_swscale: make libswscale optional + stub mp_sws_* so mpv links without
  # it (paired with ffmpeg --disable-swscale). Coupled to strip_mpv_dead via
  # swscale_stripped() because vo_tct.c/vo_kitty.c #include <libswscale/...>
  # directly and are only removed by strip_mpv_dead — so we keep libswscale
  # whenever either strip is off. Idempotent (meson.build, common/av_log.c,
  # video/sws_utils.c).
  if swscale_stripped; then
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_swscale_optional.py" "$mpv_dir"
    record_patch strip_swscale
  else
    warn "Keeping libswscale (strip_swscale or strip_mpv_dead disabled)"
  fi

  # strip_libass: no libass (subtitle and OSD text), stubbed so that the core
  # still links. Required, not a toggle: no build has its font libraries.
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_strip_libass.py" "$mpv_dir"
  record_patch strip_libass

  # strip_mpv_dead: strip dead mpv subsystems unused by an audio-only consumer —
  # the GPU/shader render stack (vo_gpu/vo_gpu_next + video/out/gpu/* — unlocks
  # libplacebo renderer dead-strip), screenshot, encode mode, bitmap-subtitle
  # decode, vo_tct/vo_kitty and the default keybindings table. Idempotent; stubs
  # all cross-TU symbols. (Disabling this also forces libswscale to be kept —
  # see swscale_stripped().)
  _mpv_patch strip_mpv_dead     patch_strip_mpv_dead.py     "$mpv_dir"

  # strip_win_resources: drop the Windows icon/manifest/version resources (~267K
  # of PE .rsrc) — only meaningful for the mpv.exe player, dead weight in a
  # libmpv DLL. No-op off Windows (the resource block is win32-gated). Idempotent.
  _mpv_patch strip_win_resources patch_strip_win_resources.py "$mpv_dir"

  # ── Optional feature patches — toggleable from Settings ▸ Patches. ───────────
  _mpv_patch afmt_reset         patch_afmt_reset.py         "$mpv_dir/options/m_option.c"
  _mpv_patch prefetch           patch_prefetch.py           "$mpv_dir"
  _mpv_patch audio_output_state patch_audio_output_state.py "$mpv_dir"
  # exclusive_output: audio-exclusive-state tells whether the output has the
  # device for itself. Two players of one app no longer take it from each other
  # on macOS, and Windows and PipeWire play shared when they do not get it.
  _mpv_patch exclusive_output   patch_exclusive_output.py   "$mpv_dir"
  # soft_volume: a volume of 12 or less was silence on an output that takes
  # 16 or 32-bit samples.
  _mpv_patch soft_volume        patch_soft_volume.py        "$mpv_dir"
  _mpv_patch embedded_cover_art patch_embedded_cover_art.py "$mpv_dir"
  _mpv_patch pcm_tap            patch_pcm_tap.py            "$mpv_dir"
  # pcm_stream: live PCM input (mak-pcm://<id> and the mak_pcm_* C API).
  # Required, not a toggle: mpv.def lists the mak_pcm_* names, which must
  # resolve in the Windows link (the other export lists use a glob).
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_pcm_stream.py" "$mpv_dir"
  _mpv_patch bulk_analysis      patch_bulk_analysis.py      "$mpv_dir"
  # loudness_scan layers on bulk_analysis (its anchors live in that
  # patch's output and the scan rides the same decode pass), so it is
  # skipped — with a warning — when bulk_analysis is disabled.
  if patch_on bulk_analysis; then
    # Part of bulk_analysis, on its functions: the exact reads of a track.
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/shared/patch_track_reader.py" "$mpv_dir"
    _mpv_patch loudness_scan    patch_loudness_scan.py      "$mpv_dir"
  elif patch_on loudness_scan; then
    warn "Skipping loudness_scan: it requires bulk_analysis (disabled)"
  fi
  # filter_label_tap also feeds the progressive waveform from the af chain
  # (mak_waveform_tap_in). It builds without bulk_analysis, but
  # bulk_analysis without it never grows a progressive or rolling envelope.
  if patch_on bulk_analysis && ! patch_on filter_label_tap; then
    warn "filter_label_tap disabled: the progressive and rolling waveform of bulk_analysis gets no frames"
  fi
  _mpv_patch filter_label_tap   patch_filter_label_tap.py   "$mpv_dir"
  _mpv_patch chain_eof          patch_chain_eof.py          "$mpv_dir"
  # gapless_tail: an output underrun in the tail of a gapless end no
  # longer leaves that tail unplayed (keep-open parked with it queued).
  _mpv_patch gapless_tail       patch_gapless_tail.py       "$mpv_dir"
  # end_wakeup: a range cut with end or length before the output's queue is
  # full starts at once, instead of at the player's next event.
  _mpv_patch end_wakeup         patch_end_wakeup.py         "$mpv_dir"
  # position_speed: the position stays where it is when the speed changes,
  # while the output plays what was made at the speed before.
  _mpv_patch position_speed     patch_position_speed.py     "$mpv_dir"
  # keep_open_park: keep-open-parked tells the park of keep-open from a
  # pause of the client in the tail, which pauses at once instead of
  # draining the output first.
  _mpv_patch keep_open_park     patch_keep_open_park.py     "$mpv_dir"
  # entry_tail: the end of a file is heard also when the next entry has a
  # start, or does not open.
  _mpv_patch entry_tail         patch_entry_tail.py         "$mpv_dir"
  _mpv_patch lavfi_eof_passthrough patch_lavfi_eof_passthrough.py "$mpv_dir"
  _mpv_patch hotplug_core_thread patch_hotplug_core_thread.py "$mpv_dir"
  _mpv_patch playlist_prev_dos_path patch_playlist_prev_dos_path.py "$mpv_dir"
  _mpv_patch chapter_list_reset patch_chapter_list_reset.py "$mpv_dir"
  _mpv_patch playlist_no_current patch_playlist_no_current.py "$mpv_dir"
  # seek_while_loading: a seek sent while a file opens is kept and made at
  # the start of its playback, as start is, instead of refused.
  _mpv_patch seek_while_loading patch_seek_while_loading.py "$mpv_dir"
  # start_preroll: an entry with start decodes from 0.5 s before it, and so
  # does a seek in an MP3, so both are right from the first sample.
  _mpv_patch start_preroll      patch_start_preroll.py      "$mpv_dir"
  # fd_pread: each stream of an fd://N (an Android content:// URI) reads at
  # its own position, so the prefetch of the same entry does not move the
  # offset the current file reads at.
  _mpv_patch fd_pread           patch_fd_pread.py           "$mpv_dir"
  # af_command_args: a successful af-command updates the arguments af and
  # the filter keep, so a seek, a track switch or the next file keeps the
  # value; a lavfi graph plays it again instead, and a command sent before
  # a graph starts waits for it. The af-command-saves-args and
  # af-command-replays-graphs flags tell a client so.
  _mpv_patch af_command_args    patch_af_command_args.py    "$mpv_dir"
  # read_error: the demuxer-read-error and demuxer-skipped-segments
  # properties and the END_FILE fields that tell a file cut short by a read
  # error from one that ended, and a seek after the error tries the read
  # again. The FFmpeg side of the same toggle (apply_ffmpeg_patches) fixes
  # the EIO of http.c and counts the segments; without it the count stays 0.
  _mpv_patch read_error         patch_read_error.py         "$mpv_dir"
  # open_error: why a file failed to open (the network, the content, a
  # block, the server) in the two END_FILE fields read_error adds. Its
  # anchors are upstream text, but the fields are read_error's: skipped,
  # with a warning, when read_error is disabled.
  if patch_on read_error; then
    _mpv_patch open_error       patch_open_error.py         "$mpv_dir"
  elif patch_on open_error; then
    warn "Skipping open_error: it requires read_error (disabled)"
  fi
  # gapless_chain: the audio filters, with their state and the samples they
  # hold back, go on from one file to the next of a gapless change, so a
  # stateful filter (equalizer, limiter, afir) no longer clicks at the join.
  _mpv_patch gapless_chain      patch_gapless_chain.py      "$mpv_dir"
  # gapless_range: the same for entries cut with end and start, cut before the
  # filters at a gapless change. Its anchors live in gapless_chain's output.
  if patch_on gapless_chain; then
    _mpv_patch gapless_range    patch_gapless_range.py      "$mpv_dir"
  elif patch_on gapless_range; then
    warn "Skipping gapless_range: it requires gapless_chain (disabled)"
  fi
  # filter_drain: a filter taken out while a file plays gives the samples it
  # holds first, and no frame between two filters is lost. alimiter needs its
  # FFmpeg patch for it (alimiter_drain). Its anchors live in chain_eof's
  # output.
  if patch_on chain_eof; then
    _mpv_patch filter_drain     patch_filter_drain.py       "$mpv_dir"
  elif patch_on filter_drain; then
    warn "Skipping filter_drain: it requires chain_eof (disabled)"
  fi
  # effect_time: the position, a seek, an A-B loop, start and end are right
  # with an effect that changes how long the audio lasts (asetrate, atempo).
  _mpv_patch effect_time      patch_effect_time.py        "$mpv_dir"
  # audio_params: an observer of audio-params is told each new format.
  _mpv_patch audio_params     patch_audio_params.py       "$mpv_dir"
  # network_hold: with network-hold on, a read error holds the file at the
  # end of what it read, and a failed open for the network holds the
  # playlist, instead of the next entry. A source the server no longer has is
  # held too, and demuxer-read-skip goes past one of its segments. Needs
  # read_error and open_error.
  if patch_on read_error && patch_on open_error; then
    _mpv_patch network_hold     patch_network_hold.py       "$mpv_dir"
  elif patch_on network_hold; then
    warn "Skipping network_hold: it requires read_error and open_error"
  fi
  # NOTE: the `timer_resolution` patch is Windows-only (it edits the
  # win32-only osdep/timer-win32.c), so it lives in patches/mpv/windows/ and
  # is applied — still toggleable via `patch_on timer_resolution` — inline in
  # build_libmpv_windows.sh, not from this shared function.
}

# ── libsmb2 source patch (Apple platforms — shared by macOS + iOS) ──────────
# libsmb2 only runs find_package(GSSAPI) on iOS, not macOS. Patch
# CMakeLists to use APPLE so it covers both.
apply_libsmb2_apple_patch() {
  local smb2_dir="$1"
  if ! grep -q 'elseif(APPLE)' "$smb2_dir/CMakeLists.txt"; then
    sed -i '' 's/elseif(IOS)/elseif(APPLE)/' "$smb2_dir/CMakeLists.txt"
  fi
}

# apply_libsmb2_bionic_patch <dir>: compat.c uses ENXIO under __ANDROID__ but
# includes <errno.h> only in #if _WINDOWS blocks.
apply_libsmb2_bionic_patch() {
  local compat="$1/lib/compat.c"
  if [[ -f "$compat" ]] && ! head -3 "$compat" | grep -q 'errno.h'; then
    sed -i.bak '1a\
#include <errno.h>
' "$compat" && rm -f "$compat.bak"
  fi
}

# ── libsmb2 for MinGW, GNU and llvm (both define __MINGW32__ and _WIN32) ─────
# Runs once on a tree: a second run would wrap asprintf.h again, so a marker
# keeps it from that.
apply_libsmb2_mingw_patch() {
  local dir="$1"
  [[ -f "$dir/.mingw_patched" ]] && return
  # Applies cleanly to both GNU MinGW and llvm-mingw (llvm-mingw also defines
  # __MINGW32__ / _WIN32, which is what these gates check).
  sed -i 's/^typedef int t_socket;/#if !defined(_WIN32)\ntypedef int t_socket;\n#endif/' \
      "$dir/include/smb2/libsmb2.h"
  sed -i 's/^int random(void);/long random(void);/' "$dir/lib/compat.h"
  # libsmb2 6.x redeclares gethostname() with a size_t length on __MINGW32__;
  # winsock2.h already declares it with int — drop the conflicting prototype.
  sed -i '/^int gethostname(char\* name, size_t len);/d' "$dir/lib/compat.h"
  # Inject `<stdlib.h>` UNCONDITIONALLY at line 1 so rand()/srand()
  # (substitutions below) are visible regardless of #ifdef platform branch.
  # GCC tolerates implicit declarations as warnings; clang on llvm-mingw
  # aarch64 errors out (`-Wimplicit-function-declaration`). The file already
  # has many `#include <stdlib.h>` but each is inside a different platform
  # #ifdef and none are active on MinGW. Idempotency: check line 1 exactly.
  if [[ "$(head -1 "$dir/lib/compat.c")" != "#include <stdlib.h>" ]]; then
    sed -i '1i #include <stdlib.h>' "$dir/lib/compat.c"
  fi
  sed -i 's/return smb2_random();/return rand();/'           "$dir/lib/compat.c"
  sed -i 's/smb2_srandom(seed);/srand(seed);/'              "$dir/lib/compat.c"
  sed -i 's/return getpid_num();/return (int)GetCurrentProcessId();/' "$dir/lib/compat.c"
  sed -i 's/return login_num;/buf[0] = 0; return 0;/'       "$dir/lib/compat.c"
  sed -i 's/^int random(void)/long random(void)/' "$dir/lib/compat.c"
  sed -i '1i #ifndef __MINGW32__' "$dir/include/asprintf.h"
  echo '#endif /* !__MINGW32__ */' >> "$dir/include/asprintf.h"
  sed -i 's/#ifndef _MSC_VER/#if !defined(_MSC_VER) \&\& !defined(_WIN32)/' \
      "$dir/lib/socket.c"
  touch "$dir/.mingw_patched"
}

# ── libsmb2 post-install fixes (every platform) ─────────────────────────────
# Fix 1 — libsmb2.h uses size_t/uint8_t/SMB2_GUID_SIZE without including the
#         needed headers. Inject the missing includes.
# Fix 2 — installed .pc misses the smb2/ include subdir. On Apple platforms,
#         also append the framework set GSS+CoreFoundation+resolv (+ krb5 on
#         macOS only) needed by Kerberos symbols.
# Usage: apply_libsmb2_post_install_fixes <prefix> <platform>
#        platform: macos | ios | tvos | linux | windows
apply_libsmb2_post_install_fixes() {
  local prefix="$1" platform="$2"
  local hdr="$prefix/include/smb2/libsmb2.h"
  local pc="$prefix/lib/pkgconfig/libsmb2.pc"

  # `-i` flavor depends on the build HOST (where sed runs), not the
  # target platform of the binary. BSD sed (macOS) needs an empty
  # argument; GNU sed (Linux) takes none.
  local sed_inplace=(-i)
  [[ "$(uname -s)" == "Darwin" ]] && sed_inplace=(-i '')

  if [[ -f "$hdr" ]] && ! grep -q 'stddef.h' "$hdr"; then
    # Inject the missing system includes at line 1. BSD sed's `1i\`
    # requires every continuation line to end with a backslash AND
    # the final line to NOT have a trailing newline before the
    # closing quote — incompatible with GNU's looser form. Use a
    # here-doc-built temp file instead so the script is portable
    # across both seds without quoting tricks.
    local injected
    injected="$(mktemp)"
    {
      printf '#include <time.h>\n'
      printf '#include <stdint.h>\n'
      printf '#include <stddef.h>\n'
      printf '#include "smb2.h"\n'
      if [[ "$platform" == windows ]]; then
        printf '%s\n' '#if defined(_WIN32) && !defined(_WINDOWS)' '#include <winsock2.h>' \
          'typedef SOCKET t_socket;' '#define SMB2_INVALID_SOCKET INVALID_SOCKET' '#endif'
      fi
      cat "$hdr"
    } > "$injected"
    mv "$injected" "$hdr"
  fi

  if [[ -f "$pc" ]] && ! grep -q 'includedir}/smb2' "$pc"; then
    sed "${sed_inplace[@]}" 's|Cflags: -I${includedir}|Cflags: -I${includedir} -I${includedir}/smb2|' "$pc"
    case "$platform" in
      macos)
        sed "${sed_inplace[@]}" 's|Libs: -L${libdir} -lsmb2|Libs: -L${libdir} -lsmb2 -framework GSS -framework CoreFoundation -lresolv -lkrb5|' "$pc"
        ;;
      ios)
        sed "${sed_inplace[@]}" 's|Libs: -L${libdir} -lsmb2|Libs: -L${libdir} -lsmb2 -framework GSS -framework CoreFoundation -lresolv|' "$pc"
        ;;
      windows)
        sed "${sed_inplace[@]}" 's|Libs: -L${libdir} -lsmb2|Libs: -L${libdir} -lsmb2 -lws2_32|' "$pc"
        ;;
      tvos)
        # tvOS has no GSS framework, so libsmb2 builds without Kerberos.
        sed "${sed_inplace[@]}" 's|Libs: -L${libdir} -lsmb2|Libs: -L${libdir} -lsmb2 -framework CoreFoundation -lresolv|' "$pc"
        ;;
    esac
  fi
}
