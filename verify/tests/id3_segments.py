#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""The segments of an HLS playlist of raw audio, each with the ID3 tag that
gives its time (com.apple.streaming.transportStreamTimestamp, RFC 8216 3.4),
from 1.4 s on as the MPEG-TS muxer of FFmpeg.

Usage: id3_segments.py <list.m3u8> <prefix>   writes <prefix>.m3u8, <prefix><n>.aac
"""
import sys
from pathlib import Path

OWNER = b'com.apple.streaming.transportStreamTimestamp\0'

source, prefix = Path(sys.argv[1]), Path(sys.argv[2])
at, n, lines = 1.4, 0, []
for line in source.read_text().splitlines():
    if line.startswith('#EXTINF:'):
        duration = float(line[8:].split(',')[0])
    elif line and not line.startswith('#'):
        body = OWNER + round(at * 90000).to_bytes(8, 'big')
        frame = b'PRIV' + len(body).to_bytes(4, 'big') + b'\0\0' + body
        tag = b'ID3\x04\0\0' + bytes((0, 0, 0, len(frame))) + frame
        name = f'{prefix.name}{n}.aac'
        prefix.with_name(name).write_bytes(tag + (source.parent / line).read_bytes())
        line, at, n = name, at + duration, n + 1
    lines.append(line)
prefix.with_suffix('.m3u8').write_text('\n'.join(lines) + '\n')
