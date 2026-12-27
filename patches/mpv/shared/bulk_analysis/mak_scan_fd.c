/* MAK_WAVEFORM_PATCH_V5 ─── the descriptors of fd:// sources.
 *
 * A loaded fd://N file keeps a duplicate of N of its own, which each pass
 * duplicates again. See mak_scan.c. */
#include "audio/mak_scan_internal.h"

/* The text after "://" of an fd://N or fdclose://N URL, NULL for others. */
const char *mak_scan_fd_num(const char *url)
{
    const char *sep = strstr(url, "://");
    if (sep && (mak_scan_scheme_is(url, sep, "fd") ||
                mak_scan_scheme_is(url, sep, "fdclose")))
        return sep + 3;
    return NULL;
}

#if MAK_SCAN_FD_IO
/* The duplicate of N that a loaded fd://N or fdclose://N file keeps, by
 * its demuxer: taken by the first start of the file (the FILE_LOADED kick,
 * whatever the flags) and closed with the file. A later start, when the
 * waveform or the loudness is turned on, duplicates this one and not N:
 * the app may have closed N and reused the number by then. [why] says why
 * there is none. One entry per loaded file of every player of the process,
 * in a list under g_held_lock, as each player has a core thread of its
 * own. */
struct scan_held {
    struct scan_held *next;
    struct demuxer *demuxer;
    int fd;
    const char *why;
};
static struct scan_held *g_held;
static mp_mutex g_held_lock = MP_STATIC_MUTEX_INITIALIZER;

/* The link to the entry of [demuxer], or to the end of the list. Under
 * g_held_lock. */
static struct scan_held **scan_held_of(struct demuxer *demuxer)
{
    struct scan_held **e = &g_held;
    while (*e && (*e)->demuxer != demuxer)
        e = &(*e)->next;
    return e;
}

void mak_scan_drop_fd(struct demuxer *demuxer)
{
    mp_mutex_lock(&g_held_lock);
    struct scan_held **link = scan_held_of(demuxer), *e = *link;
    if (demuxer && e) {
        *link = e->next;
        if (e->fd >= 0)
            mak_scan_close_fd(e->fd);
        free(e);
    }
    mp_mutex_unlock(&g_held_lock);
}

/* A duplicate of the descriptor N names ([num] is the text after "://"),
 * taken on the core thread while N is the player's file. -1, with the
 * reason in [why], when the source cannot be read ahead of time: N is not
 * an open descriptor, or not a regular file (a pipe from a cloud
 * provider). */
static int scan_dup_fd(const char *num, const char **why_out)
{
    char *end = NULL;
    errno = 0;
    long n = strtol(num, &end, 0);   /* as mpv's stream_file parses it */
    struct stat st;
    const char *why = NULL;
    if (errno || !end || end == num || *end || n < 0 || n > INT_MAX)
        why = "not a descriptor number";
    else if (fstat((int)n, &st) < 0)
        why = "not an open descriptor";
    else if (!S_ISREG(st.st_mode))
        why = "not a regular file";
    int fd = why ? -1 : fcntl((int)n, F_DUPFD_CLOEXEC, 0);
    if (!why && fd < 0)
        why = "cannot be duplicated";
    *why_out = why;
    return fd;
}

/* Takes the duplicate the file of [demuxer] keeps, once per file. Out of
 * memory nothing is held, and a pass duplicates N itself. */
void mak_scan_hold_fd(const char *url, struct demuxer *demuxer)
{
    const char *num = mak_scan_fd_num(url);
    if (!num || !demuxer)
        return;
    mp_mutex_lock(&g_held_lock);
    struct scan_held **link = scan_held_of(demuxer);
    if (!*link) {
        struct scan_held *e = calloc(1, sizeof(*e));
        if (e) {
            e->demuxer = demuxer;
            e->fd = scan_dup_fd(num, &e->why);
            *link = e;
        }
    }
    mp_mutex_unlock(&g_held_lock);
}

/* A duplicate of the file's own for one pass, of N when the file holds
 * none. -1, with a warning, when the source cannot be read ahead of time. */
int mak_scan_file_fd(const char *url, struct demuxer *demuxer,
                        struct mp_log *log)
{
    const char *why = NULL;
    int fd = -1;
    mp_mutex_lock(&g_held_lock);
    struct scan_held *e = demuxer ? *scan_held_of(demuxer) : NULL;
    if (e) {
        why = e->why;
        if (e->fd >= 0) {
            fd = fcntl(e->fd, F_DUPFD_CLOEXEC, 0);
            if (fd < 0)
                why = "cannot be duplicated";
        }
    }
    mp_mutex_unlock(&g_held_lock);
    if (!e)
        fd = scan_dup_fd(mak_scan_fd_num(url), &why);
    if (fd < 0 && log)
        mp_warn(log, "analysis: the descriptor source is %s, the waveform "
                "grows from playback and the loudness scan is unavailable\n",
                why ? why : "not open");
    return fd;
}
#endif
