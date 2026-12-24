# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# The flags of the dependency and libmpv builds (LTO, visibility, sections,
# unwind tables, hardening, size) and the checks of the ELF binaries
# (SONAME, glibc floor, NEEDED, RELR, load alignment, hardening). Sourced by
# _audio_only.sh, part of it.

# ── Dep-side LTO (default ON; disable with ENABLE_LTO_DEPS=0) ───────────────
# Returns the additional CFLAGS/CXXFLAGS to enable ThinLTO on the static
# dependency builds (zlib, xz, speexdsp, etc.). Combined with
# the LTO already on for ffmpeg + mpv, the final linker can see the entire
# bitcode universe and dead-strip / inline across `.a` boundaries.
#
# Toolchain requirements (all already met by this repo):
# - Apple platforms (macOS / iOS): Apple's `ar` and `libtool -static` are
#   `llvm-ar` underneath since Xcode 11+ — bitcode `.o` files in `.a`
#   archives are handled transparently.
# - Android: the NDK's `llvm-ar` is already used unconditionally.
# - Linux (gcc): the per-platform script auto-substitutes `gcc-ar` /
#   `gcc-ranlib` when this flag is on so the linker plugin handles bitcode.
# - Windows (MinGW cross): the per-platform script does the same gcc-ar
#   substitution.
#
# Cost: +30-90s on the final mpv link; benefit: ~1-2 MB of extra dead-code
# elimination across static-lib boundaries. Disable with ENABLE_LTO_DEPS=0
# if a specific dep refuses to link with bitcode (then file an issue).
lto_deps_cflags() {
  [[ "${ENABLE_LTO_DEPS:-1}" == "0" ]] && return
  # Compiler dispatch:
  #   Clang  → `-flto=thin` (preferred for build parallelism; lld unpacks
  #             ThinLTO bitcode natively, no fat-object workaround needed)
  #   GCC    → `-flto -ffat-lto-objects` — emits .o files with BOTH native
  #             code AND GIMPLE bitcode. Crucial for cross-MinGW: its
  #             linker plugin chain is fragile and can fail to extract
  #             bitcode from meson-built archives at the final link
  #             ("BFD: plugin needed to handle lto object"). Fat objects
  #             give the linker a native fallback so the link succeeds
  #             regardless of plugin state. The bitcode is still there
  #             for the final link's own LTO pass to consume when
  #             everything works. Mild .a size bump (~30%) for total
  #             reliability.
  local cc="${CC:-cc}"
  # Strip ccache-style prefix wrappers ("ccache gcc") — only the last token
  # is the actual compiler binary.
  cc="${cc##* }"
  if "$cc" --version 2>/dev/null | grep -qiE 'clang|llvm'; then
    # THIN on purpose — full LTO (-flto) was measured 2026-06-12 on
    # macos-arm64: −420 KiB, but the produced libmpv HANGS at runtime
    # (event loop never delivers; every Player bring-up times out).
    # Do not retry without a runtime suite pass.
    # Android ran full LTO on x86_64 with 6 players for 10 minutes without a
    # hang, and asks for it with CLANG_LTO=full.
    echo "-flto=${CLANG_LTO:-thin}"
  else
    echo "-flto -ffat-lto-objects"
  fi
}

# ── Hidden visibility for static deps (default ON) ──────────────────────────
# Returns CFLAGS/CXXFLAGS that hide every dep symbol by default. Only symbols
# with explicit `__attribute__((visibility("default")))` (mpv's MPV_EXPORT)
# remain exported. Combined with the per-platform exports list / version
# script in build_mpv, the resulting libmpv.{dylib,so} dynamic symbol table
# drops from ~8000 to ~60 — eliminating ffmpeg symbol-clash
# risk in Flutter apps that load multiple plugins linking the same libs.
#
# DISABLE with VIS_HIDDEN=0 (e.g. for crash debugging where you want to see
# internal symbols in `nm -D` output).
vis_deps_cflags() {
  if [[ "${VIS_HIDDEN:-1}" != "0" ]]; then
    echo "-fvisibility=hidden -fvisibility-inlines-hidden"
  fi
}

# ── Section-based dead-code stripping for ELF deps (default ON) ─────────────
# `-ffunction-sections -fdata-sections` puts each function/global in its own
# section. The final linker (`-Wl,--gc-sections`) then drops every section
# nothing references — typically -10 to -25% on the resulting .so.
#
# NO-OP on Apple (Mach-O always uses .subsections_via_symbols, which is the
# native equivalent and is enabled by default — `-Wl,-dead_strip` at link
# time covers the same ground for Apple targets).
#
# Returns CFLAGS to add for ELF; empty on Mach-O.
section_gc_cflags() {
  if [[ "${SECTION_GC:-1}" != "0" ]]; then
    echo "-ffunction-sections -fdata-sections"
  fi
}

