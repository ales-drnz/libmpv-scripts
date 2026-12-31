# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# This file holds C sources reproduced from mpv: like mpv, it is under the GNU
# Lesser General Public License, version 2.1 or later (see NOTICE).

"""Patch mpv audio sources for iOS compatibility.

iOS lacks the CoreAudio Hardware Abstraction Layer (HAL) that macOS provides.
This patch applies six changes:

1. ao_avfoundation.m: Comments out macOS-only setAudioOutputDeviceUniqueID
2. ao_audiounit.m, ao_avfoundation.m: The mix options of the session are the
   app's, not mpv's MixWithOthers (which prevents Now Playing on iOS)
3. ao.h: Adds iOS stub types for CoreAudio HAL types
4. ao_coreaudio_utils.c: Guards macOS code, adds iOS stub implementations
5. ao_audiounit.m, ao_avfoundation.m: Remove the MoviePlayback session mode
6. ao_audiounit.m, ao_avfoundation.m: The session is activated when the sound
   starts, not when the output opens (mono and stereo), and deactivated only
   by the output that activated it

Every change is computed first and the files are written at the end, so a
step that fails leaves the tree as it was.

Usage: python3 patch_ios_audio_stubs.py <mpv_source_dir>
"""
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402

AVF = 'audio/out/ao_avfoundation.m'
AU = 'audio/out/ao_audiounit.m'
AOH = 'audio/out/ao.h'
UTILS = 'audio/out/ao_coreaudio_utils.c'

# ── 1. ao_avfoundation.m: comment out macOS-only device property ────────────

DEVICE_ID = '[p->renderer setAudioOutputDeviceUniqueID:'

# ── 2. The mix options of the session are the app's ─────────────────────────
# mpv 0.38+ adds MixWithOthers by default when not in exclusive mode, which
# prevents iOS from assigning the Now Playing slot to this app (lock screen /
# Control Center widget never appears). On iOS there is no true exclusive
# hardware access anyway. An app that wants to mix sets the option on the
# session itself (mpv_audio_kit: MediaSession.mixWithOthers), and the outputs
# keep it: audiounit sets the category with the mixing options the session
# already has, in place of its block, and avfoundation, which set the
# category with no options and so cleared them, does the same. The block
# must be replaced exactly once and leave no other use of the option: if mpv
# changes its shape, the build stops instead of shipping a session that
# mixes.

MIX = 'AVAudioSessionCategoryOptionMixWithOthers'
MIX_MARKER = 'MAK_IOS_SESSION_MIX_V1'
# The if block: if (!(ao->init_flags & AO_INIT_EXCLUSIVE)) { ...MixWithOthers... }
MIX_BLOCK = (r'\s*if \(!\(ao->init_flags & AO_INIT_EXCLUSIVE\)\)\s*\{[^}]*'
             r'AVAudioSessionCategoryOptionMixWithOthers[^}]*\}')
MIX_OPTIONS = (
    '#define MAK_SESSION_MIX_OPTIONS (AVAudioSessionCategoryOptionMixWithOthers'
    ' | AVAudioSessionCategoryOptionDuckOthers'
    ' | AVAudioSessionCategoryOptionInterruptSpokenAudioAndMixWithOthers)\n'
)
MIX_COMMENT = (
    '    /* ' + MIX_MARKER + ': the mixing options the app put on the session\n'
    '     * stay, and only those (others belong to other categories). mpv set\n'
    '     * MixWithOthers itself, which took the Now Playing slot. */\n'
)
AU_KEEP = (
    '\n' + MIX_COMMENT + MIX_OPTIONS
    + '    options = instance.categoryOptions & MAK_SESSION_MIX_OPTIONS;'
)
AVF_CATEGORY = '    [instance setCategory:AVAudioSessionCategoryPlayback error:nil];\n'
AVF_KEEP = (
    MIX_COMMENT + MIX_OPTIONS
    + '    [instance setCategory:AVAudioSessionCategoryPlayback\n'
    '              withOptions:instance.categoryOptions & MAK_SESSION_MIX_OPTIONS\n'
    '                    error:nil];\n'
)

# ── 3. ao.h: iOS stub types for CoreAudio HAL ──────────────────────────────

