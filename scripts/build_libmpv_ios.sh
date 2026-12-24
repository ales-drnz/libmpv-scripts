#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# =============================================================================
# build_libmpv_ios.sh
#
# Compiles mpv 0.42.0 as a DYNAMIC library for iOS, and for tvOS with
# APPLE_OS=tvos (build_libmpv_tvos.sh).
#
# === OUTPUT FORMATS AND LOCATIONS ===
# Final artifact: builds/release/libmpv_ios.xcframework.zip
#                 (builds/release/libmpv_tvos.xcframework.zip on tvOS)
# Output File: libmpv.xcframework wrapping a dynamic libmpv.framework per slice.
#              Each slice contains:
#                libmpv.framework/libmpv          (Mach-O dylib, install_name
#                                                  @rpath/libmpv.framework/libmpv)
#                libmpv.framework/Headers/*.h
#                libmpv.framework/Info.plist
#                libmpv.framework/PrivacyInfo.xcprivacy
#                libmpv.framework/Modules/module.modulemap
#
# === SYSTEM & HARDWARE SPECS ===
# Target OS:   iOS or tvOS (Deployment target 15.0+)
# Target Arch: arm64 (Physical Devices); arm64 + x86_64 (Simulator)
# Compiler:    Xcode Toolchain (Apple Clang)
#
# Usage (from project root):
#   chmod +x scripts/build_libmpv_ios.sh
#   ./scripts/build_libmpv_ios.sh
#
# Options (environment variables):
#   APPLE_OS=ios|tvos     (default: ios)
#   MPV_VERSION=0.42.0    (default: 0.42.0)
#   JOBS=N                (default: number of cores)
#   FORCE_DOWNLOAD=1      (redownload sources even if cached)
#   KEEP_BUILD=1          (preserve all of BUILD_DIR for inspection)
#   WIPE_ALL=1            (also delete the src/ download cache at the end)
#   SKIP_SIMULATOR=1      (skips the simulator slice)
#   ONLY_SIMULATOR=1      (builds only the simulator slice)
#   SIM_ARCHS="arm64 x86_64"  (simulator architectures to build; default both)
#   CC_PREFIX=ccache      (prepend a wrapper to clang/clang++)
#   ENABLE_LTO_DEPS=0     (disable ThinLTO on static deps; default on)
#   VIS_HIDDEN=0          (export every internal symbol; default hides them)
#
# Note: libmpv ships as a dynamic framework with all its transitive deps
#       (ffmpeg, libplacebo, …) linked statically INTO the dylib.
#       Only the public mpv_* C API is exported (via patch_export_filter).
#       Same dependency versions as build_libmpv_macos.sh.
# =============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Shared across all build_libmpv_<platform>.sh scripts
source "$SCRIPT_DIR/shared/_helpers.sh"
source "$SCRIPT_DIR/shared/_versions.sh"
source "$SCRIPT_DIR/shared/_audio_only.sh"
source "$SCRIPT_DIR/shared/_cross.sh"
source "$SCRIPT_DIR/shared/_apple.sh"
source "$SCRIPT_DIR/build_openssl.sh"

# tvOS has the audio stack of iOS (AudioUnit, AVFoundation, AVAudioSession),
# so the same build makes it: only the SDKs, the version flags and the
# names change. The libraries keep meson's 'ios' system, which mpv's
# patches already read as Darwin.
APPLE_OS="${APPLE_OS:-ios}"
case "$APPLE_OS" in
  ios)
    DEVICE_SDK="iphoneos";  SIM_SDK="iphonesimulator"
    DEVICE_MIN_FLAG="-miphoneos-version-min"; SIM_MIN_FLAG="-mios-simulator-version-min"
    CMAKE_SYSTEM="iOS";     OS_LABEL="iOS" ;;
  tvos)
    DEVICE_SDK="appletvos"; SIM_SDK="appletvsimulator"
    DEVICE_MIN_FLAG="-mtvos-version-min";     SIM_MIN_FLAG="-mtvos-simulator-version-min"
    CMAKE_SYSTEM="tvOS";    OS_LABEL="tvOS" ;;
  *) die "APPLE_OS is ios or tvos, not $APPLE_OS" ;;
