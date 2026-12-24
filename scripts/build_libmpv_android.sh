#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# =============================================================================
# build_libmpv_android.sh
#
# Compiles mpv 0.42.0 as a shared library for Android.
#
# === OUTPUT FORMATS AND LOCATIONS ===
# Target Dir:  builds/release/
# Output File: libmpv_android-<abi>.so  (one per ABI; Shared Library)
# 
# === SYSTEM & HARDWARE SPECS ===
# Target OS:   Android (API Level 24 / Android 7.0 Nougat or newer)
# Target Arch: arm64-v8a + x86_64 when this script runs alone (physical
#              devices + emulators). ./build and the Build workflow set
#              ABIS to one of arm64-v8a, armeabi-v7a and x86_64, the three
#              ABIs that ship. ABIS also takes x86, which nothing builds
#              or tests.
# Compiler:    Android NDK (LLVM Clang) statically linking libc++_static.a
#
# Usage (from project root):
#   chmod +x scripts/build_libmpv_android.sh
#   ./scripts/build_libmpv_android.sh
#
# Options (environment variables):
#   ANDROID_NDK_ROOT=/path/to/ndk   (else searched in known SDK locations; NDK r30 auto-downloaded if absent)
#   ANDROID_API=24                   (default: 24 — minSdkVersion)
#   MPV_VERSION=0.42.0              (default: 0.42.0)
#   ABIS="arm64-v8a armeabi-v7a x86_64"      (default: arm64-v8a x86_64; x86 is accepted, never built in CI)
#   JOBS=N
#   FORCE_DOWNLOAD=1                 (redownload sources even if cached)
#   KEEP_BUILD=1                     (preserve all of BUILD_DIR for inspection)
#   WIPE_ALL=1                       (also delete the src/ download cache + ndk/)
#   SKIP_SIMULATOR=1                 (skips building emulator architectures x86/x86_64)
#   ONLY_SIMULATOR=1                 (builds ONLY emulator architectures)
#   ENABLE_LTO_DEPS=0                (disable ThinLTO on static deps; default on)
#   VIS_HIDDEN=0                     (export every internal symbol; default hides them)
#   SECTION_GC=0                     (disable section-based dead-stripping; default on)
#
# Requirements: cmake, ninja, nasm, python3, git, curl
#            On macOS also: clang (Xcode CLT).
# =============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Shared across all build_libmpv_<platform>.sh scripts
source "$SCRIPT_DIR/shared/_helpers.sh"
source "$SCRIPT_DIR/shared/_versions.sh"
source "$SCRIPT_DIR/shared/_audio_only.sh"
source "$SCRIPT_DIR/shared/_cross.sh"
source "$SCRIPT_DIR/shared/_android.sh"
source "$SCRIPT_DIR/build_openssl.sh"

ANDROID_API="${ANDROID_API:-24}"
# Guard: this library officially supports Android 7.0+ (API 24+). Building against
# a lower API would produce a .so that contradicts the Gradle minSdk and README.
if ! [[ "$ANDROID_API" =~ ^[0-9]+$ ]] || (( ANDROID_API < 24 )); then
  echo "ERROR: ANDROID_API must be >= 24 (got '$ANDROID_API'). Android 7.0+ is the supported floor." >&2
  exit 1
fi
JOBS="${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.logicalcpu 2>/dev/null || echo 4)}"

if [[ "${SKIP_SIMULATOR:-0}" == "1" ]]; then
  ABIS="${ABIS:-arm64-v8a}"
elif [[ "${ONLY_SIMULATOR:-0}" == "1" ]]; then
  ABIS="${ABIS:-x86_64}"
else
  ABIS="${ABIS:-arm64-v8a x86_64}"
fi

BUILD_DIR="${BUILD_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/work/Android}"
PREFIX_BASE="$BUILD_DIR/prefix"

# ── Mirror all stdout + stderr to a timestamped log file ─────────────────────
# Every invocation gets its own file so we can diff across runs. Each line
# in the log is prefixed with [YYYY-MM-DD HH:MM:SS] so we can measure how
# long each phase of the build actually took (the terminal stays clean —
# timestamps live only in the file). Old logs (>20) are pruned automatically.
start_build_log "android" 'build_android_*.log' \
  "FFmpeg:        $FFMPEG_VERSION   mpv: $MPV_VERSION"

