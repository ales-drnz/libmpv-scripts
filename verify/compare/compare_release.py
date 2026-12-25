#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""What a libmpv can do, beside the release before it, on the machine it runs on.

  compare_release.py jobs <kit/test/fixtures> <manifest.json> <dir>
      the files and the filter graphs to play, as <dir>/jobs.tsv, with the
      files they need: every fixture, and every filter of the manifest.
  compare_release.py dump <library> <dir> <out.tsv>
      loads the library and writes one line for each thing it can do: the
      lists of properties, commands, protocols, demuxers and decoders, every
      option with its type, default, range and choices, and for each job the
      way it ended, the bytes and the hash of the samples. dump_android.c
      writes the same lines on Android.
  compare_release.py compare <old.tsv> <new.tsv> [expected_changes.txt]
      fails when something of the old one is gone or different in the new one,
      when a filter plays nothing, or when HTTPS does and
      played in the old release. What is new is listed and is no failure.

  compare_release.py inventory <dump.tsv> <inventory.txt>
      keeps what the library has (the lists and the options, one entry a line),
      without its version and its samples: inventory/linux.txt in the repository.
  compare_release.py check <inventory.txt> <new.tsv>
      fails when the library has more or less than the inventory says. A meant
      change goes in the inventory, so the commit that makes it shows it.

