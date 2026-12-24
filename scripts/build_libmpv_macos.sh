#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# =============================================================================
# build_libmpv_macos.sh
#
# Compiles mpv 0.42.0 as a Universal dynamic library for macOS, wrapped in
# a single-slice xcframework so SwiftPM consumers can pick it up via
# `.binaryTarget` (same shape as iOS).
#
# === OUTPUT FORMATS AND LOCATIONS ===
# Final artifact: builds/release/libmpv_macos.xcframework.zip
#                 (contains libmpv.xcframework with one slice
#                  macos-arm64_x86_64/libmpv.framework wrapping a Universal
#                  dylib, install_name = @rpath/libmpv.framework/libmpv).
# Per-arch dylibs are INTERMEDIATE — they stay in the build tree and are
# lipo'd into the xcframework. builds/release/ holds only the xcframework.zip
# (same as the iOS build — no loose per-slice dylibs left behind).
#
# === SYSTEM & HARDWARE SPECS ===
# Target OS:   macOS (Deployment target 12.0+)
# Target Arch: arm64 + x86_64 (Universal). ARCHS="arm64" for arm-only;
#              ARCHS="x86_64" for Intel-only. Default builds both.
# Compiler:    Xcode Toolchain (Apple Clang) — cross-compiles both arches
#              from either host (no Rosetta needed for the toolchain).
#
# Usage:
#   chmod +x scripts/build_libmpv_macos.sh
#   ./scripts/build_libmpv_macos.sh
#
# Options (environment variables):
#   MPV_VERSION=0.42.0            (default: 0.42.0)
#   ARCHS="arm64 x86_64"          (target architectures, space-separated)
#   JOBS=N                        (default: number of cores)
#   FORCE_DOWNLOAD=1              (redownload sources even if cached)
#   KEEP_BUILD=1                  (preserve all of BUILD_DIR for inspection)
#   WIPE_ALL=1                    (also delete the src/ download cache at the end)
#   CC_PREFIX=ccache              (prepend a wrapper to clang/clang++)
#   ENABLE_LTO_DEPS=0             (disable ThinLTO on static deps; default on)
#   VIS_HIDDEN=0                  (export every internal symbol; default hides them)
#
# Requirements (installed by this script if missing via Homebrew):
#   meson, ninja, nasm, cmake, pkg-config, python3, autoconf, automake, libtool, git
# =============================================================================

set -euo pipefail

# ── Configuration ────────────────────────────────────────────────────────────
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Shared across all build_libmpv_<platform>.sh scripts
source "$SCRIPT_DIR/shared/_helpers.sh"
source "$SCRIPT_DIR/shared/_versions.sh"
source "$SCRIPT_DIR/shared/_audio_only.sh"
source "$SCRIPT_DIR/shared/_cross.sh"
source "$SCRIPT_DIR/shared/_apple.sh"
source "$SCRIPT_DIR/build_openssl.sh"

# Target architectures. Apple's clang on macOS cross-compiles to either
# arch from either host (no Rosetta required for the toolchain itself).
ARCHS="${ARCHS:-arm64 x86_64}"
for arch in $ARCHS; do
  case "$arch" in
    arm64|x86_64) ;;
    *) fail "Unsupported macOS arch: $arch (allowed: arm64, x86_64)" ;;
  esac
done
# Per-iteration in main()'s loop:
ARCH=""

MACOS_MIN="12.0"

HOST_ARCH="$(uname -m)"

# ── Build directory ──────────────────────────────────────────────────────────
# BUILD_ROOT is the shared base; BUILD_DIR is set per-arch inside main()'s
# loop to BUILD_ROOT/<arch>. Giving each arch a fully separate tree (src
# extract + build dirs + prefix) is what keeps a cross-compiled x86_64
# slice from reusing arm64 object files — the dep build dirs and the
# in-source autoconf builds are not arch-tagged individually.
BUILD_ROOT="${BUILD_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/work/macOS}"
# BUILD_DIR + PREFIX are set per-arch inside main()'s loop.
BUILD_DIR=""
PREFIX=""

# Staging dir for the assembled xcframework — in the build tree, never in the
# consumer repo. assemble_xcframework builds libmpv.xcframework here and zips
# it into builds/release/, where the manifest and the release pick it up.
# The build never writes outside libmpv-scripts.
OUTPUT_DIR="$BUILD_ROOT/xcframework-stage"