AO_H_STUBS = """
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <stdint.h>
typedef uint32_t AudioObjectID;
typedef uint32_t AudioDeviceID;
typedef uint32_t AudioStreamID;
typedef uint32_t AudioObjectPropertyScope;
typedef uint32_t AudioObjectPropertySelector;
typedef struct { AudioObjectPropertySelector mSelector; AudioObjectPropertyScope mScope; uint32_t mElement; } AudioObjectPropertyAddress;
#define kAudioObjectPropertyElementMain 0
#define kAudioObjectPropertyElementWildcard 0xFFFFFFFFu
#define kAudioObjectPropertyScopeGlobal 0x676c6f62
#define kAudioDevicePropertyScopeOutput 0x6f757470
#define kAudioDevicePropertyScopeInput 0x696e7074
#define kAudioObjectSystemObject 1
#define kAudioHardwarePropertyDefaultOutputDevice 0x646f7574
#define kAudioDevicePropertyStreamConfiguration 0x736c6179
#define kAudioDevicePropertyPreferredChannelLayout 0x706c6179
#define kAudioDevicePropertyPreferredChannelsForStereo 0x64636832
#define kAudioDevicePropertyLatency 0x6c746e63
#define kAudioDevicePropertySafetyOffset 0x7366746f
#define kAudioDevicePropertyBufferFrameSize 0x6673697a
#define kAudioDevicePropertyNominalSampleRate 0x6e737274
#define kAudioDevicePropertyStreamFormat 0x73666d74
#define kAudioStreamPropertyPhysicalFormat 0x70666f72
static inline int AudioObjectGetPropertyData(uint32_t a, const void *b, uint32_t c, const void *d, uint32_t *e, void *f) { return -1; }
static inline int AudioObjectGetPropertyDataSize(uint32_t a, const void *b, uint32_t c, const void *d, uint32_t *e) { return -1; }
static inline int AudioObjectSetPropertyData(uint32_t a, const void *b, uint32_t c, const void *d, uint32_t e, const void *f) { return -1; }
static inline int AudioObjectIsPropertySettable(uint32_t a, const void *b, void *c) { return 0; }
static inline int AudioObjectAddPropertyListener(uint32_t a, const void *b, void *c, void *d) { return -1; }
static inline int AudioObjectRemovePropertyListener(uint32_t a, const void *b, void *c, void *d) { return -1; }
#endif
"""

# ── 4. ao_coreaudio_utils.c: guard macOS code + iOS stubs ───────────────────

UTILS_MARKER = 'TARGET_OS_IPHONE_COREAUDIO_UTILS_V2_PATCHED'

