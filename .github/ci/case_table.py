#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""The cases of mpv_audio_kit by platform, and what holds back a release.

  case_table.py <case_platforms.tsv> <expected_skips.tsv> <folder>
      <Build run id> <kit commit> [<kit commit with the same content> ...]

The two lists are the ones of test/ in the kit. The folder has one folder for
each run, with the cases-<platform>.json that its jobs left. release_gate.sh
calls this.

  case_platforms.tsv    <platform> <required or trial> <why>
  expected_skips.tsv    <platform> <file or case> <test name or *> <why>
  cases-<platform>.json {"format": 1, "platform", "libmpv", "kit", "build",
                         "announced": [<id>, ...],
                         "cases": [{"id", "name", "result", "why", "ms"}]}

The columns have a tab between them, and a line with # is a comment. A name
with a dot in expected_skips.tsv is a test file: the CI of the kit judges it.

Every platform tells every case. It says no to a case that failed, that was
announced and never ended, that one platform does not know and another does,
to a skip that is not in the list and to one in the list that ran. A platform
on trial is in the table with its reason and holds nothing back.

Exit 0, 1 for a no, 3 when all that is missing are files of platforms.
"""
import json
import re
import sys
from pathlib import Path

# From the best to the worst: a platform that two runs tried has the worst.
RESULTS = ('pass', 'skip', 'never', 'fail')


def lines(path, columns):
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not line.strip() or line.startswith('#'):
            continue
        fields = [field.strip() for field in line.split('\t')]
        if len(fields) != columns or not all(fields):
            raise ValueError(f'{path.name}, line {number}: not {columns} columns with a tab between them')
        yield number, fields


def read_platforms(path):
    platforms = {}
    for number, (platform, kind, why) in lines(path, 3):
        if kind not in ('required', 'trial'):
            raise ValueError(f'{path.name}, line {number}: {kind} is neither required nor trial')
        if platform in platforms:
            raise ValueError(f'{path.name}: {platform} is there twice')
        platforms[platform] = kind, why
    if not any(kind == 'required' for kind, _ in platforms.values()):
        raise ValueError(f'{path.name} requires no platform')
    return platforms


def read_skips(path):
    skips = set()
    for _, (platform, what, test, _) in lines(path, 4):
        if '.' in what:
            continue
        if test != '*':
            raise ValueError(f'{path.name}: {platform} {what}: a case is skipped whole, with *')
        skips.add((platform, what))
    return skips


def read_cases(path, platform, build, kits):
    """{id: (result, name, why)} of a file, ValueError when it is not in the
    form or not of this release."""
    try:
        told = json.loads(path.read_text())
        if told['format'] != 1:
            raise ValueError(f"format {told['format']}")
        if told['platform'] != platform:
            raise ValueError(f"it is of {told['platform']}")
        if str(told['build']) != build:
            raise ValueError(f"it is of Build {told['build']}")
        if told['kit'] not in kits:
            raise ValueError(f"it is of the kit at {told['kit']}")
        if not told['announced']:
            raise ValueError('no case announced')
        cases = {id: ('never', '', '') for id in told['announced']}
        ended = set()
        for case in told['cases']:
            id, result = case['id'], case['result']
            if id not in cases:
                raise ValueError(f'{id} is not announced')
            if id in ended:
                raise ValueError(f'{id} is there twice')
            if result not in ('pass', 'fail', 'skip'):
                raise ValueError(f'{id} is "{result}"')
            ended.add(id)
            cases[id] = result, case['name'], case['why']
        return cases
    except (ValueError, KeyError, TypeError) as error:
        raise ValueError(f'{path.name} of run {path.parent.name} does not count: {error}') from None


def natural(id):
    return [int(part) if part.isdigit() else part for part in re.split(r'(\d+)', id)]


def judge(case, expected):
    """The cell of a case, None for one that its platform does not know, and
    what is wrong with it, if anything."""
    if case is None:
        return 'NEVER', 'not announced, and other platforms have it'
    result, _, why = case
    if result == 'fail':
        return 'FAIL', f'failed, {why}'
    if result == 'never':
        return 'NEVER', 'announced, and it never ended'
    if result == 'skip':
        return ('-', None) if expected else ('SKIP', f'skipped, and expected_skips.tsv does not say so: {why}')
    return ('RAN', 'expected_skips.tsv says that it is skipped, and it ran') if expected else ('ok', None)


def main(platforms_file, skips_file, folder, build, *kits):
    platforms, skips = read_platforms(Path(platforms_file)), read_skips(Path(skips_file))
    # What is wrong with each platform, and with none in particular.
    wrong = {platform: [] for platform in platforms}
    general, table, names = [], {}, {}
    for path in sorted(Path(folder).glob('*/cases-*.json')):
        platform = path.stem.removeprefix('cases-')
        if platform not in platforms:
            general.append(f'{platform}: case_platforms.tsv does not name it')
            continue
        merged = table.setdefault(platform, {})
        try:
            cases = read_cases(path, platform, build, kits)
        except ValueError as error:
            wrong[platform].append(str(error))
            continue
        for id, case in cases.items():
            merged[id] = max(merged.get(id, case), case, key=lambda one: RESULTS.index(one[0]))
            names[id] = names.get(id) or case[1]
    for platform in sorted({platform for platform, _ in skips} - set(platforms)):
        general.append(f'expected_skips.tsv names {platform}, which case_platforms.tsv does not')

    every = sorted(names, key=natural)
    rows = [['platform', *every, '']]
    for platform, (kind, why) in platforms.items():
        cases = table.get(platform)
        if cases:
            row = []
            for id in every:
                cell, what = judge(cases.get(id), (platform, id) in skips)
                row.append(cell)
                if what:
                    wrong[platform].append(f'{id}, {names[id]}: {what}')
            wrong[platform] += [f'expected_skips.tsv names {id}, which is no case'
                                for on, id in sorted(skips) if on == platform and id not in names]
        else:
            row = ['none' if cases is None else '?'] * len(every)
        rows.append([platform, *row, f'trial: {why}' if kind == 'trial' else ''])

    widths = [max(len(row[column]) for row in rows) for column in range(len(every) + 1)]
    for row in rows:
        print('  '.join([cell.ljust(width) for cell, width in zip(row, widths)] + row[len(widths):]).rstrip())

    no, late = general, []
    for platform, (kind, _) in platforms.items():
        absent = [f'no cases-{platform}.json in the runs that count'] if platform not in table else []
        if kind == 'trial':
            for line in absent + wrong[platform]:
                print(f'On trial, {platform}: {line}')
        else:
            late += [f'{platform}: {line}' for line in absent]
            no += [f'{platform}: {line}' for line in wrong[platform]]
    sys.stdout.flush()
    for line in no + late:
        print(line, file=sys.stderr)
    return 1 if no else 3 if late else 0


if __name__ == '__main__':
    if len(sys.argv) < 6:
        sys.exit(__doc__)
    try:
        sys.exit(main(*sys.argv[1:]))
    except ValueError as error:
        sys.exit(str(error))
