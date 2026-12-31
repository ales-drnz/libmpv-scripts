// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// ios_session_test <audiounit|avfoundation>: when an output of iOS activates
// the audio session of the app (patches/mpv/ios/session/session_insert.m). It
// drives the patched driver as audio/out/buffer.c does, in an iOS simulator
// (ios_session_test.sh), and records the calls the session gets: they go on
// to the real one, but for the refusal, which stands for a call under way.
//   opened paused, stereo and mono   no activation, no deactivation at its end
//   started                          one activation before the sound, at every
//                                    start (after an interruption too), and
//                                    one deactivation as it closes
//   refused, then started again      the second start activates it
//   six channels                     activated as it opens, as mpv does
//   a second output opened paused while the first one plays, then closed: the
//                                    session of the first one stays active
#import <AVFoundation/AVFoundation.h>
#import <objc/runtime.h>
#include <stdatomic.h>
#include "audio/out/ao.h"
#include "audio/out/internal.h"
#include "audio/format.h"
#include "common/msg.h"
#include "ta/ta_talloc.h"

extern const struct ao_driver audio_out_audiounit, audio_out_avfoundation;

static int on, off, refuse, fails, errors;
static atomic_int reads;

#define CHECK(ok, ...) do { \
    int ok_ = (ok); \
    printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); \
    fflush(stdout); \
    fails += !ok_; \
} while (0)

@interface AVAudioSession (Test)
- (BOOL)testSetActive:(BOOL)active error:(NSError **)error;
- (BOOL)testSetActive:(BOOL)active withOptions:(NSUInteger)options error:(NSError **)error;
@end
static int nested; // the short form may call the long one
@implementation AVAudioSession (Test)
- (BOOL)count:(BOOL)active
{
    if (!nested)
        *(active ? &on : &off) += 1;
    return !(active && refuse);
}
- (BOOL)testSetActive:(BOOL)active error:(NSError **)error
{
    if (![self count:active])
        return NO;
    nested++;
    BOOL r = [self testSetActive:active error:error];
    nested--;
    return r;
}
- (BOOL)testSetActive:(BOOL)active withOptions:(NSUInteger)options error:(NSError **)error
{
    if (![self count:active])
        return NO;
    nested++;
    BOOL r = [self testSetActive:active withOptions:options error:error];
    nested--;
    return r;
}
@end

// What the drivers use of mpv.
int ao_read_data(struct ao *ao, void **data, int samples, int64_t out_time_ns, bool *eof,
                 bool pad_silence, bool blocking)
{
    if (eof)
        *eof = false;
    for (int n = 0; n < ao->num_planes; n++)
        memset(data[n], 0, samples * ao->sstride);
    reads++;
    return samples;
}
void ao_stop_streaming(struct ao *ao) {}
void ao_request_reload(struct ao *ao) {}
void mp_msg(struct mp_log *log, int lev, const char *format, ...)
{
    errors += lev <= MSGL_ERR;
}
int mp_msg_level(struct mp_log *log)
{
    return MSGL_ERR;
}

static struct ao *open_ao(const struct ao_driver *d, int channels)
{
    struct ao *ao = talloc_zero(NULL, struct ao);
    ao->driver = d;
    ao->samplerate = 48000;
    ao->format = AF_FORMAT_FLOATP;
    mp_chmap_from_channels(&ao->channels, channels);
    ao->priv = talloc_zero_size(ao, d->priv_size);
    int r = d->init(ao);
    CHECK(r == CONTROL_OK, "%d channels: opened", channels);
    int planar = af_fmt_is_planar(ao->format);
    ao->num_planes = planar ? ao->channels.num : 1;
    ao->sstride = af_fmt_to_bytes(ao->format) * (planar ? 1 : ao->channels.num);
    return ao;
}

static void close_ao(struct ao *ao)
{
    ao->driver->uninit(ao);
    talloc_free(ao);
}

static void clear(void)
{
    on = off = errors = 0;
    reads = 0;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        const struct ao_driver *d = argc > 1 && !strcmp(argv[1], "avfoundation")
                                        ? &audio_out_avfoundation : &audio_out_audiounit;
        Class c = AVAudioSession.class;
        method_exchangeImplementations(
            class_getInstanceMethod(c, @selector(setActive:error:)),
            class_getInstanceMethod(c, @selector(testSetActive:error:)));
        method_exchangeImplementations(
            class_getInstanceMethod(c, @selector(setActive:withOptions:error:)),
            class_getInstanceMethod(c, @selector(testSetActive:withOptions:error:)));

        for (int channels = 1; channels <= 2; channels++) {
            clear();
            struct ao *ao = open_ao(d, channels);
            CHECK(on == 0, "opened paused: not activated (%d)", on);
            close_ao(ao);
            CHECK(off == 0, "closed with no sound: not deactivated (%d)", off);
        }

        clear();
        struct ao *ao = open_ao(d, 2);
        d->start(ao);
        CHECK(on == 1, "started: activated (%d)", on);
        usleep(500000);
        CHECK(reads > 0, "the sound is asked for (%d)", reads);
        d->reset(ao);
        d->start(ao);
        CHECK(on == 2, "started again: activated again (%d)", on);
        if (d->set_pause) {
            d->set_pause(ao, true);
            CHECK(on == 2, "paused: no change");
            d->set_pause(ao, false);
            CHECK(on == 3, "unpaused: activated (%d)", on);
        }
        CHECK(off == 0, "never deactivated while it is open (%d)", off);

        int before = on;
        struct ao *second = open_ao(d, 2);
        close_ao(second);
        CHECK(on == before && off == 0, "a second output with no sound leaves it active");
        close_ao(ao);
        CHECK(off == 1, "closed: deactivated (%d)", off);

        clear();
        ao = open_ao(d, 2);
        refuse = 1;
        d->start(ao);
        CHECK(on == 1 && errors > 0, "refused: asked for, and an error in the log");
        refuse = 0;
        d->reset(ao);
        reads = 0;
        d->start(ao);
        usleep(500000);
        CHECK(on == 2 && reads > 0, "the next start gives the sound (%d)", reads);
        close_ao(ao);
        CHECK(off == 1, "and it is deactivated at the end (%d)", off);

        clear();
        ao = open_ao(d, 6);
        CHECK(on == 1, "six channels: activated as it opens (%d)", on);
        close_ao(ao);
        CHECK(off == 1, "and deactivated as it closes (%d)", off);
    }
    printf(fails ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", fails);
    return fails != 0;
}
