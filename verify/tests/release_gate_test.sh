#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/release_gate.sh and resolve_kit.sh against a made-up
# GitHub (fake_gh.py), and that check-mpv-audio-kit.yml tests one commit of
# the kit.
#
# Usage: bash verify/tests/release_gate_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
export FAKE_GH="$TMP/state.json" RELEASE_REDS="$TMP/reds.tsv"
mkdir -p "$TMP/bin"
cp "$ROOT/verify/tests/fake_gh.py" "$TMP/bin/gh"
printf '#!/usr/bin/env bash\ncat "$2"\n' > "$TMP/bin/unzip"
chmod +x "$TMP/bin/"*
export PATH="$TMP/bin:$PATH"

# Every case is the good state with one change: a line of Python on s. A is
# the commit to publish, B has other code, D differs from A in documents
# alone. Build 77 is the one of the libraries, of commit S.
cat > "$TMP/state.py" <<'PY'
import datetime, hashlib, itertools, json, sys
A, B, D, S = (c * 40 for c in 'abde')
ago = lambda days: (datetime.datetime.now(datetime.UTC) - datetime.timedelta(days=days)).strftime('%Y-%m-%dT%H:%M:%SZ')
files = {'.github/not-tested.txt': '# comment\nREADME.md\nimgs/\n', '.github/flutter-version': '3.50.3\n',
         'lib/a.dart': 'code', 'README.md': 'one', 'imgs/a.png': 'one'}
trees = {A: files, B: {**files, 'lib/a.dart': 'other code'}, D: {**files, 'README.md': 'two', 'imgs/a.png': 'two'}}
SCRIPTS, KIT = 'ales-drnz/libmpv-scripts', 'ales-drnz/mpv_audio_kit'
def content(commit):
    lines = sorted(f'100644 blob {hashlib.sha1(c.encode()).hexdigest()}\t{p}\n' for p, c in trees[commit].items()
                   if p != 'README.md' and not p.startswith('imgs/'))
    return hashlib.sha256(''.join(lines).encode()).hexdigest()[:20]
s = {'trees': trees, 'runs': [], 'artifacts': [], 'jobs': [], 'refs': {'wip/x': A}, 'now': ago(0)}
def run(id, repo, workflow, head, conclusion='success', title='', event='workflow_dispatch', days=0, attempt=1):
    s['runs'].append({'id': id, 'repo': repo, 'workflow': workflow, 'head_sha': head, 'event': event, 'title': title,
                      'status': 'completed' if conclusion else 'in_progress', 'conclusion': conclusion,
                      'created_at': ago(days), 'run_attempt': attempt})
numbers = itertools.count(1)
def artifact(repo, run, name, body='', at=0):
    s['artifacts'].append({'id': next(numbers), 'repo': repo, 'run': run, 'name': name,
                           'created_at': f'2026-01-01T00:00:{at:02d}Z', 'content': body})
def check(id, kit, counts=True, conclusion='success', complete=True, build='77', flutter='3.50.3', at=0, **more):
    if not any(r['id'] == id for r in s['runs']): run(id, SCRIPTS, 'check-mpv-audio-kit.yml', S, conclusion, **more)
    artifact(SCRIPTS, id, 'check-result', json.dumps({'build_run': build, 'complete': complete, 'green': counts,
        'release_build': True, 'counts_for_release': counts, 'flutter': flutter, **({'kit_sha': kit} if kit else {})}), at)
def ci(id, commit, conclusion='success', full=True, build='77', lock='x', **more):
    run(id, KIT, 'ci.yml', commit, conclusion, **more)
    if full: artifact(KIT, id, f'ci-complete-{content(commit)}-{build}')
    artifact(KIT, id, f'ci-lock-{lock}')
def system(id, name, commit, conclusion='success', build='77', **more):
    run(id, KIT, name + '.yml', commit, conclusion, f'{name}, Build {build}', **more)
def job(id, run, name, conclusion='failure', attempt=1, said=''):
    s['jobs'].append({'id': id, 'run': run, 'name': name, 'conclusion': conclusion, 'run_attempt': attempt, 'said': said})
