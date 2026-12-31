#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""The cases of mpv_audio_kit by platform, and what holds back a release.

  case_table.py <case_platforms.tsv> <expected_skips.tsv> <folder>
      <Build run id> <kit commit> [<kit commit with the same content> ...]

The two lists are the ones of test/ in the kit. The folder has one folder for
each run, with the cases-<platform>.json and skips-<part>.json that its jobs
left. release_gate.sh calls this.

  case_platforms.tsv    <platform> <required or trial> <why>
  expected_skips.tsv    <platform> <file or case> <test name or *> <why>
  cases-<platform>.json {"format": 1, "platform", "libmpv", "kit", "build",
                         "announced": [<id>, ...],
                         "cases": [{"id", "name", "result", "why", "ms"}]}
  skips-<part>.json     {"format": 1, "platform", "part", "kit", "build",
                         "skips": [{"file", "test", "count"}]}

The columns have a tab between them, and a line with # is a comment. A name
with a dot in expected_skips.tsv is a test file, not a case: the CI of the
kit judges its tests one by one, and each job that runs test files says how
many a row covered. A row for a whole file, with *, is printed with that
number: a new skip cannot hide behind it.

Every platform tells every case. It says no to a case that failed, that was
announced and never ended, that one platform does not know and another does,
to a skip that is not in the list and to one in the list that ran, and to a
row for a whole file that covered nothing or that nobody counted. A platform
on trial is in the table with its reason and holds nothing back.

Exit 0, 1 for a no, 3 when all that is missing are files of the jobs.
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
    """{(platform, file or case, test or *): why}"""
    skips = {}
    for _, (platform, what, test, why) in lines(path, 4):
        if '.' not in what and test != '*':
            raise ValueError(f'{path.name}: {platform} {what}: a case is skipped whole, with *')
        if (platform, what, test) in skips:
            raise ValueError(f'{path.name}: {platform} {what} is there twice')
        skips[platform, what, test] = why
    return skips


def check_release(told, build, kits):
    if told['format'] != 1:
        raise ValueError(f"format {told['format']}")
    if str(told['build']) != build:
        raise ValueError(f"it is of Build {told['build']}")
    if told['kit'] not in kits:
        raise ValueError(f"it is of the kit at {told['kit']}")


def read_counts(path, build, kits):
    """The platform of a skips-<part>.json, None when it does not say it,
    {(file, test): (count, part)}, and why the file does not count, if so."""
    platform = None
    try:
        told = json.loads(path.read_text())
        platform = str(told['platform'])
        check_release(told, build, kits)
        return platform, {(one['file'], one['test']): (int(one['count']), told['part']) for one in told['skips']}, None
    except (ValueError, KeyError, TypeError) as error:
        return platform, {}, f'{path.name} of run {path.parent.name} does not count: {error}'


def read_cases(path, platform, build, kits):
    """{id: (result, name, why)} of a file, ValueError when it is not in the
    form or not of this release."""
    try:
        told = json.loads(path.read_text())
        if told['platform'] != platform:
            raise ValueError(f"it is of {told['platform']}")
        check_release(told, build, kits)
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


def whole_files(platforms, skips, counts, wrong, uncounted):
    """The lines on the rows for a whole file; puts what is wrong with the
    counts in wrong, and the rows that nobody counted in uncounted."""
    for platform, what, test in sorted(set(counts) - set(skips)):
        told = {part: count for part, count in counts[platform, what, test].items() if count}
        if told:
            wrong[platform].append(f'{what}, {test}: {tests(told)}, and expected_skips.tsv does not say so')
    for (platform, what, test), why in skips.items():
        if '.' not in what or test != '*' or platform not in platforms:
            continue
        told = counts.get((platform, what, test))
        if told is None:
            uncounted[platform].append(f'nobody says how many tests of {what} expected_skips.tsv skips')
        elif not any(told.values()):
            wrong[platform].append(f'{what}: expected_skips.tsv skips it whole, and no test of it was skipped')
        else:
            yield f'Skipped whole, {platform} {what}: {tests(told, "")}: {why}'


def tests(told, skipped=' skipped'):
    return ', '.join(f'{count} tests{skipped} in {part}' for part, count in sorted(told.items()))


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
    # {(platform, file, test): {part: count}}. Two runs may have a part: the
    # larger count holds.
    counts = {}
    for path in sorted(Path(folder).glob('*/skips-*.json')):
        platform, counted, error = read_counts(path, build, kits)
        if platform is None:
            general.append(error)
        elif platform not in platforms:
            general.append(f'{platform}: case_platforms.tsv does not name it')
        elif error:
            wrong[platform].append(error)
        for (what, test), (count, part) in counted.items() if platform in platforms else ():
            told = counts.setdefault((platform, what, test), {})
            told[part] = max(count, told.get(part, 0))
    for platform in sorted({platform for platform, _, _ in skips} - set(platforms)):
        general.append(f'expected_skips.tsv names {platform}, which case_platforms.tsv does not')

    every = sorted(names, key=natural)
    rows, covered = [['platform', *every, '']], []
    for platform, (kind, why) in platforms.items():
        cases = table.get(platform)
        if cases:
            row = []
            for id in every:
                cell, what = judge(cases.get(id), (platform, id, '*') in skips)
                row.append(cell)
                if cell == '-':
                    covered.append(f"Skipped whole, {platform} {id}: 1 case: {skips[platform, id, '*']}")
                if what:
                    wrong[platform].append(f'{id}, {names[id]}: {what}')
            wrong[platform] += [f'expected_skips.tsv names {id}, which is no case'
                                for on, id, _ in sorted(skips) if on == platform and '.' not in id and id not in names]
        else:
            row = ['none' if cases is None else '?'] * len(every)
        rows.append([platform, *row, f'trial: {why}' if kind == 'trial' else ''])

    widths = [max(len(row[column]) for row in rows) for column in range(len(every) + 1)]
    for row in rows:
        print('  '.join([cell.ljust(width) for cell, width in zip(row, widths)] + row[len(widths):]).rstrip())

    uncounted = {platform: [] for platform in platforms}
    covered += whole_files(platforms, skips, counts, wrong, uncounted)
    for line in covered:
        print(line)

    no, late = general, []
    for platform, (kind, _) in platforms.items():
        absent = [f'no cases-{platform}.json in the runs that count'] if platform not in table else []
        absent += uncounted[platform]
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