apple_start_log macos

mkdir -p "$OUTPUT_DIR"

# ── CFLAGS/LDFLAGS base ──────────────────────────────────────────────────────
# Includes the optional ENABLE_LTO_DEPS extra and the (default-on) hidden
# visibility flags, so every per-dep build that overrides CFLAGS via
# `arch_flags` automatically picks both up.
arch_flags() {
  local sdk
  sdk="$(xcrun --sdk macosx --show-sdk-path 2>/dev/null || echo "")"
  local sdk_flags=""
  [[ -n "$sdk" ]] && sdk_flags="-isysroot $sdk"

  echo "-arch $ARCH -mmacosx-version-min=$MACOS_MIN $sdk_flags $(lto_deps_cflags) $(vis_deps_cflags)"
}

build_for_arch() {
  mkdir -p "$PREFIX"
  export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig"
  export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig"

  local lto_extra
  lto_extra="$(lto_deps_cflags)"
  # C++-safe .eh_frame trim for the shared dep CFLAGS/CXXFLAGS (like $lto_extra).
  # dep_unwind_cflags() keeps C++ exception unwinding intact, so it is safe in
  # both CFLAGS and CXXFLAGS here. It does NOT leak into the meson objc_args
  # (those come from write_meson_native, where ObjC coreaudio/avfoundation keep
  # their unwind tables), nor into ffmpeg/mpv's own C-only knobs (those use the
  # stronger eh_frame_cflags via --extra-cflags / -Dc_args).
  local unwind_extra
  unwind_extra="$(dep_unwind_cflags)"
  local cflags
  cflags="$(arch_flags) -O2 $lto_extra $unwind_extra"
  local ldflags
  ldflags="$(arch_flags) $lto_extra"

  export CFLAGS="$cflags"
  export CXXFLAGS="$cflags"
  export LDFLAGS="$ldflags"
  export CC="$CC_BIN"
  export CXX="$CXX_BIN"

  # What the shared dep builds (_deps.sh, _apple.sh) take: this arch's tree
  # and prefix, and its autoconf host.
  export CROSS_BUILD_DIR="$BUILD_DIR"
  export CROSS_PREFIX_DIR="$PREFIX"
  CROSS_AUTOTOOLS_HOST="--host=$(apple_host "$ARCH")"
  export CROSS_AUTOTOOLS_HOST
  # shellcheck disable=SC2034  # read by the shared builds
  CROSS_BUILD_SUFFIX="" CROSS_LABEL="$ARCH"

  local af; af="$(arch_flags)"
  CFLAGS="$af -Oz" apple_build_zlib
  AR=ar RANLIB=ranlib CFLAGS="$af -Oz -D_FILE_OFFSET_BITS=64" cross_build_bzip2
  CFLAGS="$af -Oz" cross_build_xz

  # libplacebo: headers required by mpv csputils.h unconditionally.
  # Built minimal — no vulkan/shaderc/d3d11/opengl.
  apple_build_libplacebo $(write_meson_native "$PREFIX")

  CFLAGS="$af -O2" apple_build_speexdsp
  # librubberband (GPL-2.0+) only in the GPL build (gpl_build in _audio_only.sh).
  if gpl_build; then
    apple_build_rubberband $(write_meson_native "$PREFIX")
  fi
  # OpenSSL Configure honours the exported CFLAGS/LDFLAGS (which carry
  # -arch + -isysroot via arch_flags); the darwin64-<arch>-cc target
  # handles cross-compiling x86_64 on an arm64 host. OpenSSL's canonical
  # targets keep the arch verbatim — darwin64-arm64-cc / darwin64-x86_64-cc.
  local openssl_target="darwin64-${ARCH}-cc"
  build_openssl    "$PREFIX" "$BUILD_DIR" "$openssl_target"
  apple_build_libsmb2 macos \
    -DCMAKE_C_FLAGS="$(arch_flags) -O2" \
    -DCMAKE_OSX_ARCHITECTURES="$ARCH"
  CFLAGS="$af -Oz" LDFLAGS="$af" cross_build_libxml2

  # libarchive, mujs and luajit are not built: -Dlua=disabled names lua (a
  # combo), and auto_features=disabled turns off the libarchive and
  # javascript features, at the preprocessor level.

  build_ffmpeg "$PREFIX"
  build_mpv
}

