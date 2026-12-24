#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# =============================================================================
# build_libmpv_windows.sh
#
# Cross-compiles mpv as libmpv.dll for Windows x86_64 / aarch64.
#
# === TOOLCHAINS ===
#   x86_64  — GNU MinGW-w64 (gcc-mingw-w64-x86-64 from Ubuntu apt)
#   aarch64 — llvm-mingw     (clang+lld+ucrt; tarball preinstalled in Docker
#                            image at /opt/llvm-mingw)
#
# === OUTPUT ===
# builds/release/libmpv_windows-<arch>.dll
#   - <arch> is 'x86_64' or 'arm64' (Windows-canonical naming, NOT 'aarch64')
#
# Usage (from project root):
#   ./scripts/build_libmpv_windows.sh --arch=x86_64
#   ./scripts/build_libmpv_windows.sh --arch=aarch64    # internal name
#   ARCH=x86_64 ./scripts/build_libmpv_windows.sh
#
# Options (env vars):
#   ARCH=x86_64|aarch64     (default: x86_64; --arch=… overrides)
#   MPV_VERSION=0.42.0      (default: 0.42.0)
#   JOBS=N                  (default: nproc)
#   FORCE_DOWNLOAD=1        (redownload sources even if cached)
#   KEEP_BUILD=1            (preserve all of BUILD_DIR for inspection)
#   WIPE_ALL=1              (also delete the src/ download cache at the end)
#   ENABLE_LTO_DEPS=0       (disable GCC LTO on static deps; default on)
# =============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

source "$SCRIPT_DIR/shared/_helpers.sh"
source "$SCRIPT_DIR/shared/_versions.sh"
source "$SCRIPT_DIR/shared/_audio_only.sh"
source "$SCRIPT_DIR/shared/_cross.sh"
source "$SCRIPT_DIR/build_openssl.sh"

# ── Parse args ────────────────────────────────────────────────────────────────
ARCH="${ARCH:-x86_64}"
for arg in "$@"; do
  case "$arg" in
    --arch=*)  ARCH="${arg#--arch=}" ;;
    --help|-h) grep -E '^# ' "$0" | sed 's/^# //'; exit 0 ;;
    *) die "Unknown argument: $arg" ;;
  esac
done
case "$ARCH" in
  x86_64|aarch64) ;;
  *) die "Unsupported --arch=$ARCH (must be x86_64 or aarch64)" ;;
esac

JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

BUILD_DIR="${BUILD_DIR:-$LIBMPV_SCRIPTS_ROOT/builds/work/Windows/$ARCH}"
PREFIX="$BUILD_DIR/dist"

# ── Cross-compile setup ───────────────────────────────────────────────────────
export CROSS_BUILD_DIR="$BUILD_DIR"
export CROSS_PREFIX_DIR="$PREFIX"
mkdir -p "$BUILD_DIR" "$PREFIX/include" "$PREFIX/lib" "$PREFIX/lib/pkgconfig" "$BUILD_DIR/src"

# llvm-mingw lives outside PATH by default to avoid shadowing the GNU
# MinGW-w64 toolchain (which we use for Windows x86_64). Prepend it here
# only when building aarch64 — the one target where llvm-mingw is the
# only available toolchain.
if [[ "$ARCH" == "aarch64" ]]; then
  export PATH="${LLVM_MINGW_DIR:-/opt/llvm-mingw}/bin:$PATH"
fi

cross_setup windows "$ARCH"
TRIPLE="$CROSS_TRIPLE"

# Sysroot lib path for the link stage. Differs between GNU MinGW (Ubuntu apt
# layout) and llvm-mingw (relocatable tarball).
case "$CROSS_TOOLCHAIN_KIND" in
  gnu)  WIN_SYSROOT_LIB="/usr/${TRIPLE}/lib" ;;
  llvm) WIN_SYSROOT_LIB="${LLVM_MINGW_DIR:-/opt/llvm-mingw}/${TRIPLE}/lib" ;;
esac

# ── Mirror all stdout + stderr to a timestamped log file ─────────────────────
start_build_log "windows-${ARCH}" 'build_windows-*_*.log' \
  "FFmpeg:        $FFMPEG_VERSION   mpv: $MPV_VERSION   target: windows/$ARCH" \
  "Toolchain:     $TRIPLE ($CROSS_TOOLCHAIN_KIND)"

