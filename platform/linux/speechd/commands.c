/*
 * commands.c - what the module's commands share (settings.c, uservoices.c and
 * exceptions.c): their words read, and the engine started without sound, for its
 * voices, its languages and what it knows of them.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "module.h"

#include "engine/globals.h"
#include "linux_platform.h"

/* ---- words ---- */

int sd_number(const char *text, int least, int most, int *value)
{
    char *end;
    const long v = strtol(text, &end, 10);
    if (!*text || isspace((unsigned char)*text) || *end || v < least || v > most) return 0;
    *value = (int)v;
    return 1;
}

void sd_join(char *out, size_t size, int argc, char **argv)
{
    size_t n = 0;
    int k;
    out[0] = 0;
    for (k = 0; k < argc && n < size; ++k) n += (size_t)snprintf(out + n, size - n, "%s%s", k ? " " : "", argv[k]);
}

/* ---- the engine ---- */

static int g_lock = -1;

static uint32_t OO_STDCALL no_audio(uint32_t channel, int16_t *pcm, uint32_t n, oo_mark *marks, uint32_t n_marks)
{
    (void)channel;
    (void)pcm;
    (void)n;
    (void)marks;
    (void)n_marks;
    return 0;
}

uint32_t sd_command_open(void)
{
    const char *const folder = oo_linux_user_folder();
    uint32_t channel = 0;
    int32_t r;
    if (!folder) {
        fprintf(stderr, "There is no folder for what is yours: neither HOME nor XDG_CONFIG_HOME names one.\n");
        return 0;
    }
    oo_linux_make_folder(folder);
    g_lock = oo_linux_lock(folder);
    oo_engine_load();
    r = oo_tts_open(&channel, 1, no_audio);
    if (!r && sd_voices_load(channel)) return channel;
    fputs(r == 8 || !r ? "There are no voices: OpenOrpheus's share/openorpheus folder was not found.\n"
                       : "The engine did not start.\n",
          stderr);
    oo_linux_unlock(g_lock);
    return 0;
}

void sd_command_close(uint32_t channel)
{
    oo_tts_close(channel);
    oo_tts_close_down();
    oo_linux_unlock(g_lock);
}

/* ---- languages ---- */

const char *sd_command_language_text(int language)
{
    static char text[80];
    snprintf(text, sizeof text, "%s, %s", sd_language_tag(language), sd_language_name(language));
    return text;
}

static int is_installed(int language)
{
    int k;
    for (k = 0; k < sd_voices_count(); ++k)
        if (sd_voices_get(k)->language == language) return 1;
    return 0;
}

int sd_command_language(const char *text)
{
    int k, language, number;
    for (k = 0; (language = sd_language_number(k)) != 0; ++k)
        if ((sd_number(text, language, language, &number) || !strcasecmp(text, sd_language_name(language)) ||
             !strcasecmp(text, sd_language_tag(language))) &&
            is_installed(language))
            return language;
    language = sd_language_match(text);
    if (language) return language;
    fprintf(stderr, "There is no language called %s. The languages are:\n", text);
    for (k = 0; (language = sd_language_number(k)) != 0; ++k)
        if (is_installed(language)) fprintf(stderr, "%s\n", sd_command_language_text(language));
    return 0;
}
