# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Multi-stage Dockerfile for the libmpv build kit. Instead of one monolithic
# image carrying every cross-toolchain, each platform is its own stage built on
# a shared `base`, so you only build (and only keep on disk) the piece you need:
#
#   docker build --target linux   -t mpv-build-linux   ./docker/
#   docker build --target windows -t mpv-build-windows ./docker/
#   docker build --target android -t mpv-build-android ./docker/
#   docker build --target verify  -t mpv-build-verify  ./docker/
#
# The `base` layers are shared across all of them (built once, cached), so
# adding a second platform later only pulls in that platform's extra toolchain.
# The TUI's Docker tab (and expand()) build the missing target on demand.
#
#   base    : ubuntu:24.04 + multiarch + common build tooling (meson, cmake, …)
#   linux   : ubuntu:20.04 on its own (NOT base), native arch only. glibc
#             2.31, so the libmpv it links loads on every distro since then.
#   linux-noble : base + GCC cross (x86_64 + aarch64) + native audio/X11
#             dev libs; what `verify` builds on.
#   ohos    : base (the OpenHarmony SDK comes at build time)
#   windows : base + GNU MinGW-w64 (x86_64) + llvm-mingw (aarch64)
#   android : base alias — the NDK is fetched at runtime by build_libmpv_android.sh
#   verify  : linux-noble + the windows cross-compilers + qemu-user +
#             Wine/Hangover + arm32 binutils + the foreign arch's runtime libs —
#             the union needed by verify_binaries.sh.
#
# Per-image arch is chosen by the kit via `docker build/run --platform` (see
# tui/orchestrate.go): linux/windows/verify build for the HOST arch (native
# cross-compilers, no emulation), while android builds linux/amd64 so the
# x86_64-only NDK toolchain is the container's native arch (accelerated by
# Rosetta on Apple Silicon; correct, if slower, under plain emulation).
#
# NOTE: base must NOT pin `--platform=$BUILDPLATFORM`. That would force base (and
# every `FROM base` stage) to the builder's arch and make `docker build
# --platform linux/amd64 --target android` silently produce an arm64 image — an
# arm64 container running the x86_64 NDK clang with no emulator → "broken C
# compiler". Letting base follow the build's target platform is what makes the
# per-image --platform actually take effect.

# ══════════════════════════════════════════════════════════════════════════════
# base — shared by every platform stage
# ══════════════════════════════════════════════════════════════════════════════
# The tag names the release, the digest (of the multi-arch index) is what is
# pulled: a rebuilt ubuntu:24.04 enters with a commit that changes it. The
# apt packages below are still the archive's current ones.
FROM ubuntu:24.04@sha256:b70dd3c4c01054b2d52f59986b17a9b070612a0a8eee1bc8a8dde885bd120e18 AS base

ENV DEBIAN_FRONTEND=noninteractive

# ── Multiarch sources.list ───────────────────────────────────────────────────
# Ubuntu 24.04 ships /etc/apt/sources.list.d/ubuntu.sources (deb822). Replace
# with arch-pinned classic sources.list so that ports.ubuntu.com serves arm64
# and archive.ubuntu.com serves amd64 — keeping a single apt update happy on
# either host arch. The foreign arch is enabled here (verify installs the
# foreign arch's runtime libs on top; linux-noble its dev libs only with
# LINUX_FOREIGN_LIBS=1).
RUN set -eux; \
    NATIVE_ARCH="$(dpkg --print-architecture)"; \
    if [ "$NATIVE_ARCH" = "arm64" ]; then FOREIGN_ARCH="amd64"; else FOREIGN_ARCH="arm64"; fi; \
    ARM64_URL="http://ports.ubuntu.com/ubuntu-ports"; \
    AMD64_URL="http://archive.ubuntu.com/ubuntu"; \
    rm -f /etc/apt/sources.list.d/ubuntu.sources; \
    { \
      echo "deb [arch=amd64] ${AMD64_URL} noble main universe restricted multiverse"; \
      echo "deb [arch=amd64] ${AMD64_URL} noble-updates main universe restricted multiverse"; \
      echo "deb [arch=amd64] ${AMD64_URL} noble-security main universe restricted multiverse"; \
      echo "deb [arch=arm64] ${ARM64_URL} noble main universe restricted multiverse"; \
      echo "deb [arch=arm64] ${ARM64_URL} noble-updates main universe restricted multiverse"; \
      echo "deb [arch=arm64] ${ARM64_URL} noble-security main universe restricted multiverse"; \
    } > /etc/apt/sources.list; \
    dpkg --add-architecture "$FOREIGN_ARCH"; \
    apt-get update