# ── Unwind-table trim for C-only ffmpeg + mpv (default ON; EH_FRAME_TRIM=0) ──
# ffmpeg and mpv are pure C and use no exceptions, so their .eh_frame /
# .eh_frame_hdr only serve crash-backtrace quality — not any audio feature.
# Dropping them shrinks the shipped artifact (.eh_frame survives --strip-unneeded).
# This MUST NOT go into the shared CFLAGS/CXXFLAGS or any meson cross-file, which
# also compile the C++ deps (libplacebo, rubberband in the GPL build) that need unwind tables for C++ exception correctness. Wire it
# ONLY via ffmpeg --extra-cflags and mpv -Dc_args (both C-only knobs).
eh_frame_cflags() {
  [[ "${EH_FRAME_TRIM:-1}" == "0" ]] && return
  echo "-fno-asynchronous-unwind-tables -fno-unwind-tables"
}

# ── Unwind-table trim for the C/C++ DEPENDENCY builds (default ON) ───────────
# The weaker, C++-safe variant of eh_frame_cflags(): -fno-asynchronous-unwind-
# tables drops the async .eh_frame (backtrace/profiler precision) but KEEPS C++
# exception unwinding intact, so it is safe for the C++ deps (libplacebo, and
# rubberband in the GPL build). Add this to every platform's shared dep CFLAGS/CXXFLAGS export
# (ffmpeg + mpv themselves get the stronger C-only eh_frame_cflags via their own
# --extra-cflags / -Dc_args). Shared so the policy lives in one place.
dep_unwind_cflags() {
  [[ "${EH_FRAME_TRIM:-1}" == "0" ]] && return
  echo "-fno-asynchronous-unwind-tables"
}

# ── SONAME of the bundled library (linux + android) ──────────────────────────
# mpv's meson names the library libmpv.so.2 on Linux and libmpv.so on Android,
# the name another plugin's libmpv may ship too. Two libraries with one SONAME cannot live
# in one process on bionic, which resolves a dlopen by name against the
# SONAMEs already loaded, and they collide on disk too: lib/<abi>/ in the
# APK, lib/ in the Linux bundle. The kit's plugin therefore owns its own name,
# file and SONAME alike, and the consumer's build hook writes the file under
# it. The release asset names are unchanged. Emitted as a comma suffix for an
# existing `-Wl,...` group, after meson's own -soname: both GNU ld and lld take
# the last one on the line. The build scripts assert the result with readelf.
MPV_SONAME="libmpv_audio_kit.so"
export MPV_SONAME
mpv_soname_ldflags() { printf ',-soname,%s' "$MPV_SONAME"; }

# assert_soname <elf> <readelf> — die unless <elf> carries $MPV_SONAME.
assert_soname() {
  local elf="$1" readelf="${2:-readelf}" got
  got="$(LC_ALL=C "$readelf" -dW "$elf" 2>/dev/null | sed -n 's/.*(SONAME).*\[\(.*\)\].*/\1/p')"
  [[ "$got" == "$MPV_SONAME" ]] || die "SONAME is '${got:-none}', expected $MPV_SONAME: $elf"
  ok "SONAME $got"
}

# ── Linux loader floor ───────────────────────────────────────────────────────
# The newest glibc symbol version libmpv may bind on Linux. The linux Docker
# stage builds on Ubuntu 20.04 for this: 2.31 covers Debian 11, RHEL 9 and
# every Ubuntu since 20.04.
LINUX_GLIBC_FLOOR="2.31"
# On Tizen: a TV of 2021 runs Tizen 6.0, whose glibc 2.30 is the sysroot's
# (scripts/tizen/tizen_sysroot.py).
TIZEN_GLIBC_FLOOR="2.30"
# On webOS: webOS 26 is the first the TVs run Flutter apps on, and its
# glibc 2.39 is the NDK's sysroot (the webos Docker stage).
WEBOS_GLIBC_FLOOR="2.39"