# =============================================================================
# Single library builds
# =============================================================================

build_ffmpeg() {
  local prefix="$1"
  local sdk
  sdk="$(xcrun --sdk macosx --show-sdk-path 2>/dev/null || echo "")"
  # eh_frame_cflags() is the stronger C-only unwind-table trim — safe for ffmpeg
  # (pure C, no exceptions). Goes via --extra-cflags only, never the shared deps.
  local extra_cflags="-arch $ARCH -mmacosx-version-min=$MACOS_MIN -I$prefix/include -O2 $(eh_frame_cflags)"
  local extra_ldflags="-arch $ARCH -mmacosx-version-min=$MACOS_MIN -L$prefix/lib"
  [[ -n "$sdk" ]] && { extra_cflags+=" -isysroot $sdk"; extra_ldflags+=" -isysroot $sdk"; }

  # ── ffmpeg: smart audio-only build ─────────────────────────────────────────
  # See scripts/shared/_audio_only.sh for AUDIO_DECODERS / AUDIO_PARSERS /
  # AUDIO_FILTERS / AUDIO_BSFS.
  # Strategy: keep all demuxers and a protocol whitelist; strip video
  # decoders, encoders, every muxer but spdif, and avdevice. A curated
  # audio-filter whitelist stays enabled (AUDIO_FILTERS, ~86 entries, ~50 KB total)
  # so `setCustomAudioFilters` has full coverage. swscale stays enabled because
  # mpv requires it as a mandatory dependency (cover-art pipeline).
  PKG_CONFIG_PATH="$prefix/lib/pkgconfig" \
  cross_build_ffmpeg macos \
    --enable-cross-compile \
    --arch="$ARCH" \
    --target-os=darwin \
    --cc="$CC_BIN" \
    --cxx="$CXX_BIN" \
    --extra-cflags="$extra_cflags" \
    --extra-ldflags="$extra_ldflags" \
    --enable-optimizations \
    --disable-libpulse \
    --disable-videotoolbox \
    --enable-audiotoolbox
}

macos_mpv_patches() {
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/apple/patch_utils_mac.py" "$1/meson.build"
}

# The mpv-only C flags go into the machine file (see apple_meson_options): a
# command-line -Dc_args would drop -arch, and the x86_64 slice come out a stub.
build_mpv() {
  apple_build_mpv macos "mpv-$ARCH" "mpv-$ARCH" macos_mpv_patches \
    $(write_meson_native "$PREFIX" "$(apple_mpv_c_args)") \
    $(mpv_common_args) \
    -Dswift-build=disabled \
    -Davfoundation=enabled \
    -Dcoreaudio=enabled
}

# ── Helper: generate the meson machine file for the current target arch ─────
# Reused for every meson-based dep + mpv. When ARCH matches the build host a
# native-file is enough; when it differs (x86_64 slice on an Apple-Silicon
# host) meson needs a cross-file with a [host_machine] section, otherwise it
# selects the build machine's arch for asm + config. `needs_exe_wrapper =
# false` lets meson run host-arch test binaries directly (Rosetta covers
# x86_64-on-arm64).
write_meson_native() {
  local prefix="$1"
  # Optional meson-array fragment of EXTRA C-only compile flags (e.g. the mpv
  # eh_frame trim), folded straight into the cross-file `c_args` array. It must
  # go here, NOT via a command-line `-Dc_args=…`, because meson REPLACES the
  # cross-file `c_args` with a command-line `-Dc_args` (it does not append) —
  # which silently drops `-arch ${ARCH}` from the COMPILE step while the link
  # keeps it (c_link_args), so a cross-compiled x86_64 slice gets arm64 objects
  # the x86_64 link then ignores, producing a ~40 KB stub dylib. Empty for deps.
  local extra_c_args="${2:-}"
  local file="$BUILD_DIR/meson_machine_${ARCH}.ini"
  local sdk pkgcfg
  sdk="$(xcrun --sdk macosx --show-sdk-path 2>/dev/null || echo "")"
  pkgcfg="$(command -v pkg-config)"

  {
    apple_meson_binaries "$pkgcfg"
    echo
    apple_meson_options "$ARCH" "-mmacosx-version-min=${MACOS_MIN}" "$sdk" "$extra_c_args"
    echo
    echo "[properties]"
    echo "pkg_config_libdir = ['${prefix}/lib/pkgconfig', '${prefix}/lib64/pkgconfig']"
  } > "$file"

  if [[ "$ARCH" == "$HOST_ARCH" ]]; then
    echo "--native-file=${file}"
  else
    local cpu_family="aarch64"
    [[ "$ARCH" == "x86_64" ]] && cpu_family="x86_64"
    cat >> "$file" << EOF
needs_exe_wrapper = false

[host_machine]
system = 'darwin'
cpu_family = '${cpu_family}'
cpu = '${ARCH}'
endian = 'little'
EOF
    echo "--cross-file=${file}"
  fi
}

