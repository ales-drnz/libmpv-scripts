#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/release_checks.py against a made-up GitHub (fake_gh.py).
# release_gate.sh is stood in for by a script that says yes, but for one
# case: release_gate_test.sh has its own.
#
# Usage: bash verify/tests/release_checks_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/bin" "$TMP/ci"
cp "$ROOT/verify/tests/fake_gh.py" "$TMP/bin/gh"
chmod +x "$TMP/bin/gh"
cp "$ROOT/.github/ci/release_checks.py" "$ROOT/.github/ci/kit_content.sh" "$TMP/ci/"
printf '#!/usr/bin/env bash\necho "gate asked"\nexit "${GATE:-0}"\n' > "$TMP/ci/release_gate.sh"
export PATH="$TMP/bin:$PATH" RELEASE_POLL=0.05 RELEASE_HOLD=0

# The state of each case: nothing ran yet but the Build and its Checks, and
# what a line of Python changes. A run started by hand is green at once
# unless on_launch says otherwise.
cat > "$TMP/state.py" <<'PY'
import json, sys
A, B, S = (c * 40 for c in 'abe')
files = {'.github/not-tested.txt': 'README.md\n', 'lib/a.dart': 'code', 'README.md': 'one'}
SCRIPTS, KIT = 'ales-drnz/libmpv-scripts', 'ales-drnz/mpv_audio_kit'
def run(id, repo, workflow, head, conclusion='success', title='', event='workflow_dispatch'):
    s['runs'].append({'id': id, 'repo': repo, 'workflow': workflow, 'head_sha': head, 'event': event, 'title': title,
                      'status': 'completed' if conclusion else 'in_progress', 'conclusion': conclusion,
                      'created_at': s['now'], 'run_attempt': 1})
s = {'trees': {A: files, B: {**files, 'README.md': 'two'}}, 'runs': [], 'artifacts': [], 'jobs': [], 'now': '2026-01-01T00:00:00Z',
     'refs': {'wip/x': A, 'release/r35': S}, 'compare': 'ahead', 'on_launch': {}, 'launch_jobs': {}, 'on_rerun': {}}
run(77, SCRIPTS, 'build.yml', S, event='push')
run(78, SCRIPTS, 'checks.yml', S, event='push')
def red(workflow, log, name='Test', again=()):
    """The next run of that workflow has one red job, with that log; again is what its new attempts give."""
    s['on_launch'][workflow] = ['failure']
    s['launch_jobs'][workflow] = [{'id': 900, 'name': name, 'conclusion': 'failure', 'log': log}]
    s['on_rerun']['*'] = [{name: conclusion} for conclusion in again]
def building(collected, **verify):
    """The Build goes on: its Collect release ended or not, and its Verify is at."""
    s['runs'][0].update(status='in_progress', conclusion=None)
    s['jobs'] += [{'id': 700, 'run': 77, 'name': 'Collect release', 'conclusion': 'success' if collected else None, 'run_attempt': 1},
                  {'id': 701, 'run': 77, 'name': 'Verify', 'conclusion': None, 'run_attempt': 1, **verify}]
def early():
    """The kit takes the libraries of a Build that goes on."""
    files['.github/actions/libmpv-from-run/action.yml'] = 'needs Collect release'
def past(workflow, id, repo=KIT, **minutes):
    """A green run of a workflow, on other code, whose Mac jobs took so long."""
    run(id, repo, workflow, B)
    s['jobs'] += [{'id': id * 10 + n, 'run': id, 'name': name, 'conclusion': 'success', 'status': 'completed', 'run_attempt': 1,
                   'labels': ['macos-26'], 'started_at': '2026-01-01T00:00:00Z', 'completed_at': f'2026-01-01T00:{took:02d}:00Z'}
                  for n, (name, took) in enumerate(minutes.items())]