# assert_glibc_floor <elf> <max> <readelf> — die if <elf> needs a GLIBC_x.y
# symbol version newer than <max>.
assert_glibc_floor() {
  local elf="$1" max="$2" readelf="${3:-readelf}" newest
  newest="$(LC_ALL=C "$readelf" -W -V "$elf" 2>/dev/null \
    | grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sed 's/GLIBC_//' | sort -Vu | tail -1)"
  [[ -n "$newest" ]] || die "no GLIBC symbol versions found in $elf"
  [[ "$(printf '%s\n%s\n' "$newest" "$max" | sort -V | tail -1)" == "$max" ]] || \
    die "needs glibc $newest, above the $max floor: $elf"
  ok "glibc floor: needs $newest (max $max)"
}

# assert_no_needed <elf> <regex> <readelf> — die if a DT_NEEDED entry of <elf>
# matches <regex> (libraries that must be loaded at run time, not linked).
assert_no_needed() {
  local elf="$1" pattern="$2" readelf="${3:-readelf}" hits
  hits="$(LC_ALL=C "$readelf" -dW "$elf" 2>/dev/null \
    | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p' | grep -E "$pattern" || true)"
  [[ -z "$hits" ]] || die "must not be DT_NEEDED: $(echo $hits): $elf"
  ok "no DT_NEEDED on $pattern"
}

# assert_no_relr <elf> <readelf> — die if <elf> packs its relative relocs as
# DT_RELR (tag 0x24, or Android's OS-private 0x6fffe000). Linux keeps plain
# RELA: RELR needs glibc 2.36, which leaves Ubuntu 22.04 and RHEL 9 out, for
# about 1 MB saved. Android uses APS2: bionic below API 30 skips DT_RELR
# silently and the library crashes at load (see mpv_elf_size_ldflags).
assert_no_relr() {
  local elf="$1" readelf="${2:-readelf}" dyn
  dyn="$(LC_ALL=C "$readelf" -dW "$elf" 2>/dev/null)"
  [[ -n "$dyn" ]] || die "readelf -d read nothing from $elf"
  if grep -qE '^ *0x0*(24|6fffe000) ' <<<"$dyn"; then
    die "DT_RELR present (glibc < 2.36 refuses it, Android < 11 skips it): $elf"
  fi
  ok "no DT_RELR"
}

# assert_load_align <elf> <min> <readelf> — die if a LOAD segment of <elf> is
# aligned below <min> bytes. Android 15+ devices with 16 KB pages refuse a
# 64-bit library whose segments are only 4 KB aligned.
assert_load_align() {
  local elf="$1" min="$2" readelf="${3:-readelf}" aligns a
  aligns="$(LC_ALL=C "$readelf" -lW "$elf" 2>/dev/null | awk '$1 == "LOAD" {print $NF}')"
  [[ -n "$aligns" ]] || die "no LOAD segments read from $elf"
  for a in $aligns; do
    (( a >= min )) || die "LOAD segment aligned to $a, below $min: $elf"
  done
  ok "LOAD alignment >= $min"
}

# ── Hardening of the ELF builds (linux, tizen, webos) ────────────────────────
# libmpv parses untrusted network input (FFmpeg's demuxers, HLS and DASH,
# libxml2, libsmb2, TLS), so the code of every dependency gets a stack canary
# and the fortified libc calls, and the library is linked with full RELRO:
#   -fstack-protector-strong   a canary in every function with an array or an
#                              address-taken local
#   -D_FORTIFY_SOURCE=2        the __*_chk variants of memcpy, sprintf and the
#                              like. It needs optimization, which every CFLAGS
#                              here has. -U first: Ubuntu's gcc predefines it.
#                              The __*_chk symbols are in every sysroot:
#                              Tizen's glibc 2.30 has them too.
#   -z relro -z now            the GOT is resolved at load and then read-only
#   -z noexecstack             a non-executable stack whatever an assembly
#                              object says
# The callers add hardening_cflags to the CFLAGS and CXXFLAGS every dependency
# reads, and again to FFmpeg's --extra-cflags and mpv's -Dc_args: an explicit
# -Dc_args makes meson drop the CFLAGS of the environment, and -Dc_link_args
# the LDFLAGS, so mpv takes hardening_ldflags in its link arguments too.
#
# -z now and the Linux audio stubs: PipeWire and PulseAudio are loaded on
# first use by Implib.so trampolines (build_audio_stubs), which jump through
# a table of their own in .data that their resolver fills with dlsym. They
# are not PLT entries and libmpv has no dynamic relocation against either
# library, so binding at load changes nothing for them.
#
# Android and Windows do not call these: the NDK's clang and linker already
# give canary, fortify, full RELRO and BIND_NOW, and binutils and llvm-mingw
# already set the three DllCharacteristics. scripts/verify asserts both
# (layer16_elf_invariants, layer16_pe_hardening).
hardening_cflags() {
  echo "-fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2"
}
hardening_ldflags() {
  echo "-Wl,-z,relro,-z,now,-z,noexecstack"
}

