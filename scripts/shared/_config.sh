# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# The shared FFmpeg configure and mpv meson arguments, and the audit of the
# configuration they produced (verify_ffmpeg_config, verify_mpv_config).
# Sourced by _audio_only.sh, part of it.

# swscale_stripped — true only when libswscale can actually be dropped. That
# needs BOTH reduction patches on:
#   - strip_swscale   severs mpv's own libswscale link (stubs mp_sws_*) and
#                     pairs with ffmpeg --disable-swscale, AND
#   - strip_mpv_dead  removes video/out/vo_tct.c + vo_kitty.c, the only TUs that
#                     `#include <libswscale/swscale.h>` directly — they fail to
#                     compile once the libswscale headers are gone.
# If the user keeps the GPU/terminal-VO stack (strip_mpv_dead disabled) we must
# therefore keep libswscale too, regardless of the strip_swscale checkbox. Both
# ffmpeg_common_args (--disable-swscale vs --enable-swscale) and the mpv patch
# application below pivot on this single predicate so the two sides never
# disagree.
swscale_stripped() {
  patch_on strip_swscale && patch_on strip_mpv_dead
}

# libass_stripped — true when the libass subtitle/OSD stack must be removed.
# libass can only be KEPT when BOTH strip_libass AND strip_mpv_dead are disabled:
# the real sub/sd_ass.c + sub/ass_mp.c reference the subtitle decode/draw infra
# (lavc_conv_*, sd_filter_sdh, mp_get_sub_bb_list / sub-bitmap draw_bmp) that
# strip_mpv_dead removes — so stripping the dead mpv subsystems also forces
# libass out (otherwise the final mpv link fails with those undefined refs).
# Mirrors swscale_stripped()'s coupling to strip_mpv_dead. Every libass site
# (patch application, font-stack build, link flags, HAVE_LIBASS audit, verify)
# pivots on THIS predicate so the two sides never disagree.
libass_stripped() {
  patch_on strip_libass || patch_on strip_mpv_dead
}

# decoder_on <name> — true if <name> is in the (possibly user-overridden)
# AUDIO_DECODERS list. Lets the config audit assert presence only for decoders
# actually selected, so a trimmed selection never trips verify_ffmpeg_config.
decoder_on() {
  case ",${AUDIO_DECODERS:-}," in
    *",$1,"*) return 0 ;;
    *) return 1 ;;
  esac
}

# _ao_upper <token> — uppercase a component token for its CONFIG_* macro name
# (bash 3.2-safe; avoids ${var^^} which is bash 4+).
_ao_upper() { printf '%s' "$1" | tr '[:lower:]' '[:upper:]'; }

