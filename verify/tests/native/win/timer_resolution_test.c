// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// timer_resolution_test.exe <libmpv dll> <work dir>: the DLL leaves the
// system timer resolution alone by default (patch_timer_resolution.py,
// mpv_audio_kit #12). A Windows program: run_wine.sh builds it with mingw
// and runs it under Wine against a built DLL.
//
// mpv's mp_raw_time_init() picks a policy once per process, in mpv_create:
// "always" asks NtSetTimerResolution for 1 ms at init and keeps it,
// "perwait" asks for it around every short wait of playback, "never" does
// not call it. Upstream's default is "perwait" on Windows 10 and "always"
// when the host's manifest does not declare Windows 10, and either slows
// the rendering of the app that hosts the library. The patch makes "never"
// the default; MPV_HRT still picks another one.
//
// The resolution of the system cannot be read under Wine, so the test
// counts the calls: it puts a counter in the slot of NtSetTimerResolution
// in the DLL's import table before mpv_create, opens a core, plays a looped
// file on ao=null for a while and reports the calls. Each policy runs in a
// child process of its own, as mpv reads it once per process:
//   MPV_HRT unset    no call, the default of the patch
//   MPV_HRT=always   at least one call
//   MPV_HRT=perwait  at least one call, during playback
// The two controls show that the counter sees the calls of this build; a
// DLL without the patch fails on the first line, and a DLL without the
// import fails too, since nothing it does could be counted. It prints
// RESULT PASS and exits 0.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct mpv_handle mpv_handle;
typedef struct {
    int event_id, error;
    uint64_t reply_userdata;
    void *data;
} mpv_event;
enum { EVENT_SHUTDOWN = 1, EVENT_FILE_LOADED = 8 };

static mpv_handle *(__cdecl *p_create)(void);
static int (__cdecl *p_initialize)(mpv_handle *);
static int (__cdecl *p_set_option_string)(mpv_handle *, const char *, const char *);
static int (__cdecl *p_command)(mpv_handle *, const char **);
static mpv_event *(__cdecl *p_wait_event)(mpv_handle *, double);
static void (__cdecl *p_terminate_destroy)(mpv_handle *);

static volatile LONG calls;

// Takes the place of NtSetTimerResolution: counts and changes nothing.
static LONG NTAPI fake_set_timer_resolution(ULONG requested, BOOLEAN set,
                                            PULONG actual)
{
    (void)set;
    InterlockedIncrement(&calls);
    if (actual)
        *actual = requested;
    return 0; // STATUS_SUCCESS
}

// Points the DLL's import of ntdll!NtSetTimerResolution at the counter.
// Returns the slots changed: 0 when the DLL does not import it.
static int hook_import(HMODULE mod)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return 0;
    int hooked = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d =
             (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress);
         d->Name; d++) {
        if (_stricmp((const char *)(base + d->Name), "ntdll.dll"))
            continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base +
            (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            IMAGE_IMPORT_BY_NAME *by_name =
                (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((const char *)by_name->Name, "NtSetTimerResolution"))
                continue;
            DWORD old;
            if (!VirtualProtect(&slots->u1.Function, sizeof slots->u1.Function,
                                PAGE_READWRITE, &old))
                continue;
            slots->u1.Function = (ULONG_PTR)fake_set_timer_resolution;
            VirtualProtect(&slots->u1.Function, sizeof slots->u1.Function, old,
                           &old);
            hooked++;
        }
    }
    return hooked;
}

// 0.1 s of silence, 8 kHz mono 16-bit.
static int write_wav(const char *path)
{
    static const unsigned char head[44] = {
        'R','I','F','F', 0x64,0x06,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0, 1,0, 0x40,0x1F,0,0, 0x80,0x3E,0,0, 2,0, 16,0,
        'd','a','t','a', 0x40,0x06,0,0};
    static const unsigned char zero[1600];
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    fwrite(head, 1, sizeof head, f);
    fwrite(zero, 1, sizeof zero, f);
    fclose(f);
    return 1;
}

#define NEED(var, name) \
    if (!(var = (void *)GetProcAddress(dll, name))) { \
        printf("ERROR no %s in the DLL\n", name); return 1; }