esac

# LTO defaults to enabled on iOS (same as every other platform). The historic
# `ENABLE_LTO_DEPS=0` reason — bitcode-only .o files rejected by
# `xcodebuild -create-xcframework` when wrapping static archives — no longer
# applies: we now ship a real Mach-O dylib per slice, ThinLTO output is
# linked into a complete dylib before xcframework assembly.

BUILD_DIR="${BUILD_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/work/$OS_LABEL}"
PREFIX_BASE="$BUILD_DIR/prefix"

# Staging dir for the assembled xcframework — in the build tree, never in the
# consumer repo. assemble_xcframework builds libmpv.xcframework here and zips
# it into builds/release/, where the manifest and the release pick it up.
# The build never writes outside libmpv-scripts.
OUTPUT_DIR="$BUILD_DIR/xcframework-stage"

apple_start_log "$APPLE_OS"

# Slices to build (appletvos and appletvsimulator on tvOS):
#   device:    iphoneos arm64
#   simulator: iphonesimulator arm64 (Apple Silicon Macs) + x86_64 (Intel Macs).
# Simulator arm64 + x86_64 are lipo'd into a single fat slice inside the
# xcframework so the same xcframework loads on either dev host. Override the
# simulator arch set with SIM_ARCHS="arm64", SIM_ARCHS="x86_64", or empty.
SIM_ARCHS="${SIM_ARCHS:-arm64 x86_64}"

SLICES=()
if [[ "${ONLY_SIMULATOR:-0}" != "1" ]]; then
  SLICES+=("$DEVICE_SDK:arm64")
fi
if [[ "${SKIP_SIMULATOR:-0}" != "1" ]]; then
  for sim_arch in $SIM_ARCHS; do
    SLICES+=("$SIM_SDK:${sim_arch}")
  done
fi

IOS_MIN="15.0"

# ── SDK helpers ──────────────────────────────────────────────────────────────
sdk_path() { xcrun --sdk "$1" --show-sdk-path; }

cflags_for() {
  local sdk="$1" arch="$2"
  local sysroot; sysroot="$(sdk_path "$sdk")"
  local extra
  extra="$(lto_deps_cflags) $(vis_deps_cflags)"
  if [[ "$sdk" == "$DEVICE_SDK" ]]; then
    echo "-arch $arch $DEVICE_MIN_FLAG=$IOS_MIN -isysroot $sysroot $extra"
  else
    echo "-arch $arch $SIM_MIN_FLAG=$IOS_MIN -isysroot $sysroot $extra"
  fi
}

