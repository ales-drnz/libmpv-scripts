#!/usr/bin/env bash
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

# Generates the files of the native tests with the ffmpeg command line tool
# (libopus, libmp3lame and libvorbis encoders), one dir per test family.
# A file already there is kept.
#
# prefetch/ (prefetch_*, ao_close_test)
#   a.flac, b.flac 60 s, c.flac 30 s, a2.flac 2 s, each with its own title
#   tag.
# analysis/ (analysis_*)
#   x16.opus  16 channels (mapping family 255), 10 s sine
#   sm.mp3    10 s stereo MP3 then 10 s mono MP3, joined with cat
#   ms.mp3    the same, mono first
#   a.flac    30 s sine at -30 dB, 48 kHz stereo (about -51.8 LUFS)
#   b.flac    30 s pink noise, amplitude 0.5, 48 kHz stereo (about -20.6 LUFS)
#   two.mka   a.flac then b.flac as two audio tracks (Matroska, demux_mkv)
#   two.m4a   the same two tracks in AAC (MP4, demux_lavf)
#   long.flac 15 min sine, 44.1 kHz mono (14 MB)
#   gap.flac  2 s of silence then 8 s of pink noise; gap.ts the same in AAC
#             in MPEG-TS (start time 1.4 s), gaplate.ts with the timestamps
#             3600 s later, gaplate.ogg in Vorbis starting at 100 s
#   over.aac  ADTS AAC, 3 s of silence then pink noise, 40 s, whose
#             estimated duration overshoots
#   hint.opus Ogg Opus at 128 kb/s, 30 s of pink noise (about 330 KB): read
#             as a chunked stream, mpv knows no length for it
#   est.mp3   VBR MP3 without a Xing header, 3 s of loud white noise then
#             27 s of a quiet sine: lavf estimates 13 s from the bitrate of
#             its first frames
# ebu/ (loudness_ebu_test): 1 kHz sines of a known level, 48 kHz stereo
# 16-bit FLAC unless said, after the synthetic signals of EBU Tech 3341 and
# Tech 3342 (levels in dBFS of the sine's peak, so a stereo file at -23 dBFS
# measures -23.0 LUFS)
#   s23.flac, s33.flac  20 s at -23 and at -33 (3341 cases 1 and 2)
#   g3.flac   10 s at -36, 60 s at -23, 10 s at -36 (case 3)
#   g4.flac   10 s at -72, 10 s at -36, 60 s at -23, 10 s at -36, 10 s at
#             -72 (case 4)
#   g5.flac   20 s at -26, 20.1 s at -20, 20 s at -26 (case 5)
#   c50.wav   5.0(side), 20 s: -28 in L and R, -24 in C, -30 in Ls and Rs
#             (case 6), 24-bit WAV
#   c51.flac  the same in 5.1 with the surrounds as back channels and a
#             60 Hz sine at -6 in the LFE
#   m23.flac  mono at -23; r44.flac and r96.flac stereo at -23, at 44.1 and
#             at 96 kHz
#   tp15.flac to tp19.flac  5 s, a sine at a fraction of the rate and a
#             phase that puts its crest between the samples, faded in and
#             out over half a second (cases 15 to 19): rate/4 at 0 degrees,
#             rate/4 at 45, rate/6 at 60, rate/8 at 67.5, all at 0.5, then
#             rate/4 at 45 degrees at 1.41 (samples at 0.997)
#   l1.flac to l4.flac  20 s a level (3342 cases 1 to 4): -20 then -30,
#             -20 then -15, -40 then -20, and -50, -35, -20, -35, -50
# hostile/ (analysis_declared_test): headers that say something else than
# the data, written by hostile_files.py
#   chg.flac  one FLAC stream, 48 kHz 16-bit: 10.24 s of a stereo sine at
#             0.25, then 20.48 s of a mono sine at 0.5, the frames numbered
#             on and both parts declared (30.72 s). FFmpeg seeks it by
#             sample, so the bulk scan gives it four workers
#   long.wav  3 s of a 1 kHz sine at -20 dBFS, 48 kHz stereo, in an RF64
#             that declares 40 hours (a RIFF size past the file is cut to
#             the file by FFmpeg, a ds64 one is not)
#   short.flac  the same 3 s in a FLAC that declares 600 s; long.flac
#             declares 30 hours, huge.flac 2^36 - 1 samples, 16 days
#   under.flac  3 s of the sine, the first second at -40 dBFS and the rest at
#             -20, in a FLAC that declares 1 s (analysis_end_test)
#   tail.flac   3 s of the sine, the last 0.4 s at -20 dBFS and the rest at
#               -40, in a FLAC that declares the first 2.6 s
#   under.mp3   VBR MP3 without a Xing header, 30 s: quiet white noise, a
#             quiet sine, then 3 s of sine at half scale. lavf estimates
#             14 s from the bitrate of its first frames
#   loudend.wma  5 s of WMA, silent but for its last 0.1 s, whose header
#             declares 0.1 s more
#   silk.opus   1 s of a sine as Opus at 8 kb/s (SILK): its decoder keeps
#             the last 24 samples until the end of the stream
# playback/ (pcm_*, chapter_list_test, af_command_args_test): constant (DC)
# files, so a sample tells which file it came from, 3 s each unless said
#   p_st48.flac   +0.25, stereo, 48 kHz     p_mono48.flac +0.25, mono, 48 kHz
#   n_st48.flac   -0.5,  stereo, 48 kHz     n_mono48.flac -0.5,  mono, 48 kHz
#   n_st44.flac   -0.5,  stereo, 44.1 kHz
#   pn_st48.flac  +0.25 for 2 s then -0.5 for 4 s, stereo, 48 kHz
#   dc20.flac     +0.25, 20 s, stereo, 48 kHz
#   dcm20.flac    -0.25, 20 s, stereo, 48 kHz
#   dc2.mka       dc20.flac then dcm20.flac as two audio tracks
#   r44.flac      3 s sine, stereo, 44.1 kHz
#   sine60.flac   60 s sine, stereo, 48 kHz
#   sine1.flac    1 s of it in frames of 1024 samples, the last one of 896
#   g_full.flac   4 s pink noise with a fixed seed, stereo, 48 kHz; g_a.flac
#                 and g_b.flac the same split at sample 96000 (gapless_chain_test)
#   g_128.mp3, g_low.mp3, g_adts.aac, g_opus.opus  g_full.flac as MP3 at 128
#                 kbit/s, MP3 at 8 kbit/s (8 kHz mono), AAC in ADTS and Opus
#                 (start_preroll_test)
#   g_ir.wav      50 ms decaying noise, float stereo, an impulse response
# readerror/ (read_error_test), read over HTTP from slow_http.py
#   n.flac      4 s pink noise with a fixed seed, 44.1 kHz stereo (466574
#               bytes, 116 KB a second, so a seek of a second goes past the
#               read buffers); the cut offsets in run.sh are its own
#   n.mp3       n.flac as CBR MP3 at 128 kb/s with an Info header (65220
#               bytes, 16 KB a second), which FFmpeg seeks by offset
#   n.mka       n.flac copied into Matroska (460058 bytes), read by mpv's
#               own Matroska demuxer
#   n.webm      n.flac as Opus at 128 kb/s in WebM (46128 bytes), its Cues
#               after the cluster; nf.webm the same with the Cues before it
#   short.flac  1 s sine, the second entry of the playlist modes
#   n.wav       6 s pink noise, 16 bit PCM in WAV (1058478 bytes), the
#               start of its data past the stream's buffer once probed
#   n.m4a       n.flac as AAC at 128 kb/s in MP4, moov first (65763 bytes)
#   long.flac   60 s of a tone
#   na.m4a      n.wav ten times as ALAC in MP4, moov first (60 s, about 4 MB)
#   n.aac       n.flac as ADTS AAC at 128 kb/s: read with no size, mpv
#               knows no duration for it
#   vbr.mp3     VBR MP3 without Xing header, 1.5 s of silence then 2.5 s of
#               pink noise: its duration is an estimate, about 6 s for 4
#   hls.m3u8    n.flac in AAC as HLS VOD, seg0.ts to seg3.ts of 1 s and
#               seg4.ts of 23 ms
#   d.mpd       n.flac in AAC as DASH, chunk1.m4s to chunk5.m4s of about 1 s
#   adts.m3u8, mp3.m3u8  the same as raw audio, adts0.aac and mp30.mp3 on; the
#               segments of MP3 each begin with a tag and an Info frame
#   gap.m3u8, gapadts.m3u8  hls.m3u8 and adts.m3u8, which say that their third
#               segment is not there (EXT-X-GAP)
#   jump.m3u8   the first three segments of hls.m3u8, then after an
#               EXT-X-DISCONTINUITY jump0.ts to jump3.ts of 1 s, another
#               noise whose timestamps start again
#   event.m3u8  the first three segments of hls.m3u8 as an EVENT playlist
#               under way; event.b.m3u8 all of them, and its end
#   dyn.mpd     the first three fragments of d.mpd in a dynamic manifest;
#               dyn.b.mpd all of them (it stays open)
#   livef.m3u8  40 s of the same as HLS in fragmented MP4, for a live playlist
#
# Usage: bash verify/tests/native/fixtures.sh <dir>

