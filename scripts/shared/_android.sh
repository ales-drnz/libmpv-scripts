# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
# shellcheck shell=bash disable=SC2164  # pushd and popd run under the caller's set -e

# The NDK of build_libmpv_android.sh: which one, where it is found or
# downloaded, its tools for each ABI, and the meson and cmake settings made
# from them. Sourced after _helpers.sh and _audio_only.sh. Do not run directly.
#
# It reads ANDROID_API, BUILD_DIR and PREFIX_BASE.

# ── NDK ───────────────────────────────────────────────────────────────────────
NDK_VERSION="r30"
# Maps letter-format → semantic-version. Android Studio installs the NDK as
# 30.0.16248370, while Google's zip is named android-ndk-r30. Both forms are
# searched among the candidates below.
NDK_SEMVER="30.0.16248370"

# ndk_revision <dir>: Pkg.Revision of the NDK in <dir> (source.properties),
# or nothing when it is not an NDK.
ndk_revision() {
  sed -n 's/^Pkg\.Revision *= *//p' "$1/source.properties" 2>/dev/null | tr -d '\r' | head -1
}

# ndk_pinned <dir>: true when <dir> holds the NDK this script pins
# (NDK_SEMVER). ALLOW_ANY_NDK=1 takes any NDK, with a warning: the library
# is then built by another toolchain, which the build record names.
ndk_pinned() {
  local got; got="$(ndk_revision "$1")"
  [[ "$got" == "$NDK_SEMVER" ]] && return 0
  if [[ "${ALLOW_ANY_NDK:-0}" == "1" && -n "$got" ]]; then
    warn "NDK $got in $1 is not the pinned $NDK_SEMVER (ALLOW_ANY_NDK=1)"
    return 0
  fi
  return 1
}