# =============================================================================
# Build for a single ABI
# =============================================================================
build_abi() {
  local abi="$1"
  local prefix="$PREFIX_BASE/$abi"
  mkdir -p "$prefix/include" "$prefix/lib/pkgconfig"

  export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
  export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
  # Do NOT export PKG_CONFIG_SYSROOT_DIR, it breaks paths prepending the sysroot to local prefixes.

  local cc; cc="$(ndk_cc "$abi")"
  local cxx; cxx="$(ndk_cxx "$abi")"
  export CC="$cc"
  export CXX="$cxx"
  export AR="$(ndk_ar)"
  export RANLIB="$(ndk_ranlib)"
  export STRIP="$(ndk_strip)"
  # Full LTO here only: the hang that keeps the others on ThinLTO was on
  # macOS (lto_deps_cflags). The meson file of _android.sh says it for mpv.
  export CLANG_LTO=full
  local lto_extra vis_extra sec_extra unwind_extra
  lto_extra="$(lto_deps_cflags)"
  vis_extra="$(vis_deps_cflags)"
  sec_extra="$(section_gc_cflags)"
  unwind_extra="$(dep_unwind_cflags)"   # C++-safe .eh_frame trim, shared by all deps
  export CFLAGS="-O2 -fPIC $lto_extra $vis_extra $sec_extra $unwind_extra"
  export CXXFLAGS="-O2 -fPIC $lto_extra $vis_extra $sec_extra $unwind_extra"
  export LDFLAGS="$lto_extra"

  # The rest of what the cross_build_* of _deps.sh take: the NDK toolchain
  # above, one prefix and one meson cross file per ABI, and build/ dirs
  # named after the ABI. The NDK's cmake needs more than a toolchain file
  # (cmake_android_flags), so no CROSS_CMAKE_FILE here.
  export CROSS_BUILD_DIR="$BUILD_DIR"
  export CROSS_PREFIX_DIR="$prefix"
  CROSS_AUTOTOOLS_HOST="--host=$(abi_to_triple "$abi")"
  export CROSS_AUTOTOOLS_HOST
  CROSS_MESON_FILE="$(write_android_cross "$abi" "$prefix")"
  export CROSS_MESON_FILE
  # shellcheck disable=SC2034  # read by the shared builds
  CROSS_BUILD_SUFFIX="-android-$abi" CROSS_LABEL="$abi"

  log "═══ ABI: $abi ═══"

  # The size pass of the compression deps is -Oz here, after the LTO,
  # visibility and section flags of the other deps.
  CFLAGS="$CFLAGS -Oz" cross_build_zlib AR="$AR" ARFLAGS="rc" RANLIB="$RANLIB"
  CFLAGS="$CFLAGS -Oz -D_FILE_OFFSET_BITS=64" cross_build_bzip2
  CFLAGS="$CFLAGS -Oz" cross_build_xz
  CFLAGS="-O2 -fPIC" cross_build_speexdsp
  # librubberband (GPL-2.0+) only in the GPL build (gpl_build in _audio_only.sh).
  if gpl_build; then
    cross_build_rubberband
    android_rubberband_libm "$prefix"
  fi
  # OpenSSL's android-* targets own their toolchain resolution: they
  # locate `clang` / `llvm-ar` on $PATH and match them against
  # $ANDROID_NDK_ROOT (Configurations/15-android.conf) — an explicit
  # $CC is ignored, and a $CC that isn't a bare `clang` makes the
  # config fall through to a `*-gcc` probe that the NDK can't satisfy.
  # So: run in a subshell with the NDK llvm bin on $PATH and CC/AR
  # unset, letting OpenSSL's own logic drive it. `-D__ANDROID_API__`
  # pins the API to ANDROID_API — without it OpenSSL would target the
  # NDK's *max* API, producing libs that fail to load on older devices.
  local openssl_target
  case "$abi" in
    arm64-v8a)    openssl_target="android-arm64"  ;;
    armeabi-v7a)  openssl_target="android-arm"    ;;
    x86_64)       openssl_target="android-x86_64" ;;
    x86)          openssl_target="android-x86"    ;;
    *) die "no OpenSSL target mapping for Android ABI: $abi" ;;
  esac
  (
    export PATH="$(ndk_toolchain)/bin:$PATH"
    unset CC CXX AR RANLIB STRIP
    build_openssl "$prefix" "$BUILD_DIR" "$openssl_target" \
      "-D__ANDROID_API__=${ANDROID_API}"
  )
  # Out of the LTO: inlined into FFmpeg, which has no stack canary on Android,
  # its functions would lose theirs.
  # shellcheck disable=SC2046
  cross_build_libsmb2 linux apply_libsmb2_bionic_patch $(cmake_android_flags "$abi") \
    -DCMAKE_C_FLAGS="$CFLAGS -fno-lto -fno-unwind-tables"
  CFLAGS="$CFLAGS -Oz" cross_build_libxml2
  android_ffmpeg     "$abi" "$prefix"
  cross_build_libplacebo
  android_mpv        "$abi" "$prefix"

  # Copy libmpv.so into builds/release
  local release_dir="$LIBMPV_SCRIPTS_ROOT/builds/release"
  mkdir -p "$release_dir"
  local final_name="libmpv_android-${abi}.so"
  cp "$prefix/lib/libmpv.so" "$release_dir/$final_name"

  # Not masked: a strip that fails must not publish an unstripped library.
  "$(ndk_strip)" --strip-unneeded "$release_dir/$final_name"
  local readelf; readelf="$(dirname "$(ndk_strip)")/llvm-readelf"
  assert_soname "$release_dir/$final_name" "$readelf"
  assert_no_relr "$release_dir/$final_name" "$readelf"
  # 16 KB pages exist only on 64-bit devices.
  case "$abi" in
    arm64-v8a|x86_64) assert_load_align "$release_dir/$final_name" 16384 "$readelf" ;;
  esac
  write_build_record "android-$abi" "$prefix"
  # llvm-runtimes: the NDK's libc++_static, libc++abi, libunwind and
  # compiler-rt builtins, linked into libmpv.so (write_licenses).
  write_library_licenses "android-$abi" "$BUILD_DIR/src" mpv llvm-runtimes
  ok "Output: $release_dir/$final_name"
}