# ── Per-arch finalization: copy + install_name (intermediate output) ────────
# Lands in the build tree, NOT builds/release/ — assemble_xcframework lipos
# the per-arch dylibs into the Universal binary and only the xcframework.zip
# is a release artifact (mirrors the iOS build).
finalize_arch() {
  local src="$PREFIX/lib/libmpv.dylib"
  mkdir -p "$BUILD_ROOT"
  local out="$BUILD_ROOT/libmpv_macos-$ARCH.dylib"
  [[ ! -f "$src" ]] && fail "libmpv.dylib not found: $src"
  rm -f "$out"
  # `cp -L` follows the libmpv.dylib -> libmpv.<soversion>.dylib symlink
  # produced by meson so we get a real file we can rewrite in place.
  cp -L "$src" "$out"
  chmod +w "$out"
  install_name_tool -id "@rpath/libmpv.framework/libmpv" "$out" 2>/dev/null
  apple_sign "$out"
  # Stub-slice guard: a cross-compile that lost its `-arch` flag compiles the
  # wrong architecture's objects, which ld64 then silently ignores, yielding a
  # tiny dylib with no mpv_* exports. Fail HERE, per-arch, rather than lipo a
  # stub into the Universal binary and ship a broken slice (a 40 KB x86_64 stub
  # shipped once because every downstream check inspected the fat binary in
  # aggregate and never saw a single broken slice).
  local _sz _mpvn
  _sz=$(stat -f%z "$out" 2>/dev/null || stat -c%s "$out" 2>/dev/null || echo 0)
  _mpvn=$(nm -gU "$out" 2>/dev/null | grep -c ' T _mpv_' || true)
  if (( _sz < 1000000 || _mpvn < 50 )); then
    fail "Per-arch dylib looks like a STUB: $out ($_sz bytes, $_mpvn mpv_* exports)." \
         "A real libmpv is ~8 MB with 54 mpv_* exports — this almost always means" \
         "the $ARCH compile lost its -arch flag and ld ignored the wrong-arch objects."
  fi
  ok "Per-arch dylib: $out"
}

# Sanity-check a single dylib: external deps, symbol hygiene, size.
verify_dylib() {
  local out="$1"
  log "Verifying $(basename "$out")..."
  local external
  external="$(otool -L "$out" | grep '/opt/homebrew\|/usr/local' || true)"
  if [[ -n "$external" ]]; then
    warn "Warning: found Homebrew dependencies in the final binary:"
    echo "$external"
  else
    ok "No Homebrew dependencies — the dylib is fully self-sufficient"
  fi

  nm_assert_exports "$out" _ nm -gU
  ok "Size: $(du -sh "$out" | cut -f1)  →  $out"
}

