#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# android_container.sh <redroid image> <jobs dir>: dump_android with old.so and
# new.so of the jobs directory, on Android booted in a container, for an arm64
# runner. Writes old.tsv and new.tsv there. The files go in once Android is
# up, so a start that ends is never ours.
#
# The images have to be the 64only ones from Android 13 on: some runners have
# a Neoverse V3, which runs no 32-bit code, and there the 32-bit self test of
# boringssl ends the start of the others with exit 129, every time. Android
# 10 has no such image, and stays up there without ever completing its boot.
set -euo pipefail
image="$1" jobs="$(cd "$2" && pwd)"
echo "CPU part $(grep -m1 'CPU part' "${MAK_CPUINFO:-/proc/cpuinfo}" | awk '{print $4}'), kernel $(uname -r), page $(getconf PAGESIZE)"
# Most kernels of the runner have binder; the others have it in a package.
binder() { sudo modprobe binder_linux devices=binder,hwbinder,vndbinder; }
binder || { bash "$(dirname "$0")/../../.github/ci/apt_install.sh" "linux-modules-extra-$(uname -r)" && binder; }
docker pull -q "$image"
prop() { docker exec droid /system/bin/getprop "$1" 2> /dev/null || true; }
running() { [[ "$(docker inspect -f '{{.State.Running}}' droid)" == true ]]; }
# Android's init now and then ends the container as it boots: three starts.
for start in 1 2 3; do
  docker run -d --privileged --name droid "$image" \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_net_ndns=1 androidboot.redroid_net_dns1=8.8.8.8 > /dev/null
  for _ in $(seq 60); do
    running && [[ "$(prop sys.boot_completed)" != 1 ]] || break
    sleep 2
  done
  running && break
  echo "::warning::start $start of Android ended: $(docker inspect -f 'exit {{.State.ExitCode}} {{.State.Error}}' droid)"
  docker logs --tail 20 droid
  sudo dmesg | grep -a 'init: ' | tail -20 || true
  docker rm -f droid > /dev/null
  [[ "$start" != 3 ]] || { echo "::error::Android did not stay up in three starts"; exit 1; }
done
version="$(prop ro.build.version.release)" booted="$(prop sys.boot_completed)"
echo "Android $version, $(prop ro.product.cpu.abilist), boot completed: ${booted:-no}"
# Android 13 completes its boot in 12 s. The 16 never does in a container,
# nor the 10 without 32-bit code: the client needs neither.
if [[ "$version" == 13 && "$booted" != 1 ]]; then
  echo "::error::Android 13 did not complete its boot"
  docker exec droid /system/bin/sh -c 'logcat -d | tail -40' || true
  exit 1
fi
docker cp "$jobs" droid:/data/local/tmp/jobs
for side in old new; do
  docker exec droid /system/bin/sh -c "cd /data/local/tmp/jobs && chmod 755 dump_android && ./dump_android ./$side.so $side.tsv" ||
    { docker exec droid /system/bin/sh -c 'logcat -d | tail -40' || true; exit 1; }
  docker cp "droid:/data/local/tmp/jobs/$side.tsv" "$jobs/$side.tsv"
done
