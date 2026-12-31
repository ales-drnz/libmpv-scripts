#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Runs ios_session_test.m, on ao_audiounit.m and ao_avfoundation.m, in an iOS
# simulator: when each output activates the audio session. By hand on a Mac:
# it needs Xcode and a simulator that is running (xcrun simctl boot). What a
# simulator does not have stays for a device: a call, and a route with more
# than two channels.
#
# Usage: [CFLAGS=...] bash verify/tests/ios_session_test.sh <mpv source with the iOS patches> \
#          <its build dir, for config.h> <work dir> [simulator]
# CFLAGS: where the headers of libplacebo and FFmpeg are.

set -euo pipefail

USAGE="usage: ios_session_test.sh <patched mpv source> <build dir> <work dir> [simulator]"
SRC="${1:?$USAGE}" BUILD="${2:?$USAGE}" T="${3:?$USAGE}" DEVICE="${4:-booted}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$T"
sed -E 's/(HAVE_(AVFOUNDATION|AUDIOUNIT)) 0/\1 1/' "$BUILD/config.h" > "$T/config.h"
read -r -a extra <<< "${CFLAGS:-}"
# What the test does not reach stays unresolved.
xcrun --sdk iphonesimulator clang -target "$(uname -m)-apple-ios13.0-simulator" -g -w \
  -I"$T" -I"$SRC" -I"$SRC/include" -I"$BUILD" ${extra[@]+"${extra[@]}"} \
  "$SRC"/audio/out/{ao_audiounit.m,ao_avfoundation.m,ao_coreaudio_chmap.c,ao_coreaudio_utils.c} \
  "$SRC"/audio/{chmap.c,chmap_sel.c,format.c} "$SRC"/misc/bstr.c \
  "$SRC"/osdep/{timer.c,timer-darwin.c,utils-mac.c} "$SRC"/ta/{ta.c,ta_talloc.c,ta_utils.c} \
  "$HERE/ios_session_test.m" -o "$T/ios_session_test" -Wl,-undefined,dynamic_lookup \
  -framework AVFoundation -framework AudioToolbox -framework CoreAudio \
  -framework CoreMedia -framework Foundation
r=0
for ao in audiounit avfoundation; do
  echo "== $ao"
  xcrun simctl spawn "$DEVICE" "$T/ios_session_test" "$ao" || r=1
done
exit "$r"
