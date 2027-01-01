// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// DASH manifests opened by two threads at once, as two players do, or one that
// opens the next entry ahead (patch_ffmpeg_dash_threads.py), on the patched
// FFmpeg of network_test.sh and the libxml2 of the system, whose version is
// printed. The media of the manifest is not there, so that an open is little
// more than the parsing: every one has to say so, the process has to live, and
// LeakSanitizer has to find nothing at the end.
// Usage: dash_threads_test <file.mpd> <opens of each thread>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include <libavformat/avformat.h>
#include <libxml/parser.h>

enum { THREADS = 2 };

static const char *file;
static int opens;

static void *open_all(void *wrong)
{
    for (int n = 0; n < opens; n++) {
        AVFormatContext *fc = NULL;
        int err = avformat_open_input(&fc, file, NULL, NULL);
        if (err != AVERROR(ENOENT) && !(*(int *)wrong)++)
            printf("open %d: %s\n", n, err < 0 ? av_err2str(err) : "opened");
        avformat_close_input(&fc);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    pthread_t threads[THREADS];
    int wrong[THREADS] = {0}, all = 0;
    if (argc < 3)
        return 2;
    file = argv[1];
    opens = atoi(argv[2]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    av_log_set_level(AV_LOG_FATAL);
    printf("libxml2 %s\n", xmlParserVersion);
    for (int n = 0; n < THREADS; n++)
        if (pthread_create(&threads[n], NULL, open_all, &wrong[n]))
            return 2;
    for (int n = 0; n < THREADS; n++) {
        pthread_join(threads[n], NULL);
        all += wrong[n];
    }
    printf("%s every manifest is read (%d of %d are not)\n", all ? "FAIL" : "ok  ", all, THREADS * opens);
    printf("RESULT %s\n", all ? "FAIL (1)" : "PASS");
    return all != 0;
}
