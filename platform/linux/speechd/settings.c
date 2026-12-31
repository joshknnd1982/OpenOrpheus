/*
 * settings.c - the engine's own settings told and changed from a terminal, by
 * `sd_openorpheus --settings`, which the command openorpheus-settings runs: what
 * OpenOConfig's Speech page is on Windows. The settings are lines of
 * settings.conf (docs/linux.md), the user's own or everyone's.
 *
 * It says one thing a line, in words, for people who hear it. Its words are
 * those of the settings commands of the same maintainer's other voices.
 *
 * Beside what the Speech page has there are the parameters of the engine that a
 * program can give it on Windows and that Speech Dispatcher has no word for: the
 * pauses, the tone, the balance and what is read how. They go with each message
 * (sd_settings_always), and only where they are not as the engine has them.
 *
 * Only what is heard is a setting here. The original's others are left out:
 * its output device and its muting, as Speech Dispatcher plays the sound, and
 * "Speech On/Off", which the original never reads; and of the parameters the
 * interpolation speed, which it never uses.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "module.h"

#include "linux_platform.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define COMMAND "openorpheus-settings"

/* A setting: a number from `least` to `most`, or one of its words, each with
 * the number the file has for it. */
typedef struct option {
    const char *name;  /* the command's, without blanks */
    const char *line;  /* its name in settings.conf */
    const char *about;
    int least, most, first;
    const char *const *words;
    const int *values;
    int checked;       /* the engine checks it, and takes none of its settings when one is wrong */
    int kind;          /* the engine's parameter, for what goes with each message; 0 for the engine's settings */
} option;

static const char *const YES_NO[] = {"no", "yes"};
static const int YES_NO_VALUES[] = {0, 1};
static const char *const RATES[] = {"8000", "11025", "16000", "22050", "44100"};
static const int RATE_VALUES[] = {8000, 11025, 16000, 22050, 44100};
/* parameter 2's bits: 1 letters, 2 digits, 4 blanks and commas, 8 signs, 16 what ends a sentence */
static const char *const SPELLED[] = {"nothing", "digits", "blanks", "signs", "stops", "punctuation", "everything"};
static const int SPELLED_VALUES[] = {0, 2, 4, 8, 16, 28, 31};

/* `least` and `most` are the places of the first and the last word, and `first`
 * the default one's, for an option of words */
static const option OPTIONS[] = {
    {"SampleRate", "Sample Rate", "how many samples a second of sound has, more for a clearer sound", 0, 4, 3, RATES,
     RATE_VALUES, 1, 0},
    {"SoundEffectsVolume", "Sound Effects Volume", "how loud the beep for a capital letter is, in percent", 0, 100, 40,
     NULL, NULL, 1, 0},
    {"ExactSynthesis", "ExactSynthesis", "whether it speaks as the original engine did, without the improvements", 0, 1,
     0, YES_NO, YES_NO_VALUES, 0, 0},
    {"WordPause", "Word Pause", "how long it stops after each word, in milliseconds", 0, 1000, 0, NULL, NULL, 0,
     P_WORD_PAUSE},
    {"PhrasePause", "Phrase Pause",
     "how long it stops at the end of a sentence at the normal speed, in milliseconds, and half as long at a comma", 0,
     2000, 250, NULL, NULL, 0, P_PHRASE_PAUSE},
    {"BassLift", "Bass Lift", "how much stronger the low sounds are, in percent, less than 0 for weaker ones", -100, 100,
     0, NULL, NULL, 0, P_BASS},
    {"HighLift", "High Lift", "how much stronger the high sounds are, in percent, less than 0 for weaker ones", -100, 100,
     0, NULL, NULL, 0, P_HIGH},
    {"Balance", "Balance", "how far to the right it speaks, in percent, less than 0 for the left", -100, 100, 0, NULL,
     NULL, 0, P_BALANCE},
    {"SkimReadingLevel", "Skim Reading Level",
     "how many of the less important words it leaves out, 0 for none and 8 for the most", 0, 8, 0, NULL, NULL, 0, P_SKIM},
    {"Spelling", "Spelling", "what it always says one at a time or by its name, also when a program does not ask for it",
     0, 6, 0, SPELLED, SPELLED_VALUES, 0, P_SPELLING},
    {"Anomalies", "Anomalies", "whether numbers, amounts and abbreviations are read as words, not as single characters",
     0, 1, 1, YES_NO, YES_NO_VALUES, 0, P_ANOMALIES},
    {"Exceptions", "Exceptions", "whether your own pronunciations are used", 0, 1, 1, YES_NO, YES_NO_VALUES, 0,
     P_EXCEPTIONS},
};
enum { SAMPLE_RATE, EFFECTS_VOLUME, EXACT, N_OPTIONS = sizeof OPTIONS / sizeof OPTIONS[0] };
enum { RATE_44100 = 4 };

