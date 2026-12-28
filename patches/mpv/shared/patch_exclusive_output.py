#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Tells whether the output has the device for itself.

audio-exclusive is a wish. When coreaudio_exclusive does not get hog mode it
logs a warning and plays on, shared, and nothing else says so. The read-only
property audio-exclusive-state does, and it is notified on its own: an output
that opens again for another rate gives no event of audio-output-state.

    off          audio-exclusive is not set, or no output is open
    active       the output has the device for itself
    in-use       another program, or another player of this one, has it
    lost         the output had it, and something in this process released it
    refused      the device or the system does not allow it
    unsupported  the driver has no such mode

Hog mode belongs to the process, and setting it again releases it. A second
player with the same device used to take it from the first, both then played
shared, and the first one to close took it back for good. Now the lock reads
the owner first: the second player says in-use, and leaves the mixing and the
format of the device to the first.

When Windows refuses the exclusive mode, wasapi opened nothing and the player
went on in silence on the null output. It now opens shared, as on macOS, and
says in-use or refused. aaudio is asked what it gave.

PipeWire takes an exclusive stream and refuses it a moment later, when another
one is linked to the sink. mpv opened the output again, exclusive again, and so
on hundreds of times a second without a sound. init now waits for the link,
which is the answer, and without one it connects again as a shared stream.

Files patched
=============

    audio/out/ao.h, internal.h, ao.c   the state of an output
    audio/out/ao_coreaudio_utils.c     the lock and its release
    audio/out/ao_coreaudio_exclusive.c, ao_wasapi.h, ao_wasapi.c,
    ao_wasapi_utils.c, ao_aaudio.c, ao_pipewire.c   what each driver got
    player/audio.c                     the notifications
    player/mak_property_getters.inc, mak_property_table.inc   the property

Runs after patch_audio_output_state.py.