def drop(*ids):
    s['runs'] = [r for r in s['runs'] if r['id'] not in ids]
    s['artifacts'] = [a for a in s['artifacts'] if a['run'] not in ids]
def on(commit):
    """The whole round, on that commit."""
    check(1, commit); ci(2, commit)
    for n, name in enumerate(('tvos', 'tizen-emulator', 'webos-headless', 'ohos-emulator')): system(3 + n, name, commit)
def table(platforms='linux-x64\trequired\tours\ntizen-x86_64\trequired\tours\n', skips='tizen-x86_64\tC2\t*\tno such thing\n', on=(A, D)):
    """The lists of the kit, before the round: they are part of the content."""
    for commit in on:
        trees.setdefault(commit, {})['test/case_platforms.tsv'] = platforms
        if skips is not None: trees[commit]['test/expected_skips.tsv'] = skips
def cases(run, platform, repo=KIT, at=0, kit=A, build='77', body=None, **results):
    said = {'C1': 'pass', 'C2': 'pass', **results}
    artifact(repo, run, f'cases-{platform}', json.dumps({'format': 1, 'platform': platform, 'libmpv': 'r35', 'kit': kit, 'build': build,
        'announced': list(said), 'cases': [{'id': id, 'name': id, 'result': result, 'why': 'why', 'ms': 1} for id, result in said.items()]})
        if body is None else body, at)
def tried():
    """The round, with the files of its two platforms."""
    table(); on(A); cases(2, 'linux-x64'); cases(4, 'tizen-x86_64', C2='skip')
run(77, SCRIPTS, 'build.yml', S, event='push')
def libs(days):
    """When the Build made its libraries."""
    s['artifacts'] = [a for a in s['artifacts'] if a['name'] != 'libmpv-release']
    s['artifacts'].append({'id': 7000, 'repo': SCRIPTS, 'run': 77, 'name': 'libmpv-release', 'created_at': ago(days), 'content': ''})
libs(60)
job(700, 77, 'Verify', 'success')
run(78, SCRIPTS, 'checks.yml', S, event='push')
exec(sys.argv[1])
json.dump(s, open(sys.argv[2], 'w'))
PY
A="$(printf 'a%.0s' {1..40})"
failures=0 cases=0
# One case, in a folder of its own: they run four at a time, and settle
# reads what they said.
gate() { # <what> <exit> <a line it prints> <the state>
  local dir="$TMP/case$((cases += 1))"
  mkdir "$dir"
  while (($(jobs -rp | wc -l) >= 4)); do wait -n; done
  (
    export FAKE_GH="$dir/state.json"
    cp "$RELEASE_REDS" "$dir/reds.tsv"
    export RELEASE_REDS="$dir/reds.tsv"
    got=0
    python3 "$TMP/state.py" "$4" "$FAKE_GH" || { echo "$1: the state" > "$dir/failed"; exit; }
    bash "$ROOT/.github/ci/release_gate.sh" 77 "$A" > "$dir/out" 2>&1 || got=$?
    if [[ $got -ne $2 ]] || ! grep -qF -- "$3" "$dir/out"; then
      { echo "$1: want exit $2 and \"$3\", got exit $got:"; cat "$dir/out"; } > "$dir/failed"
    fi
    touch "$dir/done"
  ) &
}
settle() {
  local n
  wait
  for ((n = 1; n <= cases; n++)); do
    if [[ -f "$TMP/case$n/failed" ]]; then
      echo "FAIL: $(cat "$TMP/case$n/failed")"; failures=$((failures + 1))
    elif [[ ! -f "$TMP/case$n/done" ]]; then
      echo "FAIL: case $n did not end"; failures=$((failures + 1))
    fi
  done
}
: > "$RELEASE_REDS"

gate "all green on the commit" 0 "CI of the kit at aaaaaaaa: green, https" 'on(A)'
gate "the line release.sh of the kit reads" 0 "Complete check of Build 77 on the kit at aaaaaaaa: green, https" 'on(A)'