find_or_download_ndk() {
  # 1. Environment variable: the NDK asked for, so another version stops the
  # build instead of being passed over.
  if [[ -n "${ANDROID_NDK_ROOT:-}" && -d "$ANDROID_NDK_ROOT" ]]; then
    ndk_pinned "$ANDROID_NDK_ROOT" ||
      fail "ANDROID_NDK_ROOT=$ANDROID_NDK_ROOT is NDK $(ndk_revision "$ANDROID_NDK_ROOT")," \
           "this build pins $NDK_SEMVER ($NDK_VERSION). Unset it to download the" \
           "pinned one, or set ALLOW_ANY_NDK=1"
    ok "NDK found: $ANDROID_NDK_ROOT"
    return
  fi
  # The SDK of the GitHub runners (NDK_SYSTEM_SDK moves it, for the tests).
  local sys_sdk="${NDK_SYSTEM_SDK:-/usr/local/lib/android/sdk}"
  local candidates=(
    "$BUILD_DIR/ndk/android-ndk-${NDK_VERSION}"
    "$HOME/Library/Android/sdk/ndk/${NDK_SEMVER}"
    "$HOME/Android/Sdk/ndk/${NDK_SEMVER}"
    "$sys_sdk/ndk/${NDK_SEMVER}"
    "$HOME/Library/Android/sdk/ndk/${NDK_VERSION}"
    "$HOME/Android/Sdk/ndk/${NDK_VERSION}"
    "$sys_sdk/ndk/${NDK_VERSION}"
    "$HOME/Library/Android/sdk/ndk-bundle"
    "${TMPDIR:-/tmp}/mpv_android_build/ndk/android-ndk-${NDK_VERSION}"
  )
  # An NDK found on the machine is used only when it is the pinned one: a
  # directory of the right name with another NDK in it is passed over.
  for c in "${candidates[@]}"; do
    if [[ -d "$c" ]] && ndk_pinned "$c"; then
      export ANDROID_NDK_ROOT="$c"
      ok "NDK found: $ANDROID_NDK_ROOT"
      return
    fi
  done

  # 2.5 Dynamic search in common bases: the newest NDK of the SDK, which is
  # another version by definition, so only with ALLOW_ANY_NDK=1.
  if [[ "${ALLOW_ANY_NDK:-0}" == "1" ]]; then
    for base in "$HOME/Library/Android/sdk/ndk" "$HOME/Android/Sdk/ndk" "$sys_sdk/ndk"; do
      if [[ -d "$base" ]]; then
        local latest_ndk
        latest_ndk="$(ls -d "$base"/* 2>/dev/null | grep -Ev 'ndk-bundle' | sort -V | tail -1)"
        if [[ -n "$latest_ndk" && -d "$latest_ndk" ]] && ndk_pinned "$latest_ndk"; then
          export ANDROID_NDK_ROOT="$latest_ndk"
          ok "NDK found: $ANDROID_NDK_ROOT"
          return
        fi
      fi
    done
  fi
  # 3. Download NDK
  warn "Android NDK not found. Downloading NDK ${NDK_VERSION}..."
  local ndk_dir="$BUILD_DIR/ndk"
  mkdir -p "$ndk_dir"
  local host_tag
  if [[ "$(uname)" == "Darwin" ]]; then
    host_tag="darwin"
  else
    host_tag="linux"
  fi
  # Note: Google ships a single Darwin zip — the contained toolchain has both
  # arm64 and x86_64 binaries, with arm64 picked automatically on Apple Silicon.
  local url="https://dl.google.com/android/repository/android-ndk-${NDK_VERSION}-${host_tag}.zip"
  # Google publishes only a SHA-1 for the NDK zips (repository2-3.xml and the
  # NDK downloads page). _sources.sha256 pins the SHA-256 of the zips whose
  # SHA-1 was Google's (r30: 5107f898… linux, c060be96… darwin), and the
  # check is against that, as for every other source. A zip with no pin stops
  # the build here even without STRICT_SOURCES: bump with NDK_VERSION.
  [[ -n "$(pinned_source "$url")" ]] ||
    fail "No SHA-256 for $url in scripts/shared/_sources.sha256"
  curl -fsSL --retry 3 -o "$ndk_dir/ndk.zip" "$url" || fail "NDK download failed"
  verify_source "$url" "$ndk_dir/ndk.zip"
  # Clean any partial/previous extract first, then extract non-interactively
  # (-o). A leftover tree makes plain `unzip` prompt "replace? [y]es,[n]o,…",
  # and with no TTY in the container it reads EOF and aborts mid-extract,
  # leaving a broken NDK.
  rm -rf "$ndk_dir/android-ndk-${NDK_VERSION}"
  unzip -qo "$ndk_dir/ndk.zip" -d "$ndk_dir"
  rm -f "$ndk_dir/ndk.zip"  # ~1 GB archive — not needed once extracted
  export ANDROID_NDK_ROOT="$(ls -d "$ndk_dir/android-ndk-${NDK_VERSION}" 2>/dev/null | head -1)"
  [[ -d "$ANDROID_NDK_ROOT" ]] || fail "NDK not found after extraction"
  [[ "$(ndk_revision "$ANDROID_NDK_ROOT")" == "$NDK_SEMVER" ]] ||
    fail "The NDK of $url is $(ndk_revision "$ANDROID_NDK_ROOT"), not NDK_SEMVER=$NDK_SEMVER"
  ok "NDK installed: $ANDROID_NDK_ROOT"
}

# ── ABIs and tools ────────────────────────────────────────────────────────────
abi_to_triple() {
  case "$1" in
    arm64-v8a)   echo "aarch64-linux-android" ;;
    armeabi-v7a) echo "armv7a-linux-androideabi" ;;
    x86_64)      echo "x86_64-linux-android" ;;
    x86)         echo "i686-linux-android" ;;
    *) fail "Unknown ABI: $1" ;;
  esac
}

abi_to_arch() {
  case "$1" in
    arm64-v8a)   echo "aarch64" ;;
    armeabi-v7a) echo "arm" ;;
    x86_64)      echo "x86_64" ;;
    x86)         echo "x86" ;;
  esac
}

abi_to_cpu_family() {
  case "$1" in
    arm64-v8a)   echo "aarch64" ;;
    armeabi-v7a) echo "arm" ;;
    x86_64)      echo "x86_64" ;;
    x86)         echo "x86" ;;
  esac
}