UTILS_STUBS = r'''
/* ============================================================
 * iOS stubs for ao_coreaudio_utils.c
 * All CoreAudio HAL APIs are macOS-only; we provide minimal
 * no-op or mach_time-based implementations for iOS.
 * But we keep all format helpers intact so mpv actually plays sound!
 * ============================================================ */
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE

#include <mach/mach_time.h>
#include <stdbool.h>
#include <stdint.h>
#include "audio/out/ao_coreaudio_utils.h"
#include "common/common.h"  // mp_tag_str (otherwise only reached transitively)
#include "common/msg.h"
#include "osdep/endian.h"
#include "audio/format.h"

bool check_ca_st(struct ao *ao, int level, OSStatus code, const char *message) {
    if (code == noErr) return true;
    if (ao) mp_msg(ao->log, level, "%s (%s/%d)\n", message, mp_tag_str(code), (int)code);
    return false;
}

void ca_get_device_list(struct ao *ao, struct ao_device_list *list) {}

static void ca_fill_asbd_raw(AudioStreamBasicDescription *asbd, int mp_format, int samplerate, int num_channels) {
    asbd->mSampleRate       = samplerate;
    asbd->mFormatID         = af_fmt_is_spdif(mp_format) ? kAudioFormat60958AC3 : kAudioFormatLinearPCM;
    asbd->mChannelsPerFrame = num_channels;
    asbd->mBitsPerChannel   = af_fmt_to_bytes(mp_format) * 8;
    asbd->mFormatFlags      = kAudioFormatFlagIsPacked;
    int channels_per_buffer = num_channels;
    if (af_fmt_is_planar(mp_format)) { asbd->mFormatFlags |= kAudioFormatFlagIsNonInterleaved; channels_per_buffer = 1; }
    if (af_fmt_is_float(mp_format)) { asbd->mFormatFlags |= kAudioFormatFlagIsFloat; }
    else if (!af_fmt_is_unsigned(mp_format)) { asbd->mFormatFlags |= kAudioFormatFlagIsSignedInteger; }
    if (BYTE_ORDER == BIG_ENDIAN) asbd->mFormatFlags |= kAudioFormatFlagIsBigEndian;
    asbd->mFramesPerPacket = 1;
    asbd->mBytesPerPacket = asbd->mBytesPerFrame = asbd->mFramesPerPacket * channels_per_buffer * (asbd->mBitsPerChannel / 8);
}

void ca_fill_asbd(struct ao *ao, AudioStreamBasicDescription *asbd) {
    ca_fill_asbd_raw(asbd, ao->format, ao->samplerate, ao->channels.num);
}

bool ca_formatid_is_compressed(uint32_t formatid) {
    switch (formatid) {
    case 'IAC3': case 'iac3': case kAudioFormat60958AC3: case kAudioFormatAC3: return true;
    }
    return false;
}

static uint32_t ca_normalize_formatid(uint32_t formatID) { return ca_formatid_is_compressed(formatID) ? kAudioFormat60958AC3 : formatID; }

bool ca_asbd_equals(const AudioStreamBasicDescription *a, const AudioStreamBasicDescription *b) {
    int flags = kAudioFormatFlagIsPacked | kAudioFormatFlagIsFloat | kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsBigEndian;
    bool spdif = ca_formatid_is_compressed(a->mFormatID) && ca_formatid_is_compressed(b->mFormatID);
    return (a->mFormatFlags & flags) == (b->mFormatFlags & flags) && a->mBitsPerChannel == b->mBitsPerChannel &&
           ca_normalize_formatid(a->mFormatID) == ca_normalize_formatid(b->mFormatID) &&
           (spdif || a->mBytesPerPacket == b->mBytesPerPacket) && (spdif || a->mChannelsPerFrame == b->mChannelsPerFrame) && a->mSampleRate == b->mSampleRate;
}

int ca_asbd_to_mp_format(const AudioStreamBasicDescription *asbd) {
    for (int fmt = 1; fmt < AF_FORMAT_COUNT; fmt++) {
        AudioStreamBasicDescription mp_asbd = {0};
        ca_fill_asbd_raw(&mp_asbd, fmt, asbd->mSampleRate, asbd->mChannelsPerFrame);
        if (ca_asbd_equals(&mp_asbd, asbd)) return af_fmt_is_spdif(fmt) ? AF_FORMAT_S_AC3 : fmt;
    }
    return 0;
}

void ca_print_asbd(struct ao *ao, const char *description, const AudioStreamBasicDescription *asbd) {}

static bool value_is_better(double req, double old, double new) {
    if (new >= req) { return old < req || new <= old; } else { return old < req && new >= old; }
}

bool ca_asbd_is_better(AudioStreamBasicDescription *req, AudioStreamBasicDescription *old, AudioStreamBasicDescription *new) {
    if (new->mChannelsPerFrame > MP_NUM_CHANNELS) return false;
    if (old->mChannelsPerFrame > MP_NUM_CHANNELS) return true;
    if (req->mFormatID != new->mFormatID) return false;
    if (req->mFormatID != old->mFormatID) return true;
    if (!value_is_better(req->mBitsPerChannel, old->mBitsPerChannel, new->mBitsPerChannel)) return false;
    if (!value_is_better(req->mSampleRate, old->mSampleRate, new->mSampleRate)) return false;
    if (!value_is_better(req->mChannelsPerFrame, old->mChannelsPerFrame, new->mChannelsPerFrame)) return false;
    return true;
}

int64_t ca_frames_to_ns(struct ao *ao, uint32_t frames) {
    return MP_TIME_S_TO_NS(frames / (double)ao->samplerate);
}

int64_t ca_get_latency(const AudioTimeStamp *ts) {
    static mach_timebase_info_data_t timebase;
    if (timebase.denom == 0) mach_timebase_info(&timebase);
    uint64_t out = ts->mHostTime;
    uint64_t now = mach_absolute_time();
    if (now > out) return 0;
    return (out - now) * timebase.numer / timebase.denom;
}

#endif /* TARGET_OS_IPHONE */
'''