# ── The same content ──
gate "a round on other documents, and a light CI here" 0 "green (run at dddddddd, the same content)" 'on(D); ci(20, A, full=False)'
gate "a round on other documents, and no CI here" 1 "The CI of the kit never ran at aaaaaaaa" 'on(D)'
gate "a round on other documents, and a red CI here" 1 "CI of the kit at aaaaaaaa is not green (failure)" 'on(D); ci(20, A, "failure", full=False)'
gate "a round on other code" 1 "run 1, kit bbbbbbbb" 'on(B); ci(20, A, full=False)'
gate "a light CI alone" 1 "No complete CI of the kit on the content" 'on(A); drop(2); ci(20, A, full=False)'
gate "a light CI over a red complete one" 1 "Complete CI of the kit on Build 77 is not green (failure)" 'on(A); drop(2); ci(19, D, "failure"); ci(20, A, full=False)'
gate "a newer red round on other documents" 1 "is not green (failure)" 'on(A); check(20, D, False, "failure")'
gate "a tree too large to list" 1 "No complete check" 'on(D); ci(20, A, full=False); s["truncated"] = [D]'
gate "a commit without the list" 1 "No complete check" 'on(D); ci(20, A, full=False); trees[D] = {k: v for k, v in trees[D].items() if "not-tested" not in k}'
gate "GitHub does not answer" 1 "error connecting" 'on(A); s["down"] = True'

# ── The Build ──
gate "the Build is red" 1 "Build 77 is not green (failure)" 'on(A); s["runs"][0]["conclusion"] = "failure"'
gate "the Build still runs" 3 "Build 77 still runs (in_progress)" 'on(A); s["runs"][0].update(status="in_progress", conclusion=None)'
gate "a Build of last month with checks of this week" 0 "Build 77: green" 'on(A); s["runs"][0]["created_at"] = ago(30)'
gate "a Build whose verification was skipped" 1 "Verify of Build 77 is not green (skipped)" 'on(A); s["jobs"][0]["conclusion"] = "skipped"'
gate "a Build without a verification" 1 "Verify of Build 77 is not green (missing)" 'on(A); s["jobs"] = []'
gate "a verification that still runs, with every check green" 3 "Build 77 still runs (in_progress)" 'on(A); s["runs"][0].update(status="in_progress", conclusion=None); s["jobs"][0]["conclusion"] = None'
gate "a verification that is red, with every check green" 1 "Build 77 is not green (failure)" 'on(A); s["runs"][0]["conclusion"] = s["jobs"][0]["conclusion"] = "failure"'
gate "a check older than the libraries, made again since" 1 "Complete check of Build 77 on the kit at aaaaaaaa started before the libraries of Build 77" 'on(A); drop(1); check(1, A, days=2); libs(1)'
gate "a CI older than the libraries" 1 "Complete CI of the kit on Build 77 started before the libraries of Build 77" 'on(A); drop(2); ci(2, A, days=2); libs(1)'
gate "tvOS older than the libraries" 1 "tvos.yml of the kit at aaaaaaaa on Build 77 started before the libraries of Build 77" 'on(A); drop(3); system(3, "tvos", A, days=2); libs(1)'
gate "Checks older than the libraries, which it does not use" 0 "Checks at eeeeeeee: green" 'on(A); drop(78); run(78, SCRIPTS, "checks.yml", S, days=2, event="push"); libs(1)'
gate "a Build without its libraries" 1 "Build 77 has no libmpv-release" 'on(A); drop(77); run(77, SCRIPTS, "build.yml", S, event="push")'
gate "a red of the Build that a second attempt hid" 1 "Red before, not explained: Web, attempt 1 of https://github.com/ales-drnz/libmpv-scripts/actions/runs/77/job/907" 'on(A); s["runs"][0]["run_attempt"] = 2; job(907, 77, "Web"); job(908, 77, "Web", "success", attempt=2); job(701, 77, "Verify", "success", attempt=2)'
gate "a red job of the Build that does not fail it" 1 "not explained: Web (Firefox)" 'on(A); job(909, 77, "Web (Firefox)")'

