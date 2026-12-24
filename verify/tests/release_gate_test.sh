#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/release_gate.sh and resolve_kit.sh against a made-up
# GitHub, and that check-mpv-audio-kit.yml tests one commit of the kit.
#
# Usage: bash verify/tests/release_gate_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
export FAKE="$TMP/gh-data"
mkdir -p "$TMP/bin"
# gh api <path> [--jq <filter>], from the files under $FAKE.
cat > "$TMP/bin/gh" <<'GH'
#!/usr/bin/env bash
set -euo pipefail
[[ "$1" == api ]] || { echo "fake gh: $*" >&2; exit 99; }
path="${2%%\?*}" query="${2#*\?}"
case "$path" in
  */actions/artifacts) body="$(jq -s '{artifacts: .}' "$FAKE"/artifact/*.json 2> /dev/null || echo '{"artifacts":[]}')" ;;
  */actions/artifacts/*/zip) id="${path%/zip}"; exec cat "$FAKE/zip/${id##*/}" ;;
  */ci.yml/runs)
    [[ "$query" == *"head_sha="* ]] || { echo "fake gh: every commit asked" >&2; exit 99; }
    sha="${query#*head_sha=}"; sha="${sha%%&*}"
    body="$(cat "$FAKE/ci/$sha" 2> /dev/null || echo '{"workflow_runs":[]}')" ;;
  */workflows/*.yml/runs)
    name="${path%/runs}" sha="${query#*head_sha=}"
    body="$(cat "$FAKE/other/${name##*/}-${sha%%&*}" 2> /dev/null || echo '{"workflow_runs":[]}')" ;;
  */actions/runs/*) body="$(cat "$FAKE/run/${path##*/}")" ;;
  */commits/*) [[ "${path#*/commits/}" == wip/x ]] || { echo '{"message":"No commit found"}'; exit 1; }
    body="{\"sha\":\"$(printf 'a%.0s' {1..40})\"}" ;;
  *) echo "fake gh: $path" >&2; exit 99 ;;
esac
jq -r "$4" <<<"$body"
GH
sed -i 's#^  \*/commits/\*)#  */contents/.github/flutter-version) [[ "$query" == "ref=$(printf "a%.0s" {1..40})" ]] || exit 99; cat "$FAKE/flutter" || exit 1; exit ;;\n&#' "$TMP/bin/gh"
cat > "$TMP/bin/unzip" <<'UNZIP'
#!/usr/bin/env bash
cat "$2"
UNZIP
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$PATH"

A="$(printf 'a%.0s' {1..40})" B="$(printf 'b%.0s' {1..40})"
failures=0
# Every other system is green on Build 77 and commit A, unless a test says
# otherwise with other <workflow> <kit> <conclusion> <title>.
new() {
  rm -rf "$FAKE"; mkdir -p "$FAKE"/{artifact,zip,ci,run,other}
  local w
  for w in tvos tizen-emulator webos-headless ohos-emulator; do other "$w" "$A" success 'x, Build 77'; done
}
other() {
  jq -n --arg c "$3" --arg t "$4" '{workflow_runs: [{id: 5, created_at: "2026-01-01T00:00:05Z", display_title: $t, conclusion: $c}]}' > "$FAKE/other/$1.yml-$2"
}
# check <artifact, also its time> <run> <conclusion> <kit> <counts> [complete] [build]
check() {
  jq -n --argjson id "$1" --argjson run "$2" \
    '{id: $id, expired: false, created_at: "2026-01-01T00:00:\($id)Z", workflow_run: {id: $run}}' > "$FAKE/artifact/$1.json"
  jq -n --arg kit "$4" --argjson counts "$5" --argjson complete "${6:-true}" --arg build "${7:-77}" \
    '{build_run: $build, kit_ref: "wip/x", complete: $complete, green: $counts, release_build: true, counts_for_release: $counts}
     + (if $kit == "" then {} else {kit_sha: $kit} end)' > "$FAKE/zip/$1"
  echo "{\"conclusion\":\"$3\",\"status\":\"completed\"}" > "$FAKE/run/$2"
}
# ci <kit> <conclusion, oldest first>...
ci() {
  local sha="$1" n=10 runs=() c
  shift
  for c in "$@"; do
    n=$((n + 1))
    if [[ $c == running ]]; then c='null,"status":"in_progress"'; else c="\"$c\",\"status\":\"completed\""; fi
    runs=("{\"id\":$n,\"created_at\":\"2026-01-01T00:00:${n}Z\",\"conclusion\":$c}" "${runs[@]+"${runs[@]}"}")
  done
  (IFS=,; echo "{\"workflow_runs\":[${runs[*]}]}") > "$FAKE/ci/$sha"
}
gate() { # <what> <0 or 1> <a line it prints>
  local got=0
  bash "$ROOT/.github/ci/release_gate.sh" 77 "$A" > "$TMP/out" 2>&1 || got=$?
  if [[ $got -ne $2 ]] || ! grep -qF -- "$3" "$TMP/out"; then
    echo "FAIL: $1: want exit $2 and \"$3\", got exit $got:"; cat "$TMP/out"
    failures=$((failures + 1))
  fi
}

