#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Checks .github/ci/case_table.py, the table of the kit's cases by platform
# and what it refuses, on made-up files.
#
# Usage: bash verify/tests/case_table_test.sh

set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
failures=0

# The good state, two platforms that hold and one on trial, all with the
# cases C1, C2 and C10; web-chrome is expected to skip C2. Each case below
# changes it with a line of Python: f holds the files by run and platform.
cat > "$TMP/state.py" <<'PY'
import json, pathlib, sys
def cases(platform, **results):
    said = {'C1': 'pass', 'C2': 'pass', 'C10': 'pass', **results}
    return {'format': 1, 'platform': platform, 'libmpv': 'r38', 'kit': 'a' * 40, 'build': '77',
            'announced': list(said), 'cases': [
                {'id': id, 'name': f'the case {id}', 'result': result, 'why': '' if result == 'pass' else 'as it said', 'ms': 5}
                for id, result in said.items() if result != 'never']}
f = {(1, p): cases(p) for p in ('linux-x64', 'web-safari')}
f[1, 'web-chrome'] = cases('web-chrome', C2='skip')
platforms = '# comment\nlinux-x64\trequired\tthe desktop\nweb-chrome\trequired\tthe web\n\nweb-safari\ttrial\tnot seen green yet\n'
skips = '# comment\nweb-chrome\tC2\t*\tno such thing there\nweb-chrome\tinteg/a_test.dart\tone of its tests\ta reason\n'
WHOLE = 'linux-x64\tb_test.dart\t*\tnot there\n'
def skipped(part, count, platform='linux-x64', file='b_test.dart', test='*', **more):
    f[1, part] = {'format': 1, 'platform': platform, 'part': part, 'kit': 'a' * 40, 'build': '77',
                  'skips': [{'file': file, 'test': test, 'count': count}], **more}
exec(sys.argv[1])
out = pathlib.Path(sys.argv[2])
(out / 'case_platforms.tsv').write_text(platforms)
(out / 'expected_skips.tsv').write_text(skips)
for (run, platform), body in f.items():
    (out / f'files/{run}').mkdir(parents=True, exist_ok=True)
    kind = 'skips' if isinstance(body, dict) and 'part' in body else 'cases'
    (out / f'files/{run}/{kind}-{platform}.json').write_text(body if isinstance(body, str) else json.dumps(body))
PY
table() { # <what> <exit> <a line it prints> <the state>
  local got=0 dir
  dir="$(mktemp -d "$TMP/case.XXXX")"
  mkdir "$dir/files"
  python3 "$TMP/state.py" "$4" "$dir" || { echo "FAIL: $1: the state"; failures=$((failures + 1)); return; }
  python3 -B "$ROOT/.github/ci/case_table.py" "$dir/case_platforms.tsv" "$dir/expected_skips.tsv" "$dir/files" \
    77 "$(printf 'a%.0s' {1..40})" "$(printf 'd%.0s' {1..40})" > "$dir/out" 2>&1 || got=$?
  if [[ $got -ne $2 ]] || ! grep -qE -- "$3" "$dir/out"; then
    echo "FAIL: $1: want exit $2 and \"$3\", got exit $got:"; cat "$dir/out"; failures=$((failures + 1))
  fi
}

table "the cases in their order" 0 '^platform +C1 +C2 +C10$' ''
table "every case passed" 0 '^linux-x64 +ok +ok +ok$' ''
table "an expected skip" 0 '^web-chrome +ok +- +ok$' ''
table "why a platform is on trial" 0 '^web-safari +ok +ok +ok +trial: not seen green yet$' ''

table "a case that failed" 1 '^linux-x64: C1, the case C1: failed, as it said$' 'f[1, "linux-x64"] = cases("linux-x64", C1="fail")'
table "the cell of a case that failed" 1 '^linux-x64 +FAIL +ok +ok$' 'f[1, "linux-x64"] = cases("linux-x64", C1="fail")'
table "a case that never ended" 1 '^linux-x64: C10, the case C10: announced, and it never ended$' 'f[1, "linux-x64"] = cases("linux-x64", C10="never")'
table "a case one platform does not know" 1 '^linux-x64: C10, the case C10: not announced, and other platforms have it$' 'f[1, "linux-x64"] = cases("linux-x64", C10="never"); f[1, "linux-x64"]["announced"].remove("C10")'
table "their cells" 1 '^web-chrome +SKIP +RAN +NEVER$' 'f[1, "web-chrome"] = cases("web-chrome", C1="skip", C10="never")'
table "a skip that nobody expects" 1 '^linux-x64: C2, the case C2: skipped, and expected_skips.tsv does not say so: as it said$' 'f[1, "linux-x64"] = cases("linux-x64", C2="skip")'
table "an expected skip that ran" 1 '^web-chrome: C2, the case C2: expected_skips.tsv says that it is skipped, and it ran$' 'f[1, "web-chrome"] = cases("web-chrome")'
table "an expected skip that failed" 1 '^web-chrome: C2.* failed, as it said$' 'f[1, "web-chrome"] = cases("web-chrome", C2="fail")'
table "an expected skip of a case that is gone" 1 '^web-chrome: expected_skips.tsv names C7, which is no case$' 'skips += "web-chrome\tC7\t*\tgone\n"'
table "an expected skip of a platform that is not there" 1 '^expected_skips.tsv names linux-x46, which case_platforms.tsv does not$' 'skips += "linux-x46\tC1\t*\ta slip\n"'
table "no file" 3 '^linux-x64: no cases-linux-x64.json in the runs that count$' 'del f[1, "linux-x64"]'
table "no file, and a red elsewhere" 1 '^web-chrome: C1' 'del f[1, "linux-x64"]; f[1, "web-chrome"] = cases("web-chrome", C1="fail", C2="skip")'
table "no file at all" 3 '^web-chrome: no cases' 'f.clear()'
table "a platform nobody lists" 1 '^linux-arm64: case_platforms.tsv does not name it$' 'f[1, "linux-arm64"] = cases("linux-arm64")'

