#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
#
# What Checks and Verify would find an hour later, before a push: the names
# the LGPL build may not carry, lint, the tests of verify/tests, and the
# native tests the commits ask for (verify/tests/native/select_tests.py) in
# a container of Ubuntu 24.04, the FFmpeg 6.1 of the runners. It runs on
# half of the cores with a low priority. A green here is no green of Checks:
# memcheck, UBSan, the whole suite and the other systems run there alone.
#
#   scripts/prepush.sh [--no-native] [range]
#
# range is what the push sends: by default what the remote branch does not
# have yet, or what origin/main does not. The changes of the working tree
# count too. The container and its build stay in ~/.cache/mak-prepush.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
half=$(($(nproc) / 2))
((half > 0)) || half=1
if [[ -z "${MAK_PREPUSH_BOUND:-}" ]]; then
  export MAK_PREPUSH_BOUND=1
  exec nice -n 10 taskset -c "0-$((half - 1))" bash scripts/prepush.sh "$@"
fi
# shellcheck source=shared/_helpers.sh
source scripts/shared/_helpers.sh

native=1
if [[ "${1:-}" == --no-native ]]; then native=0; shift; fi
if [[ -n "${1:-}" ]]; then
  range="$1"
elif git rev-parse -q --verify '@{upstream}' > /dev/null 2>&1; then
  range='@{upstream}..HEAD'
else
  range='origin/main..HEAD'
fi
git rev-list "$range" > /dev/null || exit 2
logs="$(mktemp -d)"
keep=0
on_exit '((keep)) || rm -rf "$logs"'
echo "Checking $range ($(git rev-list --count "$range") commits)"

check() { # name, command...
  local name="$1" began=$SECONDS file
  shift
  file="$logs/$(tr -c 'A-Za-z0-9\n' _ <<<"$name")"
  if ("$@") > "$file" 2>&1; then
    echo "  ok    $name ($((SECONDS - began)) s)"
  elif [[ "$name" == *'(warnings)' ]]; then
    echo "  warn  $name ($((SECONDS - began)) s): $(grep -cE '^ *--> |\((warning|error)\)' "$file") to look at, $file"
    keep=1
  else
    echo "  RED   $name ($((SECONDS - began)) s)"
    mv "$file" "$file.red"
  fi
}

# The string literals of the patches, where a name reaches the library: a
# comment does not. run.sh asks the same of the libmpv it builds.
names() { python3 scripts/patch_literals.py patches/mpv patches/ffmpeg | { ! rubberband_code; }; }
ruff_check() {
  # The version of checks.yml, kept in a folder of its own.
  local ruff="$cache/ruff-0.14.3"
  [[ -x "$ruff/bin/ruff" ]] ||
    { python3 -m venv "$ruff" && "$ruff/bin/pip" install -q ruff==0.14.3; } || return 1
  "$ruff/bin/ruff" check .
}
in_container() {
  docker run --rm --init --cpus "$half" --user "$(id -u):$(id -g)" --security-opt seccomp=unconfined \
    -e HOME=/tmp -e JOBS="$half" -v "$PWD:$PWD:ro" -v "$cache:$cache" -w "$PWD" "$image" "$@"
}
shell_check() { git ls-files -z '*.sh' build | xargs -0 docker run --rm -v "$PWD:$PWD:ro" -w "$PWD" "$image" shellcheck -S warning; }
verify_tests() {
  # The ones of the TUI job of Checks, four at a time, without what
  # _helpers.sh exported here.
  unset SOURCES_FETCHED
  sed -nE 's/^        run: ((bash|python3 -B) verify\/tests\/[a-z0-9_\/]+\.(sh|py))$/\1/p' .github/workflows/checks.yml |
    xargs -P 4 -I{} bash -c 'out="$({} 2>&1)" || { echo "== {}"; echo "$out"; exit 1; }'
}
tui() { cd tui && go vet ./... && go test ./...; }
native_tests() {
  local tests
  tests="$(python3 verify/tests/native/select_tests.py "$range" --dirty)" || return 1
  if [[ -z "$tests" ]]; then echo "no patch and no native test changed"; return 0; fi
  [[ "$tests" != ALL ]] || tests=''
  # setarch: AddressSanitizer of gcc 13 can crash at start with the mmap
  # randomness of a newer kernel.
  # shellcheck disable=SC2086
  in_container setarch x86_64 -R bash verify/tests/native/run.sh --reuse "$cache/native" $tests
}

cache="${MAK_PREPUSH_CACHE:-$HOME/.cache/mak-prepush}"
mkdir -p "$cache"
image="mak-native-tests:$(cat docker/Dockerfile.checks .github/ci/native_packages.txt | sha256sum | cut -c1-12)"
if ! docker image inspect "$image" > /dev/null 2>&1; then
  echo "Building the container of the native tests, once"
  docker build -q -t "$image" -f docker/Dockerfile.checks .github/ci || exit 2
fi

check "Names the LGPL build refuses" names
# Warnings in Checks too.
check "ruff (warnings)" ruff_check
check "shellcheck (warnings)" shell_check
check "verify/tests" verify_tests
! git diff --name-only "${range/../...}" | grep -q '^tui/' || check "TUI" tui
if ((native)); then
  python3 verify/tests/native/select_tests.py "$range" --dirty | tr '\n' ' ' | sed 's/^./  the native tests: &/; s/$/\n/'
  check "Native tests" native_tests
fi

red=0
for file in "$logs"/*.red; do
  [[ -e "$file" ]] || continue
  red=$((red + 1))
  printf '\n── %s\n' "$(basename "$file" .red | tr _ ' ')"
  grep -E '^(FAIL|failed:|==)' "$file" | head -40 || true
  tail -15 "$file"
done
if ((red)); then
  printf '\n%s red. Do not push.\n' "$red"
  exit 1
fi
printf '\nGreen in %s s.\n' "$SECONDS"