# ── ffmpeg configure: shared flags ───────────────────────────────────────────
# Per-platform script appends its own toolchain / SDK / TLS-backend / hwaccel
# flags after expanding $(ffmpeg_common_args).
ffmpeg_common_args() {
  # LTO flag: ffmpeg's `--enable-lto=thin` becomes `-flto=thin` which Clang
  # accepts (and prefers) but upstream GCC rejects. Probe $CC and emit the
  # right flavour. Plain `--enable-lto` (= `-flto`) is portable and what GCC
  # gets; Clang gets the thin variant for build parallelism.
  local _ffmpeg_lto_flag="--enable-lto"
  local _cc="${CC:-cc}"; _cc="${_cc##* }"
  if "$_cc" --version 2>/dev/null | grep -qiE 'clang|llvm'; then
    _ffmpeg_lto_flag="--enable-lto=${CLANG_LTO:-thin}"
  fi
  # libsmb2 is gated by its (toggleable) ffmpeg patch. When the user disables
  # it in Settings ▸ Patches, drop the protocol token and omit --enable-libsmb2
  # so configure never sees an option it was never patched to understand.
  local _smb2_proto="" _smb2_flag=""
  if patch_on libsmb2; then
    _smb2_proto=",libsmb2"
    _smb2_flag="--enable-libsmb2"
  fi
  # Optimize ffmpeg for size (default ON; FFMPEG_SMALL=0 to disable). Trades a
  # little decode CPU for smaller libav* code; measured per-codec impact is
  # modest for the audio path. Gated so the size/CPU delta is easy to isolate.
  local _small_flag=""
  [[ "${FFMPEG_SMALL:-1}" == "1" ]] && _small_flag="--enable-small"
  # libswscale is the pixel-scaler. The audio-only consumer (vid=no, vo=null,
  # sid=no, cover-art-as-bytes) never scales a pixel, so the swscale reduction
  # patch drops it (~1.5M). When that strip is disabled — i.e. the user wants the
  # video/render path back — ffmpeg must BUILD swscale so mpv's required
  # `dependency('libswscale')` resolves via pkg-config. swscale_stripped()
  # couples this to strip_mpv_dead (see its definition above).
  local _swscale_flag="--enable-swscale"
  swscale_stripped && _swscale_flag="--disable-swscale"
  # License (see gpl_build). --enable-version3 stays on in both builds:
  # OpenSSL 3 is Apache-2.0, which is incompatible with the (L)GPLv2 but not
  # with version 3 (FFmpeg's LICENSE.md says so of its Apache-2.0 libraries;
  # what it says of OpenSSL is about the old OpenSSL license), so FFmpeg
  # links it under the LGPLv3. Configure enforces that only with
  # --enable-gpl ("OpenSSL >=3.0.0 requires --enable-version3") and would
  # build an LGPLv2.1 FFmpeg with OpenSSL 3 without a word;
  # verify_ffmpeg_config asserts CONFIG_VERSION3 instead.
  local _gpl_flag="" _rubberband_flag=""
  if gpl_build; then
    _gpl_flag="--enable-gpl"
    _rubberband_flag="--enable-librubberband"
  fi
  cat <<EOF
--enable-static
--disable-shared
--disable-programs
--disable-doc
--disable-debug
${_small_flag}
--enable-avcodec
--enable-avfilter
--enable-avformat
--enable-avutil
--enable-swresample
${_swscale_flag}
--disable-avdevice
--disable-protocols
--enable-protocol=file,http,https,httpproxy,tcp,udp,tls,data,pipe,async,cache,crypto,subfile${_smb2_proto}
--enable-demuxers
--disable-decoders
--enable-decoder=$AUDIO_DECODERS
--disable-encoders
--disable-muxers
--enable-muxer=spdif
--disable-filters
--enable-filter=$AUDIO_FILTERS
--disable-parsers
--enable-parser=$AUDIO_PARSERS
--disable-bsfs
--enable-bsf=$AUDIO_BSFS
--disable-outdevs
--disable-indevs
--enable-zlib
--disable-bzlib
--enable-lzma
--disable-iconv
--enable-network
${_gpl_flag}
--enable-version3
--enable-libxml2
${_smb2_flag}
${_rubberband_flag}
--enable-openssl
--disable-mbedtls
--disable-sdl2
--disable-xlib
--disable-libdrm
--disable-vaapi
--disable-vdpau
--disable-hwaccels
--disable-vulkan
--disable-pixelutils
${_ffmpeg_lto_flag}
EOF
}

# ── mpv meson: shared flags ─────────────────────────────────────────────────
# Per-platform script appends audio-output backends and any platform-specific
# overrides (cross-file, native-file, link args) after expanding
# \$(mpv_common_args). \`auto_features=disabled\` flips every \`auto\` feature
# off; the optional-deps patch makes libplacebo / libass not-required so
# unbuilt deps don't fail configure.
# Two are set off by name. lua is a combo, not a feature, so auto_features
# does not reach it: its `auto` takes any lua or luajit pkg-config finds,
# and with it the scripting a client could load. libcurl (mpv 0.42.0) is a
# second HTTP and TLS stack, which would bypass FFmpeg's protocol whitelist
# and its patches (embed_cacert, read_error): off by name, whatever a
# platform's sysroot holds.
mpv_common_args() {
  # License (see gpl_build). -Dgpl=false does not turn rubberband off (mpv's
  # rubberband feature does not depend on gpl), so both are set.
  local _gpl=false _rubberband=disabled
  if gpl_build; then
    _gpl=true
    _rubberband=enabled
  fi
  cat <<EOF
-Db_lto=true
-Doptimization=s
-Dauto_features=disabled
-Dgpl=${_gpl}
-Dlibmpv=true
-Dcplayer=false
-Dbuild-date=false
-Dtests=false
-Dgl=disabled
-Dplain-gl=disabled
-Drubberband=${_rubberband}
-Dzlib=enabled
-Dlua=disabled
-Dlibcurl=disabled
EOF
}

