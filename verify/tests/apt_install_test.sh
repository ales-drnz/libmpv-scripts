#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/apt_install.sh with a fake apt-get that hangs, fails or
# works, and that no workflow calls apt-get without it.
#
# Usage: bash verify/tests/apt_install_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

failures=0
expect() { # what, expected, found
  [[ "$2" == "$3" ]] && return
  echo "FAIL: $1: expected '$2', found '$3'"
  failures=$((failures + 1))
}

cat > "$TMP/apt-get" <<'FAKE'
#!/usr/bin/env bash
echo "$*" >> "$FAKE_LOG"
case "$FAKE_APT" in
  works) exit 0 ;;
  update-hangs-once) [[ "$(wc -l < "$FAKE_LOG")" -eq 1 ]] && exec sleep 30 ;;
  install-hangs-once) [[ "$*" == *" install "* && ! -f "$FAKE_LOG.once" ]] && touch "$FAKE_LOG.once" && exec sleep 30 ;;
  fails) exit 100 ;;
esac
exit 0
FAKE
cat > "$TMP/dpkg" <<'FAKE'
#!/usr/bin/env bash
echo "dpkg $*" >> "$FAKE_LOG.dpkg"
FAKE
chmod +x "$TMP/apt-get" "$TMP/dpkg"

run() { # mode, the mirrors
  printf '%b' "${2-http://cloud/\\tpriority:1\\nhttp://archive/\\tpriority:2\\n}" > "$TMP/mirrors"
  export FAKE_APT="$1" FAKE_LOG="$TMP/log"
  : > "$FAKE_LOG"
  rm -f "$FAKE_LOG.once" "$FAKE_LOG.dpkg"
  status=0
  out="$(MAK_APT_GET="$TMP/apt-get" MAK_DPKG="$TMP/dpkg" MAK_APT_FIRST_SECONDS=1 MAK_APT_TRY_SECONDS=2 MAK_APT_PAUSE=0 \
    MAK_APT_MIRRORS="$TMP/mirrors" MAK_SUDO= \
    bash "$ROOT/.github/ci/apt_install.sh" --no-install-recommends pkg-a pkg-b 2>&1)" || status=$?
}

run works
expect "works: exit" 0 "$status"
expect "works: update, then install" 2 "$(wc -l < "$TMP/log")"
expect "works: the options, the packages and the timeouts reach apt-get" 1 \
  "$(grep -c 'Acquire::http::Timeout=30 .*install -y --no-install-recommends pkg-a pkg-b$' "$TMP/log")"
expect "works: the mirror of the cloud stays" 2 "$(wc -l < "$TMP/mirrors")"

run update-hangs-once
expect "a hung update: the mirror of the cloud is left out" "http://archive/" "$(cut -f1 "$TMP/mirrors")"
run update-hangs-once 'http://cloud/\tpriority:1\n'
expect "the only mirror is never left out" "http://cloud/" "$(cut -f1 "$TMP/mirrors")"
expect "and the update is tried again" 0 "$status"

run update-hangs-once
expect "a hung update: tried again" 0 "$status"
expect "a hung update: said so" 1 "$(grep -c 'update failed or ran past 1 s (try 1 of 3)' <<<"$out")"

run install-hangs-once
expect "a hung install: tried again" 0 "$status"
expect "a hung install: said so" 1 "$(grep -c 'install failed or ran past 1 s (try 1 of 3)' <<<"$out")"
expect "a hung install: dpkg put back in order first" "dpkg --configure -a" "$(cat "$TMP/log.dpkg" 2> /dev/null)"

run fails
expect "always failing: exit" 1 "$status"
expect "always failing: three tries" 3 "$(wc -l < "$TMP/log")"

# ── The workflows ────────────────────────────────────────────────────────────

# The lines of the files given that install with apt or apt-get themselves.
direct() {
  grep -nHE '(^|[^[:alnum:]_./-])apt(-get)?[[:space:]]+([^#|;&]*[[:space:]])?(update|install)([[:space:]]|$)' "$@" \
    | grep -vE '^[^:]+:[0-9]+:[[:space:]]*#'
}
cat > "$TMP/bad.yml" <<'YML'
          sudo apt-get update
          sudo apt-get install -y ffmpeg
          sudo apt-get -qq -o Acquire::Retries=3 install -y ffmpeg
      - run: apt install ffmpeg
YML
cat > "$TMP/good.yml" <<'YML'
          # apt-get install is slow
          bash .github/ci/apt_install.sh ffmpeg
            . verify/debian11_apt.sh
            apt_install gcc libc6-dev
YML
expect "the search finds every form of a direct call" 4 "$(direct "$TMP/bad.yml" | wc -l)"
expect "the search leaves the rest alone" "" "$(direct "$TMP/good.yml")"
found="$(cd "$ROOT" && direct .github/workflows/*.yml)"
if [[ -n "$found" ]]; then
  echo "FAIL: use .github/ci/apt_install.sh, which bounds each try, in place of:"
  sed 's/^/  /' <<<"$found"
  failures=$((failures + 1))
fi

if ((failures)); then
  echo "apt_install_test: $failures failure(s)"
  exit 1
fi
echo "apt_install_test: ok"