# ── The complete check ──
gate "no check at all" 1 "No complete check of Build 77" 'on(A); drop(1)'
gate "a check that does not say its commit" 1 "run 1, kit unknown" 'on(A); drop(1); check(1, "")'
gate "the check of another Build" 1 "No complete check of Build 77" 'on(A); drop(1); check(1, A, build="78")'
gate "a partial check" 1 "No complete check of Build 77" 'on(A); drop(1); check(1, A, False, complete=False)'
gate "a red check after a green one" 1 "is not green (failure)" 'on(A); check(20, A, False, "failure")'
gate "a partial check after a complete one" 0 "actions/runs/1" 'on(A); check(20, A, False, complete=False)'
gate "a check that still runs" 3 "still runs (in_progress)" 'on(A); drop(1); check(1, A, conclusion=None)'
gate "a check with files that never started" 1 "does not count (green=false" 'on(A); drop(1); check(1, A, False)'
gate "a check on another Flutter" 1 "ran on Flutter 3.51.0, and the kit pins 3.50.3" 'on(A); drop(1); check(1, A, flutter="3.51.0")'
gate "an old run made again after a newer red one" 1 "is not green (failure)" 'on(A); check(20, A, False, "failure", at=10); check(1, A, at=20)'
gate "a check of last month" 1 "more than 7 days ago" 'on(A); drop(1); check(1, A, days=30)'

# ── The CI of the kit ──
gate "the kit's CI never ran" 1 "never ran at aaaaaaaa" 'on(A); drop(2)'
gate "a CI on another Build" 1 "with the libraries of Build 77" 'on(A); drop(2); ci(2, A, build="78")'
gate "the kit's newest CI is red" 1 "is not green (failure)" 'on(A); ci(20, A, "failure")'
gate "the kit's newest CI still runs" 3 "still runs (in_progress)" 'on(A); ci(20, A, None)'
gate "a red CI of a pull request" 0 "CI of the kit at aaaaaaaa: green" 'on(A); ci(20, A, "failure", event="pull_request")'
gate "a complete CI of a pull request alone" 1 "No complete CI" 'on(A); drop(2); ci(19, A, event="pull_request"); ci(20, A, full=False)'
gate "other versions of the dependencies" 1 "resolved other dependencies" 'on(D); ci(20, A, full=False, lock="y")'

# ── The other systems ──
gate "tvOS never ran" 1 "tvos.yml of the kit never ran at aaaaaaaa on Build 77" 'on(A); drop(3)'
gate "webOS on another Build" 1 "webos-headless.yml of the kit never ran" 'on(A); drop(5); system(5, "webos-headless", A, build="778")'
gate "Tizen is red" 1 "tizen-emulator.yml of the kit at aaaaaaaa on Build 77 is not green (failure)" 'on(A); system(20, "tizen-emulator", A, "failure")'

# ── Checks ──
gate "Checks never ran on the commit of the Build" 1 "Checks never ran at eeeeeeee" 'on(A); drop(78)'
gate "Checks is red" 1 "Checks at eeeeeeee is not green (failure)" 'on(A); run(79, SCRIPTS, "checks.yml", S, "failure", event="push")'
gate "Checks still runs" 3 "Checks at eeeeeeee still runs" 'on(A); drop(78); run(78, SCRIPTS, "checks.yml", S, None, event="push")'

gate "Checks started by hand" 0 "Checks at eeeeeeee: green" 'on(A); drop(78); run(78, SCRIPTS, "checks.yml", S)'
gate "a red Checks started by hand after a green one" 1 "Checks at eeeeeeee is not green (failure)" 'on(A); run(79, SCRIPTS, "checks.yml", S, "failure")'

