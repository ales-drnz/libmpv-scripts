// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// wasapi_output_test.exe <libmpv dll> <work dir>: the music goes on when
// Windows refuses the exclusive mode (patch_exclusive_output.py). mpv opened
// no output then, and with audio-fallback-to-null it played on in silence.
//
// The driver of Wine for PulseAudio refuses every exclusive stream, as
// Windows does with the box "Allow applications to take exclusive control of
// this device" off. run_wine.sh starts a PulseAudio with a null sink.
//   the shared output opens, audio-exclusive-state off
//   audio-exclusive asked for: wasapi still, the state refused, and
//   time-pos runs
//   the same from the start, then a file of another rate
//   not asked for any more: off
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct mpv_handle mpv_handle;

static mpv_handle *(__cdecl *p_create)(void);
static int (__cdecl *p_initialize)(mpv_handle *);
static int (__cdecl *p_set_option_string)(mpv_handle *, const char *, const char *);
static int (__cdecl *p_set_property_string)(mpv_handle *, const char *, const char *);
static int (__cdecl *p_command)(mpv_handle *, const char **);
static void *(__cdecl *p_wait_event)(mpv_handle *, double);
static char *(__cdecl *p_get_property_string)(mpv_handle *, const char *);
static void (__cdecl *p_free)(void *);
static void (__cdecl *p_terminate_destroy)(mpv_handle *);

static int failures;

static void check(int ok, const char *when, const char *what, const char *got)
{
    printf("%s %s: %s (%s)\n", ok ? "ok  " : "FAIL", when, what, got ? got : "none");
    fflush(stdout);
    failures += !ok;
}

static void le(FILE *f, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        fputc(v >> (8 * i) & 255, f);
}

// 10 s of a square wave, 16-bit stereo.
static void write_wav(const char *path, int rate)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    uint32_t size = rate * 4 * 10;
    fputs("RIFF", f); le(f, 36 + size, 4);
    fputs("WAVEfmt ", f); le(f, 16, 4); le(f, 1, 2); le(f, 2, 2);
    le(f, rate, 4); le(f, rate * 4, 4); le(f, 4, 2); le(f, 16, 2);
    fputs("data", f); le(f, size, 4);
    for (int n = 0; n < rate * 10; n++)
        le(f, n / 50 % 2 ? 0x03e803e8 : 0xfc18fc18, 4);
    fclose(f);
}

static double pos(mpv_handle *h)
{
    char *s = p_get_property_string(h, "time-pos");
    double v = s ? atof(s) : -1;
    p_free(s);
    return v;
}

static int is(mpv_handle *h, const char *name, const char *want)
{
    char *s = p_get_property_string(h, name);
    int ok = s && !strcmp(s, want);
    p_free(s);
    return ok;
}

// The output is wasapi in that state and plays, within 10 s.
static void plays(mpv_handle *h, const char *when, const char *state)
{
    DWORD end = GetTickCount() + 10000;
    while ((int)(end - GetTickCount()) > 0 &&
           !(is(h, "current-ao", "wasapi") && is(h, "audio-exclusive-state", state)))
        p_wait_event(h, 0.02);
    char *ao = p_get_property_string(h, "current-ao");
    char *got = p_get_property_string(h, "audio-exclusive-state");
    check(ao && !strcmp(ao, "wasapi"), when, "the output is wasapi", ao);
    check(got && !strcmp(got, state), when, state, got);
    p_free(ao);
    p_free(got);
    double from = pos(h);
    end = GetTickCount() + 10000;
    while ((int)(end - GetTickCount()) > 0 && pos(h) < from + 0.3)
        p_wait_event(h, 0.02);
    char t[64];
    snprintf(t, sizeof t, "%.2f then %.2f s", from, pos(h));
    check(pos(h) >= from + 0.3, when, "it plays", t);
}

static mpv_handle *create(const char *exclusive)
{
    mpv_handle *h = p_create();
    const char *opts[][2] = {{"ao", "wasapi"}, {"audio-fallback-to-null", "yes"},
        {"audio-exclusive", exclusive}, {"loop-file", "inf"}, {"vid", "no"}, {"idle", "yes"},
        {"load-scripts", "no"}, {"osc", "no"}, {"config", "no"},
        {"terminal", "yes"}, {"msg-level", "all=warn"}};
    for (size_t i = 0; i < sizeof opts / sizeof opts[0]; i++)
        p_set_option_string(h, opts[i][0], opts[i][1]);
    check(p_initialize(h) >= 0, "a player", "mpv_initialize", "");
    return h;
}

#define NEED(var, name) \
    if (!(var = (void *)GetProcAddress(dll, name))) { \
        printf("FAIL no %s in the DLL\n", name); return 1; }

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <libmpv dll> <work dir>\n", argv[0]);
        return 2;
    }
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) {
        printf("FAIL LoadLibrary: error %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    NEED(p_create, "mpv_create");
    NEED(p_initialize, "mpv_initialize");
    NEED(p_set_option_string, "mpv_set_option_string");
    NEED(p_set_property_string, "mpv_set_property_string");
    NEED(p_command, "mpv_command");
    NEED(p_wait_event, "mpv_wait_event");
    NEED(p_get_property_string, "mpv_get_property_string");
    NEED(p_free, "mpv_free");
    NEED(p_terminate_destroy, "mpv_terminate_destroy");

    char a[MAX_PATH * 2], b[MAX_PATH * 2];
    snprintf(a, sizeof a, "%s\\a48.wav", argv[2]);
    snprintf(b, sizeof b, "%s\\b44.wav", argv[2]);
    write_wav(a, 48000);
    write_wav(b, 44100);
    const char *load_a[] = {"loadfile", a, NULL}, *load_b[] = {"loadfile", b, NULL};

    mpv_handle *h = create("no");
    p_command(h, load_a);
    plays(h, "shared", "off");
    p_set_property_string(h, "audio-exclusive", "yes");
    plays(h, "asked for", "refused");
    p_set_property_string(h, "audio-exclusive", "no");
    plays(h, "not any more", "off");
    p_terminate_destroy(h);

    h = create("yes");
    p_command(h, load_a);
    plays(h, "from the start", "refused");
    p_command(h, load_b);
    plays(h, "another rate", "refused");
    p_terminate_destroy(h);
    printf(failures ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", failures);
    fflush(stdout);
    return failures ? 1 : 0;
}