def measured():
    """tvOS has the longest Mac job, then the check here, then the CI; the others have none."""
    past('ci.yml', 10, macs=8); past('ci.yml', 11, macs=9); past('tvos.yml', 12, suite=26, small=2)
    past('check-mpv-audio-kit.yml', 13, SCRIPTS, ios=17, tests=19, build=3)
    for n, name in enumerate(('tizen-emulator', 'webos-headless', 'ohos-emulator')): past(name + '.yml', 14 + n)
def goes(workflow, **status):
    """Its run does not end, and its Mac jobs are at those states."""
    s['on_launch'][workflow] = [None]
    s['launch_jobs'][workflow] = [{'id': 800 + n, 'name': name, 'conclusion': None, 'status': at, 'labels': ['macos-26']}
                                  for n, (name, at) in enumerate(status.items())]
MACHINE = '2026-01-01T00:00:00.0Z ##[error]Android did not stay up in three starts\n'
exec(sys.argv[1])
json.dump(s, open(sys.argv[2], 'w'))
PY
A="$(printf 'a%.0s' {1..40})"
failures=0
fail() { echo "FAIL: $1"; [[ ! -f "$dir/out" ]] || cat "$dir/out"; failures=$((failures + 1)); }
begin() { # the state: a folder of its own
  dir="$(mktemp -d -p "$TMP")"
  export FAKE_GH="$dir/state.json" XDG_STATE_HOME="$dir"
  python3 "$TMP/state.py" "$1" "$FAKE_GH" || fail "the state $1"
  : > "$FAKE_GH.calls"
}
follow() { # <what> <exit> <a line it prints> [arguments]
  local got=0 what="$1" want="$2" line="$3"
  shift 3
  timeout 30 python3 "$TMP/ci/release_checks.py" 77 "$A" "$@" > "$dir/out" 2>&1 || got=$?
  [[ $got -eq $want ]] && grep -qF -- "$line" "$dir/out" || fail "$what: want exit $want and \"$line\", got exit $got:"
}
calls() { grep -cE "^$1" "$FAKE_GH.calls"; }
expect() { [[ "$2" == "$3" ]] || fail "$1: expected '$2', found '$3'"; }

begin ''
follow "everything is started, and the gate says yes" 0 "gate asked" --ref wip/x
expect "six runs, the Checks of the push taken as they are" 6 "$(calls 'workflow run')"
follow "called again" 0 "gate asked" --ref wip/x
expect "nothing is started twice" 6 "$(calls 'workflow run')"
GATE=1 follow "the no of the gate is the last word" 1 "gate asked" --ref wip/x

begin 's["on_launch"]["tvos.yml"] = [None]'
follow "--status leaves" 3 "tvos missing" --status
expect "and starts nothing" 0 "$(calls 'workflow run')"
timeout 5 python3 "$TMP/ci/release_checks.py" 77 "$A" --ref wip/x > "$dir/out" 2>&1
follow "a run that goes on is taken up after a stop" 3 "tvos running" --status
expect "and not started again" 6 "$(calls 'workflow run')"

begin 'red("check-mpv-audio-kit.yml", MACHINE, "Compare Android 13", ["success"])'
follow "a red of the machine runs again" 0 "is red for the machine (redroid)" --ref wip/x
expect "once" 1 "$(calls 'run rerun')"
expect "and is in the register" "900 machine redroid" "$(cut -f1-3 "$dir/mak-release/reds.tsv" | tr '\t' ' ')"

begin 'red("check-mpv-audio-kit.yml", MACHINE, "Compare Android 13", ["success"]); s["old_gh"] = True'
follow "a gh that does not know the flag reads the log too" 0 "is red for the machine (redroid)" --ref wip/x

begin 'red("check-mpv-audio-kit.yml", MACHINE, "Compare Android 13", ["failure", "failure"])'
follow "a machine that always fails is no accident" 3 "failed 2 times for the machine (redroid)" --ref wip/x
expect "after one more try" 1 "$(calls 'run rerun')"