set -euo pipefail

D="${1:?usage: fixtures.sh <dir>}"
ff() { ffmpeg -nostdin -loglevel error -y "$@"; }

d="$D/prefetch"; mkdir -p "$d"
tone() { [[ -f "$d/$1" ]] || ff -f lavfi -i "sine=frequency=$2:sample_rate=44100:duration=$3" -ac 2 -metadata title="$4" "$d/$1"; }
tone a.flac 440 60 "Track A"
tone b.flac 660 60 "Track B"
tone c.flac 880 30 "Track C"
tone a2.flac 550 2 "Track A2"

d="$D/analysis"; mkdir -p "$d"
if [[ ! -f "$d/x16.opus" ]]; then
  pan="16c"; for i in $(seq 0 15); do pan="$pan|c$i=c0"; done
  ff -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=10" -af "pan=$pan" \
     -c:a libopus -mapping_family 255 "$d/x16.opus"
fi
if [[ ! -f "$d/sm.mp3" ]]; then
  ff -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=10" -ac 2 -c:a libmp3lame -b:a 128k "$d/s.mp3"
  ff -f lavfi -i "sine=frequency=660:sample_rate=44100:duration=10" -ac 1 -c:a libmp3lame -b:a 64k "$d/m.mp3"
  cat "$d/s.mp3" "$d/m.mp3" > "$d/sm.mp3"
