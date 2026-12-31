/*
 * linux_platform.h - what the files of the Linux layer share: names as UTF-8
 * and as the engine's UTF-16, OpenOrpheus's own folders, and the state built
 * and let go of. src/platform.h itself is in linux.c and files.c.
 */
#ifndef OO_LINUX_PLATFORM_H
#define OO_LINUX_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* UTF-8 to UTF-16 and back, `size` units of room with the terminator; the
 * units written without it, or -1 when it does not fit. A byte that is no
 * UTF-8 becomes the lone surrogate 0xDC00 + byte and comes back as that byte,
 * so that any file name survives. */
int oo_linux_to_utf16(const char *s, uint16_t *out, size_t size);
int oo_linux_to_utf8(const uint16_t *s, char *out, size_t size);

/* The folder that holds Language (the voices and the languages' rules), or
 * NULL when there is none: docs/linux.md says where it is looked for. */
const char *oo_linux_data_folder(void);

/* OpenOrpheus's folder for the user's settings, or NULL when the user has no
 * home. Not made here. */
const char *oo_linux_user_folder(void);

/* The folder of the settings for everyone who uses the computer:
 * /etc/openorpheus, or the one the environment variable OPENORPHEUS_ETC names.
 * Not made here. */
const char *oo_linux_system_folder(void);

/* A folder made, with those above it that are missing: 1 when it is there. */
int oo_linux_make_folder(const char *path);

/* A folder's files kept from changing by another of OpenOrpheus's programs, by a
 * lock on a file in it: what oo_linux_unlock takes, or -1 when there is no lock
 * to be had (the folder cannot be written, or two seconds went by). */
int oo_linux_lock(const char *folder);
void oo_linux_unlock(int lock);

/* The file this code is in: the program, or libopenorpheus.so. */
const char *oo_linux_module_file(void);

/* A setting by the name it has in settings.conf, the user's file before the
 * system's: 0 when neither has it. The files are read at the first question. */
int oo_linux_setting(const char *name, char value[80]);

/* The settings files read again at the next question (files.c). */
void oo_linux_settings_forget(void);

/* A line of settings.conf, changed in place, as its name and value: 0 when it is
 * neither, a comment or an empty line. */
int oo_linux_settings_line(char *line, char **name, char **value);

/* What oo_plat_close closes, by the int each starts with: files and mappings of
 * them (files.c), and semaphores (linux.c). */
enum { OO_HANDLE_FILE, OO_HANDLE_MAPPING, OO_HANDLE_SEMAPHORE };
void oo_linux_semaphore_delete(void *semaphore);

/* 1 while the engine's thread runs (linux.c). */
int oo_linux_engine_running(void);

#ifdef __cplusplus
}
#endif

#endif
