// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
//
// A libmpv stand-in with the entry points timer_resolution_test.c looks up
// and no import of NtSetTimerResolution, for noimport_check.sh.
__declspec(dllexport) void *mpv_create(void) { return 0; }
__declspec(dllexport) int mpv_initialize(void *h) { (void)h; return -1; }
__declspec(dllexport) int mpv_set_option_string(void *h, const char *n,
                                                const char *v)
{
    (void)h; (void)n; (void)v;
    return -1;
}
__declspec(dllexport) int mpv_command(void *h, const char **a)
{
    (void)h; (void)a;
    return -1;
}
__declspec(dllexport) void *mpv_wait_event(void *h, double t)
{
    (void)h; (void)t;
    return 0;
}
__declspec(dllexport) void mpv_terminate_destroy(void *h) { (void)h; }