# ── Android libraries ─────────────────────────────────────────────────────────

# rubberband's .pc on bionic: see the comment below. Runs after
# cross_build_rubberband.
android_rubberband_libm() {
  local prefix="$1"
  # Post-install patch — applied on every run so a previously-built
  # prefix that pre-dates this fix gets the patch on the next rerun.
  # rubberband's installed `.pc` only declares `-lrubberband`. On
  # Linux/macOS the math symbols (logf, pow, cos, sincosf, …) live in
  # libc, but Android's bionic puts them in libm. Without `-lm` ffmpeg's
  # configure-time link probe fails with "undefined symbol: logf" and
  # rejects librubberband even though pkg-config sees it. Append `-lm`
  # idempotently so subsequent reruns don't double it up.
  local pc="$prefix/lib/pkgconfig/rubberband.pc"
  if [[ -f "$pc" ]] && ! grep -q '\-lm' "$pc"; then
    awk '/^Libs:/ && !/-lm/ { print $0 " -lm"; next } { print }' "$pc" > "$pc.tmp"
    mv "$pc.tmp" "$pc"
  fi
}

android_ffmpeg() {
  local abi="$1" prefix="$2"
  local arch; arch="$(abi_to_arch "$abi")"
  local cc; cc="$(ndk_cc "$abi")"

  # Flags for armeabi-v7a: NEON
  # eh_frame_cflags(): C-only .eh_frame trim — ffmpeg is pure C, so it's safe here
  # (NOT in the shared CFLAGS/CXXFLAGS, which also compile the C++ deps).
  local extra_cflags="-O2 -fPIC $(eh_frame_cflags)"
  local extra_config=""
  [[ "$abi" == "armeabi-v7a" ]] && extra_cflags+=" -mfpu=neon -mfloat-abi=softfp"
  [[ "$abi" == "x86" ]] && extra_config="--disable-asm"

  # ── ffmpeg: smart audio-only build (see scripts/shared/_audio_only.sh) ─────────────
  cross_build_ffmpeg android \
    --enable-cross-compile \
    --arch="$arch" \
    --target-os=android \
    --cc="$cc" --cxx="$(ndk_cxx "$abi")" \
    --ar="$(ndk_ar)" --ranlib="$(ndk_ranlib)" \
    --strip="$(ndk_strip)" \
    --extra-cflags="$extra_cflags -I$prefix/include" \
    --extra-ldflags="-L$prefix/lib" \
    $extra_config \
    --enable-jni \
    --disable-mediacodec \
    --disable-v4l2-m2m
}