# ── The cases of the kit by platform ──
gate "a kit without the list of platforms" 0 "no test/case_platforms.tsv: no table of its cases" 'on(A)'
gate "GitHub does not give the list of platforms" 1 "Bad Gateway" 'on(A); s["no_file"] = "test/case_platforms.tsv"'
gate "every case on every platform" 0 "tizen-x86_64  ok  -" 'tried()'
gate "the files of a round on other documents" 0 "tizen-x86_64  ok  -" 'table(); on(D); ci(20, A, full=False); cases(2, "linux-x64", kit=D); cases(4, "tizen-x86_64", kit=D, C2="skip")'
gate "a file of the check here" 0 "macos-arm64   ok  ok" 'table("macos-arm64\trequired\tours\ntizen-x86_64\trequired\tours\n"); on(A); cases(4, "tizen-x86_64", C2="skip"); cases(1, "macos-arm64", SCRIPTS)'
gate "a case that failed in a green run" 1 "linux-x64: C1, C1: failed, why" 'table(); on(A); cases(2, "linux-x64", C1="fail"); cases(4, "tizen-x86_64", C2="skip")'
gate "a required platform without a file" 1 "linux-x64: no cases-linux-x64.json" 'table(); on(A); cases(4, "tizen-x86_64", C2="skip")'
gate "a platform whose run has not ended" 3 "tizen-x86_64: no cases-tizen-x86_64.json" 'table(); on(A); drop(4); system(4, "tizen-emulator", A, None); cases(2, "linux-x64")'
gate "the file of a run that does not count" 1 "linux-x64: no cases-linux-x64.json" 'table(); on(A); drop(2); ci(11, D); ci(12, A); cases(11, "linux-x64", kit=D); cases(4, "tizen-x86_64", C2="skip")'
gate "the newest attempt of a run" 0 "linux-x64     ok  ok" 'tried(); cases(2, "linux-x64", at=20); cases(2, "linux-x64", at=10, C1="fail")'
gate "a file of another Build" 1 "cases-linux-x64.json of run 2 does not count: it is of Build 78" 'table(); on(A); cases(2, "linux-x64", build="78"); cases(4, "tizen-x86_64", C2="skip")'
gate "a file of other code" 1 "does not count: it is of the kit at bbbbbbbb" 'table(); on(A); cases(2, "linux-x64", kit=B); cases(4, "tizen-x86_64", C2="skip")'
gate "a file that is no JSON" 1 "cases-linux-x64.json of run 2 does not count" 'table(); on(A); cases(2, "linux-x64", body="{"); cases(4, "tizen-x86_64", C2="skip")'
gate "main has the same list" 0 "tizen-x86_64  ok  -" 'tried(); trees["main"] = trees[A]'
gate "a platform that main requires, on trial here" 1 "tizen-x86_64 is required on main of the kit, and not at aaaaaaaa" 'table(platforms="linux-x64\trequired\tours\ntizen-x86_64\ttrial\tslow\n"); on(A); cases(2, "linux-x64"); cases(4, "tizen-x86_64", C2="skip"); table(on=["main"])'
gate "a platform that main requires, gone here" 1 "tizen-x86_64 is required on main of the kit, and not at aaaaaaaa" 'table(platforms="linux-x64\trequired\tours\n", skips=""); on(A); cases(2, "linux-x64"); table(on=["main"])'
gate "the list of main, gone here" 1 "linux-x64 is required on main of the kit, and not at aaaaaaaa" 'on(A); table(on=["main"])'
gate "a trial of main, gone here" 0 "linux-x64  ok  ok" 'table(platforms="linux-x64\trequired\tours\n", skips=""); on(A); cases(2, "linux-x64"); table(on=["main"], platforms="linux-x64\trequired\tours\nweb-safari\ttrial\tnew\n")'
gate "a list of main that does not come" 1 "Bad Gateway" 'tried(); s["no_file"] = "test/case_platforms.tsv@main"'
gate "the tests that a row of a file covered" 0 "linux-x64 a_test.dart: 3 tests in floor: slow" 'table(skips="tizen-x86_64\tC2\t*\tours\nlinux-x64\ta_test.dart\t*\tslow\n"); on(A); cases(2, "linux-x64"); cases(4, "tizen-x86_64", C2="skip"); artifact(KIT, 2, "skips-floor", json.dumps({"format": 1, "platform": "linux-x64", "part": "floor", "kit": A, "build": "77", "skips": [{"file": "a_test.dart", "test": "*", "count": 3}]}))'
gate "platforms without the list of skips" 1 "no test/expected_skips.tsv" 'table(skips=None); on(A)'

