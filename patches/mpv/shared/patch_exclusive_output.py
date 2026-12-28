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
    unsupported  the driver ignores the option, or the device refused it
    requested    PipeWire: asked, and the server does not answer

Hog mode belongs to the process, and setting it again releases it. A second
player with the same device used to take it from the first, both then played
shared, and the first one to close took it back for good. Now the lock reads
the owner first: the second player says in-use, and leaves the mixing and the
format of the device to the first.

wasapi opens in exclusive mode or not at all. aaudio is asked what it gave.

Files patched
=============

    audio/out/ao.h, internal.h, ao.c   the state of an output
    audio/out/ao_coreaudio_utils.c     the lock and its release
    audio/out/ao_coreaudio_exclusive.c, ao_wasapi.c, ao_aaudio.c,
    ao_pipewire.c                      what each driver got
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
     '    MAK_EXCLUSIVE_UNSUPPORTED = 0, // the driver says nothing, or was refused\n'
     '    MAK_EXCLUSIVE_OFF,             // not asked for\n'
     '    MAK_EXCLUSIVE_ACTIVE,\n'
     '    MAK_EXCLUSIVE_IN_USE,          // another process or player has the device\n'
     '    MAK_EXCLUSIVE_LOST,            // the output had it\n'
     '    MAK_EXCLUSIVE_REQUESTED,       // asked, with no answer\n'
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

WASAPI_C = [
    ('the exclusive option',
     '    state->opt_exclusive |= ao->init_flags & AO_INIT_EXCLUSIVE;\n',
     '    state->opt_exclusive |= ao->init_flags & AO_INIT_EXCLUSIVE;\n'
     '    // ' + MARKER + ': it opens so, or not at all.\n'
     '    if (state->opt_exclusive)\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_ACTIVE);\n'),
]

AAUDIO_C = [
    ('the open stream',
     '    if (p->device_api < 32) {\n'
     '        int32_t channel_count = p->AAudioStream_getChannelCount(p->stream);\n',
     '    // ' + MARKER + ': the system may give a shared stream instead.\n'
     '    if (p->AAudioStream_getSharingMode(p->stream) == AAUDIO_SHARING_MODE_EXCLUSIVE)\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_ACTIVE);\n'
     '\n'
     '    if (p->device_api < 32) {\n'
     '        int32_t channel_count = p->AAudioStream_getChannelCount(p->stream);\n'),
]

PIPEWIRE_C = [
    ('the exclusive flag',
     '    if (ao->init_flags & AO_INIT_EXCLUSIVE)\n'
     '        flags |= PW_STREAM_FLAG_EXCLUSIVE;\n',
     '    if (ao->init_flags & AO_INIT_EXCLUSIVE) {\n'
     '        flags |= PW_STREAM_FLAG_EXCLUSIVE;\n'
     '        ao_mak_set_exclusive(ao, MAK_EXCLUSIVE_REQUESTED); // ' + MARKER + '\n'
     '    }\n'),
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
    '        [MAK_EXCLUSIVE_REQUESTED] = "requested",\n'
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
    p.edits(OUT + 'ao_wasapi.c', WASAPI_C)
    p.edits(OUT + 'ao_aaudio.c', AAUDIO_C)
    p.edits(OUT + 'ao_pipewire.c', PIPEWIRE_C)
    p.edits('player/audio.c', AUDIO_C)
    seam.table(p, TABLE)
    seam.getters(p, GETTER)


anchor.main(apply, 'patch_exclusive_output', marker=MARKER,
            usage='<mpv_src_dir>')
