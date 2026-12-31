#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
The length of an MP3 with a large tag at its end (FFmpeg 9.0.3).

mp3dec.c compares the bytes that the Xing or Info tag declares with the size
of the file. A file more than 1/16 larger counts as two files joined: the
frame count is dropped, the length is guessed from the bit rate, and the
samples to cut at the end are lost. The tag never counts the ID3v1 and APEv2
tags at the end, so an APE tag with a cover made the track look longer.

Their size is now taken off before the comparison. The end of the file is
read only when the comparison would drop the frame count, so an ordinary
file over a network costs no more requests, and if that read fails the
result is the one of before. The same defect is fixed upstream by FFmpeg
2b0654784, on a function that 9.0 does not have: drop this patch when the
pinned FFmpeg has it.

Usage:
    python3 patch_ffmpeg_mp3_tail_tags.py <ffmpeg_src_dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '_lib'))
import anchor  # noqa: E402

MARKER = 'MAK_MP3_TAIL_TAGS_V1'

HELPER = '''\
/* ''' + MARKER + ''': the bytes of the APEv2 and ID3v1 tags that end the file at
 * end. The read position is lost. */
static int64_t tail_tags_size(AVIOContext *pb, int64_t end)
{
    uint8_t buf[32];
    int64_t size = 0;

    if (end > ID3v1_TAG_SIZE &&
        avio_seek(pb, end - ID3v1_TAG_SIZE, SEEK_SET) >= 0 &&
        avio_read(pb, buf, 3) == 3 && !memcmp(buf, "TAG", 3))
        size = ID3v1_TAG_SIZE;
    if (end - size > sizeof(buf) &&
        avio_seek(pb, end - size - sizeof(buf), SEEK_SET) >= 0 &&
        avio_read(pb, buf, sizeof(buf)) == sizeof(buf) &&
        !memcmp(buf, "APETAGEX", 8)) {
        /* The size counts the footer, not the header that bit 31 declares. */
        int64_t ape = AV_RL32(buf + 12);
        if (AV_RL32(buf + 20) & (1U << 31))
            ape += sizeof(buf);
        if (ape >= sizeof(buf) && ape <= end - size)
            size += ape;
    }
    return size;
}

'''


def apply(p):
    p.edits('libavformat/mp3dec.c', [
        (
            'static void mp3_parse_info_tag(AVFormatContext *s, AVStream *st,\n',
            HELPER +
            'static void mp3_parse_info_tag(AVFormatContext *s, AVStream *st,\n',
        ),
        (
            '        uint64_t min, delta;\n'
            '        min = FFMIN(fsize, mp3->header_filesize);\n',
            '        uint64_t min, delta;\n'
            '        /* ' + MARKER + ': the checksum of the Info tag goes on after. */\n'
            '        if (fsize > mp3->header_filesize &&\n'
            '            fsize - mp3->header_filesize > mp3->header_filesize >> 4 &&\n'
            '            s->pb->seekable & AVIO_SEEKABLE_NORMAL) {\n'
            '            unsigned long checksum = ffio_get_checksum(s->pb);\n'
            '            int64_t at = avio_tell(s->pb);\n'
            '            fsize -= FFMIN(fsize, tail_tags_size(s->pb, mp3->filesize));\n'
            '            avio_seek(s->pb, at, SEEK_SET);\n'
            '            ffio_init_checksum(s->pb, ff_crcA001_update, checksum);\n'
            '        }\n'
            '        min = FFMIN(fsize, mp3->header_filesize);\n',
        ),
    ])


anchor.main(apply, 'patch_ffmpeg_mp3_tail_tags', marker=MARKER)
