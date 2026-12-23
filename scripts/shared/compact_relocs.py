#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Make a stripped library compress better, in place, at the same size.

GNU ld stores the value of every RELATIVE relocation twice: in the entry's addend
and in the word it patches. With RELA the loader reads only the addend, so the word
is cleared (lld and aarch64 --no-apply-dynamic-relocs do the same). The RELATIVE
entries are then ordered by addend: their order has no meaning, and the first
DT_RELACOUNT entries stay the RELATIVE ones.

Usage:
    python3 compact_relocs.py <elf64-rela.so>
"""
import struct
import sys

path = sys.argv[1]
b = bytearray(open(path, 'rb').read())
if b[:6] != b'\x7fELF\x02\x01':
    sys.exit(f'{path}: not a little-endian ELF64')
relative = {62: 8, 183: 1027}[struct.unpack_from('<H', b, 18)[0]]
phoff, shoff = struct.unpack_from('<QQ', b, 32)
phsize, phnum, shsize, shnum = struct.unpack_from('<HHHH', b, 54)
loads = []
for i in range(phnum):
    kind, _, off, va, _, size = struct.unpack_from('<IIQQQQ', b, phoff + i * phsize)
    if kind == 1:
        loads.append((va, off, size))
cleared = 0
for i in range(shnum):
    _, kind, flags, _, off, size = struct.unpack_from('<IIQQQQ', b, shoff + i * shsize)
    if kind != 4 or flags & 0x40:  # SHT_RELA, without .rela.plt (SHF_INFO_LINK)
        continue
    entries = [struct.unpack_from('<QQq', b, p) for p in range(off, off + size, 24)]
    n = 0
    while n < len(entries) and entries[n][1] == relative:
        n += 1
    if any(e[1] == relative for e in entries[n:]):
        sys.exit(f'{path}: RELATIVE relocations are not grouped first')
    for target, _, addend in entries[:n]:
        va, foff, _ = next(s for s in loads if s[0] <= target and target + 8 <= s[0] + s[2])
        at = foff + target - va
        if struct.unpack_from('<q', b, at)[0] not in (0, addend):
            sys.exit(f'{path}: unexpected word at {target:#x}')
        b[at:at + 8] = bytes(8)
        cleared += 1
    entries[:n] = sorted(entries[:n], key=lambda e: (e[2], e[0]))
    b[off:off + size] = b''.join(struct.pack('<QQq', *e) for e in entries)
if not cleared:
    sys.exit(f'{path}: no RELATIVE relocation found')
open(path, 'wb').write(b)
print(f'{cleared} RELATIVE relocations compacted')