# ── meson cross-file for iOS ──────────────────────────────────────────────────
write_ios_cross() {
  local sdk="$1" arch="$2"
  local sysroot; sysroot="$(sdk_path "$sdk")"
  local file="$BUILD_DIR/meson_cross_${sdk}_${arch}.ini"
  local min_flag
  if [[ "$sdk" == "$DEVICE_SDK" ]]; then
    min_flag="$DEVICE_MIN_FLAG=$IOS_MIN"
  else
    min_flag="$SIM_MIN_FLAG=$IOS_MIN"
  fi
  local cpu_family="aarch64"
  [[ "$arch" == "x86_64" ]] && cpu_family="x86_64"
  # The mpv C-only flags (eh_frame trim, -Oz) go INTO the cross-file c_args,
  # see apple_meson_options.
  {
    apple_meson_binaries pkg-config
    echo
    apple_meson_options "$arch" "$min_flag" "$sysroot" "$(apple_mpv_c_args)"
    echo
  } > "$file"
  cat >> "$file" << EOF
[host_machine]
system = 'ios'
cpu_family = '${cpu_family/x86_64/x86}'
cpu = '$arch'
endian = 'little'

[build_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
EOF
  echo "$file"
}

# ── Native-file meson (build machine compilers) ─────────────────────────────
write_native_file() {
  local file="$BUILD_DIR/meson_native.ini"
  [[ -f "$file" ]] && { echo "$file"; return; }
  apple_meson_binaries pkg-config > "$file"
  echo "$file"
}

# =============================================================================
# Build for a single slice (sdk:arch)
# =============================================================================
build_slice() {
  local sdk="$1" arch="$2"
  local prefix="$PREFIX_BASE/${sdk}_${arch}"
  mkdir -p "$prefix"
  export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
  export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"

  mkdir -p "$prefix/lib/pkgconfig"

  local cf; cf="$(cflags_for "$sdk" "$arch")"
  # $(dep_unwind_cflags): C++-safe .eh_frame trim, shared across all deps
  # (matches $LTO_EXTRA/$VIS_EXTRA wiring in the linux reference). The
  # stronger C-only eh_frame_cflags() goes into ffmpeg --extra-cflags +
  # mpv -Dc_args instead, never here (these compile the C++/ObjC deps).
  export CFLAGS="$cf -O2 $(dep_unwind_cflags)"
  export CXXFLAGS="$cf -O2 $(dep_unwind_cflags)"
  export LDFLAGS="$cf"
  export CC="$CC_BIN"
  export CXX="$CXX_BIN"

  # What the shared dep builds (_deps.sh, _apple.sh) take: one prefix per
  # slice, the src/ trees shared by the slices, build/ dirs named after it.
  export CROSS_BUILD_DIR="$BUILD_DIR"
  export CROSS_PREFIX_DIR="$prefix"
  CROSS_AUTOTOOLS_HOST="--host=$(apple_host "$arch")"
  export CROSS_AUTOTOOLS_HOST
  # shellcheck disable=SC2034  # read by the shared builds
  CROSS_BUILD_SUFFIX="-${sdk}-${arch}" CROSS_LABEL="$sdk/$arch"

  local sysroot; sysroot="$(sdk_path "$sdk")"
  # Note: Do NOT export SDKROOT here.  The -isysroot flag in CFLAGS / cross-file
  # is sufficient for cross-compilation, and exporting SDKROOT causes dyld to
  # reject native (build-machine) binaries during meson/ninja code-generation.

  log "═══ Slice: $sdk / $arch ═══"

  # Order: base → audio → core
  local machine=(--cross-file="$(write_ios_cross "$sdk" "$arch")" --native-file="$(write_native_file)")
  CFLAGS="$cf -Oz" apple_build_zlib
  AR=ar RANLIB=ranlib CFLAGS="$cf -Oz -D_FILE_OFFSET_BITS=64" cross_build_bzip2
  CFLAGS="$cf -Oz" cross_build_xz
  CFLAGS="$cf -O2" apple_build_speexdsp
  # librubberband (GPL-2.0+) only in the GPL build (gpl_build in _audio_only.sh).
  if gpl_build; then
    apple_build_rubberband "${machine[@]}"
  fi
  slice_openssl    "$sdk" "$arch" "$prefix" "$cf"
  slice_libsmb2    "$sdk" "$arch"
  CFLAGS="$cf -Oz" LDFLAGS="$cf" cross_build_libxml2
  slice_ffmpeg     "$sdk" "$arch" "$prefix" "$cf" "$sysroot"
  apple_build_libplacebo "${machine[@]}"
  slice_mpv        "$sdk" "$arch"
}

# ── Libraries (pattern: check sentinel → build) ───────────────────────

slice_openssl() {
  local sdk="$1" arch="$2" prefix="$3" cf="$4"
  # OpenSSL Configure honours the exported CC/CFLAGS/LDFLAGS set in
  # build_slice (cf carries -arch + -isysroot). The Configure target
  # depends on the SDK, not the arch — the simulator target is xcrun-
  # driven and covers both arm64 and x86_64. OpenSSL has no tvOS target:
  # the iOS ones add only -arch, -isysroot and CC, which the exported flags
  # replace with the tvOS SDK and version.
  local openssl_target
  case "$sdk" in
    iphoneos|appletvos)               openssl_target="ios64-cross"        ;;
    iphonesimulator|appletvsimulator) openssl_target="iossimulator-xcrun" ;;
    *) die "no OpenSSL target mapping for sdk: $sdk" ;;
  esac
  build_openssl "$prefix" "$BUILD_DIR" "$openssl_target"
}

