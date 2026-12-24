#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# android_container.sh <redroid image> <jobs dir>: dump_android with old.so and
# new.so of the jobs directory, on Android booted in a container, for an arm64
# runner. Writes old.tsv and new.tsv there.
set -euo pipefail
image="$1" jobs="$(cd "$2" && pwd)"
# Most kernels of the runner have binder; the others have it in a package.
binder() { sudo modprobe binder_linux devices=binder,hwbinder,vndbinder; }
binder || { bash "$(dirname "$0")/../../.github/ci/apt_install.sh" "linux-modules-extra-$(uname -r)" && binder; }
docker pull -q "$image"
prop() { docker exec droid /system/bin/getprop "$1" 2> /dev/null || true; }
running() { [[ "$(docker inspect -f '{{.State.Running}}' droid)" == true ]]; }
# Android's init now and then ends the container as it boots: three starts.
for start in 1 2 3; do
  docker run -d --privileged --name droid -v "$jobs:/data/local/tmp/jobs" "$image" \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_net_ndns=1 androidboot.redroid_net_dns1=8.8.8.8 > /dev/null
  for _ in $(seq 60); do
    running && [[ "$(prop sys.boot_completed)" != 1 ]] || break
    sleep 2
  done
  running && break
  echo "::warning::start $start of Android ended: $(docker inspect -f 'exit {{.State.ExitCode}} {{.State.Error}}' droid)"
  docker logs --tail 20 droid
  docker rm -f droid > /dev/null
  [[ "$start" != 3 ]] || { echo "::error::Android did not stay up in three starts"; exit 1; }
done
echo "Android $(prop ro.build.version.release), $(prop ro.product.cpu.abi), boot completed: $(prop sys.boot_completed)"
for side in old new; do
  docker exec droid /system/bin/sh -c "cd /data/local/tmp/jobs && chmod 755 dump_android && ./dump_android ./$side.so $side.tsv" ||
    { docker exec droid /system/bin/sh -c 'logcat -d | tail -40' || true; exit 1; }
done
sudo chown -R "$(id -u)" "$jobs"