# ── The xcframework ──────────────────────────────────────────────────────────
# The per-arch dylibs in one Universal binary, in a libmpv.framework with the
# versioned layout of macOS. It is not the shallow bundle of iOS: the payload
# is in Versions/A/, with a Current symlink and top-level symlinks into it, and
# xcodebuild and Xcode's embed step reject a flat one ("expected
# Versions/Current/Resources/...").
assemble_xcframework() {
  log "Assembling macOS xcframework..."
  mkdir -p "$OUTPUT_DIR"
  local universal="$BUILD_ROOT/libmpv_universal.dylib" dylibs=() prefixes=() arch
  for arch in $ARCHS; do
    dylibs+=("$BUILD_ROOT/libmpv_macos-$arch.dylib")
    prefixes+=("$BUILD_ROOT/$arch/prefix")
  done
  local first="${ARCHS%% *}"
  apple_lipo "$universal" "${dylibs[@]}"
  # Local symbols and debug (~1.2M; meson does not strip). -x keeps the
  # exported mpv_* API and the @rpath install_name.
  strip -x "$universal"

  local fw="$BUILD_ROOT/libmpv.framework_macos/libmpv.framework"
  local ver="$fw/Versions/A" entry
  rm -rf "$fw"
  mkdir -p "$ver"
  cp "$universal" "$ver/libmpv"
  chmod +w "$ver/libmpv"
  install_name_tool -id "@rpath/libmpv.framework/libmpv" "$ver/libmpv"
  # After the last edit, see apple_sign.
  apple_sign "$ver/libmpv" || warn "codesign (adhoc) of $ver/libmpv failed: a dlopen on Apple Silicon may SIGKILL"
  # The headers are the same for every arch.
  apple_framework_files "$BUILD_ROOT/$first/prefix/include/mpv" "$ver" "$ver/Resources" \
    LSMinimumSystemVersion "$MACOS_MIN"
  ln -s A "$fw/Versions/Current"
  for entry in libmpv Headers Modules Resources; do
    ln -s "Versions/Current/$entry" "$fw/$entry"
  done

  # -y stores the symlinks as symlinks: without it zip follows them, and Xcode
  # rejects the framework that comes out.
  apple_xcframework "$OUTPUT_DIR" macos -y "$fw"
  write_build_record macos "${prefixes[@]}"
  write_library_licenses macos "$BUILD_ROOT/$first/src" "mpv=mpv-$first"
  verify_dylib "$fw/libmpv"
}

# ── Main ────────────────────────────────────────────────────────────────────
main() {
  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  echo "║   build_libmpv_macos.sh — dynamic mpv $MPV_VERSION (xcframework) ║"
  echo "╚══════════════════════════════════════════════════════════════╝"
  echo "  ARCHS : $ARCHS"
  echo "  JOBS  : $JOBS"
  echo "  OUTPUT: $OUTPUT_DIR"
  echo "  BUILD : $BUILD_DIR"
  [[ -n "$CC_PREFIX" ]] && echo "  CCACHE: $CC_PREFIX"
  if [[ "${ENABLE_LTO_DEPS:-1}" != "0" ]]; then
    echo "  LTO   : deps + ffmpeg + mpv (ThinLTO)"
  else
    echo "  LTO   : ffmpeg + mpv only (deps disabled via ENABLE_LTO_DEPS=0)"
  fi
  if [[ "${VIS_HIDDEN:-1}" != "0" ]]; then
    echo "  VIS   : hidden (dynsym limited to mpv_*)"
  else
    echo "  VIS   : default (all internals exported via VIS_HIDDEN=0)"
  fi
  echo ""

  apple_check_tools meson ninja nasm cmake pkg-config python3 autoconf automake libtool git
  apple_toolchain_notes macosx

  # Build each requested arch into its own fully separate tree
  # (BUILD_ROOT/<arch>: src extract + build dirs + prefix) so a
  # cross-compiled slice can't reuse another arch's object files.
  for arch in $ARCHS; do
    ARCH="$arch"
    BUILD_DIR="$BUILD_ROOT/$ARCH"
    PREFIX="$BUILD_DIR/prefix"
    mkdir -p "$BUILD_DIR/src"
    log "═══ macOS slice: $ARCH ═══"
    build_for_arch
    finalize_arch
  done

  # Lipo per-arch dylibs + wrap in libmpv.framework + assemble xcframework.
  assemble_xcframework

  for arch in $ARCHS; do
    cleanup_build "$BUILD_ROOT/$arch"
  done

  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  echo "║  Build completed successfully!                               ║"
  echo "║                                                              ║"
  echo "║  Next steps:                                                 ║"
  echo "║  1. builds/release/libmpv_macos.xcframework.zip (final)      ║"
  echo "║  2. Upload xcframework.zip to GitHub releases                ║"
  echo "║  3. Run mpv_audio_kit's scripts/update_libmpv.sh             ║"
  echo "╚══════════════════════════════════════════════════════════════╝"
  echo ""
}

main "$@"
