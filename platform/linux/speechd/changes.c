/*
 * changes.c - whether the files the engine reads as it starts are still as they
 * were then: the settings, the list of voices and the user's exceptions. The
 * module looks before each message, and starts the engine again when one of them
 * is not (speaker.c), so that what a user changes is heard in the next message.
 *
 * A look is a stat of each file, some thirty of them and as many microseconds.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "module.h"

#include "linux_platform.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

enum { VOICES, SYSTEM_SETTINGS, SETTINGS, LEXICONS, FIRST_LEXICON, MOST_FILES = 64 };

/* What tells one state of a file from another; all 0 when there is none. */
typedef struct state {
    long long size, seconds, nanoseconds, node;
} state;

static state g_states[MOST_FILES];

/* the k-th file's name, 0 after the last */
static int file_name(int k, char *path, size_t size)
{
    const char *const user = oo_linux_user_folder(), *const folder = user ? user : "/nonexistent";
    int n;
    if (k == VOICES) {
        n = snprintf(path, size, "%s/PlusSettings/UserVoices.vcn", folder);
    } else if (k == SYSTEM_SETTINGS) {
        n = snprintf(path, size, "%s/settings.conf", oo_linux_system_folder());
    } else if (k == SETTINGS) {
        n = snprintf(path, size, "%s/settings.conf", folder);
    } else if (k == LEXICONS) {
        n = snprintf(path, size, "%s/Lexicon", folder); /* the folder: files that come and go, by any name */
    } else {
        const int language = k < MOST_FILES ? sd_language_number(k - FIRST_LEXICON) : 0;
        if (!language) return 0;
        n = snprintf(path, size, "%s/Lexicon/%05d.exc", folder, language);
    }
    if (n < 0 || (size_t)n >= size) path[0] = 0;
    return 1;
}

static state look(const char *path)
{
    struct stat st;
    state s = {0, 0, 0, 0};
    if (path[0] && !stat(path, &st)) {
        s.size = (long long)st.st_size;
        s.seconds = (long long)st.st_mtim.tv_sec;
        s.nanoseconds = (long long)st.st_mtim.tv_nsec;
        s.node = (long long)st.st_ino;
    }
    return s;
}

static int same(const state *a, const state *b)
{
    return a->size == b->size && a->seconds == b->seconds && a->nanoseconds == b->nanoseconds && a->node == b->node;
}

void sd_files_before(void)
{
    char path[PATH_MAX];
    int k;
    for (k = 0; file_name(k, path, sizeof path); ++k) g_states[k] = look(path);
}

/* The engine's start makes the folders and writes the list of voices, when what
 * is installed changed: that is no change to start again for. */
void sd_files_after(void)
{
    char path[PATH_MAX];
    if (file_name(VOICES, path, sizeof path)) g_states[VOICES] = look(path);
    if (!g_states[LEXICONS].node && file_name(LEXICONS, path, sizeof path)) g_states[LEXICONS] = look(path);
}

int sd_files_changed(void)
{
    char path[PATH_MAX];
    int k;
    for (k = 0; file_name(k, path, sizeof path); ++k) {
        const state now = look(path);
        if (!same(&now, &g_states[k])) return 1;
    }
    return 0;
}