enum { EVERYBODY = 1, OWN = 2 }; /* whose file */

/* ---- the files ---- */

static const char *file_of(int whose)
{
    static char path[PATH_MAX];
    const char *const folder = whose == EVERYBODY ? oo_linux_system_folder() : oo_linux_user_folder();
    if (!folder || (size_t)snprintf(path, sizeof path, "%s/settings.conf", folder) >= sizeof path) return NULL;
    return path;
}

/* a setting's text in one of the files, the last line's; 0 when it has none */
static int text_in(int whose, const char *name, char *out, size_t size)
{
    const char *const path = file_of(whose);
    char line[512], *key, *value;
    int found = 0;
    FILE *const f = path ? fopen(path, "re") : NULL;
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (oo_linux_settings_line(line, &key, &value) && !strcasecmp(key, name)) {
            snprintf(out, size, "%s", value);
            found = 1;
        }
    fclose(f);
    return found;
}

/* A setting's value as the engine reads it: its number, or its word's place.
 * `whose` is EVERYBODY for their file alone, or both for the two together. */
enum { NOT_SET = -100000, WRONG = -100001 }; /* below any value */

static int value_read(int whose, const option *o)
{
    char text[512], *end;
    long n;
    int k;
    if (!((whose & OWN) && text_in(OWN, o->line, text, sizeof text)) &&
        !((whose & EVERYBODY) && text_in(EVERYBODY, o->line, text, sizeof text)))
        return NOT_SET;
    n = strtol(text, &end, 0);
    if (end == text || *end || n > 0xFFFF || n < (o->least < 0 ? -0xFFFF : 0))
        return NOT_SET; /* the engine passes over what is no number */
    if (o->words == YES_NO) return n != 0;
    if (!o->words) return n >= o->least && n <= o->most ? (int)n : WRONG;
    for (k = o->least; k <= o->most; ++k)
        if (o->values[k] == n) return k;
    return WRONG;
}

/* whether a value in the files is none it can be: the engine then takes none of theirs */
static int any_wrong(int whose)
{
    int k;
    for (k = 0; k < N_OPTIONS; ++k)
        if (OPTIONS[k].checked && value_read(whose, &OPTIONS[k]) == WRONG) return 1;
    return 0;
}

static int value_now(int whose, const option *o)
{
    const int v = value_read(whose, o);
    return v <= NOT_SET || (o->checked && any_wrong(whose)) ? o->first : v;
}

/* ---- what goes with each message ---- */

static sd_always g_always;

void sd_settings_load(void)
{
    int k;
    memset(&g_always, 0, sizeof g_always);
    for (k = 0; k < N_OPTIONS; ++k) {
        const option *const o = &OPTIONS[k];
        const int now = o->kind ? value_now(EVERYBODY | OWN, o) : o->first;
        const int value = o->values ? o->values[now] : now;
        if (now == o->first) continue;
        if (o->kind == P_SPELLING) {
            g_always.spelling = value; /* what a program has spelled goes with it (text.c) */
        } else if (o->kind == P_BALANCE) {
            g_always.balance = value; /* the module's to do, as the engine's device does it on Windows (speaker.c) */
        } else {
            if (o->kind == P_PHRASE_PAUSE) g_always.own_pause = 1;
            g_always.kinds[g_always.count] = o->kind;
            g_always.values[g_always.count++] = value;
        }
    }
}

const sd_always *sd_settings_always(void) { return &g_always; }

/* One setting's line in a file changed, or taken out (value NULL), or every
 * setting's (name NULL); whatever else is in the file stays. 0, or 1 when it
 * could not be written. */