# elf_hardening_gaps <elf> <readelf>: prints one line for each mitigation
# <elf> lacks, nothing when it has them all: a non-executable GNU_STACK, a
# GNU_RELRO segment, BIND_NOW, the canary's __stack_chk_fail among the
# undefined dynamic symbols, and no TEXTREL. Returns 2 when readelf read
# nothing. Reads the output of GNU readelf and of llvm-readelf.
elf_hardening_gaps() {
  local elf="$1" readelf="${2:-readelf}" segs dyn syms stack
  segs="$(LC_ALL=C "$readelf" -lW "$elf" 2>/dev/null)"
  dyn="$(LC_ALL=C "$readelf" -dW "$elf" 2>/dev/null)"
  syms="$(LC_ALL=C "$readelf" -W --dyn-syms "$elf" 2>/dev/null)"
  [[ -n "$segs" && -n "$dyn" && -n "$syms" ]] || return 2
  # The flags are what stands between the six columns after the name and the
  # alignment: "RW" or "RWE", and "R E" in two fields.
  stack="$(awk '$1 == "GNU_STACK" { f = ""; for (i = 7; i < NF; i++) f = f $i; print "flags=" f; exit }' <<<"$segs")"
  if [[ -z "$stack" ]]; then
    echo "no GNU_STACK segment (the loader takes the stack as executable)"
  elif [[ "$stack" == *E* ]]; then
    echo "GNU_STACK is executable"
  fi
  grep -qE '^ *GNU_RELRO ' <<<"$segs" || echo "no GNU_RELRO segment"
  grep -qE '\(BIND_NOW\)|\(FLAGS\).*BIND_NOW|\(FLAGS_1\).*NOW' <<<"$dyn" || \
    echo "no BIND_NOW (RELRO is partial: the PLT's GOT stays writable)"
  if grep -qE '\(TEXTREL\)|\(FLAGS\).*TEXTREL' <<<"$dyn"; then
    echo "TEXTREL (relocations in the code, which must then be writable)"
  fi
  awk '$7 == "UND" && $8 ~ /^__stack_chk_fail(@|$)/ { found = 1 } END { exit !found }' <<<"$syms" || \
    echo "no __stack_chk_fail among the undefined symbols (no stack canary)"
  return 0
}

# assert_hardening <elf> <readelf>: die unless elf_hardening_gaps finds
# nothing missing in <elf>.
assert_hardening() {
  local elf="$1" readelf="${2:-readelf}" gaps rc=0
  gaps="$(elf_hardening_gaps "$elf" "$readelf")" || rc=$?
  (( rc == 0 )) || die "readelf read nothing from $elf"
  [[ -z "$gaps" ]] || die "hardening missing in $elf: $(tr '\n' ';' <<<"$gaps")"
  ok "hardening: NX stack, full RELRO, BIND_NOW, stack canary, no TEXTREL"
}

# mpv_lld_size_ldflags: the size flags of the platforms that link with lld
# (Android, OHOS, Tizen, Windows arm64), as a comma suffix too.
#   -O2                      merge string tails in .rodata (ELF only)
#   --icf=safe               fold identical functions whose address is not taken
#   -import-instr-limit=5    ThinLTO imports only small functions
mpv_lld_size_ldflags() {
  [[ "${MPV_SIZE_LD:-1}" == "0" ]] && return
  echo ",-O2,--icf=safe,-mllvm,-import-instr-limit=5"
}