table "what a row for a whole case covered" 0 '^Skipped whole, web-chrome C2: 1 case: no such thing there$' ''
table "how many tests a row for a whole file covered" 0 '^Skipped whole, linux-x64 b_test.dart: 3 tests in floor, 5 tests in suite: not there$' 'skips += WHOLE; skipped("suite", 5); skipped("floor", 3)'
table "a row for a whole file that nobody counted" 3 '^linux-x64: nobody says how many tests of b_test.dart' 'skips += WHOLE'
table "one that covered no test" 1 '^linux-x64: b_test.dart: expected_skips.tsv skips it whole, and no test of it was skipped$' 'skips += WHOLE; skipped("suite", 0)'
table "one on trial" 0 '^On trial, web-safari: nobody says how many tests of b_test.dart' 'skips += WHOLE.replace("linux-x64", "web-safari")'
table "a skip of a file that no row names" 1 '^linux-x64: c_test.dart, [*]: 2 tests skipped in suite, and expected_skips.tsv does not say so$' 'skipped("suite", 2, file="c_test.dart")'
table "a count of another Build" 1 '^linux-x64: skips-suite.json of run 1 does not count: it is of Build 78' 'skips += WHOLE; skipped("suite", 5, build="78")'
table "a count that is no number" 1 '^linux-x64: skips-suite.json of run 1 does not count: ' 'skips += WHOLE; skipped("suite", "many")'
table "a count of a platform nobody lists" 1 '^linux-x46: case_platforms.tsv does not name it$' 'skipped("suite", 5, platform="linux-x46")'
table "a row for a whole file without a reason" 1 '^expected_skips.tsv, line 4: ' 'skips += "linux-x64\tb_test.dart\t*\t\n"'
table "a row twice" 1 '^expected_skips.tsv: web-chrome C2 is there twice' 'skips += "web-chrome\tC2\t*\tagain\n"'

table "two runs of a platform: the worst holds" 1 '^linux-x64: C1.* failed' 'f[2, "linux-x64"] = cases("linux-x64"); f[1, "linux-x64"] = cases("linux-x64", C1="fail")'
table "in either order" 1 '^linux-x64: C1.* failed' 'f[2, "linux-x64"] = cases("linux-x64", C1="fail")'

table "a red on trial is shown" 0 '^On trial, web-safari: C1.* failed' 'f[1, "web-safari"] = cases("web-safari", C1="fail")'
table "a trial with no file" 0 '^On trial, web-safari: no cases' 'del f[1, "web-safari"]'
table "a trial whose file is broken" 0 '^On trial, web-safari: cases-web-safari.json' 'f[1, "web-safari"] = "{"'

table "a file that is no JSON" 1 '^linux-x64: cases-linux-x64.json of run 1 does not count: ' 'f[1, "linux-x64"] = "{"'
table "an empty file" 1 '^linux-x64: cases-linux-x64.json of run 1 does not count: ' 'f[1, "linux-x64"] = ""'
table "another format" 1 'does not count: format 2' 'f[1, "linux-x64"]["format"] = 2'
table "the file of another platform" 1 'does not count: it is of web-chrome' 'f[1, "linux-x64"] = cases("web-chrome")'
table "the file of another Build" 1 'does not count: it is of Build 78' 'f[1, "linux-x64"]["build"] = "78"'
table "a file of other code" 1 'does not count: it is of the kit at bbb' 'f[1, "linux-x64"]["kit"] = "b" * 40'
table "a file of the same content" 0 '^linux-x64 +ok +ok +ok$' 'f[1, "linux-x64"]["kit"] = "d" * 40'
table "the file of another Build on trial" 0 '^On trial, web-safari: .* it is of Build 78' 'f[1, "web-safari"]["build"] = "78"'
table "a run that announced nothing" 1 'does not count: no case announced' 'f[1, "linux-x64"].update(announced=[], cases=[])'
table "a count in place of the names" 1 'does not count: ' 'f[1, "linux-x64"]["announced"] = 3'
table "a case nobody announced" 1 'does not count: C10 is not announced' 'f[1, "linux-x64"]["announced"].remove("C10")'
table "a case told twice" 1 'does not count: C1 is there twice' 'f[1, "linux-x64"]["cases"] += f[1, "linux-x64"]["cases"][:1]'
table "a result with another name" 1 'does not count: C1 is "ok"' 'f[1, "linux-x64"] = cases("linux-x64", C1="ok")'

table "a platform neither required nor on trial" 1 '^case_platforms.tsv, line 2: ' 'platforms = platforms.replace("required\tthe desktop", "optional\tthe desktop")'
table "a platform without a reason" 1 '^case_platforms.tsv, line 2: ' 'platforms = platforms.replace("\tthe desktop", "")'
table "a platform listed twice" 1 '^case_platforms.tsv: linux-x64 is there twice' 'platforms += "linux-x64\ttrial\tquiet\n"'
table "no platform that holds" 1 '^case_platforms.tsv requires no platform' 'platforms = platforms.replace("required", "trial")'
table "a skip without a reason" 1 '^expected_skips.tsv, line 4: ' 'skips += "linux-x64\tC1\t*\t\n"'
table "a skip of a part of a case" 1 '^expected_skips.tsv: linux-x64 C1: a case is skipped whole' 'skips += "linux-x64\tC1\thalf\tslow\n"'

if ((failures)); then echo "case_table_test: $failures failure(s)"; exit 1; fi
echo "case_table_test: ok"