new; check 11 1 success "$A" true; ci "$A" success
gate "both green on the commit" 0 "CI of the kit at aaaaaaaa: green"
new; ci "$A" success
gate "no check at all" 1 "No complete check of Build 77"
new; check 11 1 success "$B" true; ci "$A" success
gate "the check of another commit" 1 "run 1, kit bbbbbbbb"
new; check 11 1 success '' true; ci "$A" success
gate "a check that does not say its commit" 1 "run 1, kit unknown"
new; check 11 1 success "$A" true true 78; ci "$A" success
gate "the check of another Build" 1 "No complete check of Build 77"
new; check 11 1 success "$A" false false; ci "$A" success
gate "a partial check" 1 "No complete check of Build 77"
new; check 11 1 success "$A" true; check 12 2 failure "$A" false; ci "$A" success
gate "a red check after a green one" 1 "does not count (failure"
new; check 11 1 success "$A" true; check 12 2 success "$A" false false; ci "$A" success
gate "a partial check after a complete one" 0 "actions/runs/1"
new; check 11 1 failure "$A" false; check 12 1 success "$A" true; ci "$A" success
gate "a red check whose failed jobs ran again" 0 "actions/runs/1"
new; check 11 1 failure "$A" true; ci "$A" success
gate "a check red outside the jobs of a release" 1 "does not count (failure"
new; check 11 1 success "$A" true
gate "the kit's CI never ran" 1 "never ran at aaaaaaaa"
new; check 11 1 success "$A" true; ci "$A" success failure
gate "the kit's newest CI is red" 1 "not green (failure)"
new; check 11 1 success "$A" true; ci "$A" success running
gate "the kit's newest CI still runs" 1 "not green (in_progress)"
new; check 11 1 success "$A" true; ci "$A" failure success
gate "a green CI after a red one" 0 "actions/runs/12"

new; check 11 1 success "$A" true; ci "$A" success; rm "$FAKE/other/tvos.yml-$A"
gate "tvOS never ran" 1 "tvos.yml of the kit never ran at aaaaaaaa on Build 77"
new; check 11 1 success "$A" true; ci "$A" success; other webos-headless "$A" success 'webOS, Build 778'
gate "webOS on another Build" 1 "webos-headless.yml of the kit never ran at aaaaaaaa on Build 77"
new; check 11 1 success "$A" true; ci "$A" success; other tizen-emulator "$A" failure 'Tizen, Build 77'
gate "Tizen is red" 1 "The newest tizen-emulator.yml of the kit at aaaaaaaa on Build 77 is not green (failure)"

got=0; bash "$ROOT/.github/ci/release_gate.sh" 77 > /dev/null 2>&1 || got=$?
[[ $got -eq 2 ]] || { echo "FAIL: no kit commit given: want exit 2, got $got"; failures=$((failures + 1)); }

new
echo 3.50.3 > "$FAKE/flutter"
out="$(bash "$ROOT/.github/ci/resolve_kit.sh" wip/x 2>&1)"
[[ "$out" == "kit_sha=$A"$'\n'"flutter=3.50.3" ]] || { echo "FAIL: wip/x resolves to: $out"; failures=$((failures + 1)); }
out="$(bash "$ROOT/.github/ci/resolve_kit.sh" wip/x 3.51.0 2>&1)"
[[ "$out" == "kit_sha=$A"$'\n'"flutter=3.51.0" ]] || { echo "FAIL: with a Flutter asked for: $out"; failures=$((failures + 1)); }
rm "$FAKE/flutter"
if bash "$ROOT/.github/ci/resolve_kit.sh" wip/x > "$TMP/out" 2>&1; then
  echo "FAIL: a kit without its Flutter version is no error:"; cat "$TMP/out"; failures=$((failures + 1))
fi
if bash "$ROOT/.github/ci/resolve_kit.sh" wip/none > "$TMP/out" 2>&1 || grep -q kit_sha= "$TMP/out"; then
  echo "FAIL: a branch that is not there is no error:"; cat "$TMP/out"; failures=$((failures + 1))
fi

# Every checkout of the kit takes the commit of the Plan job.
if ! python3 - "$ROOT/.github/workflows/check-mpv-audio-kit.yml" <<'PY'
import re, sys
lines = open(sys.argv[1]).read().split('\n')
at = [i for i, line in enumerate(lines) if re.search(r'repository: \$\{\{ env\.KIT_REPO \}\}', line)]
bad = [i + 1 for i in at
       if 'ref: ${{ needs.plan.outputs.kit_sha }}' not in '\n'.join(lines[i:i + 3])]
if not at or bad:
    print('FAIL: checkouts of the kit that do not take the commit of Plan, at lines', bad or 'none found')
    sys.exit(1)
if not re.search(r'run: bash \.github/ci/resolve_kit\.sh "\$KIT_REF" "\$FLUTTER" >> "\$GITHUB_OUTPUT"$', '\n'.join(lines), re.M):
    print('FAIL: the Plan job does not resolve the commit of the kit, or a pipe hides its failure')
    sys.exit(1)
flutters = [line.strip() for line in lines if 'flutter-version:' in line]
if not flutters or set(flutters) != {'flutter-version: ${{ needs.plan.outputs.flutter }}'}:
    print('FAIL: a job that does not take the Flutter of the kit from Plan:', set(flutters))
    sys.exit(1)
if "'kit_sha': plan" not in '\n'.join(lines):
    print('FAIL: the check result does not say the commit of the kit')
    sys.exit(1)
PY
then failures=$((failures + 1)); fi

[[ $failures -eq 0 ]] && echo "release_gate_test: ok"
exit $((failures > 0))