fi
[[ -f "$d/ms.mp3" ]] || cat "$d/m.mp3" "$d/s.mp3" > "$d/ms.mp3"
[[ -f "$d/a.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=30" \
  -af volume=-30dB -ac 2 -c:a flac "$d/a.flac"
[[ -f "$d/b.flac" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=48000:duration=30" \
  -ac 2 -c:a flac "$d/b.flac"
[[ -f "$d/two.mka" ]] || ff -i "$d/a.flac" -i "$d/b.flac" -map 0 -map 1 -c copy "$d/two.mka"
[[ -f "$d/long.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=900" \
  -ac 1 -c:a flac "$d/long.flac"
[[ -f "$d/two.m4a" ]] || ff -i "$d/a.flac" -i "$d/b.flac" -map 0 -map 1 -c:a aac -b:a 160k "$d/two.m4a"
# Start time (F64): 2 s of silence, then 8 s of pink noise.
[[ -f "$d/gap.flac" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=48000:duration=10" \
  -af "volume=enable='lt(t,2)':volume=0" -ac 2 -c:a flac "$d/gap.flac"
[[ -f "$d/gap.ts" ]] || ff -i "$d/gap.flac" -c:a aac -b:a 192k -f mpegts "$d/gap.ts"
[[ -f "$d/gaplate.ts" ]] || ff -i "$d/gap.flac" -c:a aac -b:a 192k -output_ts_offset 3600 -f mpegts "$d/gaplate.ts"
[[ -f "$d/gaplate.ogg" ]] || ff -i "$d/gap.flac" -c:a libvorbis -q:a 5 -output_ts_offset 100 "$d/gaplate.ogg"
# A sound that dies away and starts again every 0.37 s: libvorbis goes from
# long to short blocks at each start. The reference is its own decode.
[[ -f "$d/shorts.ogg" ]] || ff -f lavfi -i "aevalsrc='0.4*sin(2*PI*(200+90*t)*t)*exp(-6*mod(t\,0.37))+0.05*sin(2*PI*330*t)':s=48000:d=10" \
  -ac 2 -c:a libvorbis -q:a 5 "$d/shorts.ogg"
[[ -f "$d/shorts.wav" ]] || ff -i "$d/shorts.ogg" -c:a pcm_f32le "$d/shorts.wav"
# Duration overestimate (F66): ADTS AAC that starts with 3 s of silence, so
# the duration lavf estimates from the bitrate of its first frames is far
# longer than its 40 s.
[[ -f "$d/over.aac" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=40" \
  -af "volume=enable='lt(t,3)':volume=0" -ac 2 -c:a aac -q:a 2 -f adts "$d/over.aac"
# A transcode served without a length (mpv_audio_kit #29).
[[ -f "$d/hint.opus" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=48000:duration=30" \
  -ac 2 -c:a libopus -b:a 128k "$d/hint.opus"
# A transcode whose length lavf estimates short (Subsonic's MP3 with an
# estimated Content-Length).
[[ -f "$d/est.mp3" ]] || ff -f lavfi -i "anoisesrc=color=white:amplitude=0.9:sample_rate=44100:duration=3" \
  -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=27" \
  -filter_complex "[1]volume=0.05[q];[0][q]concat=n=2:v=0:a=1" \
  -ac 2 -c:a libmp3lame -q:a 4 -write_xing 0 "$d/est.mp3"
# AC-3 with a dynamic range control gain. The cutoff leaves room in the
# frames for the eight bits of the gain (ac3_drc.py).
# In Matroska: lavf knows a raw AC-3 file by its checksums.
if [[ ! -f "$d/drc.mka" ]]; then
  ff -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=10" -af volume=12dB -ac 2 \
     -c:a ac3 -b:a 640k -cutoff 4000 "$d/plain.ac3"
  python3 "$(dirname "${BASH_SOURCE[0]}")/ac3_drc.py" "$d/plain.ac3" "$d/drc.ac3"
  for f in plain drc; do ff -f ac3 -i "$d/$f.ac3" -c copy "$d/$f.mka"; done
fi

# Exact reads (track_reader_test): one signal that never repeats, in each
# format, and beside each file its samples as the ffmpeg tool decodes them
# from the start (.f32), the reference.
d="$D/reader"; mkdir -p "$d"
if [[ ! -f "$d/done" ]]; then
  signal() { ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.6:seed=7:sample_rate=44100:duration=$1" \
    -f lavfi -i "aevalsrc=0.3*sin(2*PI*(200+90*t)*t)|0.3*sin(2*PI*(3000-70*t)*t):sample_rate=44100:duration=$1" \
    -filter_complex "[0]aformat=channel_layouts=stereo[n];[n][1]amix=inputs=2:normalize=0" "${@:2}"; }
  signal 24 "$d/long.wav"; signal 7 "$d/wav.wav"
  ff -i "$d/long.wav" -c:a flac "$d/flac.flac"
  ff -i "$d/long.wav" -c:a libmp3lame -b:a 128k "$d/mp3.mp3"
  ff -i "$d/long.wav" -ar 24000 -c:a libmp3lame -b:a 8k "$d/mp3low.mp3"
  ff -i "$d/mp3.mp3" -c:a copy "$d/mp3mp4.mp4"
  ff -i "$d/wav.wav" -c:a alac "$d/alac.m4a"
  ff -i "$d/wav.wav" -c:a wavpack "$d/wavpack.wv"
  ff -i "$d/wav.wav" -c:a tta "$d/tta.tta"
  ff -i "$d/wav.wav" -c:a aac -b:a 48k "$d/aac.m4a"
  ff -ss 1.5 -i "$d/aac.m4a" -c copy "$d/aaccut.m4a"
  ff -i "$d/wav.wav" -ar 48000 -c:a ac3 -b:a 192k "$d/ac3.mka"
  ff -i "$d/wav.wav" -c:a libopus -b:a 64k "$d/opus.opus"
  ff -i "$d/wav.wav" -c:a libvorbis -q:a 3 "$d/vorbis.ogg"
  ff -i "$d/wav.wav" -c:a wmav2 -b:a 128k "$d/wma.wma"
  ff -i "$d/wav.wav" -c:a flac "$d/flacmka.mka"
  # One file after the other, whose times start again in the middle.
  ff -i "$d/wav.wav" -c:a libmp3lame -b:a 96k "$d/short.mp3"
  cat "$d/mp3.mp3" "$d/short.mp3" > "$d/mp3cat.mp3"
  cat "$d/vorbis.ogg" "$d/vorbis.ogg" > "$d/oggcat.ogg"
  # Joined without encoding again: the times step over what the encoder added
  # at each joint, the decoder does not.
  printf "file 'aac.m4a'\n%.0s" 1 2 3 4 > "$d/m4acat.txt"
  ff -f concat -i "$d/m4acat.txt" -c copy "$d/m4acat.m4a"; rm "$d/m4acat.txt"
  for f in "$d"/*.*; do ff -i "$f" -map 0:a:0 -f f32le "${f%.*}.f32"; done
  # An adaptive stream: its one segment is not there, and must not be asked.
  printf '#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\nnone.ts\n#EXT-X-ENDLIST\n' > "$d/list.m3u8"
  # The tag of the second MP3 is a frame that does not decode, 1152 samples
  # of the player's clock, which the ffmpeg tool leaves out: it goes at the
  # frame boundary 1105 samples of encoder delay before 920 frames.
  at=$(((920 * 1152 - 1105) * 8))
  { head -c "$at" "$d/mp3cat.f32"; head -c $((1152 * 8)) /dev/zero
    tail -c +$((at + 1)) "$d/mp3cat.f32"; } > "$d/mp3cat.new"
  mv "$d/mp3cat.new" "$d/mp3cat.f32"
  # The header of two frames in the middle written over. In MP4 the frames
  # keep their bounds and their times. In a bare MP3 the demuxer finds the
  # next header, and joins what it lost to the frame before.
  cp "$d/mp3mp4.mp4" "$d/broken.mp4"
  cp "$d/mp3.mp3" "$d/brokenbare.mp3"
  for f in "$d/broken.mp4" "$d/brokenbare.mp3"; do
    ffprobe -v error -select_streams a:0 -show_entries packet=pos -of csv=p=0 "$f" \
      | tr -d , | sed -n '460,461p' | while read -r at; do
        head -c 4 /dev/zero | dd of="$f" bs=1 seek="$at" conv=notrunc status=none
      done
  done
  touch "$d/done"
fi

# MP4s whose packets are not where their times say (inexact*, exact*).
if [[ ! -f "$d/done.places" ]]; then
  # It begins with the short last packet of one of the four.
  at="$(ffprobe -v error -show_entries packet=dts_time,duration -of csv=p=0 "$d/m4acat.m4a" |
        awk -F, '$1 > 1 && $2 < 1024 { print $1; exit }')"
  ff -ss "$at" -i "$d/m4acat.m4a" -c copy "$d/m4ajoint.m4a"
  # Frames that Matroska times in milliseconds, and frames the encoder added
  # at each joint.
  ff -i "$d/flacmka.mka" -c copy -strict -2 "$d/flacms.mp4"
  ff -i "$d/wav.wav" -c:a libmp3lame -b:a 128k "$d/one.mp4"
  printf "file 'one.mp4'\n%.0s" 1 2 3 4 > "$d/cat.txt"
  ff -f concat -i "$d/cat.txt" -c copy "$d/mp3joint.mp4"; rm "$d/cat.txt" "$d/one.mp4"
  for f in m4ajoint.m4a flacms.mp4 mp3joint.mp4; do ff -i "$d/$f" -map 0:a:0 -f f32le "$d/${f%.*}.f32"; done
  touch "$d/done.places"
fi

# The files of track_cache_test: long enough to be read while they download.
d="$D/download"; mkdir -p "$d"
if [[ ! -f "$d/done" ]]; then
  cp "$D/reader/flac.flac" "$D/reader/mp3.mp3" "$d/"
  ff -i "$D/reader/long.wav" -c:a aac -b:a 256k "$d/aac.m4a"
  ff -i "$D/reader/long.wav" -c:a aac -b:a 256k -movflags +faststart "$d/faststart.m4a"
  ff -i "$D/reader/long.wav" -c:a aac -b:a 256k -f adts "$d/adts.aac"
  ff -i "$D/reader/long.wav" -c:a alac "$d/alac.m4a"
  ff -i "$D/reader/long.wav" -c:a wavpack "$d/wavpack.wv"
  ff -i "$D/reader/long.wav" -c:a libopus -b:a 256k "$d/opus.opus"
  ff -i "$D/reader/long.wav" -c:a libvorbis -q:a 9 "$d/vorbis.ogg"
  for f in "$d"/*.*; do ff -i "$f" -map 0:a:0 -f f32le "${f%.*}.f32"; done
  touch "$d/done"
fi
# The same in segments of 2 s: hls<codec>.m3u8 and dash<codec>.mpd.
if [[ ! -f "$d/done.segments" ]]; then
  hls() {
    local n="$1" type="$2" x="$3"; shift 3
    ff -i "$D/reader/long.wav" "$@" -f hls -hls_time 2 -hls_playlist_type vod -hls_segment_type "$type" \
      -hls_fmp4_init_filename "$n.init.mp4" -hls_segment_filename "$d/$n%d.$x" "$d/$n.m3u8"
  }
  dash() {
    local n="$1"; shift
    ff -i "$D/reader/long.wav" "$@" -f dash -seg_duration 2 -init_seg_name "$n.init.m4s" \
      -media_seg_name "$n\$Number\$.m4s" "$d/$n.mpd"
  }
  hls hlsaac mpegts ts -c:a aac -b:a 256k
  hls hlsmp3 mpegts ts -c:a libmp3lame -b:a 256k
  hls hlsfmp4 fmp4 m4s -c:a aac -b:a 256k
  hls hlsflac fmp4 m4s -c:a flac
  dash dashaac -c:a aac -b:a 256k
  dash dashopus -c:a libopus -b:a 192k
  for f in "$d"/hls*.m3u8 "$d"/dash*.mpd; do
    ff -allowed_extensions ALL -i "$f" -map 0:a:0 -f f32le "${f%.*}.f32" 2> /dev/null ||
      ff -i "$f" -map 0:a:0 -f f32le "${f%.*}.f32"
  done
  touch "$d/done.segments"
fi
# The segments from 4 s on as a server encodes them that starts there: what
# precedes them does not reach the encoder.
if [[ ! -f "$d/done.restarted" ]]; then
  ff -ss 4 -i "$D/reader/long.wav" -c:a aac -b:a 256k -copyts -avoid_negative_ts disabled -f hls -hls_time 2 \
    -hls_playlist_type vod -start_number 2 -hls_segment_filename "$d/hlsaac%d.b.ts" "$d/restarted.m3u8"
  rm "$d/restarted.m3u8"
  touch "$d/done.restarted"
fi
# hlsevent: a transcode under way, whose playlist grows. hlsjump: three
# segments of it do not come, and nothing says so but the times.
if [[ ! -f "$d/hlsjump.m3u8" ]]; then
  sed 's/PLAYLIST-TYPE:VOD/PLAYLIST-TYPE:EVENT/; /ENDLIST/d' "$d/hlsaac.m3u8" > "$d/hlsevent.m3u8"
  awk '/^#EXTINF/ { inf = $0; next } /^hlsaac[345]\.ts/ { next }
       /^hlsaac/ { print inf } { print }' "$d/hlsaac.m3u8" > "$d/hlsjump.m3u8"
fi
# The radios of live_samples_test, 72 s that tell no length: no Xing header.
if [[ ! -f "$d/done.radio" ]]; then
  radio() { ff -stream_loop 2 -i "$D/reader/long.wav" "$@"; }
  radio -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 "$d/radiomp3.mp3"
  radio -c:a aac -b:a 128k -f adts "$d/radioadts.aac"
  radio -c:a libopus -b:a 128k "$d/radioopus.opus"
  radio -c:a flac "$d/radioflac.ogg"
  for f in "$d"/radio*.*; do ff -i "$f" -map 0:a:0 -f f32le "${f%.*}.f32"; done
  radio -t 8 -ac 1 -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 "$d/mono.mp3"
  { head -c 160000 "$d/radiomp3.mp3"; cat "$d/mono.mp3"; } > "$d/radiochanged.mp3"
  rm "$d/mono.mp3"
  awk '/^#EXTINF/ { inf = $0; next } /^hlsaac[78]\.ts/ { next }
       /^hlsaac/ { print inf } { print }' "$d/hlsaac.m3u8" > "$d/livejump.m3u8"
  touch "$d/done.radio"
fi

d="$D/ebu"; mkdir -p "$d"
# amp <dBFS>: the linear amplitude, as an expression of aevalsrc.
amp() { echo "pow(10\\,$1/20)"; }
# steps <dBFS> <seconds> ... <dBFS>: the amplitude over time, each level
# held for the seconds after it and the last one to the end.
steps() {
  local out="" close="" at=0
  while (( $# > 1 )); do
    at="$(awk "BEGIN { print $at + $2 }")"
    out+="if(lt(t\\,$at)\\,$(amp "$1")\\,"; close+=")"
    shift 2
  done
  echo "$out$(amp "$1")$close"
}
# ebu <file> <rate> <seconds> <layout> <expression per channel> [codec options]
ebu() {
  local f="$1" rate="$2" secs="$3" layout="$4" expr="$5"; shift 5
  [[ -f "$d/$f" ]] && return
  (( $# )) || set -- -c:a flac -sample_fmt s16
  ff -f lavfi -i "aevalsrc=$expr:s=$rate:d=$secs:c=$layout" "$@" "$d/$f"
}
SIN="sin(2*PI*1000*t)"
both() { echo "$1*$SIN|$1*$SIN"; }
ebu s23.flac 48000 20 stereo "$(both "$(amp -23)")"
ebu s33.flac 48000 20 stereo "$(both "$(amp -33)")"
ebu g3.flac 48000 80 stereo "$(both "$(steps -36 10 -23 60 -36)")"
ebu g4.flac 48000 100 stereo "$(both "$(steps -72 10 -36 10 -23 60 -36 10 -72)")"
ebu g5.flac 48000 60.1 stereo "$(both "$(steps -26 20 -20 20.1 -26)")"
ebu c50.wav 48000 20 "5.0(side)" \
  "$(amp -28)*$SIN|$(amp -28)*$SIN|$(amp -24)*$SIN|$(amp -30)*$SIN|$(amp -30)*$SIN" -c:a pcm_s24le
ebu c51.flac 48000 20 "5.1" \
  "$(amp -28)*$SIN|$(amp -28)*$SIN|$(amp -24)*$SIN|$(amp -6)*sin(2*PI*60*t)|$(amp -30)*$SIN|$(amp -30)*$SIN"
ebu m23.flac 48000 20 mono "$(amp -23)*$SIN"
ebu r44.flac 44100 20 stereo "$(both "$(amp -23)")"
ebu r96.flac 96000 20 stereo "$(both "$(amp -23)")"
# peak <file> <rate divisor> <phase in degrees> <amplitude>
peak() {
  local e="$4*min(1\\,min(t\\,5-t)*2)*sin(2*PI*48000/$2*t+$3*PI/180)"
  ebu "$1" 48000 5 stereo "$e|$e"
}
peak tp15.flac 4 0 0.5
peak tp16.flac 4 45 0.5
peak tp17.flac 6 60 0.5
peak tp18.flac 8 67.5 0.5
peak tp19.flac 4 45 1.41
ebu l1.flac 48000 40 stereo "$(both "$(steps -20 20 -30)")"
ebu l2.flac 48000 40 stereo "$(both "$(steps -20 20 -15)")"
ebu l3.flac 48000 40 stereo "$(both "$(steps -40 20 -20)")"
ebu l4.flac 48000 100 stereo "$(both "$(steps -50 20 -35 20 -20 20 -35 20 -50)")"

d="$D/hostile"; mkdir -p "$d"
HOSTILE="$(dirname "${BASH_SOURCE[0]}")/hostile_files.py"
if [[ ! -f "$d/chg.flac" ]]; then
  ff -f lavfi -i "aevalsrc=0.25*sin(2*PI*440*t)|0.25*sin(2*PI*440*t):s=48000:d=10.24" \
     -c:a flac -sample_fmt s16 -frame_size 4096 "$d/stereo.flac"
  ff -f lavfi -i "aevalsrc=0.5*sin(2*PI*660*t):s=48000:d=20.48" \
     -c:a flac -sample_fmt s16 -frame_size 4096 "$d/mono.flac"
  python3 -B "$HOSTILE" join "$d/stereo.flac" "$d/mono.flac" "$d/chg.flac"
fi
[[ -f "$d/long.wav" ]] || python3 -B "$HOSTILE" wav 144000 "$d/long.wav"
if [[ ! -f "$d/huge.flac" ]]; then
  ff -f lavfi -i "aevalsrc=$(amp -20)*$SIN|$(amp -20)*$SIN:s=48000:d=3" -c:a flac -sample_fmt s16 "$d/tone3.flac"
  python3 -B "$HOSTILE" declare "$d/tone3.flac" $((600 * 48000)) "$d/short.flac"
  python3 -B "$HOSTILE" declare "$d/tone3.flac" $((30 * 3600 * 48000)) "$d/long.flac"
  python3 -B "$HOSTILE" declare "$d/tone3.flac" $(((1 << 36) - 1)) "$d/huge.flac"
fi
if [[ ! -f "$d/under.flac" ]]; then
  ff -f lavfi -i "aevalsrc=if(lt(t\\,1)\\,$(amp -40)\\,$(amp -20))*$SIN|if(lt(t\\,1)\\,$(amp -40)\\,$(amp -20))*$SIN:s=48000:d=3" \
     -c:a flac -sample_fmt s16 "$d/step3.flac"
  python3 -B "$HOSTILE" declare "$d/step3.flac" 48000 "$d/under.flac"
fi
# 128 bytes of ID3v1 after the last frame, which the decoder refuses.
[[ -f "$d/tagged.flac" ]] || { cat "$d/step3.flac"; printf 'TAG%0125d' 0; } > "$d/tagged.flac"
if [[ ! -f "$d/tail.flac" ]]; then
  ff -f lavfi -i "sine=frequency=1000:sample_rate=48000:duration=3,volume='if(lt(t,2.6),0.08,0.8)':eval=frame" \
    -ac 2 -c:a flac "$d/tailstep.flac"
  python3 -B "$HOSTILE" declare "$d/tailstep.flac" 124800 "$d/tail.flac"
fi
[[ -f "$d/under.mp3" ]] || ff -f lavfi -i "anoisesrc=color=white:amplitude=0.045:sample_rate=44100:duration=3" \
  -f lavfi -i "aevalsrc=0.00625*sin(2*PI*440*t):s=44100:d=24" -f lavfi -i "aevalsrc=0.5*sin(2*PI*1000*t):s=44100:d=3" \
  -filter_complex "[0][1][2]concat=n=3:v=0:a=1" -ac 2 -c:a libmp3lame -q:a 4 -write_xing 0 "$d/under.mp3"
if [[ ! -f "$d/loudend.wma" ]]; then
  ff -f lavfi -i "aevalsrc=if(lt(t\\,4.9)\\,0\\,0.125)*sin(2*PI*1000*t):s=44100:d=5" \
    -ac 2 -c:a wmav2 -b:a 128k "$d/loudend0.wma"
  python3 -B "$HOSTILE" asflen "$d/loudend0.wma" 0.1 "$d/loudend.wma"
fi
[[ -f "$d/silk.opus" ]] || ff -f lavfi -i "aevalsrc=0.5*sin(2*PI*300*t):s=48000:d=1" \
  -ac 1 -c:a libopus -application voip -b:a 8k "$d/silk.opus"

d="$D/playback"; mkdir -p "$d"
dc() { [[ -f "$d/$1" ]] || ff -f lavfi -i "aevalsrc=$2:s=$3:d=$4" -c:a flac "$d/$1"; }
dc p_st48.flac "0.25|0.25" 48000 3
dc p_mono48.flac "0.25" 48000 3
dc n_st48.flac "-0.5|-0.5" 48000 3
dc n_mono48.flac "-0.5" 48000 3
dc n_st44.flac "-0.5|-0.5" 44100 3
dc pn_st48.flac "if(lt(t\,2)\,0.25\,-0.5)|if(lt(t\,2)\,0.25\,-0.5)" 48000 6
dc dc20.flac "0.25|0.25" 48000 20
dc dcm20.flac "-0.25|-0.25" 48000 20
[[ -f "$d/dc2.mka" ]] || ff -i "$d/dc20.flac" -i "$d/dcm20.flac" -map 0 -map 1 -c copy "$d/dc2.mka"
[[ -f "$d/r44.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=3" -ac 2 "$d/r44.flac"
[[ -f "$d/sine60.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=60" -ac 2 -c:a flac "$d/sine60.flac"
[[ -f "$d/sine1.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=1" -ac 2 -c:a flac -frame_size 1024 "$d/sine1.flac"
if [[ ! -f "$d/g_b.flac" ]]; then
  ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.3:sample_rate=48000:duration=4:seed=7" -ac 2 -c:a flac "$d/g_full.flac"
  ff -i "$d/g_full.flac" -af atrim=end_sample=96000 -c:a flac "$d/g_a.flac"
  ff -i "$d/g_full.flac" -af atrim=start_sample=96000 -c:a flac "$d/g_b.flac"
fi
[[ -f "$d/g_128.mp3" ]] || ff -i "$d/g_full.flac" -c:a libmp3lame -b:a 128k "$d/g_128.mp3"
[[ -f "$d/g_low.mp3" ]] || ff -i "$d/g_full.flac" -ar 8000 -ac 1 -c:a libmp3lame -b:a 8k "$d/g_low.mp3"
[[ -f "$d/g_adts.aac" ]] || ff -i "$d/g_full.flac" -c:a aac -aac_pns 0 -b:a 128k "$d/g_adts.aac"
[[ -f "$d/g_aac.m4a" ]] || ff -i "$d/g_full.flac" -c:a aac -aac_pns 0 -b:a 128k "$d/g_aac.m4a"
[[ -f "$d/g_opus.opus" ]] || ff -i "$d/g_full.flac" -c:a libopus -b:a 96k "$d/g_opus.opus"
[[ -f "$d/g_block.flac" ]] || ff -i "$d/g_full.flac" -af asetnsamples=4608:p=0 -c:a flac -frame_size 4608 "$d/g_block.flac"
if [[ ! -f "$d/rates.cue" ]]; then
  ff -f lavfi -i "sine=sample_rate=22050:duration=5" "$d/rate_a.wav"
  ff -f lavfi -i "sine=sample_rate=96000:duration=5" -ac 2 "$d/rate_b.wav"
  printf 'FILE "rate_%s.wav" WAVE\n  TRACK 0%d AUDIO\n    INDEX 01 00:00:00\n' a 1 b 2 > "$d/rates.cue"
fi
[[ -f "$d/loud_silent.flac" ]] || ff -f lavfi -i "sine=frequency=400:sample_rate=48000:duration=2,volume=6,apad=pad_dur=1" -ac 2 -c:a flac "$d/loud_silent.flac"
[[ -f "$d/g_ir.wav" ]] || ff -f lavfi -i "aevalsrc=exp(-n/400)*(random(0)-0.5)/40:s=48000:d=0.05" -ac 2 -c:a pcm_f32le "$d/g_ir.wav"

d="$D/readerror"; mkdir -p "$d"
[[ -f "$d/n.flac" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=4:seed=1" \
  -ac 2 -c:a flac "$d/n.flac"
[[ -f "$d/n.mp3" ]] || ff -i "$d/n.flac" -bitexact -c:a libmp3lame -b:a 128k "$d/n.mp3"
[[ -f "$d/n.mka" ]] || ff -i "$d/n.flac" -c:a copy "$d/n.mka"
[[ -f "$d/n.webm" ]] || ff -i "$d/n.flac" -c:a libopus -b:a 128k "$d/n.webm"
[[ -f "$d/nf.webm" ]] || ff -i "$d/n.flac" -c:a libopus -b:a 128k -cues_to_front 1 "$d/nf.webm"
[[ -f "$d/short.flac" ]] || ff -f lavfi -i "sine=frequency=660:sample_rate=44100:duration=1" -ac 2 "$d/short.flac"
[[ -f "$d/n.wav" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=6:seed=1" \
  -ac 2 -c:a pcm_s16le "$d/n.wav"
[[ -f "$d/long.flac" ]] || ff -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=60" -ac 2 "$d/long.flac"
[[ -f "$d/n.m4a" ]] || ff -i "$d/n.flac" -c:a aac -b:a 128k -movflags +faststart "$d/n.m4a"
[[ -f "$d/na.m4a" ]] || ff -stream_loop 9 -i "$d/n.wav" -c:a alac -movflags +faststart "$d/na.m4a"
[[ -f "$d/n.aac" ]] || ff -i "$d/n.flac" -c:a aac -b:a 128k -f adts "$d/n.aac"
[[ -f "$d/vbr.mp3" ]] || ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=4:seed=1" \
  -af "volume=enable='lt(t,1.5)':volume=0" -ac 2 -c:a libmp3lame -q:a 6 -write_xing 0 "$d/vbr.mp3"
[[ -f "$d/hls.m3u8" ]] || ff -i "$d/n.flac" -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod \
  -hls_segment_filename "$d/seg%d.ts" "$d/hls.m3u8"
for c in "adts aac aac" "mp3 mp3 libmp3lame"; do
  read -r n x c <<< "$c"
  [[ -f "$d/$n.m3u8" ]] || ff -i "$d/n.flac" -c:a "$c" -b:a 128k -f segment -segment_time 1 \
    -segment_format "$n" -segment_list_type m3u8 -segment_list "$d/$n.m3u8" "$d/$n%d.$x"
done
for l in "hls gap" "adts gapadts"; do
  read -r of l <<< "$l"
  [[ -f "$d/$l.m3u8" ]] || awk '/^#EXTINF/ && ++n == 3 { print "#EXT-X-GAP" } { print }' \
    "$d/$of.m3u8" > "$d/$l.m3u8"
done
[[ -f "$d/d.mpd" ]] || (cd "$d" && ff -i n.flac -c:a aac -b:a 128k -f dash -seg_duration 1 \
  -init_seg_name init.m4s -media_seg_name 'chunk$Number$.m4s' d.mpd)
[[ -f "$d/jump.m3u8" ]] || {
  ff -f lavfi -i "anoisesrc=color=pink:amplitude=0.5:sample_rate=44100:duration=3.99:seed=2" -ac 2 \
    -c:a aac -b:a 128k -f hls -hls_time 1 -hls_playlist_type vod \
    -hls_segment_filename "$d/jump%d.ts" "$d/jumped.m3u8"
  { sed '/^seg2/q' "$d/hls.m3u8"; echo '#EXT-X-DISCONTINUITY'
    sed -n '/^#EXTINF/,$p' "$d/jumped.m3u8"; } > "$d/jump.m3u8"
  rm "$d/jumped.m3u8"
}
[[ -f "$d/livef.m3u8" ]] || ff -stream_loop 9 -i "$d/n.flac" -c:a aac -b:a 128k -f hls -hls_time 1 \
  -hls_playlist_type vod -hls_segment_type fmp4 -hls_fmp4_init_filename linit.mp4 \
  -hls_segment_filename "$d/lf%d.m4s" "$d/livef.m3u8"
[[ -f "$d/event.b.m3u8" ]] || {
  sed 's/PLAYLIST-TYPE:VOD/PLAYLIST-TYPE:EVENT/' "$d/hls.m3u8" > "$d/event.b.m3u8"
  sed '/^seg2/q' "$d/event.b.m3u8" > "$d/event.m3u8"
}
[[ -f "$d/dyn.b.mpd" ]] || (cd "$d" && ff -i n.flac -c:a aac -b:a 128k -f dash -seg_duration 1 \
    -use_template 1 -use_timeline 0 -init_seg_name init.m4s -media_seg_name 'chunk$Number$.m4s' t.mpd &&
  sed -e 's/ duration="1000000"//' -e '/mediaPresentationDuration/d' \
    -e 's|</SegmentTemplate>|<SegmentTimeline><S t="0" d="1000000" r="4"/></SegmentTimeline>&|' \
    -e 's/type="static"/type="dynamic" availabilityStartTime="2026-01-01T00:00:00Z" minimumUpdatePeriod="PT1S"/' \
    t.mpd > dyn.b.mpd &&
  sed 's/r="4"/r="2"/' dyn.b.mpd > dyn.mpd && rm t.mpd)
# fLaC, then 4000 bytes that are no FLAC (open_error_test corrupt).
[[ -f "$d/corrupt.flac" ]] || python3 -I -c 'import sys
x = 12345
out = bytearray(b"fLaC")
for _ in range(4000):
    x = (x * 1103515245 + 12345) % 2**32
    out.append((x >> 16) & 0xff)
open(sys.argv[1], "wb").write(out)' "$d/corrupt.flac"
# 400 null packets of MPEG-TS: the format, and no stream (nostreams).
[[ -f "$d/nostreams.ts" ]] || python3 -I -c 'import sys
open(sys.argv[1], "wb").write((bytes([0x47, 0x1f, 0xff, 0x10]) + b"\xff" * 184) * 400)' "$d/nostreams.ts"
# A Sun audio header of an encoding that does not exist, then silence
# (open_error_test unsupported).
[[ -f "$d/unsupported.au" ]] || python3 -I -c 'import struct, sys
open(sys.argv[1], "wb").write(b".snd" + struct.pack(">5I", 24, 200000, 99, 44100, 2) + bytes(200000))' "$d/unsupported.au"