# ── Build-time config audit ─────────────────────────────────────────────────
# Catches the silent auto-detect-disabled bug class: a `--enable-foo` flag
# passes through configure without error but ends up as `#define CONFIG_FOO 0`
# in config.h because the probe failed to find headers / pkg-config / a
# subordinate dependency. Without this audit the build proceeds, links a
# stub'd-out function in place of the real one, and the failure only shows
# at runtime as a confusing "X has not been registered" / "ENOSYS" message
# (e.g. ffmpeg's CONFIG_JNI=0 → audiotrack errors with
# "No Java virtual machine has been registered" on Android).
#
# Each verify_*_config function aborts the build via `die` on first
# mismatch — ~1 second after configure returns — instead of after the
# 10-min compile + flaky on-device smoke that would otherwise reveal it.

# Asserts a `#define <key> <expected>` line exists in <file>. Treats a
# missing line as `#define <key> 0` (ffmpeg / mpv conventions both omit
# disabled features rather than emit `#define CONFIG_X 0`).
assert_define() {
  local file="$1" key="$2" expected="$3"
  local actual
  actual=$(awk -v k="$key" '$1=="#define" && $2==k {print $3; found=1; exit}
                            END { if (!found) print "0" }' "$file")
  if [[ "$actual" != "$expected" ]]; then
    die "Config audit: $(basename "$file"): $key=$actual (expected $expected)"
  fi
}

# Audits ffmpeg's post-configure config files. Call from each
# build_libmpv_<platform>.sh right after `./configure` returns.
#
# ffmpeg 6+ splits its compile-time configuration across two files:
#   - config.h            : global flags (CONFIG_AUDIOTOOLBOX,
#                           CONFIG_LIBSMB2, CONFIG_LIBXML2, CONFIG_JNI,
#                           the *_VA / *_TOOLBOX hwaccel toggles, …).
#   - config_components.h : per-component opt-ins
#                           (CONFIG_*_DECODER, CONFIG_*_PARSER,
#                            CONFIG_*_BSF, CONFIG_*_DEMUXER, …).
# `assert_define` is called against whichever file owns each key.
#
# Usage: verify_ffmpeg_config <ffmpeg_build_dir> <platform>
verify_ffmpeg_config() {
  local dir="$1" platform="$2"
  local cfg="$dir/config.h"
  local cmp="$dir/config_components.h"
  [[ -f "$cfg" ]] || die "verify_ffmpeg_config: $cfg not found (call after ./configure)"
  [[ -f "$cmp" ]] || die "verify_ffmpeg_config: $cmp not found (call after ./configure)"

  log "Auditing ffmpeg config for $platform..."

  # ── Required across every platform ───────────────────────────────────
  # SMB2/3 protocol (Samba / NAS playback) — adaptive: assert ON when the
  # libsmb2 patch is enabled, OFF when the user disabled it in Settings.
  if patch_on libsmb2; then
    assert_define "$cfg" "CONFIG_LIBSMB2" "1"
  else
    assert_define "$cfg" "CONFIG_LIBSMB2" "0"
  fi
  # libxml2 — required by the DASH demuxer's manifest parser (Plex etc).
  assert_define "$cfg" "CONFIG_LIBXML2"   "1"

  # License (see gpl_build): (L)GPL version 3 in both builds, never nonfree,
  # GPL only in the opt-in build, the only one that links librubberband.
  assert_define "$cfg" "CONFIG_VERSION3" "1"
  assert_define "$cfg" "CONFIG_NONFREE"  "0"
  if gpl_build; then
    assert_define "$cfg" "CONFIG_GPL"           "1"
    assert_define "$cfg" "CONFIG_LIBRUBBERBAND" "1"
  else
    assert_define "$cfg" "CONFIG_GPL"           "0"
    assert_define "$cfg" "CONFIG_LIBRUBBERBAND" "0"
  fi

  # The spdif muxer behind audio-spdif. Without it ad_spdif drops every
  # packet with no log, so a passthrough file plays nothing.
  assert_define "$cmp" "CONFIG_SPDIF_MUXER" "1"

  if [[ "$platform" == "web" ]]; then
    # The browser does the transport and TLS: no sockets, no OpenSSL, the
    # protocols that read memory and WasmFS, and http, https and blob: URLs
    # through fetch (webio), which the HLS and DASH demuxers open too.
    assert_define "$cfg" "CONFIG_OPENSSL"         "0"
    assert_define "$cfg" "CONFIG_NETWORK"         "0"
    assert_define "$cmp" "CONFIG_FILE_PROTOCOL"   "1"
    assert_define "$cmp" "CONFIG_DATA_PROTOCOL"   "1"
    assert_define "$cmp" "CONFIG_HTTP_PROTOCOL"   "0"
    assert_define "$cmp" "CONFIG_WEBIO_HTTP_PROTOCOL"    "1"
    assert_define "$cmp" "CONFIG_WEBIO_HTTPS_PROTOCOL"   "1"
    assert_define "$cmp" "CONFIG_WEBIO_MAKBLOB_PROTOCOL" "1"
    assert_define "$cmp" "CONFIG_HLS_DEMUXER"     "1"
    assert_define "$cmp" "CONFIG_DASH_DEMUXER"    "1"
  else
    # TLS backend: OpenSSL on every platform. We deliberately avoid
    # SecureTransport on Apple — Apple deprecated it (no TLS 1.3, on its
    # way out of upstream curl/ffmpeg). Assert it is OFF too, to catch a
    # future regression that would silently re-enable both backends.
    assert_define "$cfg" "CONFIG_OPENSSL"         "1"
    case "$platform" in
      macos|ios|tvos) assert_define "$cfg" "CONFIG_SECURETRANSPORT" "0" ;;
    esac
    # An https source opens https over tls, and through http-proxy (or the
    # http_proxy variable) tls opens an httpproxy:// URL: without httpproxy
    # every https source fails with "Protocol not found" behind a proxy.
    assert_define "$cmp" "CONFIG_HTTPS_PROTOCOL"     "1"
    assert_define "$cmp" "CONFIG_TLS_PROTOCOL"       "1"
    assert_define "$cmp" "CONFIG_HTTPPROXY_PROTOCOL" "1"
  fi

  # Full 1:1 audit: EVERY selected decoder and filter must have actually
  # compiled (CONFIG_X=1). This catches a flag that passed ./configure but
  # silently produced CONFIG_X=0 (missing header / unmet sub-dependency) —
  # which would otherwise surface only at runtime as "file fails to play" or
  # "filter not found". The selection drives it, so a trimmed build asserts
  # exactly what it asked for. Apple-only AudioToolbox decoders are excluded
  # here and asserted per-platform below (they only compile on Apple).
  local _appleonly=" aac_at alac_at mp3_at "
  local _tok
  for _tok in $(printf '%s' "$AUDIO_DECODERS" | tr ',' ' '); do
    case "$_appleonly" in *" $_tok "*) continue ;; esac
    assert_define "$cmp" "CONFIG_$(_ao_upper "$_tok")_DECODER" "1"
  done
  for _tok in $(printf '%s' "$AUDIO_FILTERS" | tr ',' ' '); do
    assert_define "$cmp" "CONFIG_$(_ao_upper "$_tok")_FILTER" "1"
  done
  # Parser coverage: every whitelisted parser must have compiled. A decoder
  # advertised WITHOUT its companion raw-stream parser would silently fail on
  # bare elementary streams (e.g. truehd/mlp without the `mlp` parser) while
  # still passing the decoder audit above — this closes that blind spot.
  for _tok in $(printf '%s' "$AUDIO_PARSERS" | tr ',' ' '); do
    assert_define "$cmp" "CONFIG_$(_ao_upper "$_tok")_PARSER" "1"
  done
  # BSF coverage: same idea for the auto-inserted bitstream filters.
  for _tok in $(printf '%s' "$AUDIO_BSFS" | tr ',' ' '); do
    assert_define "$cmp" "CONFIG_$(_ao_upper "$_tok")_BSF" "1"
  done

  # Audio-only invariant: the 4 most common video decoders MUST be off.
  # If one is present, the binary is at least 30% larger than necessary
  # (and the audio-only branding is a lie).
  assert_define "$cmp" "CONFIG_H264_DECODER" "0"
  assert_define "$cmp" "CONFIG_HEVC_DECODER" "0"
  assert_define "$cmp" "CONFIG_VP9_DECODER"  "0"
  assert_define "$cmp" "CONFIG_AV1_DECODER"  "0"

  # ── AudioToolbox decoders: Apple-only ────────────────────────────────
  # Even though the AUDIO_DECODERS whitelist lists them on every
  # platform, ffmpeg's configure silently skips them when
  # AudioToolbox.framework is absent from the cross sysroot. Assert
  # both branches to catch a future toolchain regression.
  case "$platform" in
    macos|ios|tvos)
      # Adaptive: assert each AudioToolbox decoder present only when selected,
      # and AudioToolbox itself enabled when any of them is.
      for _d in "aac_at:AAC_AT" "alac_at:ALAC_AT" "mp3_at:MP3_AT"; do
        if decoder_on "${_d%%:*}"; then
          assert_define "$cmp" "CONFIG_${_d##*:}_DECODER" "1"
        fi
      done
      if decoder_on aac_at || decoder_on alac_at || decoder_on mp3_at; then
        assert_define "$cfg" "CONFIG_AUDIOTOOLBOX" "1"
      fi
      ;;
    *)
      # Non-Apple: the *_at decoders never compile (no AudioToolbox), so they
      # must be off regardless of selection.
      assert_define "$cmp" "CONFIG_AAC_AT_DECODER"  "0"
      assert_define "$cmp" "CONFIG_ALAC_AT_DECODER" "0"
      assert_define "$cmp" "CONFIG_MP3_AT_DECODER"  "0"
      ;;
  esac

  # ── Platform-specific ─────────────────────────────────────────────────
  case "$platform" in
    android)
      # JNI bootstrap — without it, av_jni_set_java_vm becomes a stub
      # returning AVERROR(ENOSYS), audiotrack reports "no JVM registered"
      # at runtime and falls back to opensles (slower, no audio focus).
      assert_define "$cfg" "CONFIG_JNI"        "1"
      # Audio-only: mediacodec is the Android hardware video decoder.
      assert_define "$cfg" "CONFIG_MEDIACODEC" "0"
      ;;
    windows)
      # No DirectX video acceleration in audio-only build.
      assert_define "$cfg" "CONFIG_D3D11VA" "0"
      assert_define "$cfg" "CONFIG_DXVA2"   "0"
      ;;
    macos|ios|tvos)
      # No HW video acceleration in audio-only build.
      assert_define "$cfg" "CONFIG_VIDEOTOOLBOX" "0"
      ;;
  esac

  ok "ffmpeg config audit passed ($platform)"
}

