#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""Prints the C string literals of the patches, one a line, with their place.

They are the names a patch can put in a library: the comments of the C code
and of the Python around it are left out.

Usage: patch_literals.py <file or folder>...
"""
import io
import re
import sys
import tokenize
from pathlib import Path

C = re.compile(r'//[^\n]*|/\*.*?\*/|"((?:[^"\\\n]|\\.)*)"|\'(?:[^\'\\\n]|\\.)*\'', re.S)


def literals(text):
    for found in C.finditer(text):
        if found[1]:
            yield text.count('\n', 0, found.start()), found[1]


for root in map(Path, sys.argv[1:]):
    for path in sorted(root.rglob('*')) if root.is_dir() else [root]:
        if path.suffix in ('.c', '.h', '.m', '.mm', '.cpp'):
            for line, text in literals(path.read_text()):
                print(f'{path}:{line + 1}: {text}')
        elif path.suffix == '.py':
            for token in tokenize.generate_tokens(io.StringIO(path.read_text()).readline):
                # The C code of a patch is in the strings of its script, and
                # FSTRING_MIDDLE is the text of an f-string.
                if token.type == tokenize.STRING or tokenize.tok_name[token.type] == 'FSTRING_MIDDLE':
                    for line, text in literals(re.sub(r'^\w*("""|\'\'\'|\')|("""|\'\'\'|\')$', '', token.string)):
                        print(f'{path}:{token.start[0] + line}: {text}')
