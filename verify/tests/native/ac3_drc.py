#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Writes a dynamic range control gain of -12 dB into every AC-3 frame.

    python3 ac3_drc.py <in.ac3> <out.ac3>

FFmpeg's AC-3 encoder writes no such gain, and broadcast and disc audio does.
Each frame says "no gain" with one bit in its first audio block: this sets
the bit, puts the eight bits of the gain after it, and drops eight bits of
the padding at the end of the frame, which must be zero. The first checksum
is then wrong, which a decoder that does not check it never sees.
"""
import sys

GAIN = '11000000'  # dynrng of A/52 7.7.1.2: 0.5 * 2^(-2 + 1), -12 dB


def frame(bits):
    """One frame with the gain in, from and to a string of bits."""
    at = 0

    def take(n):
        nonlocal at
        value = int(bits[at:at + n], 2)
        at += n
        return value

    def optional(n):
        if take(1):
            take(n)

    take(16 + 16 + 2 + 6 + 5 + 3)
    acmod = take(3)
    if acmod & 1 and acmod != 1:
        take(2)
    if acmod & 4:
        take(2)
    if acmod == 2:
        take(2)
    take(1 + 5)       # lfeon, dialnorm
    optional(8)       # compr
    optional(8)       # langcod
    optional(7)       # mixlevel, roomtyp
    take(2)
    optional(14)
    optional(14)
    if take(1):
        take(8 * (take(6) + 1))
    channels = (2, 1, 2, 3, 3, 4, 4, 5)[acmod]
    take(2 * channels)  # blksw, dithflag
    if acmod == 0 or bits[at] != '0':
        sys.exit('ac3_drc.py: a frame that has a gain already, or 1+1 channels')
    # The end: padding, auxdatae, crcrsv and the second checksum.
    tail = len(bits) - 18
    if '1' in bits[tail - 8:tail]:
        sys.exit('ac3_drc.py: no room for the gain in a frame')
    return bits[:at] + '1' + GAIN + bits[at + 1:tail - 8] + bits[tail:]


def main():
    data = open(sys.argv[1], 'rb').read()
    out = bytearray()
    # Every frame of a constant bit rate at 48 kHz has the size of the first.
    size = data.index(b'\x0b\x77', 2)
    for at in range(0, len(data), size):
        one = data[at:at + size]
        bits = ''.join(f'{b:08b}' for b in one)
        out += int(frame(bits), 2).to_bytes(size, 'big')
    open(sys.argv[2], 'wb').write(out)


if __name__ == '__main__':
    main()
