#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
#
# apt-get update and install of the packages given, with a bound on each
# try: scripts/ci/apt_install.sh of mpv_audio_kit, the same code. A mirror of
# the runner's cloud that sent the packages in fits and starts held an
# install for 45 minutes, until the job's timeout (UBSan of Checks
# 51404088429). Each connection gives up after 30 s without data, each try
# after MAK_APT_TRY_SECONDS (300), and a failed try runs again, three tries
# in all. What a try downloaded is kept for the next.
#
# Every workflow installs through it: verify/tests/apt_install_test.sh fails
# on one that calls apt-get itself.
#
#   .github/ci/apt_install.sh [--no-install-recommends] ffmpeg brotli
set -uo pipefail

opts=(-o Acquire::Retries=3 -o Acquire::http::Timeout=30 -o Acquire::https::Timeout=30)
limit="${MAK_APT_TRY_SECONDS:-300}"
apt="${MAK_APT_GET:-sudo apt-get}"
apt_dpkg="${MAK_DPKG:-sudo dpkg}"

try() { # what, command...
  local what=$1 n
  shift
  for n in 1 2 3; do
    # An install that the timeout cut leaves dpkg half done.
    [ "$n" -gt 1 ] && [ "$what" = install ] && timeout "$limit" $apt_dpkg --configure -a
    if timeout "$limit" "$@"; then return 0; fi
    echo "::warning::apt-get $what failed or ran past $limit s (try $n of 3)"
    sleep $((n * ${MAK_APT_PAUSE:-10}))
  done
  echo "::error::apt-get $what failed three times"
  return 1
}

try update $apt "${opts[@]}" update || exit 1
try install $apt "${opts[@]}" install -y "$@" || exit 1
