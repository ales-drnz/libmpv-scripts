#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
The files of seek_test: two minutes of noise as MP3 and FLAC, and the same
ones with what a seek must not trust.

Usage: seek_fixtures.py <dir>, with ffmpeg and ffprobe in PATH.
"""
import random
import struct
import subprocess
import sys
from pathlib import Path

D = Path(sys.argv[1])
SECONDS = 120


def ffmpeg(name, rate, channels, *codec):
    noise = f'anoisesrc=d={SECONDS}:c=pink:r={rate}:a=0.3:seed=1'
    subprocess.run(['ffmpeg', '-nostdin', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', noise,
                    '-ac', str(channels), *codec, str(D / name)], check=True)
    return (D / name).read_bytes()


def put(name, data):
    (D / name).write_bytes(data)


def mp3_files():
    lame = ['-c:a', 'libmp3lame']
    cbr = ffmpeg('cbr.mp3', 44100, 2, *lame, '-b:a', '128k', '-id3v2_version', '0')
    ffmpeg('cbr_48000.mp3', 48000, 2, *lame, '-b:a', '320k')
    ffmpeg('cbr_22050.mp3', 22050, 1, *lame, '-b:a', '64k')
    vbr = ffmpeg('vbr.mp3', 44100, 2, *lame, '-q:a', '2')
    other = ffmpeg('other.mp3', 44100, 2, *lame, '-b:a', '192k', '-id3v2_version', '0')
    noise = random.Random(1).randbytes(65536)
    half = len(cbr) // 2

    size = 20 << 20
    id3 = b'ID3\x04\0\0' + bytes(size >> s & 127 for s in (21, 14, 7, 0))
    # A frame of a private tag that fills it.
    body = b'PRIV' + bytes((size - 10) >> s & 127 for s in (21, 14, 7, 0)) + b'\0\0' + b'x\0'
    put('id3.mp3', id3 + body.ljust(size, b'\xff') + cbr)
    # Tags at the end that a cover makes large: an APEv2 one, with its header
    # and its footer, alone and before an ID3v1 one.
    def ape_part(flags, items):
        return b'APETAGEX' + struct.pack('<IIII', 2000, len(items) + 32, 1, flags) + bytes(8)
    items = struct.pack('<II', 300_000, 2) + b'Cover Art (Front)\0' + bytes(300_000)
    ape = ape_part(0xA0000000, items) + items + ape_part(0x80000000, items)
    put('ape.mp3', cbr + ape)
    put('ape_id3v1.mp3', cbr + ape + b'TAG' + bytes(125))
    put('ape_vbr.mp3', vbr + ape)
    put('cut.mp3', cbr[:half])
    # An Info tag on a file of variable bit rate, and one that lies on the
    # size of the file it is in.
    put('false_info.mp3', vbr.replace(b'Xing', b'Info', 1))
    put('false_info_other.mp3', cbr[:417] + other[626:])
    put('concat_same.mp3', cbr + cbr)
    put('concat_other.mp3', cbr + other)
    put('concat_short.mp3', cbr + cbr[:40000])
    put('junk.mp3', cbr[:half] + noise[:1000] + cbr[half:])
    put('no_info.mp3', cbr.replace(b'Info', b'\0\0\0\0', 1))
    put('damaged.mp3', cbr[:half] + noise + cbr[half + len(noise):])
    # Free bit rate: the index of the bit rate is 0 in every header.
    free = bytearray(cbr)
    at = 0
    while at + 4 <= len(free):
        padding = free[at + 2] >> 1 & 1
        free[at + 2] &= 0x0F
        at += 417 + padding
    put('free.mp3', bytes(free))


def with_table(flac, points):
    """The FLAC file with a SEEKTABLE after its STREAMINFO."""
    table = b''.join(struct.pack('>QQH', ts & (1 << 64) - 1, pos, 4096) for ts, pos in points)
    streaminfo = bytes([flac[4] & 0x7F]) + flac[5:42]
    last = flac[4] & 0x80
    return flac[:4] + streaminfo + bytes([last | 3]) + len(table).to_bytes(3, 'big') + table + flac[42:]


def flac_files():
    flac = ffmpeg('no_table.flac', 44100, 2, '-c:a', 'flac')
    out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'packet=pts,pos', '-of', 'csv=p=0',
                          str(D / 'no_table.flac')], check=True, capture_output=True, text=True).stdout
    frames = [tuple(int(v) for v in line.split(',')[:2]) for line in out.split()]
    # One frame fewer: what the parser skips at the end falls elsewhere.
    put('no_table_odd.flac', flac[:frames[-1][1]])
    first = frames[0][1]
    # A point every 10 s or so, as the flac command writes them.
    points = [(ts, pos - first) for ts, pos in frames[::108]]
    put('table.flac', with_table(flac, points))
    put('table_placeholders.flac', with_table(flac, points + [(-1, 0)] * 20))
    put('table_samples.flac', with_table(flac, [(ts + 4096, pos) for ts, pos in points]))
    put('table_places.flac', with_table(flac, [(ts, pos + 100) for ts, pos in points]))
    put('table_order.flac', with_table(flac, points[::-1]))
    put('table_start.flac', with_table(flac, points[:2]))
    put('table_empty.flac', with_table(flac, []))
    table = (D / 'table.flac').read_bytes()
    put('table_cut.flac', table[:len(table) // 2])


mp3_files()
flac_files()