// The child: one core, a second of looped playback, then "CALLS <n>".
static int child(const char *dll_path, const char *dir)
{
    HMODULE dll = LoadLibraryA(dll_path);
    if (!dll) {
        printf("ERROR LoadLibrary: error %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    NEED(p_create, "mpv_create");
    NEED(p_initialize, "mpv_initialize");
    NEED(p_set_option_string, "mpv_set_option_string");
    NEED(p_command, "mpv_command");
    NEED(p_wait_event, "mpv_wait_event");
    NEED(p_terminate_destroy, "mpv_terminate_destroy");
    if (!hook_import(dll)) {
        printf("NOIMPORT\n");
        return 0;
    }

    char file[MAX_PATH * 2];
    snprintf(file, sizeof file, "%s\\tone.wav", dir);
    if (!write_wav(file)) {
        printf("ERROR cannot write %s\n", file);
        return 1;
    }
    mpv_handle *h = p_create();
    if (!h) {
        printf("ERROR mpv_create\n");
        return 1;
    }
    const char *opts[][2] = {{"ao", "null"}, {"vid", "no"},
        {"loop-file", "inf"}, {"idle", "yes"}, {"load-scripts", "no"},
        {"osc", "no"}, {"terminal", "no"}, {"config", "no"}};
    for (size_t i = 0; i < sizeof opts / sizeof opts[0]; i++)
        p_set_option_string(h, opts[i][0], opts[i][1]);
    if (p_initialize(h) < 0) {
        printf("ERROR mpv_initialize\n");
        return 1;
    }
    const char *load[] = {"loadfile", file, NULL};
    int loaded = 0;
    if (p_command(h, load) >= 0) {
        for (int i = 0; i < 200 && !loaded; i++) {
            mpv_event *e = p_wait_event(h, 0.05);
            loaded = e->event_id == EVENT_FILE_LOADED;
            if (e->event_id == EVENT_SHUTDOWN)
                break;
        }
    }
    if (!loaded) {
        printf("ERROR the file never loaded\n");
        return 1;
    }
    // A second of playback: ten loops of the file, and the playloop's
    // short waits.
    for (int i = 0; i < 20; i++)
        p_wait_event(h, 0.05);
    p_terminate_destroy(h);
    printf("CALLS %ld\n", (long)calls);
    return 0;
}

// Runs the child with MPV_HRT set to hrt (NULL: unset). Returns the calls,
// -1 when the DLL does not import the function, -2 on an error.
static long run_child(const char *self, const char *dll, const char *dir,
                      const char *hrt, char *out, size_t out_size)
{
    char cmd[MAX_PATH * 4];
    snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" \"%s\" --child", self, dll, dir);
    SetEnvironmentVariableA("MPV_HRT", hrt);

    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return -2;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si = {sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    CloseHandle(wr);
    SetEnvironmentVariableA("MPV_HRT", NULL);
    if (!ok) {
        CloseHandle(rd);
        snprintf(out, out_size, "CreateProcess: error %lu",
                 (unsigned long)GetLastError());
        return -2;
    }
    size_t len = 0;
    DWORD n;
    while (len + 1 < out_size &&
           ReadFile(rd, out + len, (DWORD)(out_size - 1 - len), &n, NULL) && n)
        len += n;
    out[len] = 0;
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (strstr(out, "NOIMPORT"))
        return -1;
    const char *c = strstr(out, "CALLS ");
    if (code != 0 || !c)
        return -2;
    return strtol(c + 6, NULL, 10);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <libmpv dll> <work dir>\n", argv[0]);
        return 2;
    }
    char dll[MAX_PATH], dir[MAX_PATH], self[MAX_PATH];
    if (!GetFullPathNameA(argv[1], sizeof dll, dll, NULL) ||
        !GetFullPathNameA(argv[2], sizeof dir, dir, NULL) ||
        !GetModuleFileNameA(NULL, self, sizeof self)) {
        printf("FAIL the paths of the arguments\n");
        return 1;
    }
    if (argc > 3 && !strcmp(argv[3], "--child"))
        return child(dll, dir);

    static const struct {
        const char *hrt, *label;
        int want_calls;
    } cases[] = {
        {NULL, "the default", 0},
        {"always", "MPV_HRT=always", 1},
        {"perwait", "MPV_HRT=perwait", 1},
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char out[4096];
        long n = run_child(self, dll, dir, cases[i].hrt, out, sizeof out);
        if (n == -1) {
            // Without the import the counter sees no call, the controls
            // included: the default would pass on a count of nothing.
            // A build that calls it some other way must be counted
            // some other way.
            printf("FAIL the DLL does not import NtSetTimerResolution: "
                   "the counter cannot see the calls\n");
            failures++;
            break;
        }
        if (n == -2) {
            printf("FAIL %s: the child did not report\n", cases[i].label);
            printf("%s\n", out);
            failures++;
            continue;
        }
        int ok = cases[i].want_calls ? n > 0 : n == 0;
        printf("%s %s: %ld calls of NtSetTimerResolution\n",
               ok ? "    " : "FAIL", cases[i].label, n);
        failures += !ok;
    }
    printf(failures ? "RESULT FAIL (%d)\n" : "RESULT PASS\n", failures);
    fflush(stdout);
    return failures ? 1 : 0;
}