begin 'red("ci.yml", "x\n00:03 +5 -1: a pause stays a pause [E]\n##[error]Process completed with exit code 1.\n")'
follow "a red test stops the command" 1 "a pause stays a pause [E]" --ref wip/x
expect "and is never run again" 0 "$(calls 'run rerun')"
follow "nor when called again" 1 "--explain 900" --ref wip/x
explained() { timeout 30 python3 "$TMP/ci/release_checks.py" --explain "$@" > "$dir/out" 2>&1; }
explained 900 "flaky" && fail "a reason of one word is taken"
explained 900 "the machine was slow: 0 of 1350 when repeated" || fail "a reason is not taken"
follow "an explained test is still not run again by itself" 1 "gh run rerun" --ref wip/x
expect "by itself" 0 "$(calls 'run rerun')"

begin 'red("ci.yml", MACHINE + "00:03 +5 -1: a pause stays a pause [E]\n")'
follow "a test beside a line of the machine is a test" 1 "is red" --ref wip/x
begin 'red("ci.yml", "echo Android did not stay up in three starts\n##[error]exit 129\n")'
follow "a line that is no error is nobody's word" 1 "is red" --ref wip/x
begin 'red("ci.yml", "")'
follow "a red without a log is ours" 1 "is red" --ref wip/x

begin 'red("ci.yml", MACHINE); s["no_logs"] = "HTTP 404"'
follow "a log that is not there is not an empty one" 1 "Its log could not be read (gh: HTTP 404)" --ref wip/x
expect "and nothing is saved as its log" 0 "$(find "$dir/mak-release" -name 'red-*.log' | wc -l | tr -d ' ')"
begin 'red("ci.yml", MACHINE); s["no_logs"] = "HTTP 502"'
RELEASE_PATIENCE=0.2 follow "a log that does not come now is asked for again" 4 "the log of job 900: gh: HTTP 502" --ref wip/x

begin 'red("ci.yml", ""); s["on_launch"]["ci.yml"] = ["cancelled"]; s["launch_jobs"]["ci.yml"][0].update(conclusion="cancelled", said="The job has exceeded the maximum execution time of 1h30m0s")'
follow "a job that hung until its time limit is a red" 1 "--explain 900" --ref wip/x

begin 's["refs"]["wip/x"] = B'
follow "a branch that moved" 2 "wip/x is at bbbbbbbb, not at aaaaaaaa" --ref wip/x
begin ''
follow "no branch" 2 "give --ref"
begin 's["compare"] = "diverged"'
follow "a main that moved" 2 "cannot move forward" --ref wip/x
begin 's["runs"][0]["conclusion"] = "failure"'
follow "a red Build" 2 "is not green" --ref wip/x
old='s["runs"][0]["run_attempt"] = 2; s["jobs"] += [{"id": 907, "run": 77, "name": "Linux outputs", "conclusion": "failure", "run_attempt": 1, "log": "FAIL default:pipewire"}, {"id": 908, "run": 77, "name": "Linux outputs", "conclusion": "success", "run_attempt": 2}]'
begin "$old"
follow "a red of the Build that a second attempt hid stops at the start" 1 "release_checks.py --explain 907" --ref wip/x
expect "before anything is started" 0 "$(calls 'workflow run')"
timeout 30 python3 "$TMP/ci/release_checks.py" --explain 907 "the sink came late: 0 of 200 when repeated" > "$dir/out" 2>&1
follow "and goes on once it is explained" 0 "gate asked" --ref wip/x
begin "$old; s['jobs'][0]['log'] = MACHINE"
follow "a red of the Build for the machine is written down" 0 "Build: Linux outputs is red for the machine (redroid)" --ref wip/x