ndk_toolchain() {
  # The NDK ships a single prebuilt directory per host OS — `darwin-x86_64`
  # for macOS and `linux-x86_64` for Linux — even on Apple Silicon (the
  # toolchain is universal, picks the right slice via Rosetta or natively).
  local host_tag
  if [[ "$(uname)" == "Darwin" ]]; then
    host_tag="darwin-x86_64"
  else
    host_tag="linux-x86_64"
  fi
  echo "$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/$host_tag"
}

ndk_cc() {
  local abi="$1"
  local triple; triple="$(abi_to_triple "$abi")"
  local tc; tc="$(ndk_toolchain)"
  # The NDK names the clang of each ABI after its triple and API level
  # (armeabi-v7a: armv7a-linux-androideabi<api>-clang).
  echo "$tc/bin/${triple}${ANDROID_API}-clang"
}

ndk_cxx() {
  local abi="$1"; echo "$(ndk_cc "$abi")++"
}

ndk_ar() {
  local tc; tc="$(ndk_toolchain)"
  echo "$tc/bin/llvm-ar"
}

ndk_ranlib() {
  local tc; tc="$(ndk_toolchain)"
  echo "$tc/bin/llvm-ranlib"
}

ndk_strip() {
  local tc; tc="$(ndk_toolchain)"
  echo "$tc/bin/llvm-strip"
}

# ── meson and cmake ───────────────────────────────────────────────────────────
write_android_cross() {
  local abi="$1"
  local prefix="$2"
  local file="$BUILD_DIR/meson_cross_android_${abi}.ini"
  local triple; triple="$(abi_to_triple "$abi")"
  local cpu_family; cpu_family="$(abi_to_cpu_family "$abi")"
  local arch; arch="$(abi_to_arch "$abi")"
  local cc; cc="$(ndk_cc "$abi")"
  local cxx; cxx="$(ndk_cxx "$abi")"
  local ar; ar="$(ndk_ar)"
  local strip; strip="$(ndk_strip)"
  local lto_arg=""
  [[ "${ENABLE_LTO_DEPS:-1}" != "0" ]] && lto_arg=", '-flto=full'"
  local vis_arg=""
  [[ "${VIS_HIDDEN:-1}" != "0" ]] && vis_arg=", '-fvisibility=hidden', '-fvisibility-inlines-hidden'"
  local sec_arg=""
  [[ "${SECTION_GC:-1}" != "0" ]] && sec_arg=", '-ffunction-sections', '-fdata-sections'"
  cat > "$file" << EOF
[binaries]
c = '$cc'
cpp = '$cxx'
ar = '$ar'
strip = '$strip'
pkg-config = 'pkg-config'

[built-in options]
c_args = ['-I${prefix}/include', '-fno-asynchronous-unwind-tables'${lto_arg}${vis_arg}${sec_arg}]
cpp_args = ['-I${prefix}/include', '-fno-asynchronous-unwind-tables'${lto_arg}${vis_arg}${sec_arg}]
# -static-libstdc++ tells the NDK clang driver to link libc++_static.a +
# libc++abi.a + libunwind.a AT THE END of the link line (correct order for
# static-archive symbol resolution) AND to skip the legacy -lstdc++
# auto-injection. The legacy libstdc++.so shim was removed in API 37, so
# any binary that depends on it crashes on Android 17+.
c_link_args = ['-L${prefix}/lib', '-static-libstdc++'${lto_arg}]
cpp_link_args = ['-L${prefix}/lib', '-static-libstdc++'${lto_arg}]

[host_machine]
system = 'android'
cpu_family = '${cpu_family}'
cpu = '${arch}'
endian = 'little'
EOF
  echo "$file"
}

cmake_android_flags() {
  local abi="$1"
  local prefix="$PREFIX_BASE/$abi"
  echo "-DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=$abi \
    -DANDROID_PLATFORM=android-$ANDROID_API \
    -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POLICY_DEFAULT_CMP0074=NEW \
    -DCMAKE_FIND_ROOT_PATH=$prefix"
}