static int change_file(int whose, const char *name, const char *value)
{
    const char *const folder = whose == EVERYBODY ? oo_linux_system_folder() : oo_linux_user_folder();
    const char *path = file_of(whose);
    char target[PATH_MAX], temporary[PATH_MAX + 8], line[4096], copy[4096], *key, *was;
    FILE *in, *out;
    int lock, ended = 1, failed;

    if (!path) {
        fprintf(stderr, "There is no folder for your settings: neither HOME nor XDG_CONFIG_HOME names one.\n");
        return 1;
    }
    if (!value && access(path, F_OK)) return 0; /* nothing in it to take out */
    if (!oo_linux_make_folder(folder)) {
        fprintf(stderr, "%s could not be written: its folder cannot be made\n", path);
        return 1;
    }
    /* a link's own file is the one to change */
    if (realpath(path, target)) path = target;
    lock = oo_linux_lock(folder);
    snprintf(temporary, sizeof temporary, "%s.new", path);
    out = fopen(temporary, "we");
    if (!out) {
        fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno));
        oo_linux_unlock(lock);
        return 1;
    }
    in = fopen(path, "re");
    if (!in) fprintf(out, "# Settings of the OpenOrpheus voices. " COMMAND " lists them all.\n");
    while (in && fgets(line, sizeof line, in)) {
        strcpy(copy, line);
        /* a line longer than there is room for comes in parts, and only its start can name a setting */
        if (ended && oo_linux_settings_line(copy, &key, &was) && (!name || !strcasecmp(key, name))) continue;
        ended = strchr(line, '\n') != NULL;
        fputs(line, out);
    }
    if (in) fclose(in);
    if (!ended) fputc('\n', out);
    if (value) fprintf(out, "%s = %s\n", name, value);
    failed = ferror(out) != 0;
    if (fclose(out) || failed || rename(temporary, path)) {
        fprintf(stderr, "%s could not be written: %s\n", path, strerror(errno));
        unlink(temporary);
        failed = 1;
    }
    oo_linux_unlock(lock);
    return failed;
}

/* ---- what it says ---- */

static void words_of(const option *o, FILE *to)
{
    int k;
    for (k = o->least; k <= o->most; ++k)
        fprintf(to, "%s%s", k == o->least ? "" : k == o->most ? " or " : ", ", o->words[k]);
}

/* one line about one setting, and one more when what is heard is another thing */
static void tell(int whose, const option *o)
{
    const int now = value_now(whose, o);
    if (o->words) {
        printf("%s is %s. It is %s: ", o->name, o->words[now], o->about);
        words_of(o, stdout);
        printf("; %s at first.\n", o->words[o->first]);
    } else {
        printf("%s is %d. It is %s: %d to %d; %d at first.\n", o->name, now, o->about, o->least, o->most, o->first);
    }
    if (o == &OPTIONS[SAMPLE_RATE] && now == RATE_44100 && value_now(whose, &OPTIONS[EXACT]))
        printf("While ExactSynthesis is yes, 44100 sounds as 22050 does.\n");
    if (o->kind == P_SKIM && now)
        printf("The rules of Greek, Croatian, Danish, Polish and Mandarin know no such words, so all is read in those.\n");
    if (whose == EVERYBODY && value_read(OWN, o) != NOT_SET) {
        const int own = value_now(OWN, o);
        if (o->words)
            printf("Your own settings have %s, which is what you hear.\n", o->words[own]);
        else
            printf("Your own settings have %d, which is what you hear.\n", own);
    }
}

static void tell_wrong(int whose)
{
    int k;
    for (k = 0; k < N_OPTIONS; ++k) {
        if (value_read(whose, &OPTIONS[k]) != WRONG) continue;
        if (OPTIONS[k].checked)
            printf("The settings file has a value that %s cannot have, so the engine takes neither SampleRate nor "
                   "SoundEffectsVolume from it. Change %s to put that right.\n",
                   OPTIONS[k].name, OPTIONS[k].name);
        else
            printf("The settings file has a value that %s cannot have, so it is as it was at first. Change it to put "
                   "that right.\n",
                   OPTIONS[k].name);
    }
}

static int usage(void)
{
    printf(COMMAND "                    lists the settings and what they are now\n"
           COMMAND " SETTING            tells about one\n"
           COMMAND " SETTING VALUE      changes it; it is heard from the next message on\n"
           COMMAND " SETTING default    puts it back\n"
           COMMAND " --reset            puts all of them back\n"
           "With --system as the first word, for everybody on this computer (it needs sudo).\n");
    return 0;
}

