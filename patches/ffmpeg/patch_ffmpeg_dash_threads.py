#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
DASH manifests read by several threads at once (FFmpeg 9.0.3).

dashdec.c calls xmlCleanupParser() after every manifest. It frees what
libxml2 holds for the whole process, for a program that is done with it, and
libxml2 says that it is not thread-safe. Two players, or one that opens the
next entry ahead, parse in threads of their own: one of them found its
encodings or its mutexes gone, and the process crashed.

How much there is to lose depends on the version. An old one, such as 2.9,
frees the encoding handlers, which every parser looks up. 2.15.4, the one of
the release, allocates nothing for the whole process as it starts, but the
call still destroys its mutexes and the key of the state of each thread, with
no lock, and lets the next parser set them up again.

The call is gone. The document is freed as before; what libxml2 holds for
the process is allocated once, and does not grow. FFmpeg 9dec80d removes the
same line: drop this patch when the pinned FFmpeg has it.

Usage:
    python3 patch_ffmpeg_dash_threads.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_DASH_THREADS_V1'


def apply(p):
    p.edits('libavformat/dashdec.c', [(
        '        xmlFreeDoc(doc);\n'
        '        xmlCleanupParser();\n',
        '        xmlFreeDoc(doc); /* ' + MARKER + ': the parser is of the process */\n',
    )])


anchor.main(apply, 'patch_ffmpeg_dash_threads', marker=MARKER)