slice_libsmb2() {
  local sdk="$1" arch="$2"
  apple_build_libsmb2 "$APPLE_OS" \
    -DCMAKE_OSX_ARCHITECTURES="$arch" \
    -DCMAKE_OSX_SYSROOT="$(sdk_path "$sdk")" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$IOS_MIN" \
    -DCMAKE_SYSTEM_NAME="$CMAKE_SYSTEM"
}

slice_ffmpeg() {
  local sdk="$1" arch="$2" prefix="$3" cf="$4" sysroot="$5"
  local min_flag
  if [[ "$sdk" == "$DEVICE_SDK" ]]; then
    min_flag="$DEVICE_MIN_FLAG=$IOS_MIN"
  else
    min_flag="$SIM_MIN_FLAG=$IOS_MIN"
  fi

  # ── ffmpeg: smart audio-only build (see scripts/shared/_audio_only.sh) ─────────────
  PKG_CONFIG_PATH="$prefix/lib/pkgconfig" \
  cross_build_ffmpeg "$APPLE_OS" \
    --enable-cross-compile \
    --arch="$arch" \
    --target-os=darwin \
    --cc="$CC_BIN" --cxx="$CXX_BIN" \
    --extra-cflags="-arch $arch $min_flag -isysroot $sysroot -I$prefix/include -O2 $(eh_frame_cflags)" \
    --extra-ldflags="-arch $arch $min_flag -isysroot $sysroot -L$prefix/lib" \
    --disable-videotoolbox \
    --enable-audiotoolbox
}

# The mpv patches of iOS and tvOS. patch_compat_apple.py gates the
# kAudioObjectPropertyElementMain shim on TARGET_OS_OSX, so iOS 15+ uses the
# native symbol (the upstream shim references the
# kAudioObjectPropertyElementMaster that iOS 26 removed).
ios_mpv_patches() {
  local dir="$1" p="$LIBMPV_SCRIPTS_ROOT/patches/mpv"
  python3 "$p/ios/patch_ios_platform.py"     "$dir" "$SLICE_SDK"
  python3 "$p/ios/patch_ios_audio_stubs.py"  "$dir"
  python3 "$p/apple/patch_utils_mac.py"      "$dir/meson.build"
  python3 "$p/ios/patch_compat_apple.py"     "$dir"
}

slice_mpv() {
  local sdk="$1" arch="$2"
  SLICE_SDK="$sdk"
  apple_build_mpv "$APPLE_OS" "mpv-${sdk}_${arch}" "mpv-${sdk}-${arch}" ios_mpv_patches \
    --cross-file="$(write_ios_cross "$sdk" "$arch")" \
    --native-file="$(write_native_file)" \
    $(mpv_common_args) \
    -Dswift-build=disabled \
    -Davfoundation=enabled \
    -Daudiounit=enabled
}