# The checks start once the libraries are there, before Verify ends.
begin 'early(); building(False)'
follow "a Build that has no libraries yet" 3 "Build running" --status
timeout 5 python3 "$TMP/ci/release_checks.py" 77 "$A" --ref wip/x > "$dir/out" 2>&1
expect "nothing starts before Collect release" 0 "$(calls 'workflow run')"
begin 'early(); building(True)'
timeout 8 python3 "$TMP/ci/release_checks.py" 77 "$A" --ref wip/x > "$dir/out" 2>&1
expect "everything starts at Collect release" 6 "$(calls 'workflow run')"
grep -q "gate asked" "$dir/out" && fail "the gate is asked before Verify ended"
ends() { python3 - "$FAKE_GH" "$1" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
s['runs'][0].update(status='completed', conclusion=sys.argv[2])
s['jobs'][1].update(conclusion=sys.argv[2], log='FAIL L12: a symbol is missing')
json.dump(s, open(sys.argv[1], 'w'))
PY
}
ends success
follow "the gate is asked once Verify is green" 0 "gate asked" --ref wip/x
expect "and nothing started twice" 6 "$(calls 'workflow run')"
ends failure
follow "a red Verify stops the release, with every check green" 1 "Build: Verify is red" --ref wip/x
timeout 30 python3 "$TMP/ci/release_checks.py" --explain 701 "a symbol of a newer glibc, understood" > "$dir/out" 2>&1
follow "and an explained one is still no green Build" 2 "Build 77 is not green (failure)" --ref wip/x
begin 'early(); building(True, conclusion="failure", log="FAIL L12: a symbol is missing")'
follow "a Verify that is red while the Build goes on" 1 "Build: Verify is red" --ref wip/x
expect "starts nothing" 0 "$(calls 'workflow run')"
begin 'files[".github/actions/libmpv-from-run/action.yml"] = "wants success"; building(True)'
timeout 5 python3 "$TMP/ci/release_checks.py" 77 "$A" --ref wip/x > "$dir/out" 2>&1
grep -q "CI of the kit missing" "$dir/out" || fail "the CI of the kit is not waited for"
expect "a kit that wants a green Build waits for it, the check here does not" 1 "$(calls 'workflow run')"
grep -q "^workflow run check-mpv-audio-kit.yml" "$FAKE_GH.calls" || fail "the check here did not start"
for job in 'Collect release' Verify; do
  grep -qx "    name: $job" "$ROOT/.github/workflows/build.yml" || fail "build.yml has no job $job"
done

# The runs with the longest Mac jobs start first, and the others with Mac
# jobs once those have their places.
started() { sed -nE 's/^workflow run ([a-z0-9-]+)\.yml.*/\1/p' "$FAKE_GH.calls" | tr '\n' ' '; }
part() { timeout 5 python3 "$TMP/ci/release_checks.py" 77 "$A" --ref wip/x > "$dir/out" 2>&1; }
begin 'measured()'
follow "by the time of their longest Mac job" 0 "gate asked" --ref wip/x
expect "the longest first" "tvos check-mpv-audio-kit ci tizen-emulator webos-headless ohos-emulator " "$(started)"
begin 'measured(); goes("tvos.yml", suite="queued", small="completed")'
RELEASE_HOLD=60 part
expect "while a long Mac job waits, only runs without Mac jobs start" "tvos tizen-emulator webos-headless ohos-emulator " "$(started)"
grep -q "CI of the kit held" "$dir/out" || fail "it does not say what is held"
begin 'measured(); goes("tvos.yml", suite="in_progress", small="queued"); goes("check-mpv-audio-kit.yml", ios="in_progress", build="queued")'
RELEASE_HOLD=60 part
expect "a long job that is not listed yet holds, a short one does not" "tvos check-mpv-audio-kit tizen-emulator webos-headless ohos-emulator " "$(started)"
begin 'measured(); goes("tvos.yml", suite="queued")'
RELEASE_HOLD=1 part
expect "no run is held for ever" "tvos tizen-emulator webos-headless ohos-emulator check-mpv-audio-kit ci " "$(started)"
begin 'measured(); s["runs"] = [r for r in s["runs"] if r["workflow"] != "ci.yml"]; goes("ci.yml", macs="queued")'
RELEASE_HOLD=60 part
expect "a workflow that was never green goes first" "ci tizen-emulator webos-headless ohos-emulator " "$(started)"

begin 's["down"] = True'
RELEASE_PATIENCE=0.2 follow "GitHub does not answer" 4 "does not answer" --ref wip/x

if ((failures)); then echo "release_checks_test: $failures failure(s)"; exit 1; fi
echo "release_checks_test: ok"
