#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""The test files a device job of Check mpv_audio_kit has not run.

A device job is green with a file that never started (an install that never
ended, an app that never attached): its summary says infra for an emulator,
launch-timeout for the simulator. A job whose logs are not there says
nothing of its files, so its artifact is in the list too: the download of
the logs goes on after an error, and an upload can fail.

Prints one line each, nothing when every file started its tests.

Usage:
    python3 device_files.py <logs dir> <job>=<result> [...]
"""
import re
import sys
from pathlib import Path

# The artifacts of each job: its matrix, which device_files_test.sh compares.
ARTIFACTS = {
    'android-emu': ['android-emu-24', 'android-emu-29', 'android-emu-34',
                    'android-emu-36-tv', 'android-emu-34-wear'],
    # The number of the Build run ends the name.
    'ios-integration': ['ios-integration-1-*', 'ios-integration-2-*',
                        'ios-integration-3-*'],
}


def missing(logs, job):
    for name in ARTIFACTS[job]:
        found = sorted(logs.glob(name))
        lines = [line for d in found for f in sorted(d.glob('summary*.txt'))
                 for line in f.read_text(errors='replace').splitlines()
                 if line.strip()]
        if not lines:
            yield f'{name.removesuffix("-*")}: no summary in its logs'
        for line in lines:
            m = re.match(r'(?:--- )?(\S+?):? (infra|launch-timeout)\s*$', line)
            if m:
                yield f'{found[0].name}: {m.group(1)}'


if __name__ == '__main__':
    for arg in sys.argv[2:]:
        job, result = arg.split('=')
        if result != 'skipped':
            for line in missing(Path(sys.argv[1]), job):
                print(line)