# =============================================================================
# Assemble xcframework from slices.
#
# Each slice ships as a dynamic framework wrapper (`libmpv.framework/`) whose
# binary is a Mach-O dylib with `install_name = @rpath/libmpv.framework/libmpv`.
# The Dart side loads it via `DynamicLibrary.open('libmpv.framework/libmpv')`;
# Xcode embeds & code-signs the framework into the consumer app's
# `App.app/Frameworks/` at build time.
#
# Simulator slices arm64 + x86_64 are lipo'd into a single fat dylib before
# wrapping so one xcframework runs on Apple-Silicon AND Intel dev hosts.
# =============================================================================
assemble_xcframework() {
  log "Assembling xcframework..."
  mkdir -p "$OUTPUT_DIR"
  local frameworks=() base arch

  if [[ "${ONLY_SIMULATOR:-0}" != "1" ]]; then
    base="$PREFIX_BASE/${DEVICE_SDK}_arm64"
    make_framework "$BUILD_DIR/libmpv.framework_device/libmpv.framework" "$base/include/mpv" \
      "$base/lib/libmpv.dylib"
    frameworks+=("$BUILD_DIR/libmpv.framework_device/libmpv.framework")
  fi
  if [[ "${SKIP_SIMULATOR:-0}" != "1" ]]; then
    local dylibs=()
    for arch in $SIM_ARCHS; do
      dylibs+=("$PREFIX_BASE/${SIM_SDK}_${arch}/lib/libmpv.dylib")
    done
    # The headers are the same for every arch.
    make_framework "$BUILD_DIR/libmpv.framework_sim/libmpv.framework" \
      "$PREFIX_BASE/${SIM_SDK}_${SIM_ARCHS%% *}/include/mpv" "${dylibs[@]}"
    frameworks+=("$BUILD_DIR/libmpv.framework_sim/libmpv.framework")
  fi
  apple_xcframework "$OUTPUT_DIR" "$APPLE_OS" "" "${frameworks[@]}"

  local prefixes=() slice
  for slice in "${SLICES[@]}"; do
    prefixes+=("$PREFIX_BASE/${slice%%:*}_${slice##*:}")
  done
  write_build_record "$APPLE_OS" "${prefixes[@]}"
  # The mpv tree of a slice is mpv-<sdk>_<arch> (slice_mpv): the first one.
  local first="${SLICES[0]}"
  write_library_licenses "$APPLE_OS" "$BUILD_DIR/src" "mpv=mpv-${first%%:*}_${first##*:}"
}

# make_framework <framework> <headers> <dylib...>: the shallow bundle of iOS.
make_framework() {
  local fw="$1" headers="$2"; shift 2
  rm -rf "$fw"
  mkdir -p "$fw"
  apple_lipo "$fw/libmpv" "$@"
  chmod +w "$fw/libmpv"
  install_name_tool -id "@rpath/libmpv.framework/libmpv" "$fw/libmpv"
  # Defensive: Xcode 14+ no longer accepts bitcode segments on upload.
  xcrun bitcode_strip -r "$fw/libmpv" -o "$fw/libmpv" 2>/dev/null || true
  # Local symbols and debug (~1.3M; meson does not strip). -x keeps the
  # exported mpv_* API and the @rpath install_name.
  strip -x "$fw/libmpv" 2>/dev/null || true
  # After the last edit, see apple_sign.
  apple_sign "$fw/libmpv" || true
  nm_assert_exports "$fw/libmpv" _ nm -gU
  apple_framework_files "$headers" "$fw" "$fw" MinimumOSVersion "$IOS_MIN"
}

# ── Main ──────────────────────────────────────────────────────────────────────
main() {
  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  echo "║   build_libmpv_ios.sh — mpv $MPV_VERSION (dynamic xcframework) ║"
  echo "╚══════════════════════════════════════════════════════════════╝"
  apple_check_tools meson ninja nasm cmake pkg-config python3 autoconf automake libtool git xcodebuild
  apple_toolchain_notes "$DEVICE_SDK" "$SIM_SDK"
  mkdir -p "$BUILD_DIR/src" "$BUILD_DIR/build"

  for slice in "${SLICES[@]}"; do
    local sdk="${slice%%:*}"
    local arch="${slice##*:}"
    build_slice "$sdk" "$arch"
  done

  assemble_xcframework

  cleanup_build "$BUILD_DIR"

  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  printf '║  %-60s║\n' "$OS_LABEL build complete!"
  printf '║  %-60s║\n' "Output: builds/release/libmpv_${APPLE_OS}.xcframework.zip"
  echo "╚══════════════════════════════════════════════════════════════╝"
}

main "$@"
