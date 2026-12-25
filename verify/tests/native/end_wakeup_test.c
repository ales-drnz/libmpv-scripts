// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// end_wakeup_test <mode> <fixtures> <tmpdir>: a file cut with "end" before
// the queue of the output is full. The playback starts when the queue is
// full or the audio is over: here it is over first, and the player must
// notice it on its own. The source (stream callback) gives n.aac up to the
// last frame before the cut, lets the player settle, then gives the frame at
// the cut and nothing more. Without the wake-up the player goes on only at
// its next cache update, every 0.25 s while the source is read.
//   end     end=3: the playback starts as the frame comes in (the median of
//           9 loads, whose frame comes at different points of the 0.25 s).
//   length  the same with length=3.
#include <stdatomic.h>
#include <stdbool.h>
#include "playback_test.h"
#include <mpv/stream_cb.h>

#define CUT_SECS 3
#define LOADS 9

static unsigned char *data;
static size_t size;
static atomic_size_t given; // the bytes the source gives

struct source {
    size_t at;
    atomic_bool cancelled;
};

static int64_t src_read(void *cookie, char *buf, uint64_t n)
{
    struct source *s = cookie;
    while (s->at >= atomic_load(&given)) {
        if (atomic_load(&s->cancelled))
            return -1;
        mt_sleep_ms(2);
    }
    size_t left = atomic_load(&given) - s->at;
    n = n > left ? left : n;
    memcpy(buf, data + s->at, n);
    s->at += n;
    return n;
}

static void src_close(void *cookie) { free(cookie); }

static void src_cancel(void *cookie)
{
    atomic_store(&((struct source *)cookie)->cancelled, true);
}

static int src_open(void *user, char *uri, mpv_stream_cb_info *info)
{
    info->cookie = calloc(1, sizeof(struct source));
    info->read_fn = src_read;
    info->close_fn = src_close;
    info->cancel_fn = src_cancel;
    return 0;
}

// The byte where ADTS frame n starts.
static size_t adts_frame(int n)
{
    size_t at = 0;
    while (n-- > 0 && at + 7 < size)
        at += (data[at + 3] & 3) << 11 | data[at + 4] << 3 | data[at + 5] >> 5;
    return at;
}

static int by_value(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    if (argc < 4 || (strcmp(argv[1], "end") && strcmp(argv[1], "length"))) {
        fprintf(stderr, "usage: %s end|length <fixtures> <tmpdir>\n", argv[0]);
        return 2;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/n.aac", argv[2]);
    FILE *f = fopen(path, "rb");
    mt_check(f != NULL, "n.aac opens");
    if (!f)
        return mt_result();
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc(size);
    mt_check(fread(data, 1, size, f) == size, "n.aac read");
    fclose(f);
    // The first frame at the cut or past it, 1024 samples each at 44.1 kHz.
    int cut = (CUT_SECS * 44100 + 1023) / 1024;
    size_t before = adts_frame(cut) + 100, after = adts_frame(cut + 1) + 100;

    mpv_handle *h = pb_create();
    mpv_set_option_string(h, "audio-buffer", "8");
    mpv_set_option_string(h, "ao-null-untimed", "yes");
    mpv_set_option_string(h, argv[1], "3");
    mpv_initialize(h);
    mpv_stream_cb_add_ro(h, "held", NULL, src_open);
    double waits[LOADS];
    int stuck = 0, early = 0;
    for (int n = 0; n < LOADS; n++) {
        atomic_store(&given, before);
        mt_cmd(h, "loadfile", "held://x", NULL, NULL);
        double t0 = mt_now(), sent = -1, started = -1, ended = -1;
        while (ended < 0 && mt_now() - t0 < mt_ceil(5)) {
            // Each load a further ninth of the 0.25 s.
            if (sent < 0 && mt_now() - t0 > 0.5 + n * 0.25 / LOADS) {
                sent = mt_now();
                atomic_store(&given, after);
            }
            mpv_event *e = mpv_wait_event(h, 0.005);
            if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && started < 0)
                started = mt_now();
            if (e->event_id == MPV_EVENT_END_FILE)
                ended = mt_now();
        }
        early += started >= 0 && (sent < 0 || started < sent);
        waits[n] = started < 0 ? 1e9 : started - sent;
        printf("     load %d: started %.3f s after the frame at the cut\n", n, waits[n]);
        if (ended < 0) {
            stuck++;
            mt_cmd(h, "stop", NULL, NULL, NULL);
            while (mpv_wait_event(h, 5)->event_id != MPV_EVENT_END_FILE)
                ;
        }
    }
    qsort(waits, LOADS, sizeof waits[0], by_value);
    mt_check(stuck == 0, "every load starts and ends (%d stuck)", stuck);
    mt_check(early == 0, "none starts before the frame at the cut (%d did)", early);
    mt_check(waits[LOADS / 2] < 0.03, "the start does not wait for the next update "
             "(median %.3f s)", waits[LOADS / 2]);
    mpv_terminate_destroy(h);
    free(data);
    return mt_result();
}
