#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# android_emulator.sh <jobs dir>: dump_android with old.so and new.so of the
# jobs directory, on the emulator adb sees. Writes old.tsv and new.tsv there.
set -euo pipefail
at=/data/local/tmp/jobs
echo "Android $(adb shell getprop ro.build.version.release), $(adb shell getprop ro.product.cpu.abilist)"
adb push "$1" "$at" > /dev/null
for side in old new; do
  adb shell "cd $at && chmod 755 dump_android && ./dump_android ./$side.so $side.tsv" || { adb logcat -d | tail -40; exit 1; }
  adb pull "$at/$side.tsv" "$1/$side.tsv" > /dev/null
done