A change that is meant goes in expected_changes.txt with its release and its
reason: a line there covers that one release.
"""
import ctypes as C
import fnmatch
import hashlib
import json
import math
import os
import shutil
import struct
import sys
import tempfile
import wave

MEDIA = ('.flac .mp3 .m4a .ogg .opus .wav .aac .ac3 .eac3 .dts .wma .ape .wv .mka .mkv .webm '
         '.aiff .aif .tta .mpc .dsf .dff .caf .thd .mp4 .spx .alac .mp2').split()
LISTS = ('property-list', 'command-list', 'options', 'decoder-list', 'demuxer-lavf-list', 'protocol-list')
FACETS = ('type', 'default-value', 'min', 'max', 'choices')
HTTPS = 'https://raw.githubusercontent.com/ales-drnz/mpv_audio_kit/main/test/fixtures/sine_5s.flac'
# The filters that play nothing, or without an end, with their defaults alone.
# Paths are relative to the directory of the jobs: a drive letter would need
# escapes.
GRAPHS = {
    'adecorrelate': 'adecorrelate=seed=1',
    'aeval': 'aeval=exprs=val(0)*0.5',
    'afir': 'amovie=short.wav[ir];[in][ir]afir',
    'amix': 'amix=inputs=1',
    'amovie': 'amovie=short.wav,apad=whole_len=48000[b];[in][b]amix=inputs=2',
    'apad': 'apad=pad_dur=0.5',
    'arnndn': 'arnndn=m=model.rnnn',
    'asplit': 'asplit=1',
    'channelmap': 'channelmap=map=0',
    'chorus': 'chorus=0.7:0.9:55:0.4:0.25:2',
    'headphone': 'amovie=short.wav,asplit[l][r];[in][l][r]headphone=map=FL|FR',
    'pan': 'pan=stereo|c0=c0|c1=0.5*c0',
}


# One second for the filters. Not `length=1` on a longer file: mpv does not wake
# its core for an end before the buffer of the output is full, and with a slow
# filter on a busy machine the file then never starts, in every release.
def one_second(path):
    with wave.open(path, 'wb') as f:
        f.setparams((2, 2, 48000, 0, 'NONE', ''))
        for i in range(48000):
            t = 2 * math.pi * i / 48000
            f.writeframes(struct.pack('<hh', round(12000 * math.sin(440 * t)),
                                      round(9000 * math.sin(660 * t) + 3000 * math.sin(5000 * t))))


def jobs(fixtures, manifest, out):
    os.makedirs(out, exist_ok=True)
    lines = []
    for root, _, names in os.walk(fixtures):
        for name in names:
            path = os.path.join(root, name)
            if os.path.splitext(name)[1].lower() in MEDIA:
                key = os.path.relpath(path, fixtures).replace(os.sep, '/')
                flat = key.replace('/', '__')
                shutil.copyfile(path, os.path.join(out, flat))
                lines.append(f'file {key}\t{flat}\t\t')
    if len(lines) < 40:
        sys.exit(f'only {len(lines)} fixtures in {fixtures}')
    shutil.copyfile(os.path.join(fixtures, 'sine_50ms.wav'), os.path.join(out, 'short.wav'))
    shutil.copyfile(os.path.join(fixtures, 'arnndn_model.rnnn'), os.path.join(out, 'model.rnnn'))
    src = 'sine_stereo_48k_5s.flac'
    one_second(os.path.join(out, 'second.wav'))
    with open(manifest, encoding='utf8') as f:
        filters = json.load(f)['audioFilters']
    for name in filters:
        lines.append(f'filter {name}\tsecond.wav\tlavfi=[{GRAPHS.get(name, name)}]\t')
    for name, opt in (('speed', 'speed=1.5'), ('pitch', 'pitch=1.2'), ('gain', 'volume=50'), ('start', 'start=2')):
        lines.append(f'play {name}\t{src}\t\t{opt}')
    lines.append(f'https\t{HTTPS}\t\t')
    with open(os.path.join(out, 'jobs.tsv'), 'w', encoding='utf8', newline='\n') as f:
        f.write('\n'.join(sorted(lines)) + '\n')
    print(f'{len(lines)} jobs, {len(filters)} filters')


class Event(C.Structure):
    _fields_ = [('id', C.c_int), ('error', C.c_int), ('userdata', C.c_uint64), ('data', C.c_void_p)]


class EndFile(C.Structure):
    _fields_ = [('reason', C.c_int), ('error', C.c_int)]


class Mpv:
    def __init__(self, library):
        self.lib = lib = C.CDLL(library)
        handle, text = C.c_void_p, C.c_char_p
        lib.mpv_create.restype = handle
        lib.mpv_initialize.argtypes = [handle]
        lib.mpv_set_option_string.argtypes = [handle, text, text]
        lib.mpv_get_property_string.argtypes = [handle, text]
        lib.mpv_get_property_string.restype = handle
        lib.mpv_free.argtypes = [handle]
        lib.mpv_command.argtypes = [handle, C.POINTER(text)]
        lib.mpv_wait_event.argtypes = [handle, C.c_double]
        lib.mpv_wait_event.restype = C.POINTER(Event)
        lib.mpv_terminate_destroy.argtypes = [handle]

    def open(self, options):
        h = self.lib.mpv_create()
        for name, value in [('config', 'no'), ('vid', 'no'), ('idle', 'yes'), *options]:
            if self.lib.mpv_set_option_string(h, name.encode(), value.encode()) < 0:
                self.lib.mpv_terminate_destroy(h)
                return None
        if self.lib.mpv_initialize(h) < 0:
            sys.exit('mpv_initialize failed')
        return h

    def get(self, h, name):
        p = self.lib.mpv_get_property_string(h, name.encode())
        if not p:
            return ''
        value = C.string_at(p).decode('utf8', 'replace')
        self.lib.mpv_free(p)
        return value

    def play(self, path, af, option):
        pcm = os.path.join(tempfile.gettempdir(), f'compare-{os.getpid()}.pcm')
        options = [('ao', 'pcm'), ('ao-pcm-file', pcm), ('ao-pcm-waveheader', 'no'), ('audio-format', 's16')]
        options += [('af', af)] if af else []
        options += [tuple(option.split('=', 1))] if option else []
        h = self.open(options)
        if h is None:
            return 'refused 0 -'
        self.lib.mpv_command(h, (C.c_char_p * 3)(b'loadfile', path.encode(), None))
        end = 'timeout'
        while True:
            event = self.lib.mpv_wait_event(h, 60).contents
            if event.id == 0:
                break
            if event.id == 7:
                data = C.cast(event.data, C.POINTER(EndFile)).contents
                end = f'end:{data.reason}:{data.error}'
                break
        self.lib.mpv_terminate_destroy(h)
        samples = b''
        if os.path.exists(pcm):
            with open(pcm, 'rb') as f:
                samples = f.read()
            os.remove(pcm)
        return f'{end} {len(samples)} {hashlib.sha256(samples).hexdigest()[:16]}'


def dump(library, where, out):
    out = os.path.abspath(out)
    library = os.path.abspath(library)
    # mpv takes its working directory from PWD, which chdir leaves behind.
    os.chdir(where)
    os.environ['PWD'] = os.getcwd()
    mpv = Mpv(library)
    lines = []
    h = mpv.open([('ao', 'null')])
    lines.append(('version', mpv.get(h, 'mpv-version')))
    for name in LISTS:
        lines.append((f'list {name}', mpv.get(h, name)))
    for name in mpv.get(h, 'options').split(','):
        lines.append((f'option {name}', ' | '.join(mpv.get(h, f'option-info/{name}/{f}') for f in FACETS)))
    mpv.lib.mpv_terminate_destroy(h)
    with open('jobs.tsv', encoding='utf8') as f:
        for line in f:
            key, path, af, option = line.rstrip('\n').split('\t')
            result = mpv.play(path, af, option)
            for _ in range(3 if key == 'https' else 0):
                if result.split()[1] != '0':
                    break
                result = mpv.play(path, af, option)
            lines.append((key, result))
    with open(out, 'w', encoding='utf8', newline='\n') as f:
        for key, value in lines:
            value = value.replace('\n', ' ').replace('\t', ' ')
            f.write(f'{key}\t{value}\n')
    print(f'{lines[0][1]}: {len(lines)} lines')
    # The threads of a player that just closed may still hold the library.
    sys.stdout.flush()
    os._exit(0)


def read(path):
    with open(path, encoding='utf8') as f:
        return dict(line.rstrip('\n').split('\t', 1) for line in f)


def expected_changes(path, release):
    globs = []
    if path:
        with open(path, encoding='utf8') as f:
            for line in f:
                fields = line.split('#')[0].split(None, 1)
                if len(fields) == 2 and fields[0] == release:
                    globs.append(fields[1].strip())
    return globs


def compare(old, new, expected=None):
    a, b = read(old), read(new)
    release = b.get('version', '').rpartition('+')[2]
    globs = expected_changes(expected, release)
    bad, meant, added = [], [], []

    def report(key, what):
        (meant if any(fnmatch.fnmatchcase(key, g) for g in globs) else bad).append(f'{key}: {what}')

    # The published release opened that address when it came out: where it does
    # not either, this machine has no network (Android 16 in a container).
    offline = a.get('https', '').split()[1:2] == ['0']
    for key, was in a.items():
        now = b.get(key)
        if key == 'version' or (key == 'https' and offline):
            continue
        if now is None:
            report(key, 'gone')
        elif key.startswith('list '):
            gone = sorted(set(was.split(',')) - set(now.split(',')))
            added += [f'{key}: {x}' for x in sorted(set(now.split(',')) - set(was.split(',')))]
            if gone:
                report(key, 'without ' + ', '.join(gone))
        elif was != now:
            report(key, f'was {was[:200]}, is {now[:200]}')
    added += [key for key in b if key not in a]
    filters = [key for key in b if key.startswith('filter ')]
    if offline:
        print('::warning::HTTPS not compared: neither release reaches the network here')
    for key in filters + ([] if offline else ['https']):
        if b.get(key, 'missing 0 -').split()[1] == '0':
            report(key, f'plays nothing ({b.get(key, "missing")})')
    if len(filters) < 91 or len(a) < 600:
        bad.insert(0, f'the dumps are too short to compare: {len(a)} and {len(b)} lines, {len(filters)} filters')
    print(f'{a.get("version")} beside {b.get("version")}: {len(a)} lines, {len(filters)} filters')
    for title, rows in (('New', added), ('Meant (expected_changes.txt)', meant), ('LOST OR DIFFERENT', bad)):
        if rows:
            print(f'{title}: {len(rows)}')
            print('\n'.join('  ' + r for r in rows[:200]))
    print('FAIL' if bad else 'OK: nothing is gone')
    return 1 if bad else 0


def entries(rows):
    out = set()
    for key, value in rows.items():
        if key.startswith('list '):
            out |= {f'{key}: {x}' for x in value.split(',')}
        elif key.startswith('option '):
            out.add(f'{key}: {value}')
    return out


def inventory(source, out):
    with open(out, 'w', encoding='utf8', newline='\n') as f:
        f.write('\n'.join(sorted(entries(read(source)))) + '\n')


def check(known, new):
    with open(known, encoding='utf8') as f:
        was = set(f.read().splitlines())
    now = entries(read(new))
    if len(was) < 1000:
        sys.exit(f'FAIL: only {len(was)} entries in {known}')
    for title, rows in (('Not in the library', was - now), ('Not in the inventory', now - was)):
        if rows:
            print(f'{title}: {len(rows)}')
            print('\n'.join('  ' + r[:300] for r in sorted(rows)[:200]))
    if was != now:
        print(f'FAIL: {known} is not what the library has. If the change is meant, write it with '
              '"compare_release.py inventory" and commit it')
        return 1
    print(f'OK: the {len(was)} entries of the inventory')
    return 0


if __name__ == '__main__':
    commands = {'jobs': (jobs, (3,)), 'dump': (dump, (3,)), 'compare': (compare, (2, 3)),
                'inventory': (inventory, (2,)), 'check': (check, (2,))}
    name, args = (sys.argv[1] if len(sys.argv) > 1 else ''), sys.argv[2:]
    if name not in commands or len(args) not in commands[name][1]:
        sys.exit(__doc__)
    sys.exit(commands[name][0](*args))