/* ---- the commands ---- */

/* a setting's name, with or without blanks, in any case */
static const option *find_option(const char *name)
{
    int k;
    for (k = 0; k < N_OPTIONS; ++k)
        if (!strcasecmp(OPTIONS[k].name, name) || !strcasecmp(OPTIONS[k].line, name)) return &OPTIONS[k];
    return NULL;
}

/* 1 and the value (a number, or a word's place), or 0 when it is none of the setting's */
static int parse_value(const option *o, const char *text, int *value)
{
    int k;
    if (o->words) {
        for (k = o->least; k <= o->most; ++k)
            if (!strcasecmp(text, o->words[k])) {
                *value = k;
                return 1;
            }
        if (o->words != YES_NO) return 0;
        *value = !strcasecmp(text, "on") || !strcasecmp(text, "true") || !strcmp(text, "1");
        return *value || !strcasecmp(text, "off") || !strcasecmp(text, "false") || !strcmp(text, "0");
    }
    return sd_number(text, o->least, o->most, value);
}

int sd_options_command(void)
{
    int k, w;
    for (k = 0; k < N_OPTIONS; ++k) {
        const option *const o = &OPTIONS[k];
        printf("%s\t%s\t%d\t%d\t%d\t", o->name, o->words ? "words" : "number", o->least, o->most, o->first);
        for (w = o->least; o->words && w <= o->most; ++w) printf("%s%s", w == o->least ? "" : ",", o->words[w]);
        putchar('\n');
    }
    return 0;
}

int sd_settings_command(int argc, char **argv)
{
    int whose = EVERYBODY | OWN, file = OWN, value, k;
    char text[256], number[16];
    const option *o;

    if (argc && !strcmp(argv[0], "--system")) {
        whose = file = EVERYBODY;
        --argc;
        ++argv;
    }
    if (argc && (!strcmp(argv[0], "--help") || !strcmp(argv[0], "-h"))) return usage();
    if (argc == 1 && !strcmp(argv[0], "--reset")) {
        if (change_file(file, NULL, NULL)) return 1;
        for (k = 0; k < N_OPTIONS && value_read(whose, &OPTIONS[k]) == NOT_SET; ++k) {
        }
        puts(k < N_OPTIONS ? "Every setting is back to what it is for everybody on this computer."
                           : "Every setting is back to what it was at first.");
        return 0;
    }
    if (!argc) {
        for (k = 0; k < N_OPTIONS; ++k) tell(whose, &OPTIONS[k]);
        tell_wrong(whose);
        return 0;
    }
    o = find_option(argv[0]);
    if (!o) {
        fprintf(stderr, "There is no setting called %s. " COMMAND " lists them.\n", argv[0]);
        return 2;
    }
    if (argc == 1) {
        tell(whose, o);
        tell_wrong(whose);
        return 0;
    }
    sd_join(text, sizeof text, argc - 1, argv + 1);
    if (!strcasecmp(text, "default")) {
        if (change_file(file, o->line, NULL)) return 1;
        tell(whose, o);
        tell_wrong(whose);
        return 0;
    }
    if (!parse_value(o, text, &value)) {
        fprintf(stderr, "%s can be ", o->name);
        if (o->words)
            words_of(o, stderr);
        else
            fprintf(stderr, "a number from %d to %d", o->least, o->most);
        fprintf(stderr, ".\n");
        return 2;
    }
    if (o == &OPTIONS[SAMPLE_RATE] && value == RATE_44100 && value_now(whose, &OPTIONS[EXACT])) {
        fprintf(stderr, "SampleRate can be 44100 only while ExactSynthesis is no: the original engine has no such rate.\n");
        return 2;
    }
    if (o == &OPTIONS[EXACT] && value && value_now(whose, &OPTIONS[SAMPLE_RATE]) == RATE_44100) {
        fprintf(stderr, "ExactSynthesis can be yes only while SampleRate is 22050 or less: "
                        "the original engine has no 44100.\n");
        return 2;
    }
    snprintf(number, sizeof number, "%d", o->values ? o->values[value] : value);
    if (change_file(file, o->line, number)) return 1;
    tell(whose, o);
    tell_wrong(whose);
    return 0;
}