# ── Extra ELF size flags for the final libmpv link (linux + android) ─────────
# Returned as a COMMA SUFFIX to append inside an existing `-Wl,...` group, e.g.
#   ld_args="-Wl,--gc-sections,--exclude-libs=ALL,--no-undefined$(mpv_elf_size_ldflags relr)"
#   -Bsymbolic            bind libmpv's internal global refs at link time (no
#                         interposition; only mpv_* is exported) — cuts PLT/GOT.
# libmpv carries ~44k relative dynrelocs, ~1MB as plain .rela.dyn, so they get
# packed — but WHICH packing is safe depends on the loader, so the caller picks:
#   relr     -z pack-relative-relocs → bit-packed .relr.dyn, ~3% of .rela.dyn.
#            Needs glibc>=2.36 / musl>=2022 / bionic API 30+. On glibc lld also
#            emits a GLIBC_ABI_DT_RELR version dep, so an older loader refuses
#            the library outright instead of misbehaving.
#   android  --pack-dyn-relocs=android → APS2 (DT_ANDROID_RELA, or
#            DT_ANDROID_REL on 32-bit arm), understood by bionic since API 23.
#            Bulkier than RELR, because a RELA group carries an addend per
#            reloc: on libmpv's ~44k relative relocs that is ~166K against
#            RELR's ~16K, still far under the ~1MB of unpacked .rela.dyn. The
#            32-bit arm REL form has no addend and costs only ~41K.
#   none     -Bsymbolic only, plain .rela.dyn. What Linux ships since r16: RELR
#            there needs glibc 2.36 (Ubuntu 22.04 has 2.35, RHEL 9 has 2.34)
#            and the ~1 MB it saves is not worth that floor on a desktop.
# Android MUST NOT use relr while minSdk is 24. Bionic learned the official
# DT_RELR tags only in API 30 (it had them under OS-private tags since API 28);
# below that it SKIPS them silently, so every relative reloc stays unapplied,
# .init_array[0] keeps its link-time value and dlopen() segfaults before any app
# code runs. Android has no GLIBC_ABI_DT_RELR equivalent to turn that into a
# clean load error. See mpv_audio_kit issue #16.
#
# Emit exactly one packing flag: lld selects the format with an if/else, not a
# merge, so appending an override does NOT undo an earlier flag — `-z
# pack-relative-relocs` beats `--pack-dyn-relocs=none`, and
# `--pack-dyn-relocs=relr` beats `-z nopack-relative-relocs`.
#
# ELF-only: Mach-O (macOS/iOS) uses automatic chained fixups and PE (Windows)
# has no RELR, so those platforms must NOT call this. Env opt-out: MPV_SIZE_LD=0.
mpv_elf_size_ldflags() {
  [[ "${MPV_SIZE_LD:-1}" == "0" ]] && return
  # ${1-relr}, not ${1:-relr}: an omitted argument defaults, an empty one is a
  # caller bug and must hit the error branch rather than silently pick relr.
  case "${1-relr}" in
    android) echo ",-Bsymbolic,--pack-dyn-relocs=android$(mpv_lld_size_ldflags)" ;;
    relr)    echo ",-Bsymbolic,-z,pack-relative-relocs" ;;
    none)    echo ",-Bsymbolic" ;;
    *)       echo "mpv_elf_size_ldflags: unknown packing '$1'" >&2; return 1 ;;
  esac
}

# ── Exported symbols ─────────────────────────────────────────────────────────
# assert_exports <library> <functions> <mpv_* functions>: the counts of what a
# library exports. The export list lets out the mpv_* API and a few symbols of
# ours (63 on Linux in libmpv-r24). More than 200 means it was not bound into
# the link, and the library leaks FFmpeg symbols that clash with those of
# another plugin; none means the tool could not read it.
assert_exports() {
  ok "Symbols: $2 total, $3 mpv_* ($(basename "$1"))"
  [[ "$3" -gt 0 ]] || die "No mpv_* symbol exported by $1"
  if [[ "${VIS_HIDDEN:-1}" != "0" && "$2" -gt 200 ]]; then
    die "Export-filter regression: expected ~60 exported symbols with" \
        "VIS_HIDDEN=1 but got $2: $1"
  fi
}

# elf_assert_exports <library> [readelf]: assert_exports on the defined global
# functions of its .dynsym. readelf -W --dyn-syms columns:
#   Num Value Size Type Bind Vis Ndx Name
elf_assert_exports() {
  local total mpv
  read -r total mpv < <("${2:-readelf}" -W --dyn-syms "$1" 2>/dev/null \
    | awk '$5=="GLOBAL" && $4=="FUNC" && $7!="UND" {n++; if ($8 ~ /^mpv_/) m++} END {print n+0, m+0}')
  assert_exports "$1" "$total" "$mpv"
}

# nm_assert_exports <library> <prefix of a C symbol> <nm> [args...]: the same
# through nm, on Mach-O ("_") and with the NDK's llvm-nm ("").
nm_assert_exports() {
  local lib="$1" c="$2" syms; shift 2
  syms="$("$@" "$lib" 2>/dev/null)" || true
  # || true, not || echo 0: grep -c already prints its 0 when it fails.
  assert_exports "$lib" "$(grep -c ' T ' <<< "$syms" || true)" \
    "$(grep -c " T ${c}mpv_" <<< "$syms" || true)"
}