# ── Clock skew fix for Docker on Windows hosts ────────────────────────────────
# When Docker mounts a Windows (NTFS) volume into a Linux container, mtime
# can drift hundreds of ms ahead of the container clock. Meson and ninja then
# abort with "clock skew detected". Touch any "future" file mtimes to now.
if [[ -d "$BUILD_DIR" ]]; then
  find "$BUILD_DIR" -newer /proc/1 -exec touch -m {} + 2>/dev/null || true
fi

# ── Toolchain sanity ──────────────────────────────────────────────────────────
MISSING=()
for tool in "$CC" "$CXX" "$AR" "$RANLIB" "$STRIP" "$WINDRES" "$DLLTOOL" \
            nasm ninja meson cmake python3 autoreconf curl git gperf; do
  command -v "$tool" >/dev/null 2>&1 || MISSING+=("$tool")
done
[[ ${#MISSING[@]} -gt 0 ]] && fail "Missing toolchain: ${MISSING[*]}"

# ── Common build flags ────────────────────────────────────────────────────────
WIN_FLAGS="-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00"
LTO_EXTRA="$(lto_deps_cflags)"
VIS_EXTRA="$(vis_deps_cflags)"
SEC_EXTRA="$(section_gc_cflags)"
UNWIND_EXTRA="$(dep_unwind_cflags)"   # C++-safe .eh_frame trim, shared by all deps
CFLAGS_COMMON="-O2 -pipe $WIN_FLAGS -I$PREFIX/include $LTO_EXTRA $VIS_EXTRA $SEC_EXTRA $UNWIND_EXTRA"
CXXFLAGS_COMMON="-O2 -pipe $WIN_FLAGS -I$PREFIX/include $LTO_EXTRA $VIS_EXTRA $SEC_EXTRA $UNWIND_EXTRA"
CPPFLAGS_COMMON="-I$PREFIX/include"
# Static-runtime flags differ between GCC and clang. GCC: -static-libgcc /
# -static-libstdc++ embed libgcc & libstdc++. clang/llvm-mingw: rely on
# --rtlib=compiler-rt and statically link via -static.
case "$CROSS_TOOLCHAIN_KIND" in
  gnu)  STATIC_RUNTIME_LDFLAGS="-static-libgcc"; STATIC_RUNTIME_LDFLAGS_CXX="-static-libgcc -static-libstdc++" ;;
  llvm) STATIC_RUNTIME_LDFLAGS="";               STATIC_RUNTIME_LDFLAGS_CXX="" ;;
esac
LDFLAGS_COMMON="-L$PREFIX/lib $STATIC_RUNTIME_LDFLAGS $LTO_EXTRA"

# ── pkg-config wrapper override ───────────────────────────────────────────────
# cross_setup() already created one, but the Windows builds want $PREFIX scope
# only (no host's /usr/lib/.../pkgconfig leaking). Re-pin LIBDIR explicitly.
export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:$PREFIX/share/pkgconfig"
export PKG_CONFIG_PATH="$PKG_CONFIG_LIBDIR"

# =============================================================================
# The dependencies are the cross_build_* of _deps.sh. zlib keeps its own default
# CFLAGS here (none are exported); the others take the common flags on the call.
# =============================================================================

build_deps() {
  cross_build_zlib
  CFLAGS="$CFLAGS_COMMON" cross_build_bzip2
  CFLAGS="$CFLAGS_COMMON" cross_build_xz
  CFLAGS="$CFLAGS_COMMON" cross_build_speexdsp speexdsp_stdint
  # librubberband (GPL-2.0+) only in the GPL build (gpl_build in _audio_only.sh).
  if gpl_build; then
    cross_build_rubberband rubberband_winarm64 -Dresampler=builtin
  fi
  # `-DPL_STATIC` mutes the `PL_API` macro so it doesn't expand to
  # `__declspec(dllexport)`. Without it, every `pl_*` function lands
  # in the .o's `.drectve` COFF section as `-export:pl_*`, which the
  # linker honors regardless of `--exclude-all-symbols` at the final
  # libmpv-2.dll link: 300+ libplacebo symbols in the public export table.
  cross_build_libplacebo --libdir=lib \
    -Dc_args="$CFLAGS_COMMON -DPL_STATIC" -Dcpp_args="$CXXFLAGS_COMMON -DPL_STATIC"
  build_openssl_windows
  cross_build_libsmb2 windows apply_libsmb2_mingw_patch \
    -DCMAKE_TOOLCHAIN_FILE="$CROSS_CMAKE_FILE" -DCMAKE_C_FLAGS="$CFLAGS_COMMON"
  CFLAGS="$CFLAGS_COMMON" cross_build_libxml2
}

# rubberband_winarm64 <dir>: a barrier in x86 assembly of the versions before
# 4.0, which have it, becomes a portable one. Nothing to do on later ones.
rubberband_winarm64() {
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/rubberband/patch_rubberband_winarm64.py" "$1"
}

# speexdsp_stdint <dir> (canonical MSYS2 fix): resample_neon.h uses int32_t / uint32_t
# without including <stdint.h>. Compiles on Linux because stdint
# leaks transitively, but on MinGW aarch64 (clang/llvm-mingw) the
# types are undeclared and the build fails with "unknown type name
# 'int32_t'". Insert before the first `#ifdef FIXED_POINT` (stable
# anchor across speexdsp versions). Idempotent.
speexdsp_stdint() {
  if ! grep -q '#include <stdint.h>' "$1/libspeexdsp/resample_neon.h"; then
    sed -i '/^#ifdef FIXED_POINT/i\
#include <stdint.h>\

' "$1/libspeexdsp/resample_neon.h"
  fi
}

# Both arches use OpenSSL's "mingw64" Configure target — for aarch64 the
# llvm-mingw clang set as $CC by cross_setup drives the codegen.
# build_openssl honours CC/AR/RANLIB (exported by cross_setup) + CFLAGS/
# LDFLAGS, which the Windows build keeps as CFLAGS_COMMON/LDFLAGS_COMMON
# rather than exported env, so pass them inline for this call.
#
# OpenSSL ships no ARM64-mingw target. For aarch64 build "mingw64" with
# `no-asm`: its asm modules are x86_64-only and won't assemble for AArch64;
# the pure-C crypto is fine for TLS. The target's `-m64` cflag is silently
# accepted by clang on aarch64.
build_openssl_windows() {
  local extra=""
  [[ "$ARCH" == "aarch64" ]] && extra="no-asm"
  CFLAGS="$CFLAGS_COMMON" LDFLAGS="$LDFLAGS_COMMON" \
    build_openssl "$PREFIX" "$BUILD_DIR" "mingw64" "$extra"

  # OpenSSL's libcrypto.pc keeps the Win32 syslibs (ws2_32/crypt32/gdi32) under
  # Libs.private. ffmpeg's openssl probe links the test against the non-static
  # `pkg-config --libs` set, drops those syslibs, fails to link, and then wrongly
  # aborts ("openssl (>= 1.1.1) not found", or "OpenSSL <3.0.0 is incompatible
  # with the gpl" in the GPL build). Promote the private
  # syslibs onto the public Libs line so the probe links.
  local crypto_pc priv
  crypto_pc="$PREFIX/lib/pkgconfig/libcrypto.pc"
  if [[ -f "$crypto_pc" ]] && ! grep -qE '^Libs:.*-lws2_32' "$crypto_pc"; then
    priv="$(sed -n 's/^Libs\.private:[[:space:]]*//p' "$crypto_pc")"
    [[ -n "$priv" ]] && sed -i "s|^\(Libs:.*\)|\1 $priv|" "$crypto_pc"
  fi
}

build_ffmpeg() {
  # shellcheck disable=SC2086
  cross_build_ffmpeg windows \
    $FFMPEG_CROSS_ARGS \
    --disable-d3d11va --disable-dxva2 --disable-cuda-llvm \
    --extra-cflags="-I$PREFIX/include $WIN_FLAGS $(eh_frame_cflags)" \
    --extra-cxxflags="-I$PREFIX/include $WIN_FLAGS" \
    --extra-ldflags="-L$PREFIX/lib $STATIC_RUNTIME_LDFLAGS"
}

# timer_resolution (toggleable) stops mpv pinning the system-wide timer
# resolution to 1 ms at init, which fights the frame pacing of DWM (micro-stutter
# in the UI of the host app). It edits timer-win32.c, so it is applied here
# rather than in apply_mpv_patches_common.
windows_mpv_patches() {
  python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/windows/patch_windows_deps.py" "$1/meson.build"
  if patch_on timer_resolution; then
    python3 "$LIBMPV_SCRIPTS_ROOT/patches/mpv/windows/patch_timer_resolution.py" "$1"
    record_patch timer_resolution
  else
    warn "Skipping disabled patch: timer_resolution"
  fi
}

build_mpv() {
  log "Building mpv $MPV_VERSION..."
  cross_mpv_source windows_mpv_patches

  # Export hygiene: PE/COFF doesn't honor `-fvisibility=hidden`, so by default
  # MinGW's auto-export dumps every global symbol from every static archive
  # into the DLL's export table (~500 entries, +3-5 MB).
  #
  # `--exclude-all-symbols` alone should restrict exports to symbols marked
  # with `__declspec(dllexport)` (which mpv's MPV_EXPORT macro applies to
  # every public API function), but in practice with `-flto` the dllexport
  # attribute can be lost when LTO bitcode is unpacked at the final link.
  # The robust fix is a DEF file: when a DEF is supplied to MinGW ld, the
  # auto-export table is replaced wholesale by the DEF's EXPORTS list,
  # which is independent of LTO state.
  #
  # mpv.def lists exactly the public mpv_* C API — same surface as
  # mpv.ver (Linux ELF version-script) and mpv.exports (macOS Mach-O).
  # `--gc-sections` drops unreferenced code from the static archives
  # (mirrors the Linux build's same flag).
  # `--exclude-libs=ALL` is a GNU ld extension; lld (llvm-mingw, aarch64)
  # rejects it. `--exclude-all-symbols` plus the DEF file is sufficient on
  # both linkers — the DEF entry list is what gets exported, period.
  EXTRA_EXCLUDE_LIBS=""
  [[ "$CROSS_TOOLCHAIN_KIND" == "gnu" ]] && EXTRA_EXCLUDE_LIBS="-Wl,--exclude-libs=ALL,--version-script=${SCRIPT_DIR}/shared/mpv.ver"
  # The version script changes no export (the DEF decides): it is how ld tells
  # GCC's LTO which symbols stay inside the DLL. PE has no hidden visibility,
  # so without it LTO keeps every global function of the archives.
  EXPORT_HYGIENE_LDFLAGS="-Wl,--exclude-all-symbols $EXTRA_EXCLUDE_LIBS -Wl,--gc-sections ${SCRIPT_DIR}/shared/mpv.def"
  [[ "$CROSS_TOOLCHAIN_KIND" == "llvm" ]] && \
    EXPORT_HYGIENE_LDFLAGS="-Wl,--gc-sections$(mpv_lld_size_ldflags) $EXPORT_HYGIENE_LDFLAGS"

  # Explicit static-deps list. meson's pkg-config dependency resolver doesn't
  # always pull `Requires.private` transitively in cross builds with
  # `auto_features=disabled`, so we list every static archive mpv ultimately
  # depends on. `--start-group` lets ld revisit archives for circular refs.
  #
  # Layered order (left → right means consumer → provider):
  #   media:      libplacebo, libsmb2, libxml2, libspeexdsp (and librubberband
  #               in the GPL build)
  #   compression: zlib, bz2, lzma
  #   tls:        openssl (ssl + crypto)
  #   threading + winsock: winpthread, ws2_32 (libsmb2)
  #   Windows system libs: avrt, dwmapi, gdi32, …
  # libswscale needs no entry here: when kept it comes in via mpv's own
  # dependency('libswscale') pkg-config, like the other libav* archives.
  _rubberband_lib=""
  if gpl_build; then
    _rubberband_lib="-lrubberband "
  fi
  WIN_USR_LIBS="-Wl,--start-group \
    -lplacebo ${_rubberband_lib}-lsmb2 -lxml2 -lspeexdsp \
    -lz -lbz2 -llzma \
    -lssl -lcrypto \
    -Wl,--end-group"
  # -luxtheme: w32_common.c calls SetWindowTheme. GNU ld GCs the dead win32-VO
  # path in the audio-only build before it needs the import; lld keeps the
  # reference, so the import lib must be listed explicitly.
  # -luuid: the win32-desktop block lists cc.find_library('uuid') (COM/CLSID
  # GUID symbols). We make all those find_library calls optional, so provide
  # it explicitly as cheap insurance — it links today only because the
  # audio-only build GCs the COM-consuming VO paths; an unreferenced import
  # is GC'd at link, so listing it costs nothing.
  WIN_SYS_LIBS="-lwinpthread -lws2_32 -lcrypt32 \
    -lavrt -ldwmapi -luxtheme -lgdi32 -limm32 -lntdll -lole32 -luser32 -lwinmm \
    -lshlwapi -lshell32 -lsetupapi -lcfgmgr32 -lversion -lshcore -lpathcch -luuid"
  C_LINK_ARGS="-static -L$PREFIX/lib -L${WIN_SYSROOT_LIB} $STATIC_RUNTIME_LDFLAGS $EXPORT_HYGIENE_LDFLAGS $WIN_USR_LIBS -lstdc++ $WIN_SYS_LIBS"
  CPP_LINK_ARGS="-static -L$PREFIX/lib -L${WIN_SYSROOT_LIB} $STATIC_RUNTIME_LDFLAGS_CXX $EXPORT_HYGIENE_LDFLAGS $WIN_USR_LIBS $WIN_SYS_LIBS"

  # GCC's partial inlining clones an exported function into `<fn>.part.N`, and
  # GNU mingw ld force-exports that clone (it inherits MPV_EXPORT's dllexport)
  # ON TOP of the DEF — leaking a 55th `mpv_*` export (seen as
  # `mpv_render_context_free.part.0` on win-x86_64). Disable it so the export
  # table is exactly the DEF's 54. GCC-only: clang (llvm-mingw, win-arm64)
  # neither knows the flag nor emits `.part` clones.
  NO_PARTIAL_INLINING=""
  [[ "$CROSS_TOOLCHAIN_KIND" == "gnu" ]] && NO_PARTIAL_INLINING="-fno-partial-inlining"

  # shellcheck disable=SC2046
  cross_mpv_build windows --cross-file "$CROSS_MESON_FILE" \
    --prefix="$PREFIX" --libdir=lib \
    --buildtype=release \
    --default-library=shared \
    $(mpv_common_args) \
    -Dwasapi=enabled \
    -Dwin32-threads=enabled \
    -Dc_args="-I$PREFIX/include $WIN_FLAGS $(eh_frame_cflags) $NO_PARTIAL_INLINING" \
    -Dcpp_args="-I$PREFIX/include $WIN_FLAGS $NO_PARTIAL_INLINING" \
    -Dc_link_args="$C_LINK_ARGS" \
    -Dcpp_link_args="$CPP_LINK_ARGS"
}

finalize() {
  local release_dir="$LIBMPV_SCRIPTS_ROOT/builds/release"
  mkdir -p "$release_dir"
  # Output filename uses the platform-canonical folder arch ('arm64' for
  # Windows aarch64), matching the layout under windows/libs/<arch>/.
  # The build produces libmpv-2.dll (the '-2' is the mpv ABI/soname version
  # baked into the meson library() call); we rename it to drop the suffix.
  OUT_ARCH="$(cross_folder_arch windows "$ARCH")"
  OUT_FILE="$release_dir/libmpv_windows-${OUT_ARCH}.dll"
  cp "$PREFIX/bin/libmpv-2.dll" "$OUT_FILE"
  # Strip the shipped DLL — meson leaves the COFF symbol table + DWARF debug
  # sections in the .dll (~2.5-3.4M of dead weight). The mpv_* exports live in the
  # PE export table (.edata), NOT the COFF symbol table, so --strip-all keeps the
  # full public API. (Linux/Android already strip; Windows/macOS/iOS did not.)
  "$STRIP" --strip-all "$OUT_FILE"
  write_build_record "windows-$OUT_ARCH" "$PREFIX"
  # The toolchain's runtime libraries -static links in (write_licenses):
  # mingw-w64's winpthreads and CRT on both, and on aarch64 llvm-mingw's libc++,
  # libunwind and compiler-rt. GCC's libgcc and libstdc++ (x86_64) need no notice.
  local runtime=(winpthreads mingw-w64-crt)
  [[ "$CROSS_TOOLCHAIN_KIND" == "llvm" ]] && runtime+=(llvm-runtimes)
  write_library_licenses "windows-$OUT_ARCH" "$BUILD_DIR/src" mpv "${runtime[@]}"
  ok "Output: $OUT_FILE"
}

# ── Main ──────────────────────────────────────────────────────────────────────
main() {
  mkdir -p "$BUILD_DIR/build"
  build_deps
  build_ffmpeg
  build_mpv
  finalize
  cleanup_build "$BUILD_DIR"
  ok "Windows build complete"
}

main "$@"
