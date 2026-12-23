#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Cross-compile OpenSSL statically into $prefix/.
#
# OpenSSL is the TLS backend for FFmpeg (HTTPS/HLS/DASH/RTMPS/
# RTSPS) and libsmb2 (SMB3 signing) on every platform.
#
# Caller exports:
#   CC / AR / RANLIB              (cross-toolchain)
#   CFLAGS / LDFLAGS              (target arch + sysroot)
#   plus a third positional arg `openssl_target` for OpenSSL's Configure.
#   Required because OpenSSL doesn't auto-detect the cross target —
#   Configure needs an explicit platform string (darwin64-arm64-cc,
#   linux-aarch64, mingw64, android-arm64, ios64-cross, etc.).
#
# Outputs (all in $prefix/lib):
#   libssl.a libcrypto.a   (static, Apache 2.0)
#
# Link order for consumers: -lssl -lcrypto (ssl depends on crypto).
#
# Sourced by every per-platform build script. Do not run directly.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/shared/_helpers.sh"
source "$SCRIPT_DIR/shared/_versions.sh"

# Cross-compile OpenSSL into $prefix.
#
# Args:
#   1  prefix          install prefix (libssl.a / libcrypto.a land in lib/)
#   2  b               build dir (source download + extract cache)
#   3  openssl_target  OpenSSL Configure target string for this platform/arch
#
# Common targets:
#   macOS arm64       darwin64-arm64-cc
#   macOS x86_64      darwin64-x86_64-cc
#   iOS arm64         ios64-cross
#   iOS sim arm64     iossimulator-xcrun
#   iOS sim x86_64    iossimulator-xcrun
#   Linux x86_64      linux-x86_64
#   Linux aarch64     linux-aarch64
#   Windows x86_64    mingw64
#   Windows aarch64   mingw64   (with llvm-mingw CC + appropriate flags)
#   Android arm64     android-arm64
#   Android x86_64    android-x86_64
build_openssl() {
    local prefix="$1" b="$2" openssl_target="${3:-}" extra_config="${4:-}"
    # The key names what the cached build was configured with: a build
    # kept from before a Configure change (no-atexit) is rebuilt, not reused.
    local key="$OPENSSL_VERSION $openssl_target ${extra_config} no-atexit aes-const-time tls-only-v1"
    if [[ -f "$prefix/lib/libssl.a" &&
          "$(cat "$prefix/lib/.openssl-key" 2>/dev/null)" == "$key" ]]; then
        ok "openssl already built"; return
    fi
    [[ -n "$openssl_target" ]] || die "build_openssl: third arg (openssl_target) is required"
    log "Build openssl $OPENSSL_VERSION (target=$openssl_target)..."

    # OpenSSL release tarballs live at github.com/openssl/openssl/releases.
    # Filename convention: openssl-<version>.tar.gz.
    local src="$b/src/openssl-$OPENSSL_VERSION.tar.gz"
    download "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VERSION}/openssl-${OPENSSL_VERSION}.tar.gz" "$src"
    local dir; dir="$(extract "$src" "$b/src")"

    # OpenSSL's Configure is in-tree (it writes Makefile next to it),
    # so we cannot do an out-of-tree build cleanly. Wipe + reconfigure
    # in-place. Safe because we extract into a per-version directory.
    pushd "$dir" >/dev/null
    make clean 2>/dev/null || true
    # What a TLS client or server cannot reach leaves the tables of libcrypto.
    python3 "$SCRIPT_DIR/../patches/openssl/patch_openssl_tls_only.py" .

    # Static-only + minimal: no shared libs, no docs, no apps, no tests,
    # no engines (gone in 4.0, no-engine is kept for older trees), no deprecated APIs we do not use.
    # Threads stay on (libsmb2 needs them). The legacy and rarely used
    # algorithms are off (list below); what TLS 1.2/1.3 needs stays on.
    #
    # Caller's CFLAGS/LDFLAGS get passed via env (Configure honours them).
    # extra_config (4th arg, optional): extra Configure tokens — e.g.
    # Android passes `-D__ANDROID_API__=N` so OpenSSL targets the same
    # API level as the rest of the build instead of the NDK's max.
    #
    # no-asm: the assembly of every algorithm for every CPU is 1.3 MB of
    # the Linux x86_64 library (9.99 MB with it, 8.70 MB without, measured
    # for libmpv-r26), so it stays out, as from 0.1.1. AES, GHASH, ChaCha20,
    # SHA-2 and the curves run as generic C, without AES-NI, PCLMUL, the
    # ARMv8 Crypto extensions or NEON: fast enough for the bitrates of
    # audio. OPENSSL_AES_CONST_TIME makes the C AES of aes_core.c the
    # constant-time one, not the table one, whose timing follows the key.
    # It does not reach GHASH, the hash of AES-GCM, which stays the C one
    # of gcm128.c with its 4-bit table.
    # Windows aarch64 needs no-asm in any case, see build_libmpv_windows.sh.
    #
    # no-atexit: OpenSSL would register atexit(OPENSSL_cleanup) at first TLS
    # use, after mpv's analysis drain (mak_scan.c) registered its own, so it
    # would run first and free TLS state under a scan still running.
    #
    # no-ui-console: a client key with a password fails at once, where OpenSSL
    # asked for it on the terminal of the app and waited.
    # no-autoload-config: openssl.cnf and OPENSSL_CONF are not read, so the
    # system of the user does not change the TLS of the library.
    # SLH-DSA stays: the ClientHello offers it.
    ./Configure "$openssl_target" \
        --prefix="$prefix" \
        --openssldir="$prefix/ssl" \
        --libdir=lib \
        no-shared \
        no-tests \
        no-apps \
        no-docs \
        no-engine \
        no-legacy \
        no-quic \
        no-dtls \
        no-srp \
        no-psk \
        no-cms \
        no-ts \
        no-ct \
        no-comp \
        no-asm \
        no-ec2m no-dsa no-aria no-camellia no-bf no-cast no-idea no-rc2 no-rc4 \
        no-seed no-md4 no-mdc2 no-rmd160 no-whirlpool no-blake2 \
        no-sm2 no-sm3 no-sm4 no-ocsp no-cmp no-siphash no-scrypt no-argon2 no-rfc3779 \
        no-dso no-dynamic-engine no-module no-static-engine \
        no-afalgeng no-capieng no-padlockeng \
        no-async no-http no-nextprotoneg no-ocb no-ssl-trace \
        no-thread-pool no-uplink no-filenames no-cmac no-siv \
        no-atexit \
        no-lms no-krb5kdf no-ikev2kdf no-snmpkdf no-srtpkdf no-sshkdf \
        no-sskdf no-x942kdf no-x963kdf no-kbkdf no-pvkkdf no-hmac-drbg-kdf \
        no-des no-ech no-multiblock no-ui-console no-autoload-config \
        threads \
        -Os -DOPENSSL_SMALL_FOOTPRINT -DOPENSSL_AES_CONST_TIME \
        ${extra_config}
    # The table of the object names is generated: trimmed before the build.
    make crypto/objects/obj_dat.h crypto/objects/obj_xref.h
    python3 "$SCRIPT_DIR/../patches/openssl/trim_openssl_objects.py" .
    make -j"${JOBS:-$(sysctl -n hw.logicalcpu 2>/dev/null || nproc)}"
    make install_sw       # install_sw = libs + headers, skip docs/man
    printf '%s\n' "$key" > "$prefix/lib/.openssl-key"
    popd >/dev/null

    [[ -f "$prefix/lib/libssl.a"    ]] || die "openssl install missing libssl.a"
    [[ -f "$prefix/lib/libcrypto.a" ]] || die "openssl install missing libcrypto.a"
    ok "openssl built"
}