# ── 5. ao_audiounit.m, ao_avfoundation.m: no MoviePlayback mode ─────────────
# mpv sets AVAudioSessionModeMoviePlayback at every AO init. Apple means that
# mode for video, and it replaced the default mode that the host declares
# (the kit's media session sets .default), so the mode depended on who wrote
# last. The category stays: an app without a media session relies on mpv for
# .playback. Each file must lose exactly this line and keep no other setMode
# call: a call of another shape stops the build. The text read is the one
# with the edits so far, since step 2 already edits ao_audiounit.m.

MOVIE_MODE = '    [instance setMode:AVAudioSessionModeMoviePlayback error:nil];\n'


# ── 6. ao_audiounit.m, ao_avfoundation.m: when the session is active ────────
# session/session_insert.m says the rule. What the app must see at each step:
#   opened paused, mono or stereo   nothing: the other apps play on
#   start, unpause, seek            activated, then the latency of the route
#                                   is read
#   interruption, then start        activated again
#   refused                         an error in the log; the next start tries
#                                   again
#   closed                          deactivated if it was activated here
# The restart of avfoundation on a notification of the renderer is not a start
# of the player, and activates nothing.

SESSION_MARKER = 'MAK_IOS_SESSION_ACTIVE_V1'
PRIV = 'struct priv {\n'
PRIV_NEW = PRIV + '    struct mak_session session;\n'
MAX_CHANNELS = '    NSInteger maxChannels = instance.maximumOutputNumberOfChannels;\n'
PREF_CHANNELS = '    NSInteger prefChannels = MIN(maxChannels, ao->channels.num);\n'
ACTIVATE = (
    '    [instance setActive:YES error:nil];\n'
    '    [instance setPreferredOutputNumberOfChannels:prefChannels error:nil];\n'
)
OPEN = '    mak_session_open(ao, &p->session); // ' + SESSION_MARKER + '\n'
CLOSE = '    mak_session_close(&p->session); // ' + SESSION_MARKER + '\n'

# The channels of a route that is not active are not those of the route.
AU_STEREO = '    if (af_fmt_is_spdif(ao->format) || instance.outputNumberOfChannels <= 2 ||\n'
AU_STEREO_NEW = (
    '    if (af_fmt_is_spdif(ao->format) || ao->channels.num <= 2 || // ' + SESSION_MARKER + '\n'
    '        instance.outputNumberOfChannels <= 2 ||\n'
)
AU_LATENCY = '    p->device_latency = [instance outputLatency];\n'
AU_LATENCY_NEW = (
    '    mak_session_activate(ao, &p->session); // ' + SESSION_MARKER + '\n'
    + AU_LATENCY
)
AU_CLOSE = (
    '    [AVAudioSession.sharedInstance\n'
    '        setActive:NO\n'
    '        withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation\n'
    '        error:nil];\n'
)
# A failed init is not closed by uninit().
AU_FAILED = 'coreaudio_error:\n    return CONTROL_ERROR;\n'
AU_FAILED_NEW = (
    'coreaudio_error:\n'
    '    mak_session_close(&((struct priv *)ao->priv)->session); // ' + SESSION_MARKER + '\n'
    '    return CONTROL_ERROR;\n'
)

AVF_PAUSE = '    } else {\n        [p->synchronizer setRate:1];\n'
AVF_PAUSE_NEW = (
    '    } else {\n'
    '        mak_session_activate(ao, &p->session); // ' + SESSION_MARKER + '\n'
    '        [p->synchronizer setRate:1];\n'
)
AVF_SET_PAUSE = 'static bool set_pause(struct ao *ao, bool paused)\n'
AVF_SET_PAUSE_NEW = (
    '// ' + SESSION_MARKER + ': start() alone is also the restart of a notification.\n'
    'static void mak_start(struct ao *ao)\n'
    '{\n'
    '    struct priv *p = ao->priv;\n'
    '    mak_session_activate(ao, &p->session);\n'
    '    start(ao);\n'
    '}\n'
    '\n'
    + AVF_SET_PAUSE
)
AVF_DRIVER = '    .start          = start,\n'
AVF_DRIVER_NEW = '    .start          = mak_start, // ' + SESSION_MARKER + '\n'
AVF_CLOSE = (
    '    [AVAudioSession.sharedInstance setActive:NO\n'
    '        withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation\n'
    '        error:nil\n'
    '    ];\n'
)


