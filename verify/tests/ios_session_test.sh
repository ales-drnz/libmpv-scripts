#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Runs ios_session_test.m, on the patched ao_audiounit.m and
# ao_avfoundation.m, in a simulator: when each output activates the audio
# session. What a simulator does not have stays for a device: a call, and a
# route with more than two channels.
#
# It downloads mpv and FFmpeg (for a few headers of libavutil), checks them
# against scripts/shared/_sources.sha256, applies the patches of the iOS build
# and compiles the two drivers alone: under a minute, and no library to build.
# The sources stay in the work dir for the next run. MPV_TARBALL and
# FFMPEG_TARBALL name local copies.
#
# Needs a Mac with Xcode and a simulator of each system. One that is running
# is used and left as it is, otherwise the first is started, then shut down.
#
# Usage: bash verify/tests/ios_session_test.sh <work dir> [ios|tvos ...]   (default ios)

set -euo pipefail

T="${1:?usage: ios_session_test.sh <work dir> [ios|tvos ...]}"; shift
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LIBMPV_SCRIPTS_ROOT="$(cd "$HERE/../.." && pwd)"
mkdir -p "$T"; T="$(cd "$T" && pwd)"
# shellcheck source=/dev/null
for part in helpers versions audio_only patches; do source "$LIBMPV_SCRIPTS_ROOT/scripts/shared/_$part.sh"; done
eval "$(sed -n '/^ios_mpv_patches()/,/^}/p' "$LIBMPV_SCRIPTS_ROOT/scripts/build_libmpv_ios.sh")"

# fetch <url> <local copy or ""> <dir>
fetch() {
  [[ -d "$3" ]] && return
  [[ -s "$3.tar.gz" || -z "$2" ]] || cp "$2" "$3.tar.gz"
  download "$1" "$3.tar.gz"
  mkdir -p "$3.tmp"
  tar -xzf "$3.tar.gz" --strip-components=1 -C "$3.tmp"
  mv "$3.tmp" "$3"
}
fetch "https://github.com/mpv-player/mpv/archive/refs/tags/v${MPV_VERSION}.tar.gz" "${MPV_TARBALL:-}" "$T/mpv"
fetch "https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.gz" "${FFMPEG_TARBALL:-}" "$T/ffmpeg"

# What the configure of the two would write, as far as these files ask.
mkdir -p "$T/include/libavutil"
printf '#define HAVE_%s 1\n' AUDIOUNIT AVFOUNDATION DARWIN POSIX > "$T/include/config.h"
printf '#define AV_HAVE_%s\n' 'BIGENDIAN 0' 'FAST_UNALIGNED 1' > "$T/include/libavutil/avconfig.h"

# simulator <iOS|tvOS>: the UDID of one, running if there is any, and its state.
simulator() {
  xcrun simctl list devices available -j | python3 -c '
import json, sys
devices = [d for runtime, found in json.load(sys.stdin)["devices"].items()
           if ".SimRuntime.%s-" % sys.argv[1] in runtime for d in found]
devices.sort(key=lambda d: d["state"] != "Booted")
if not devices:
    sys.exit("no %s simulator" % sys.argv[1])
print(devices[0]["udid"], devices[0]["state"])' "$1"
}

r=0
for os in "${@:-ios}"; do
  case "$os" in
    ios) sdk=iphonesimulator name=iOS ;;
    tvos) sdk=appletvsimulator name=tvOS ;;
    *) die "$os is neither ios nor tvos" ;;
  esac
  src="$T/$os"
  rm -rf "$src"; cp -R "$T/mpv" "$src"
  SLICE_SDK="$sdk"
  echo "Patching mpv $MPV_VERSION for $name (log: $T/$os.patch.log)"
  # No || here: bash ignores set -e on the left of it, and a failed patch
  # would go unseen.
  { apply_mpv_patches_common "$src"; ios_mpv_patches "$src"; } > "$T/$os.patch.log" 2>&1
  # What the test does not reach stays unresolved.
  xcrun --sdk "$sdk" clang -target "$(uname -m)-apple-${os}13.0-simulator" -g -w \
    -I"$T/include" -I"$src" -I"$src/include" -I"$T/ffmpeg" \
    "$src"/audio/out/{ao_audiounit.m,ao_avfoundation.m,ao_coreaudio_chmap.c,ao_coreaudio_utils.c} \
    "$src"/audio/{chmap.c,chmap_sel.c,format.c} "$src"/misc/bstr.c \
    "$src"/osdep/{timer.c,timer-darwin.c,utils-mac.c} "$src"/ta/{ta.c,ta_talloc.c,ta_utils.c} \
    "$HERE/ios_session_test.m" -o "$T/ios_session_test-$os" -Wl,-undefined,dynamic_lookup \
    -framework AVFoundation -framework AudioToolbox -framework CoreAudio \
    -framework CoreMedia -framework Foundation
  found="$(simulator "$name")"
  read -r udid state <<< "$found"
  if [[ "$state" != Booted ]]; then
    on_exit "xcrun simctl shutdown $udid"
    xcrun simctl boot "$udid"
    xcrun simctl bootstatus "$udid" -b > /dev/null
  fi
  for ao in audiounit avfoundation; do
    echo "== $name, $ao"
    xcrun simctl spawn "$udid" "$T/ios_session_test-$os" "$ao" || r=1
  done
done
exit "$r"
