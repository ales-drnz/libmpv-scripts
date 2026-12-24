#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# android_client.sh <abi> <out>: dump_android.c for that ABI, with the NDK of an
# x86_64 Linux host (ANDROID_NDK_LATEST_HOME or ANDROID_NDK_HOME).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
case "$1" in
  arm64-v8a) triple=aarch64-linux-android24 ;;
  armeabi-v7a) triple=armv7a-linux-androideabi24 ;;
  *) echo "usage: $0 arm64-v8a|armeabi-v7a <out>" >&2; exit 2 ;;
esac
ndk="${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}"
[[ -d "$ndk" ]] || { echo "::error::no Android NDK here" >&2; exit 1; }
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" --target="$triple" -O1 -Wall -Wextra \
  "$here/dump_android.c" -o "$2" -ldl