# ── The reds on the way ──
gate "the jobs of a run do not come" 1 "Bad Gateway" 'on(A); s["no_jobs"] = [2]'
gate "a job that hung until its time limit" 1 "not explained: Test (macOS 1/2)" 'on(A); job(903, 2, "Test (macOS 1/2)", "cancelled", said="The job has exceeded the maximum execution time of 1h30m0s")'
gate "a job that a newer run cancelled" 0 "green" 'on(A); job(904, 2, "Test (macOS 1/2)", "cancelled", said="Canceling since a higher priority waiting request exists")'
gate "a red of a partial check on the same Build" 1 "not explained: Emulator" 'on(A); check(20, A, False, "failure", complete=False); job(905, 20, "Emulator")'
gate "a red of a partial check on other code" 0 "green" 'on(A); check(20, B, False, "failure", complete=False); job(905, 20, "Emulator")'
gate "a red of the repeated tests" 1 "not explained: Repeat (macos-26, 1)" 'on(A); run(30, KIT, "repeat.yml", D, "failure"); job(906, 30, "Repeat (macos-26, 1)")'
gate "a red of the repeated tests on other code" 0 "green" 'on(A); run(30, KIT, "repeat.yml", B, "failure"); job(906, 30, "Repeat (macos-26, 1)")'
gate "a red of a first attempt" 1 "Red before, not explained: Test (Windows), attempt 1" 'on(A); job(900, 2, "Test (Windows)")'
gate "a red of an older run on the same content" 1 "not explained: Test (macOS 1/2)" 'on(A); ci(1, D, "failure"); job(901, 1, "Test (macOS 1/2)")'
gate "the analysis on the Flutter of the day" 0 "green" 'on(A); job(902, 2, "Analyze (Flutter latest)")'
printf '900\ttest\ta slow machine, 0 of 1350 when repeated\n' > "$RELEASE_REDS"
gate "a red that is explained" 0 "explained: Test (Windows), attempt 1 of run 2: test: a slow machine" 'on(A); job(900, 2, "Test (Windows)")'
gate "a red of the Build that is explained" 0 "explained: Linux outputs, attempt 1 of run 77" 'on(A); job(900, 77, "Linux outputs")'
gate "the explanation of another job" 1 "not explained: Test (Web)" 'on(A); job(90, 2, "Test (Web)")'
settle

got=0; bash "$ROOT/.github/ci/release_gate.sh" 77 > /dev/null 2>&1 || got=$?
[[ $got -eq 2 ]] || { echo "FAIL: no kit commit given: want exit 2, got $got"; failures=$((failures + 1)); }

python3 "$TMP/state.py" 'on(A)' "$FAKE_GH"
out="$(bash "$ROOT/.github/ci/resolve_kit.sh" wip/x 2>&1)"
[[ "$out" == "kit_sha=$A"$'\n'"flutter=3.50.3" ]] || { echo "FAIL: wip/x resolves to: $out"; failures=$((failures + 1)); }
out="$(bash "$ROOT/.github/ci/resolve_kit.sh" wip/x 3.51.0 2>&1)"
[[ "$out" == "kit_sha=$A"$'\n'"flutter=3.51.0" ]] || { echo "FAIL: with a Flutter asked for: $out"; failures=$((failures + 1)); }
if bash "$ROOT/.github/ci/resolve_kit.sh" wip/none > "$TMP/out" 2>&1 || grep -q kit_sha= "$TMP/out"; then
  echo "FAIL: a branch that is not there is no error:"; cat "$TMP/out"; failures=$((failures + 1))
fi
python3 "$TMP/state.py" 'on(A); del trees[A][".github/flutter-version"]' "$FAKE_GH"
if bash "$ROOT/.github/ci/resolve_kit.sh" wip/x > "$TMP/out" 2>&1; then
  echo "FAIL: a kit without its Flutter version is no error:"; cat "$TMP/out"; failures=$((failures + 1))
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