# Audits mpv's post-configure `config.h` (meson convention:
# `#define HAVE_<X> 1`). Call from each build_libmpv_<platform>.sh
# right after `meson setup` returns.
#
# Usage: verify_mpv_config <mpv_build_dir> <platform>
verify_mpv_config() {
  local dir="$1" platform="$2"
  local cfg="$dir/config.h"
  [[ -f "$cfg" ]] || die "verify_mpv_config: $cfg not found (call after meson setup)"

  log "Auditing mpv config.h for $platform..."

  # ── Cross-platform must-haves ─────────────────────────────────────────
  assert_define "$cfg" "HAVE_LIBPLACEBO" "1"
  # Off by name (lua is a combo, not a feature) or out of reach: a second
  # HTTP stack (libcurl) or disc reader (dvda) would bypass the FFmpeg one.
  assert_define "$cfg" "HAVE_LUA" "0"
  assert_define "$cfg" "HAVE_LIBCURL" "0"
  assert_define "$cfg" "HAVE_DVDA" "0"
  # libass: adaptive. Stripped by default (audio-only: sid=no, vo=null) → HAVE
  # is 0; when the user disables BOTH strip_libass AND strip_mpv_dead (see
  # libass_stripped) the whole font stack is rebuilt and mpv re-detects libass
  # via pkg-config → HAVE is 1.
  if libass_stripped; then
    assert_define "$cfg" "HAVE_LIBASS" "0"
  else
    assert_define "$cfg" "HAVE_LIBASS" "1"
  fi
  # License (see gpl_build): -Dgpl and -Drubberband move together.
  if gpl_build; then
    assert_define "$cfg" "HAVE_GPL"        "1"
    assert_define "$cfg" "HAVE_RUBBERBAND" "1"
  else
    assert_define "$cfg" "HAVE_GPL"        "0"
    assert_define "$cfg" "HAVE_RUBBERBAND" "0"
  fi
  assert_define "$cfg" "HAVE_ZLIB"       "1"

  # ── Audio outputs per platform ────────────────────────────────────────
  # An accidentally-disabled AO = "library loads fine but sounds nothing".
  case "$platform" in
    android)
      assert_define "$cfg" "HAVE_AUDIOTRACK" "1"
      assert_define "$cfg" "HAVE_AAUDIO"     "1"
      assert_define "$cfg" "HAVE_OPENSLES"   "1"
      ;;
    linux)
      assert_define "$cfg" "HAVE_ALSA"     "1"
      assert_define "$cfg" "HAVE_PULSE"    "1"
      assert_define "$cfg" "HAVE_PIPEWIRE" "1"
      ;;
    macos)
      assert_define "$cfg" "HAVE_COREAUDIO"    "1"
      assert_define "$cfg" "HAVE_AVFOUNDATION" "1"
      ;;
    ios|tvos)
      assert_define "$cfg" "HAVE_AUDIOUNIT"    "1"
      assert_define "$cfg" "HAVE_AVFOUNDATION" "1"
      ;;
    windows)
      assert_define "$cfg" "HAVE_WASAPI" "1"
      ;;
    web)
      # patch_ao_webaudio.py and -Dwebaudio=enabled: the only output there.
      assert_define "$cfg" "HAVE_WEBAUDIO" "1"
      ;;
    tizen)
      # patch_ao_tizen.py and -Dtizen-audio=enabled: an app has no other
      # output there, and the Linux ones would only fail at runtime.
      assert_define "$cfg" "HAVE_TIZEN_AUDIO" "1"
      assert_define "$cfg" "HAVE_ALSA"        "0"
      assert_define "$cfg" "HAVE_PULSE"       "0"
      assert_define "$cfg" "HAVE_PIPEWIRE"    "0"
      ;;
    ohos)
      # patch_ao_ohaudio.py and -Dohaudio=enabled: OHAudio is the output of
      # an app there, the Linux ones would only fail at runtime.
      assert_define "$cfg" "HAVE_OHAUDIO"  "1"
      assert_define "$cfg" "HAVE_ALSA"     "0"
      assert_define "$cfg" "HAVE_PULSE"    "0"
      assert_define "$cfg" "HAVE_PIPEWIRE" "0"
      ;;
    webos)
      # ALSA, the one sound API of the NDK's sysroot: no PulseAudio nor
      # PipeWire there.
      assert_define "$cfg" "HAVE_ALSA"     "1"
      assert_define "$cfg" "HAVE_PULSE"    "0"
      assert_define "$cfg" "HAVE_PIPEWIRE" "0"
      ;;
  esac

  ok "mpv config audit passed ($platform)"
}