def guard_utils(src):
    """ao_coreaudio_utils.c with its code wrapped in !TARGET_OS_IPHONE and
    the iOS stubs appended."""
    # Find end of license block
    license_end = src.find('*/\n')
    if license_end == -1:
        license_end = 0
    else:
        license_end += 3
    # Walk forward to first non-blank line
    code_start = license_end
    while code_start < len(src) and src[code_start] == '\n':
        code_start += 1
    return (
        src[:code_start]
        + '#if !TARGET_OS_IPHONE\n'
        + src[code_start:]
        + '\n#endif /* !TARGET_OS_IPHONE */\n'
        + UTILS_STUBS
        + '\n#define ' + UTILS_MARKER + ' 1\n'
    )


def apply(p):
    if '//' + DEVICE_ID not in p.text(AVF):
        p.edit(AVF, DEVICE_ID, '//' + DEVICE_ID, 'setAudioOutputDeviceUniqueID')

    if MIX_MARKER not in p.text(AU):
        p.regex(AU, MIX_BLOCK, lambda _: AU_KEEP, 'MixWithOthers block')
        if p.text(AU).count(MIX) != 1:
            p.fail(f'{AU}: MixWithOthers still used after the block went; '
                   f'the session code of mpv changed')
    if MIX_MARKER not in p.text(AVF):
        p.edit(AVF, AVF_CATEGORY, AVF_KEEP, 'avfoundation setCategory')

    if 'TARGET_OS_IPHONE' not in p.text(AOH):
        p.edit(AOH, '#define MPLAYER_AUDIO_OUT_H',
               '#define MPLAYER_AUDIO_OUT_H\n' + AO_H_STUBS)

    if UTILS_MARKER in p.text(UTILS):
        print('ao_coreaudio_utils.c: already patched, skipping')
    else:
        p.write(UTILS, guard_utils(p.text(UTILS)))

    for rel in (AU, AVF):
        text = p.text(rel)
        if 'setMode:' not in text:
            continue
        if text.count('setMode:') != 1:
            p.fail(f'{rel}: expected one MoviePlayback setMode line and no '
                   f'other setMode call; the session code of mpv changed')
            continue
        p.edit(rel, MOVIE_MODE, '', 'MoviePlayback setMode line')

    session = p.asset('session/session_insert.m')
    p.edits(AU, [
        ('struct priv', PRIV, session + PRIV_NEW),
        ('preferred channels', PREF_CHANNELS, ''),
        ('setActive of init', ACTIVATE, OPEN),
        ('stereo output', AU_STEREO, AU_STEREO_NEW),
        ('start', AU_LATENCY, AU_LATENCY_NEW),
        ('setActive of uninit', AU_CLOSE, CLOSE),
        ('failed init', AU_FAILED, AU_FAILED_NEW),
    ], marker=SESSION_MARKER)
    if p.edits(AVF, [
        ('struct priv', PRIV, session + PRIV_NEW),
        ('channels of the route', MAX_CHANNELS + PREF_CHANNELS, ''),
        ('setActive of init', ACTIVATE, OPEN),
        ('set_pause', AVF_SET_PAUSE, AVF_SET_PAUSE_NEW),
        ('unpause', AVF_PAUSE, AVF_PAUSE_NEW),
        ('start of the driver', AVF_DRIVER, AVF_DRIVER_NEW),
    ], marker=SESSION_MARKER):
        p.edit(AVF, AVF_CLOSE, CLOSE, 'setActive of a failed init and of uninit', times=2)


anchor.main(apply, 'patch_ios_audio_stubs', usage='<mpv_source_dir>')
