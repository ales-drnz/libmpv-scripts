#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""The native tests that a range of commits asks for, for prepush.sh.

They are the tests the range changes, and for every patch script it changes
the tests that changed in the same commit as that script before: a commit
with more than six tests is one about something else. A patch whose history
names no test, or a change to what every test stands on, asks for the whole
suite: ALL. Prints the names for run.sh, one a line, nothing when the range
changes no patch and no test. Checks runs the whole suite in any case.

Usage: select_tests.py <range> [working tree changes too: --dirty]
"""
import re
import subprocess
import sys

NATIVE = 'verify/tests/native/'
PATCHES = 'verify/tests/patches/'
# What all of them stand on.
BASE = re.compile(r'verify/tests/native/(slow_http\.py|mpv_test\.h|real_alloc\.h)$'
                  r'|scripts/shared/(_patches|_versions|_audio_only|_helpers)\.sh$')
# The two files a new test adds lines to.
CASE = re.compile(r'\s*"(?:lib|unit|tsan|audiotrack|tizen|ohos) (\w+) |\s*"(\w+_test)(?: \{\w+\})+"')


def git(*args):
    return subprocess.run(['git', *args], check=True, text=True, stdout=subprocess.PIPE).stdout


def test_of(path):
    """The name run.sh knows the test of a file by, or None."""
    if path.startswith(NATIVE) and path.endswith('_test.c'):
        return path[len(NATIVE):-2]
    if path.startswith(PATCHES) and path.endswith('_patch_test.sh'):
        return path[len(PATCHES):-3]
    return None


def lines_of(base, path):
    """The lines of a file that changed since base, comments left out."""
    lines = git('diff', '--unified=0', base, '--', path).splitlines()
    return [line for line in lines if line[:1] in '+-' and line[:3] not in ('+++', '---')
            and line[1:].strip() and not line[1:].strip().startswith('#')]


def main():
    span = sys.argv[1].replace('...', '..')
    changed = set(git('diff', '--name-only', '--no-renames', span).split())
    # What the lines of run.sh and fixtures.sh are compared with.
    base = span.split('..')[0] if '--dirty' in sys.argv else span
    if '--dirty' in sys.argv:
        changed |= set(git('diff', '--name-only', '--no-renames', 'HEAD').split())
        changed |= set(git('ls-files', '--others', '--exclude-standard').split())
    listed = {line.split()[0] for line in
              subprocess.run(['bash', NATIVE + 'run.sh', '--list'], check=True, text=True,
                             stdout=subprocess.PIPE).stdout.splitlines()}
    picked = {test_of(path) for path in changed} & listed
    # A case of run.sh changes its own test, and a fixture that is added none.
    if NATIVE + 'run.sh' in changed:
        cases = [CASE.match(line[1:]) for line in lines_of(base, NATIVE + 'run.sh')]
        if all(cases):
            picked |= {case[1] or case[2] for case in cases} & listed
            changed.discard(NATIVE + 'run.sh')
    if NATIVE + 'fixtures.sh' in changed:
        if all(line[0] == '+' for line in lines_of(base, NATIVE + 'fixtures.sh')):
            changed.discard(NATIVE + 'fixtures.sh')
    # The helpers of the tests: a file there that is no test of its own.
    for path in sorted(changed):
        helper = path.startswith((NATIVE, PATCHES)) and test_of(path) is None and not path.endswith(
            ('.md', 'select_tests.py', '.supp'))
        if BASE.search(path) or helper:
            print(f'{path} changed: the whole suite', file=sys.stderr)
            print('ALL')
            return
    for patch in sorted(p for p in changed if p.startswith('patches/')):
        near = set()
        for commit in git('log', '--format=%H', '--', patch).split():
            tests = {test_of(path) for path in
                     git('show', '--format=', '--name-only', '--no-renames', commit).split()} & listed
            if 0 < len(tests) <= 6:
                near |= tests
        if not near:
            print(f'no test goes with {patch}: the whole suite', file=sys.stderr)
            print('ALL')
            return
        picked |= near
    print('\n'.join(sorted(picked)), end='\n' if picked else '')


main()