# ── Common build tooling (arch-agnostic) ──────────────────────────────────────
# `apt-get update` is repeated inside this RUN so the package index is fresh in
# this same layer — otherwise a cached index goes stale when Ubuntu prunes
# superseded point-release .debs and the install 404s.
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential \
      cmake \
      ninja-build \
      nasm \
      pkg-config \
      autoconf \
      automake \
      libtool \
      git \
      curl \
      ca-certificates \
      python3 \
      python3-pip \
      unzip \
      xz-utils \
      gperf \
      gettext \
      autopoint \
      patchelf \
      file \
    && rm -rf /var/lib/apt/lists/*

# Meson from pip, not apt: Ubuntu 24.04 ships meson 1.3.2, but fontconfig 2.16+
# and other recent deps require meson >= 1.6.0. --break-system-packages is fine
# in a throwaway build image (PEP 668 / Ubuntu 24.04). One version, with the
# hash of its wheel.
RUN printf '%s\n' \
      'meson==1.12.1 --hash=sha256:930bc7542cbd9f57009e182fd014eba48cf1a0180a7b9006d2d32d8f168d8b02' \
      > /tmp/requirements.txt \
    && pip3 install --break-system-packages --no-cache-dir --require-hashes -r /tmp/requirements.txt \
    && rm /tmp/requirements.txt \
    && meson --version

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# linux-noble — GCC cross-toolchains (both arches) + native audio/X11 dev libs
# ══════════════════════════════════════════════════════════════════════════════
FROM base AS linux-noble

RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-x86-64-linux-gnu g++-x86-64-linux-gnu binutils-x86-64-linux-gnu \
      gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu \
    && rm -rf /var/lib/apt/lists/*

# ── Linux dev libs for BOTH arches via multiarch ──────────────────────────────
# System audio/video backend headers + .so files that mpv links against on
# Linux. They MUST be installed in two passes (native first, foreign second):
# libpulse-dev / libpipewire-0.3-dev pull libglib2.0-dev, which transitively
# requires libglib2.0-dev-bin — a Multi-Arch: foreign package allowing only one
# arch at a time. Both archs in one `apt install` makes the solver abort with
# "held broken packages". Splitting lets the native arch's libglib2.0-dev-bin
# land first; the foreign-arch pass then pulls only Multi-Arch: same packages.
RUN apt-get update && apt-get install -y --no-install-recommends \
      libasound2-dev libpulse-dev libpipewire-0.3-dev \
      libx11-dev libxext-dev libxrandr-dev libxinerama-dev \
      libva-dev libvdpau-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

# Off by default: the foreign dev packages no longer install cleanly. The
# verify stage on top needs the foreign arch only to load that binary, and
# installs its runtime libraries itself. LINUX_FOREIGN_LIBS=1 turns it back on.
ARG LINUX_FOREIGN_LIBS=0
RUN set -eux; \
    if [ "$LINUX_FOREIGN_LIBS" = "0" ]; then exit 0; fi; \
    NATIVE_ARCH="$(dpkg --print-architecture)"; \
    if [ "$NATIVE_ARCH" = "arm64" ]; then FOREIGN_ARCH=amd64; else FOREIGN_ARCH=arm64; fi; \
    apt-get update && apt-get install -y --no-install-recommends \
      libasound2-dev:${FOREIGN_ARCH} libpulse-dev:${FOREIGN_ARCH} libpipewire-0.3-dev:${FOREIGN_ARCH} \
      libx11-dev:${FOREIGN_ARCH} libxext-dev:${FOREIGN_ARCH} libxrandr-dev:${FOREIGN_ARCH} libxinerama-dev:${FOREIGN_ARCH} \
      libva-dev:${FOREIGN_ARCH} libvdpau-dev:${FOREIGN_ARCH} zlib1g-dev:${FOREIGN_ARCH} \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# linux — the libmpv the kit ships for Linux
# ══════════════════════════════════════════════════════════════════════════════
# Built on its own old base, not on `base`: a shared library needs the glibc
# it was linked against or newer, and the symbols it binds decide the floor.
# Ubuntu 20.04 gives glibc 2.31 (Debian 11, RHEL 9 and every Ubuntu since),
# where noble's 2.39 toolchain produced a libmpv needing 2.38.
#
# Native arch only (no multiarch cross): build x86_64 on an x86_64 host and
# aarch64 on an arm64 one (CI uses GitHub's arm64 runners). gcc 10 is the
# newest focal ships; its libstdc++ (GLIBCXX 3.4.28) is on the same systems.
# The scripts call triple-prefixed tools, so the triple names point at it.
#
# No libpipewire-0.3-dev: focal's 0.3.5 is below mpv's floor, and libmpv does
# not link PipeWire anyway. build_libmpv_linux.sh builds PipeWire's headers
# and turns both audio client libraries into lazily loaded stubs.
FROM ubuntu:20.04@sha256:8feb4d8ca5354def3d8fce243717141ce31e2c428701f6682bd2fafe15388214 AS linux

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential gcc-10 g++-10 \
      nasm pkg-config autoconf automake libtool \
      git curl ca-certificates \
      python3 python3-pip python3-setuptools \
      unzip xz-utils bzip2 gperf gettext autopoint patchelf file \
      libasound2-dev libpulse-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

RUN set -eux; \
    triple="$(gcc -dumpmachine)"; \
    for tool in gcc g++ cpp gcc-ar gcc-nm gcc-ranlib; do \
      ln -sf "/usr/bin/${triple}-${tool}-10" "/usr/local/bin/${triple}-${tool}"; \
      ln -sf "/usr/bin/${triple}-${tool}-10" "/usr/local/bin/${tool}"; \
    done; \
    ln -sf "/usr/bin/${triple}-gcc-10" /usr/local/bin/cc; \
    ln -sf "/usr/bin/${triple}-g++-10" /usr/local/bin/c++; \
    "${triple}-gcc" --version | head -1

# Python from python-build-standalone, first on PATH: focal's 3.8 is too old
# for mpv 0.42.0, whose build runs TOOLS/matroska.py (3.9 syntax), and for
# meson 1.12 (3.10). The interpreter only runs build tools: nothing of it is
# linked into the library. Pinned with the SHA-256 GitHub lists for the asset.
ARG PYTHON_STANDALONE_RELEASE=20261110
ARG PYTHON_STANDALONE_VERSION=3.14.10
ARG PYTHON_STANDALONE_SHA256_X86_64=3fe0d7c0538eb5d190c34582992d26230532551355cbd789fabc6591621cfc07
ARG PYTHON_STANDALONE_SHA256_AARCH64=e59f83159984a55e719bb3805a0b2b5b281f645769222218084b78b92eedc07f
RUN set -eux; \
    case "$(dpkg --print-architecture)" in \
      amd64) arch=x86_64;  SHA="$PYTHON_STANDALONE_SHA256_X86_64" ;; \
      arm64) arch=aarch64; SHA="$PYTHON_STANDALONE_SHA256_AARCH64" ;; \
      *) echo "unsupported host arch" >&2; exit 1 ;; \
    esac; \
    curl -fsSL --retry 3 -o /tmp/python.tar.gz \
      "https://github.com/astral-sh/python-build-standalone/releases/download/${PYTHON_STANDALONE_RELEASE}/cpython-${PYTHON_STANDALONE_VERSION}+${PYTHON_STANDALONE_RELEASE}-${arch}-unknown-linux-gnu-install_only.tar.gz"; \
    echo "$SHA  /tmp/python.tar.gz" | sha256sum -c -; \
    tar -xzf /tmp/python.tar.gz -C /opt; \
    rm /tmp/python.tar.gz; \
    /opt/python/bin/python3 --version
ENV PATH=/opt/python/bin:$PATH

# meson, ninja and cmake from pip, on that Python: focal's are too old for the
# dependency builds (meson >= 1.3 for mpv and libplacebo). Each with the
# hashes of its x86_64 and aarch64 wheels.
RUN printf '%s\n' \
      'meson==1.12.1 --hash=sha256:930bc7542cbd9f57009e182fd014eba48cf1a0180a7b9006d2d32d8f168d8b02' \
      'ninja==1.13.2 --hash=sha256:65a24341b5ac09fcadcc37082660be40a94174e51a937fabf6e2cae26225fa2c --hash=sha256:d775a5e43e9088f507a6250d57fcf5678eb31268c545feb5064ffeee33735622' \
      'cmake==4.4.5 --hash=sha256:85625a9b6d5e88ff99c7eb79123d85570844e77ac076366cf75c609cc0b1b579 --hash=sha256:25fc8469e67857124ef10c002331c0ab416eb7b8d9e1d6e4c58e84e730013ece' \
      > /tmp/requirements.txt \
    && python3 -m pip install --no-cache-dir --require-hashes -r /tmp/requirements.txt \
    && rm /tmp/requirements.txt \
    && meson --version && ninja --version && cmake --version | head -1

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# tizen — clang and lld for the Tizen TVs (armv7l) and their emulator (x86_64)
# ══════════════════════════════════════════════════════════════════════════════
# No cross gcc: build_libmpv_tizen.sh drives clang against a sysroot of
# Tizen 6.0 packages (scripts/tizen/tizen_sysroot.py), whose glibc and
# libgcc are the TVs' own. The llvm tools stand in for binutils.
FROM base AS tizen

RUN apt-get update && apt-get install -y --no-install-recommends \
      clang lld llvm \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# ohos — OpenHarmony and HarmonyOS (arm64-v8a, x86_64)
# ══════════════════════════════════════════════════════════════════════════════
# Nothing on top of base: build_libmpv_ohos.sh fetches the public
# OpenHarmony SDK at its pin (scripts/ohos/ohos_sdk.sh) into the build dir,
# so the image stays small and the 2.5 GB of the SDK go to the Actions cache
# of the job, not into a layer.
FROM base AS ohos

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# webos: LG's webOS NDK (GCC 13.3, glibc 2.39, ARM EABI softfp)
# ══════════════════════════════════════════════════════════════════════════════
# The NDK flutter-webos builds apps with, for webOS 26 TVs, installed from
# LG's release at its checksum. Its licence (the installer's, accepted with
# -y) allows it on our machines only: the image is never pushed, and the
# Build job builds it without a cache.
FROM base AS webos

ARG WEBOS_NDK_VERSION=11.2.0
# sha256 of webos-ndk-flutter-starfish-x86_64-ca9v1-<version>.sh. Bump with
# WEBOS_NDK_VERSION.
ARG WEBOS_NDK_SHA256=3c93af87505a8771d5662cc4a15b596d46791e3c7d8a0cb9113fa8e846e15a42

RUN set -eux; \
    apt-get update; \
    apt-get install -y --no-install-recommends file xz-utils; \
    rm -rf /var/lib/apt/lists/*; \
    ndk="webos-ndk-flutter-starfish-x86_64-ca9v1-${WEBOS_NDK_VERSION}.sh"; \
    curl -fsSL -o "/tmp/$ndk" \
      "https://github.com/lg-flutter-webos/ndk/releases/download/${WEBOS_NDK_VERSION}/$ndk"; \
    echo "${WEBOS_NDK_SHA256}  /tmp/$ndk" | sha256sum -c -; \
    sh "/tmp/$ndk" -y -d /opt/webos-ndk; \
    rm -f "/tmp/$ndk"; \
    test -f /opt/webos-ndk/environment-setup-ca9v1-webosmllib32-linux-gnueabi

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# windows — GNU MinGW-w64 (x86_64) + llvm-mingw (aarch64)
# ══════════════════════════════════════════════════════════════════════════════
FROM base AS windows

ARG LLVM_MINGW_VERSION=20261104
# sha256 of the release assets, as GitHub lists them for the release. Bump
# with LLVM_MINGW_VERSION.
ARG LLVM_MINGW_SHA256_X86_64=919380403de87dca3c581c2053230cd298af5e891286628ba0613b7fed370926
ARG LLVM_MINGW_SHA256_AARCH64=595e95bdffabfc62559fe26e30bdfbccf277cbaed4902793555015ee47306b94
ENV LLVM_MINGW_DIR=/opt/llvm-mingw
# llvm-mingw is intentionally NOT prepended to PATH: its tarball ships
# x86_64-w64-mingw32-* shadow wrappers that would override the GNU MinGW-w64
# toolchain — Windows x86_64 builds must keep using GCC. The Windows build
# script adds /opt/llvm-mingw/bin to PATH only when building Windows aarch64.

RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 \
      mingw-w64-tools mingw-w64-common \
    && rm -rf /var/lib/apt/lists/*

# ── llvm-mingw (Windows aarch64 cross-toolchain) ──────────────────────────────
# GNU MinGW-w64 has no aarch64-Windows target; llvm-mingw (Martin Storsjö) is
# the standard alternative — clang+lld+ucrt builds for Windows on ARM64.
# Tarball arch = host arch (it runs the toolchain natively).
RUN set -eux; \
    HOST_ARCH="$(dpkg --print-architecture)"; \
    case "$HOST_ARCH" in \
      arm64) LLVM_TARBALL_ARCH="aarch64"; SHA="$LLVM_MINGW_SHA256_AARCH64" ;; \
      amd64) LLVM_TARBALL_ARCH="x86_64";  SHA="$LLVM_MINGW_SHA256_X86_64" ;; \
      *) echo "unsupported host arch: $HOST_ARCH" >&2; exit 1 ;; \
    esac; \
    URL="https://github.com/mstorsjo/llvm-mingw/releases/download/${LLVM_MINGW_VERSION}/llvm-mingw-${LLVM_MINGW_VERSION}-ucrt-ubuntu-22.04-${LLVM_TARBALL_ARCH}.tar.xz"; \
    mkdir -p "$LLVM_MINGW_DIR"; \
    curl -fsSL --retry 3 -o /tmp/llvm-mingw.tar.xz "$URL"; \
    echo "$SHA  /tmp/llvm-mingw.tar.xz" | sha256sum -c -; \
    tar -xJf /tmp/llvm-mingw.tar.xz --strip-components=1 -C "$LLVM_MINGW_DIR"; \
    rm -f /tmp/llvm-mingw.tar.xz; \
    "${LLVM_MINGW_DIR}/bin/aarch64-w64-mingw32-clang" --version

WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# android — base (built linux/amd64; the NDK is x86_64-only)
# ══════════════════════════════════════════════════════════════════════════════
# The Android build uses the NDK's own LLVM toolchain (fetched at runtime by
# build_libmpv_android.sh; cached in the build work dir, freed by "clean work").
# Google ships ONLY a linux-x86_64 host NDK, so the kit builds/runs this image as
# linux/amd64 (see orchestrate.go): the NDK clang is then the container's NATIVE
# arch — native on an x86_64 host, Rosetta-accelerated on Apple Silicon — so no
# in-container emulator (qemu) is needed and the image stays just `base`.
FROM base AS android
WORKDIR /src

# ══════════════════════════════════════════════════════════════════════════════
# verify — the union needed by scripts/verify_binaries.sh
# ══════════════════════════════════════════════════════════════════════════════
# Built on the `linux-noble` stage so it inherits the Linux cross-compilers and
# the native audio libs, and adds the foreign arch's runtime libs below. The
# verifier needs those present, not just at mpv-compile time:
#   • L12 (UND resolvability) resolves the binary's NEEDED symbols against the
#     container's actual .so files;
#   • L13 (dlopen) loads the binary, which fails if a NEEDED .so is missing;
#   • the foreign-arch glibc loader (/lib64/ld-linux-x86-64.so.2) from the
#     :amd64 libs is what qemu-user needs to run the x86_64 dlopen helper.
# On top it adds the Windows cross-compilers, qemu-user-static (run foreign-arch
# helpers), Wine/Hangover (load Windows DLLs) and arm32 binutils (Android JNI
# stub detection). The Android NDK sysroot is bind-mounted at runtime.
FROM linux-noble AS verify

ARG LLVM_MINGW_VERSION=20261104
# sha256 of the release assets, as GitHub lists them for the release. Bump
# with LLVM_MINGW_VERSION.
ARG LLVM_MINGW_SHA256_X86_64=919380403de87dca3c581c2053230cd298af5e891286628ba0613b7fed370926
ARG LLVM_MINGW_SHA256_AARCH64=595e95bdffabfc62559fe26e30bdfbccf277cbaed4902793555015ee47306b94
ENV LLVM_MINGW_DIR=/opt/llvm-mingw

# Windows cross — GNU MinGW (x86_64) + llvm-mingw (aarch64) for the LoadLibrary
# helper, and llvm-objdump / llvm-readobj (Mach-O + COFF) used across platforms.
RUN apt-get update && apt-get install -y --no-install-recommends \
      gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 \
      mingw-w64-tools mingw-w64-common \
    && rm -rf /var/lib/apt/lists/*
RUN set -eux; \
    HOST_ARCH="$(dpkg --print-architecture)"; \
    case "$HOST_ARCH" in \
      arm64) LLVM_TARBALL_ARCH="aarch64"; SHA="$LLVM_MINGW_SHA256_AARCH64" ;; \
      amd64) LLVM_TARBALL_ARCH="x86_64";  SHA="$LLVM_MINGW_SHA256_X86_64" ;; \
      *) echo "unsupported host arch: $HOST_ARCH" >&2; exit 1 ;; \
    esac; \
    URL="https://github.com/mstorsjo/llvm-mingw/releases/download/${LLVM_MINGW_VERSION}/llvm-mingw-${LLVM_MINGW_VERSION}-ucrt-ubuntu-22.04-${LLVM_TARBALL_ARCH}.tar.xz"; \
    mkdir -p "$LLVM_MINGW_DIR"; \
    curl -fsSL --retry 3 -o /tmp/llvm-mingw.tar.xz "$URL"; \
    echo "$SHA  /tmp/llvm-mingw.tar.xz" | sha256sum -c -; \
    tar -xJf /tmp/llvm-mingw.tar.xz --strip-components=1 -C "$LLVM_MINGW_DIR"; \
    rm -f /tmp/llvm-mingw.tar.xz; \
    "${LLVM_MINGW_DIR}/bin/aarch64-w64-mingw32-clang" --version

# ── Cross-arch + Windows runtime tools ────────────────────────────────────────
# qemu-user-static: run a foreign-arch ELF helper inside this native-arch image
#   (binfmt-support hooks binfmt_misc so /usr/bin/qemu-*-static runs it).
# winbind: Wine's NTLM auth path (pulled transitively by the runtime-DLL chain).
# binutils-arm-linux-gnueabihf: ARM 32-bit nm/objdump for the armeabi-v7a JNI
#   stub-detection layer — the only target with no 32-bit-ARM toolchain here.
RUN apt-get update && apt-get install -y --no-install-recommends \
      qemu-user-static binfmt-support \
      winbind \
      binutils-arm-linux-gnueabihf \
    && rm -rf /var/lib/apt/lists/*

# Runtime libraries of the foreign Linux arch, for the load test of that
# binary under qemu-user: its glibc loader, libstdc++ and the audio libraries.
RUN set -eux; \
    if [ "$(dpkg --print-architecture)" = "arm64" ]; then F=amd64; else F=arm64; fi; \
    apt-get update && apt-get install -y --no-install-recommends \
      libc6:$F libstdc++6:$F libgcc-s1:$F \
      libasound2t64:$F libpulse0:$F libpipewire-0.3-0t64:$F \
    && rm -rf /var/lib/apt/lists/*

# Wine for the Windows DLL load test. The build-host arch decides which Wine:
#   • x86_64 host → distro Wine runs x86_64 PEs natively.
#   • arm64 host (Apple Silicon — the usual case) → distro Wine is arm64-only
#     and CANNOT load an x86_64 PE. Install Hangover instead: Wine + WoW64 with
#     the FEX (libarm64ecfex, x86_64) and Box64 emulators, so one arm64 machine
#     runtime-loads BOTH x86_64 and aarch64 Windows PEs. hangover-wine
#     Provides/Replaces the distro `wine`, so the two never coexist.
# Pinned (like LLVM_MINGW_VERSION): the .deb set / default emulator can shift
# between releases — bump consciously and re-verify against
# https://github.com/AndreRH/hangover/releases
ENV HANGOVER_VERSION=11.16
# sha256 of the arm64 noble tarball as GitHub lists it. Bump with the version.
ARG HANGOVER_SHA256=94611dad2b23978d35825a018c81b3947caaec174aa04c052849d37bc6a39e72
RUN set -eux; \
    arch="$(dpkg --print-architecture)"; \
    apt-get update; \
    if [ "$arch" = "arm64" ]; then \
      cd /tmp; \
      curl -fsSL -o hangover.tar \
        "https://github.com/AndreRH/hangover/releases/download/hangover-${HANGOVER_VERSION}/hangover_${HANGOVER_VERSION}_ubuntu2404_noble_arm64.tar"; \
      echo "$HANGOVER_SHA256  hangover.tar" | sha256sum -c -; \
      mkdir hangover && tar xf hangover.tar -C hangover; \
      apt-get install -y --no-install-recommends \
        ./hangover/hangover-wine_*.deb \
        ./hangover/hangover-libarm64ecfex_*.deb \
        ./hangover/hangover-libwow64fex_*.deb \
        ./hangover/hangover-wowbox64_*.deb; \
      rm -rf hangover hangover.tar; \
    else \
      apt-get install -y --no-install-recommends wine; \
    fi; \
    apt-get install -y --no-install-recommends pulseaudio; \
    rm -rf /var/lib/apt/lists/*

# Wine's first run wants gecko/mono; disabled via WINEDLLOVERRIDES at runtime by
# verify_binaries.sh rather than pre-initing the prefix here (the pre-init step
# was unreliable across host arches — Wine arm64 chokes on a clean headless
# wineboot). Each verify run lets Wine init its prefix lazily.
ENV WINEDLLOVERRIDES="mscoree=,mshtml="

# ── Sanity: every cross-compiler resolves + the load-test emulators work ──────
RUN set -eux; \
    x86_64-linux-gnu-gcc                              --version | head -1; \
    aarch64-linux-gnu-gcc                             --version | head -1; \
    x86_64-w64-mingw32-gcc                            --version | head -1; \
    "${LLVM_MINGW_DIR}/bin/aarch64-w64-mingw32-clang" --version | head -1; \
    qemu-x86_64-static --version | head -1 || true; \
    qemu-aarch64-static --version | head -1 || true; \
    wine --version | head -1 || true; \
    if [ "$(dpkg --print-architecture)" = "arm64" ]; then \
      test -f /usr/lib/wine/aarch64-windows/libarm64ecfex.dll \
        && echo "Hangover FEX (x86_64-on-arm64) present" \
        || { echo "ERROR: Hangover FEX emulator missing on arm64" >&2; exit 1; }; \
    fi

WORKDIR /src
