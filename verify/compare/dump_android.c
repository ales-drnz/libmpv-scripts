/*
 * Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
 * All rights reserved.
 * Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
 */

/* dump_android.c — `compare_release.py dump` for Android, which has no
 * Python: the same lines, with a hash of its own (FNV-1a, 64 bits). Only two
 * dumps of this program are ever compared with each other.
 *
 * Usage, in the directory of the jobs: dump_android <library> <out.tsv>
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct { int id, error; uint64_t userdata; void *data; } event;
typedef struct { int reason, error; } end_file;

static void *(*m_create)(void);
static int (*m_init)(void *);
static int (*m_option)(void *, const char *, const char *);
static char *(*m_get)(void *, const char *);
static void (*m_free)(void *);
static int (*m_command)(void *, const char **);
static event *(*m_wait)(void *, double);
static void (*m_destroy)(void *);

static void *open_player(const char *ao)
{
    void *h = m_create();
    m_option(h, "config", "no");
    m_option(h, "vid", "no");
    m_option(h, "idle", "yes");
    m_option(h, "ao", ao);
    return h;
}

static void put(FILE *out, void *h, const char *property)
{
    char *v = m_get(h, property);
    for (char *p = v; p && *p; p++)
        fputc(*p == '\n' || *p == '\t' ? ' ' : *p, out);
    m_free(v);
}

/* Whether it played something. */
static int play(FILE *out, const char *path, const char *af, char *option)
{
    const char *pcm = "out.pcm";
    remove(pcm);
    void *h = open_player("pcm");
    m_option(h, "ao-pcm-file", pcm);
    m_option(h, "ao-pcm-waveheader", "no");
    m_option(h, "audio-format", "s16");
    int refused = *af && m_option(h, "af", af) < 0;
    char *value = strchr(option, '=');
    if (value) {
        *value++ = 0;
        refused |= m_option(h, option, value) < 0;
    }
    char end[64] = "timeout";
    if (refused) {
        strcpy(end, "refused");
    } else if (m_init(h) < 0) {
        strcpy(end, "no-init");
    } else {
        m_command(h, (const char *[]){"loadfile", path, NULL});
        for (;;) {
            event *e = m_wait(h, 120);
            if (e->id == 0)
                break;
            if (e->id == 7) {
                end_file *d = e->data;
                snprintf(end, sizeof end, "end:%d:%d", d->reason, d->error);
                break;
            }
        }
    }
    m_destroy(h);
    uint64_t hash = 0xcbf29ce484222325u;
    long bytes = 0;
    FILE *f = fopen(pcm, "rb");
    for (int c; f && (c = getc(f)) != EOF; bytes++)
        hash = (hash ^ (uint64_t)c) * 0x100000001b3u;
    if (f)
        fclose(f);
    fprintf(out, "%s %ld %016llx", end, bytes, (unsigned long long)hash);
    return bytes > 0;
}

int main(int argc, char **argv)
{
    void *lib = argc == 3 ? dlopen(argv[1], RTLD_NOW) : NULL;
    FILE *out = lib ? fopen(argv[2], "w") : NULL;
    FILE *jobs = fopen("jobs.tsv", "r");
    if (!lib || !out || !jobs) {
        fprintf(stderr, "dump_android: %s\n", argc == 3 && !lib ? dlerror() : "usage, or a file that does not open");
        return 2;
    }
#define SYM(var, name) if (!(*(void **)&var = dlsym(lib, name))) return 3
    SYM(m_create, "mpv_create");
    SYM(m_init, "mpv_initialize");
    SYM(m_option, "mpv_set_option_string");
    SYM(m_get, "mpv_get_property_string");
    SYM(m_free, "mpv_free");
    SYM(m_command, "mpv_command");
    SYM(m_wait, "mpv_wait_event");
    SYM(m_destroy, "mpv_terminate_destroy");

    void *h = open_player("null");
    if (m_init(h) < 0)
        return 4;
    fputs("version\t", out);
    put(out, h, "mpv-version");
    fputc('\n', out);
    static const char *const lists[] = {"property-list", "command-list", "options",
                                        "decoder-list", "demuxer-lavf-list", "protocol-list"};
    for (int i = 0; i < 6; i++) {
        fprintf(out, "list %s\t", lists[i]);
        put(out, h, lists[i]);
        fputc('\n', out);
    }
    static const char *const facets[] = {"type", "default-value", "min", "max", "choices"};
    char *options = m_get(h, "options"), *save = NULL;
    for (char *o = strtok_r(options, ",", &save); o; o = strtok_r(NULL, ",", &save)) {
        fprintf(out, "option %s\t", o);
        for (int i = 0; i < 5; i++) {
            char name[256];
            snprintf(name, sizeof name, "option-info/%s/%s", o, facets[i]);
            put(out, h, name);
            fputs(i < 4 ? " | " : "\n", out);
        }
    }
    m_free(options);
    m_destroy(h);

    char line[4096];
    while (fgets(line, sizeof line, jobs)) {
        char *field[4], *rest = line;
        line[strcspn(line, "\n")] = 0;
        for (int i = 0; i < 4; i++)
            field[i] = rest ? strsep(&rest, "\t") : "";
        fprintf(out, "%s\t", field[0]);
        /* The network of a phone that just booted comes up late. */
        long at = ftell(out);
        for (int tries = strcmp(field[0], "https") ? 1 : 10; !play(out, field[1], field[2], field[3]) && --tries;) {
            sleep(3);
            fseek(out, at, SEEK_SET);
        }
        fflush(out);
        ftruncate(fileno(out), ftell(out));
        fputc('\n', out);
        fflush(out);
    }
    fclose(out);
    printf("%s: done\n", argv[1]);
    /* The threads of a player that just closed may still hold the library. */
    _exit(0);
}