Usage: patch_exclusive_output.py <mpv source dir>
"""
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / '_lib'))
import anchor  # noqa: E402
import property_seam as seam  # noqa: E402

MARKER = 'MAK_EXCLUSIVE_OUTPUT_PATCH_V1'
OUT = 'audio/out/'

AO_H = [
    ('the events',
     '    AO_EVENT_HOTPLUG = 2,\n'
     '};\n',
     '    AO_EVENT_HOTPLUG = 2,\n'
     '    AO_EVENT_MAK_EXCLUSIVE = 4, // ' + MARKER + ': see ao_mak_exclusive()\n'
     '};\n'
     '\n'
     '// ' + MARKER + ': what became of AO_INIT_EXCLUSIVE.\n'
     'enum mak_exclusive {\n'
     '    MAK_EXCLUSIVE_UNSUPPORTED = 0, // the driver says nothing\n'
     '    MAK_EXCLUSIVE_OFF,             // not asked for\n'
     '    MAK_EXCLUSIVE_ACTIVE,\n'
     '    MAK_EXCLUSIVE_IN_USE,          // another process or player has the device\n'
     '    MAK_EXCLUSIVE_LOST,            // the output had it\n'
     '    MAK_EXCLUSIVE_REFUSED,         // by the device or the system\n'
     '};\n'),
    ('ao_hotplug_event',
     'void ao_hotplug_event(struct ao *ao);\n',
     'void ao_hotplug_event(struct ao *ao);\n'
     'enum mak_exclusive ao_mak_exclusive(struct ao *ao); // ' + MARKER + '\n'),
]

INTERNAL_H = [
    ('the events of an output',
     '    atomic_uint events_;\n',
     '    atomic_uint events_;\n'
     '\n'
     '    _Atomic int mak_exclusive; // ' + MARKER + ': enum mak_exclusive\n'),
    ('init_buffer_pre',
     'void init_buffer_pre(struct ao *ao);\n',
     '// ' + MARKER + ': the driver says what it got. From any thread.\n'
     'void ao_mak_set_exclusive(struct ao *ao, enum mak_exclusive state);\n'
     '\n'
     'void init_buffer_pre(struct ao *ao);\n'),
]

AO_C = [
    ('ao_hotplug_event',
     '    ao_add_events(ao, AO_EVENT_HOTPLUG);\n'
     '}\n',
     '    ao_add_events(ao, AO_EVENT_HOTPLUG);\n'
     '}\n'
     '\n'
     '// ' + MARKER + '\n'
     'void ao_mak_set_exclusive(struct ao *ao, enum mak_exclusive state)\n'
     '{\n'
     '    if (atomic_exchange(&ao->mak_exclusive, state) != state)\n'
     '        ao_add_events(ao, AO_EVENT_MAK_EXCLUSIVE);\n'
     '}\n'
     '\n'
     'enum mak_exclusive ao_mak_exclusive(struct ao *ao)\n'
     '{\n'
     '    return ao->init_flags & AO_INIT_EXCLUSIVE ? atomic_load(&ao->mak_exclusive)\n'
     '                                              : MAK_EXCLUSIVE_OFF;\n'
     '}\n'),
]

UTILS_C = [
    ('the lock and its release',
     '    *pid = getpid();\n'
     '    OSStatus err = CA_SET(device, kAudioDevicePropertyHogMode, pid);\n'
     '    if (err != noErr)\n'
     '        *pid = -1;\n'
     '\n'
     '    return err;\n'
     '}\n'
     '\n'
     'OSStatus ca_unlock_device(AudioDeviceID device, pid_t *pid)\n'
     '{\n'
     '    if (*pid == getpid()) {\n'
     '        *pid = -1;\n'
     '        return CA_SET(device, kAudioDevicePropertyHogMode, &pid);\n'
     '    }\n'
     '    return noErr;\n'
     '}\n',
     '    // ' + MARKER + ': a set takes a free device and releases one\n'
     '    // of this process, whatever its value: who has it is read before\n'
     '    // and after. *pid is this process only if this call took it.\n'
     '    *pid = -1;\n'
     '    mp_mutex_lock(&mak_hog_lock);\n'
     '    pid_t owner = -1, me = getpid();\n'
     '    OSStatus err = CA_GET(device, kAudioDevicePropertyHogMode, &owner);\n'
     '    if (err == noErr && owner == -1) {\n'
     '        pid_t set = me;\n'
     '        err = CA_SET(device, kAudioDevicePropertyHogMode, &set);\n'
     '        if (err == noErr)\n'
     '            err = CA_GET(device, kAudioDevicePropertyHogMode, &owner);\n'
     '        if (err == noErr && owner == me)\n'
     '            *pid = me;\n'
     '    }\n'
     '    mp_mutex_unlock(&mak_hog_lock);\n'
     '    return err;\n'
     '}\n'
     '\n'
     'OSStatus ca_unlock_device(AudioDeviceID device, pid_t *pid)\n'
     '{\n'
     '    OSStatus err = noErr;\n'
     '    if (*pid == getpid()) {\n'
     '        // ' + MARKER + ': released meanwhile, a set would take it.\n'
     '        mp_mutex_lock(&mak_hog_lock);\n'
     '        pid_t owner = -1;\n'
     '        err = CA_GET(device, kAudioDevicePropertyHogMode, &owner);\n'
     '        if (err == noErr && owner == *pid)\n'
     '            err = CA_SET(device, kAudioDevicePropertyHogMode, pid);\n'
     '        mp_mutex_unlock(&mak_hog_lock);\n'
     '        *pid = -1;\n'
     '    }\n'
     '    return err;\n'
     '}\n'),
    ('ca_lock_device',
     'OSStatus ca_lock_device(AudioDeviceID device, pid_t *pid)\n',
     '// ' + MARKER + ': two players of this process open at once.\n'
     'static mp_static_mutex mak_hog_lock = MP_STATIC_MUTEX_INITIALIZER;\n'
     '\n'
     'OSStatus ca_lock_device(AudioDeviceID device, pid_t *pid)\n'),
    ('the includes',
     # Not osdep/endian.h: the iOS stubs further down include it again.
     '#include "osdep/mac/compat.h"\n',
     '#include "osdep/mac/compat.h"\n'
     '#include "osdep/threads.h" // ' + MARKER + '\n'),
]

EXCLUSIVE_C = [
    ('the private fields',
     '    bool changed_mixing;\n',
     '    bool changed_mixing;\n'
     '\n'
     '    bool mak_in_use; // ' + MARKER + ': the device is of someone else\n'),
    ('the property listener',
     '    // Check whether we need to reset the compressed output stream.\n',
     '    // ' + MARKER + '\n'
     '    pid_t owner = -1;\n'
     '    if (p->hog_pid == getpid() &&\n'
     '        CA_GET(p->device, kAudioDevicePropertyHogMode, &owner) == noErr &&\n'
     '        owner != p->hog_pid)\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_LOST);\n'
     '\n'
     '    // Check whether we need to reset the compressed output stream.\n'),
    ('the listened properties',
     '    uint32_t selectors[] = {kAudioDevicePropertyDeviceHasChanged,\n'
     '                            kAudioHardwarePropertyDevices};\n'
     '    AudioDeviceID devs[] = {p->device,\n'
     '                            kAudioObjectSystemObject};\n',
     '    uint32_t selectors[] = {kAudioDevicePropertyDeviceHasChanged,\n'
     '                            kAudioDevicePropertyHogMode, // ' + MARKER + '\n'
     '                            kAudioHardwarePropertyDevices};\n'
     '    AudioDeviceID devs[] = {p->device,\n'
     '                            p->device,\n'
     '                            kAudioObjectSystemObject};\n'),
    ('the lock',
     '    CHECK_CA_WARN("failed to set hogmode");\n'
     '\n'
     '    err = ca_disable_mixing(ao, p->device, &p->changed_mixing);\n'
     '    CHECK_CA_WARN("failed to disable mixing");\n',
     '    CHECK_CA_WARN("failed to set hogmode");\n'
     '\n'
     '    // ' + MARKER + ': whoever has the device also has its mixing\n'
     '    // and its format.\n'
     '    if (p->hog_pid == getpid()) {\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_ACTIVE);\n'
     '    } else {\n'
     '        pid_t owner = -1;\n'
     '        p->mak_in_use =\n'
     '            CA_GET(p->device, kAudioDevicePropertyHogMode, &owner) == noErr &&\n'
     '            owner != -1;\n'
     '        if (p->mak_in_use) {\n'
     '            ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_IN_USE);\n'
     '            MP_WARN(ao, "not exclusive: process %d has the device\\n", (int)owner);\n'
     '        } else {\n'
     '            ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_REFUSED);\n'
     '        }\n'
     '    }\n'
     '\n'
     '    if (!p->mak_in_use) {\n'
     '        err = ca_disable_mixing(ao, p->device, &p->changed_mixing);\n'
     '        CHECK_CA_WARN("failed to disable mixing");\n'
     '    }\n'),
    ('the physical format',
     '    ca_change_physical_format_sync(ao, p->stream, hwfmt);\n',
     '    if (!p->mak_in_use) // ' + MARKER + '\n'
     '        ca_change_physical_format_sync(ao, p->stream, hwfmt);\n'),
    ('the physical format put back',
     '    if (!ca_change_physical_format_sync(ao, p->stream, p->original_asbd))\n',
     '    if (!p->mak_in_use && // ' + MARKER + '\n'
     '        !ca_change_physical_format_sync(ao, p->stream, p->original_asbd))\n'),
]

WASAPI_H = [
    ('the exclusive option',
     '    int opt_exclusive;\n',
     '    int opt_exclusive;\n'
     '    bool mak_in_use; // ' + MARKER + ': the device is of someone else\n'),
]

WASAPI_C = [
    ('the includes',
     '#include "ao_wasapi.h"\n',
     '#include "ao_wasapi.h"\n'
     '#include "audio/format.h" // ' + MARKER + '\n'),
    ('the start of the audio thread',
     '    state->init_ok = wasapi_thread_init(ao);\n',
     '    state->init_ok = wasapi_thread_init(ao);\n'
     '    // ' + MARKER + ': refused, it opens shared.\n'
     '    if (state->init_ok && state->opt_exclusive) {\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_ACTIVE);\n'
     '    } else if (state->opt_exclusive && af_fmt_is_pcm(ao->format)) {\n'
     '        bool in_use = state->mak_in_use;\n'
     '        wasapi_thread_uninit(ao);\n'
     '        state->opt_exclusive = 0;\n'
     '        state->init_ok = wasapi_thread_init(ao);\n'
     '        if (state->init_ok) {\n'
     '            MP_WARN(ao, "not exclusive: %s\\n", in_use ?\n'
     '                    "the device is in use" : "the device refused it");\n'
     '            ao_mak_set_exclusive(ao, in_use ? MAK_EXCLUSIVE_IN_USE\n'
     '                                            : MAK_EXCLUSIVE_REFUSED);\n'
     '        }\n'
     '    }\n'),
]

WASAPI_UTILS_C = [
    ('the answer to a format',
     '               waveformat_to_str(&wformat->Format), mp_format_res_str(hr));\n'
     '    return SUCCEEDED(hr);\n',
     '               waveformat_to_str(&wformat->Format), mp_format_res_str(hr));\n'
     '    state->mak_in_use = hr == AUDCLNT_E_DEVICE_IN_USE; // ' + MARKER + '\n'
     '    return SUCCEEDED(hr);\n'),
    ('the answer to the stream',
     '    hr = fix_format(ao, align_hack);\n',
     '    hr = fix_format(ao, align_hack);\n'
     '    state->mak_in_use = hr == AUDCLNT_E_DEVICE_IN_USE; // ' + MARKER + '\n'),
]

AAUDIO_C = [
    ('the open stream',
     '    if (p->device_api < 32) {\n'
     '        int32_t channel_count = p->AAudioStream_getChannelCount(p->stream);\n',
     '    // ' + MARKER + ': the system may give a shared stream instead.\n'
     '    ao_mak_set_exclusive(ao, p->AAudioStream_getSharingMode(p->stream) ==\n'
     '                             AAUDIO_SHARING_MODE_EXCLUSIVE ? MAK_EXCLUSIVE_ACTIVE\n'
     '                                                           : MAK_EXCLUSIVE_REFUSED);\n'
     '\n'
     '    if (p->device_api < 32) {\n'
     '        int32_t channel_count = p->AAudioStream_getChannelCount(p->stream);\n'),
]

PIPEWIRE_C = [
    ('the private fields',
     '    enum init_state init_state;\n',
     '    enum init_state init_state;\n'
     '    // ' + MARKER + ': init waits for an exclusive link.\n'
     '    bool mak_exclusive, mak_paused;\n'),
    ('the latency, which comes before the link',
     '    if (id == SPA_PARAM_Latency) {\n',
     '    // ' + MARKER + ': the first latency comes with the node, before the\n'
     '    // stream is paused, and the one of the link after it.\n'
     '    if (id == SPA_PARAM_Latency && (p->mak_paused || !p->mak_exclusive)) {\n'),
    ('the state of the stream',
     '    if (state == PW_STREAM_STATE_ERROR) {\n',
     '    // ' + MARKER + ': init answers an exclusive stream that is refused.\n'
     '    if (state == PW_STREAM_STATE_PAUSED)\n'
     '        p->mak_paused = true;\n'
     '    if (state == PW_STREAM_STATE_ERROR && p->mak_exclusive &&\n'
     '        p->init_state == INIT_STATE_NONE) {\n'
     '        p->init_state = INIT_STATE_ERROR;\n'
     '        pw_thread_loop_signal(p->loop, false);\n'
     '        return;\n'
     '    }\n'
     '\n'
     '    if (state == PW_STREAM_STATE_ERROR) {\n'),
    ('the wait for the stream',
     '    r = pw_thread_loop_get_time(p->loop, &abstime, 50 * SPA_NSEC_PER_MSEC);\n',
     '    // ' + MARKER + '\n'
     '    int ms = p->mak_exclusive ? 1000 : 50;\n'
     '    r = pw_thread_loop_get_time(p->loop, &abstime, ms * SPA_NSEC_PER_MSEC);\n'),
    ('init',
     'static int init(struct ao *ao)\n'
     '{\n',
     'static int mak_init(struct ao *ao) // ' + MARKER + '\n'
     '{\n'),
    ('the exclusive flag',
     '    if (ao->init_flags & AO_INIT_EXCLUSIVE)\n',
     '    if (p->mak_exclusive)\n'),
    ('the end of init',
     'static void reset(struct ao *ao)\n',
     '// ' + MARKER + ': without an exclusive link, a shared stream.\n'
     'static int init(struct ao *ao)\n'
     '{\n'
     '    struct priv *p = ao->priv;\n'
     '    p->mak_exclusive = ao->init_flags & AO_INIT_EXCLUSIVE;\n'
     '    int r = mak_init(ao);\n'
     '    if (r >= 0 && p->mak_exclusive)\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_ACTIVE);\n'
     '    // Open, or refused for another reason: there was no stream to link.\n'
     '    if (r >= 0 || !p->mak_exclusive || !p->mak_paused)\n'
     '        return r;\n'
     '    bool in_use = p->init_state == INIT_STATE_ERROR;\n'
     '    p->mak_exclusive = false;\n'
     '    p->init_state = INIT_STATE_NONE;\n'
     '    r = mak_init(ao);\n'
     '    if (r >= 0) {\n'
     '        MP_WARN(ao, "not exclusive: %s\\n", in_use ?\n'
     '                "the sink is in use" : "PipeWire did not link the stream");\n'
     '        ao_mak_set_exclusive(ao, in_use ? MAK_EXCLUSIVE_IN_USE\n'
     '                                        : MAK_EXCLUSIVE_REFUSED);\n'
     '    }\n'
     '    return r;\n'
     '}\n'
     '\n'
     'static void reset(struct ao *ao)\n'),
]

AUDIO_C = [
    ('the output closed',
     '    mpctx->ao = NULL;\n'
     '    TA_FREEP(&mpctx->ao_filter_fmt);\n',
     '    mpctx->ao = NULL;\n'
     '    TA_FREEP(&mpctx->ao_filter_fmt);\n'
     '    mp_notify_property(mpctx, "audio-exclusive-state"); // ' + MARKER + '\n'),
    ('the output open',
     '    MP_INFO(mpctx, "AO: [%s] %s\\n", ao_get_name(mpctx->ao),\n',
     '    mp_notify_property(mpctx, "audio-exclusive-state"); // ' + MARKER + '\n'
     '\n'
     '    MP_INFO(mpctx, "AO: [%s] %s\\n", ao_get_name(mpctx->ao),\n'),
    ('the events of the output',
     '    if (mpctx->ao && ao_query_and_reset_events(mpctx->ao, AO_EVENT_RELOAD))\n'
     '        reload_audio_output(mpctx);\n',
     '    // ' + MARKER + '\n'
     '    if (mpctx->ao && ao_query_and_reset_events(mpctx->ao, AO_EVENT_MAK_EXCLUSIVE))\n'
     '        mp_notify_property(mpctx, "audio-exclusive-state");\n'
     '\n'
     '    if (mpctx->ao && ao_query_and_reset_events(mpctx->ao, AO_EVENT_RELOAD))\n'
     '        reload_audio_output(mpctx);\n'),
]

TABLE = (
    '    /* ' + MARKER + ' */\n'
    '    {"audio-exclusive-state", mp_property_mak_exclusive_state},\n'
)

GETTER = (
    '/* ' + MARKER + ' ─── whether the output has the device for itself. */\n'
    'static int mp_property_mak_exclusive_state(void *ctx, struct m_property *prop,\n'
    '                                           int action, void *arg)\n'
    '{\n'
    '    static const char *const names[] = {\n'
    '        [MAK_EXCLUSIVE_UNSUPPORTED] = "unsupported",\n'
    '        [MAK_EXCLUSIVE_OFF] = "off",\n'
    '        [MAK_EXCLUSIVE_ACTIVE] = "active",\n'
    '        [MAK_EXCLUSIVE_IN_USE] = "in-use",\n'
    '        [MAK_EXCLUSIVE_LOST] = "lost",\n'
    '        [MAK_EXCLUSIVE_REFUSED] = "refused",\n'
    '    };\n'
    '    MPContext *mpctx = ctx;\n'
    '    return m_property_strdup_ro(action, arg, names[mpctx->ao ?\n'
    '                                ao_mak_exclusive(mpctx->ao) : MAK_EXCLUSIVE_OFF]);\n'
    '}\n'
    '\n'
)


def apply(p):
    p.edits(OUT + 'ao.h', AO_H)
    p.edits(OUT + 'internal.h', INTERNAL_H)
    p.edits(OUT + 'ao.c', AO_C)
    p.edits(OUT + 'ao_coreaudio_utils.c', UTILS_C)
    p.edits(OUT + 'ao_coreaudio_exclusive.c', EXCLUSIVE_C)
    p.edits(OUT + 'ao_wasapi.h', WASAPI_H)
    p.edits(OUT + 'ao_wasapi_utils.c', WASAPI_UTILS_C)
    p.edits(OUT + 'ao_wasapi.c', WASAPI_C)
    p.edits(OUT + 'ao_aaudio.c', AAUDIO_C)
    p.edits(OUT + 'ao_pipewire.c', PIPEWIRE_C)
    p.edits('player/audio.c', AUDIO_C)
    seam.table(p, TABLE)
    seam.getters(p, GETTER)


anchor.main(apply, 'patch_exclusive_output', marker=MARKER,
            usage='<mpv_src_dir>')