android_mpv() {
  local abi="$1" prefix="$2"
  [[ -f "$prefix/lib/libmpv.so" ]] && return
  log "mpv $MPV_VERSION ($abi) [shared]..."
  # A pristine tree for each ABI, with the shared mpv patches (cross_mpv_source):
  # on a reused tree the 2nd ABI would die on a duplicate definition (e.g.
  # mp_property_waveform_data).
  cross_mpv_source
  local dir="$CROSS_MPV_DIR"
  local bdir="$dir/build"; mkdir -p "$bdir" # the one of cross_mpv_build
  # audiotrack (toggleable): fixes of mpv's default Android output, see
  # patches/mpv/android/patch_audiotrack.py. ao_audiotrack.c is compiled on
  # Android only, so the patch is applied here rather than from
  # apply_mpv_patches_common.
  if patch_on audiotrack; then
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/android/patch_audiotrack.py" "$dir"
    record_patch audiotrack
  else
    warn "Skipping disabled patch: audiotrack"
  fi

  # ── JNI bridge (Android-only) ────────────────────────────────────────────
  # Compile a tiny `.o` containing JNI_OnLoad → av_jni_set_java_vm and
  # pass it as a positional input to the mpv link below. Positional `.o`
  # files are always included (no archive symbol-resolution dance) and
  # are immune to `--exclude-libs=ALL` (which only affects archive
  # members), so JNI_OnLoad stays exported via the Android version
  # script. When the consumer's Kotlin plugin does
  # System.loadLibrary("mpv_audio_kit"), the Android loader fires
  # JNI_OnLoad and ffmpeg's JNI globals get the JavaVM* — required for
  # audiotrack and any mediacodec / content:// path.
  local bridge_src="$LIBMPV_SCRIPTS_ROOT/patches/mpv/android/android_jni_bridge.c"
  local bridge_obj="$bdir/android_jni_bridge.o"
  "$(ndk_cc "$abi")" -fPIC -O2 -c "$bridge_src" -o "$bridge_obj"

  # ELF dynsym hygiene + section dead-strip + self-contained C++ runtime:
  #   --gc-sections           drop unreferenced sections (audio-only build)
  #   --exclude-libs=ALL      hide static-archive symbols from .dynsym
  #   --version-script        export only mpv_*
  #   --no-undefined          fail link if any symbol unresolved (catches
  #                           any future libc++ leak instantly)
  #   -Bstatic … -Bdynamic    statically embed libc++_static.a +
  #                           libc++abi.a + libunwind.a into libmpv.so.
  #                           libstdc++.so (the legacy NDK shim providing
  #                           __gxx_personality_v0 + a few C++ ABI symbols)
  #                           was removed in API 37 — a binary that depends
  #                           on it crashes on Android 17+. The clang driver
  #                           flag `-static-libstdc++` is not enough on its
  #                           own when meson + LTO drives the link directly
  #                           (driver-level lib injection gets bypassed),
  #                           so pin the archives explicitly via -Bstatic.
  #                           They sit AT THE END of the link line so static
  #                           refs from libplacebo / ffmpeg (/ librubberband)
  #                           resolve against them.
  #
  # link_extra must be a bash array, not a string: meson's -D options use
  # whitespace as a list separator inside an array option's value, so the
  # whole `-Dc_link_args=…` chunk has to expand as a SINGLE shell token.
  local link_extra=()
  if [[ "${VIS_HIDDEN:-1}" != "0" || "${SECTION_GC:-1}" != "0" ]]; then
    # Android: Android-specific version script keeps `mpv_*` AND
    # `JNI_OnLoad` global. `--exclude-libs=ALL` is fine here because the
    # JNI bridge enters the link as a positional `.o` (NOT an archive
    # member) — `--exclude-libs` only suppresses exports from archives,
    # so JNI_OnLoad survives into .dynsym and the version script keeps
    # it global.
    # Shared ELF size flags (-Bsymbolic + relative-reloc packing) come from
    # mpv_elf_size_ldflags() in _audio_only.sh. Android asks for APS2 rather
    # than the RELR that linux uses: bionic ignores DT_RELR below API 30 and
    # then segfaults in dlopen, and minSdk here is 24. See issue #16.
    # Declared before assigning: `local x="$(cmd)"` reports local's own exit
    # status, so a failure inside the substitution slips past set -e and the
    # link would silently proceed without the size flags.
    local ld_args
    # The SONAME suffix renames the library to the kit's own name (MPV_SONAME
    # in _audio_only.sh): on bionic a dlopen by name resolves against the SONAMEs
    # already loaded, so libmpv.so would hand back another plugin's copy.
    ld_args="-Wl,--gc-sections,--exclude-libs=ALL,--no-undefined$(mpv_elf_size_ldflags android)$(mpv_soname_ldflags)"
    [[ "${VIS_HIDDEN:-1}" != "0" ]] && \
      ld_args="$ld_args,--version-script=${SCRIPT_DIR}/shared/mpv_android.ver"
    # Pin C++ runtime statically. -l:<filename>.a forces ld to use that
    # exact static archive (resolved via the NDK clang driver's default
    # library search path). -Bstatic / -Bdynamic flips ld between static
    # and dynamic resolution for the immediately-following -l libs.
    # Kept as a SEPARATE -Wl,... chunk (space-separated from $ld_args
    # within the meson option value) — joining with a comma would emit
    # a literal `-Wl` arg to ld between the two groups.
    local cxx_static="-Wl,-Bstatic,-l:libc++_static.a,-l:libc++abi.a,-l:libunwind.a,-Bdynamic"
    # liblog (-llog) provides __android_log_print, referenced by JNI_OnLoad in
    # the bridge object. It MUST follow $bridge_obj in the link order so the
    # symbol resolves — otherwise --no-undefined (above) makes the link fail
    # with "undefined symbol: __android_log_print".
    link_extra+=("-Dc_link_args=$ld_args $cxx_static $bridge_obj -llog")
    link_extra+=("-Dcpp_link_args=$ld_args $cxx_static $bridge_obj -llog")
  fi

  cross_mpv_build android \
    --prefix="$prefix" \
    --buildtype=release \
    --default-library=shared \
    --cross-file="$CROSS_MESON_FILE" \
    $(mpv_common_args) \
    -Daudiotrack=enabled \
    -Daaudio=enabled \
    -Dopensles=enabled \
    -Dc_args="$(eh_frame_cflags) -Oz" \
    "${link_extra[@]}"

  "$(ndk_strip)" --strip-unneeded "$prefix/lib/libmpv.so"
  nm_assert_exports "$prefix/lib/libmpv.so" "" "$(ndk_toolchain)/bin/llvm-nm" -D --defined-only
  ok "mpv shared ($abi) ✓"
}

# ── Main ──────────────────────────────────────────────────────────────────────
main() {
  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  echo "║   build_libmpv_android.sh — mpv $MPV_VERSION for Android       ║"
  echo "╚══════════════════════════════════════════════════════════════╝"
  echo "  ABI: $ABIS"
  echo "  API: $ANDROID_API"
  echo ""

  for t in cmake ninja nasm python3 git curl; do
    command -v "$t" &>/dev/null || fail "$t not found"
  done

  find_or_download_ndk
  # The NDK that compiles, in the record of the build (write_build_record).
  toolchain_note ndk "$(ndk_revision "$ANDROID_NDK_ROOT")"
  mkdir -p "$BUILD_DIR/src" "$BUILD_DIR/build"

  for abi in $ABIS; do
    build_abi "$abi"
  done

  # Keep ndk/ and src/ between runs (persistent caches), wipe only build byproducts.
  cleanup_build "$BUILD_DIR"

  echo ""
  echo "╔══════════════════════════════════════════════════════════════╗"
  echo "║  Android build complete!                                     ║"
  echo "║  Output: builds/release/libmpv_android-{abi}.so             ║"
  echo "╚══════════════════════════════════════════════════════════════╝"
}

main "$@"
