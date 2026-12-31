/*
 * uservoices.c - the user's own voices made, changed and deleted from a
 * terminal, by `sd_openorpheus --voices`, which the command openorpheus-voices
 * runs: what OpenOConfig's Voices page and its Edit Voice dialog are on Windows
 * (platform/windows/openoconfig/voices.c), with the same rules.
 *
 * The voices are entries of UserVoices.vcn (docs/formats.md), which the engine
 * reads as it starts. Each is based on an installed voice, whose file it speaks
 * from. The module sees the file change and starts the engine again (changes.c),
 * so a new voice is there at the next message.
 *
 * The dialog's Voicing Pulse is left out: the engine puts its number where
 * nothing reads it any more, so no voice sounds otherwise for it.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "module.h"

#include "engine/pending.h"
#include "engine/voicedata.h"
#include "linux_platform.h"

#define COMMAND "openorpheus-voices"

enum { FLAG_UNITS = 0x10, FLAG_ANALYSIS = 0x20, FLAG_RULE = 0x40, FLAG_DEFAULT = 0x1000 };
enum { UNITS, ANALYSIS, RULE };       /* an entry's methods */
enum { FIRST_KEY = 0x8000, MOST_KEY = 0xFFFF }; /* the user's voices' numbers */
enum { NAME_ROOM = 32 };              /* a name's characters, with the 0 after it */
enum { MOST_VOICES = 64 };            /* a language's: parameter 7 goes from 0 to 63 */

/* An entry's settings as Edit Voice has them, by their places in the entry
 * (oo_voice_entry's shape and method): 32-bit words */
typedef struct attribute {
    const char *name;
    int at, least, most;
    const char *const *words;
    const char *about;
} attribute;

static const char *const METHODS[] = {"units", "analysis", "rule"};
static const char *const GENDERS[] = {"neutral", "female", "male"};
static const char *const AGES[] = {"baby", "toddler", "child", "youth", "adult", "senior"};

enum { METHOD, PITCH, INTONATION, GENDER, AGE, HEAD_SIZE, VOICING, N_ATTRIBUTES };
static const attribute ATTRIBUTES[N_ATTRIBUTES] = {
    {"Method", 0x110, 0, 2, METHODS, "how the voice is made, from its recordings or by a kind of synthesis"},
    {"Pitch", 0xF4, 50, 500, NULL, "how high the voice is, in hertz"},
    {"Intonation", 0xF8, 0, 100, NULL, "how lively the voice is, 0 for a level one"},
    {"Gender", 0xFC, 0, 2, GENDERS,
     "whose voice it is for programs that ask for a man's, a woman's or a child's, not a change of its sound"},
    {"Age", 0x100, 0, 5, AGES,
     "how old the speaker is for programs that ask for a child's voice, which a baby's, a toddler's and a child's are, "
     "not a change of its sound"},
    {"HeadSize", 0x104, -50, 50, NULL, "how much bigger the speaker's head is, in percent, less than 0 for a smaller one"},
    {"Voicing", 0x108, 0, 100, NULL, "how much voice there is in the sound, in percent, less for more of a whisper"},
};

static int32_t get(const oo_voice_entry *e, int at)
{
    int32_t v;
    memcpy(&v, (const uint8_t *)e + at, sizeof v);
    return v;
}

static void put(oo_voice_entry *e, int at, int32_t v) { memcpy((uint8_t *)e + at, &v, sizeof v); }

/* ---- the lists ---- */

static oo_voice_list g_list; /* the user's, as the file has it */

static const uint16_t *base_of(const oo_voice_entry *e) { return e->voice_name + NAME_ROOM; }

static int same_text(const uint16_t *a, const uint16_t *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

/* a name for the screen, in one of a few places so that a line can have several */
static const char *text_of(const uint16_t *name)
{
    static char texts[4][200];
    static int next;
    char *const out = texts[next = (next + 1) % 4];
    if (oo_linux_to_utf8(name, out, sizeof texts[0]) < 0) out[0] = 0;
    return out;
}

/* the installed voice of a language by its name, NULL when there is none */
static const oo_voice_entry *installed(int language, const uint16_t *name)
{
    const oo_voice_list *const list = oo_global_installed_voices();
    int32_t k;
    for (k = 0; k < list->count; ++k)
        if (list->entries[k].lang == language && same_text(list->entries[k].voice_name, name)) return &list->entries[k];
    return NULL;
}

/* Whether a voice is one of the installed ones, which keeps its name and stays
 * (as OpenOConfig has it): its name and its base's are both an installed one's. */
static int is_installed(const oo_voice_entry *e)
{
    return same_text(e->voice_name, base_of(e)) && installed(e->lang, e->voice_name) != NULL;
}

/* a compact voice, by its file's name: speech units are its one method */
static int is_compact(const oo_voice_entry *e)
{
    const char *const file = text_of(e->name);
    const size_t n = strlen(file);
    return n >= 11 && !strcasecmp(file + n - 11, "compact.vcx");
}

/* the methods a voice's file has what is needed for */
static int method_allowed(const oo_voice_entry *e, int method)
{
    const int32_t flags = get(e, 0xE8);
    return is_compact(e) ? method == UNITS : (flags & (FLAG_UNITS << method)) != 0;
}

static int method_of(const oo_voice_entry *e)
{
    const int32_t m = get(e, ATTRIBUTES[METHOD].at);
    return is_compact(e) ? UNITS : m >= UNITS && m <= RULE ? m : RULE;
}

/* A setting's value, within its limits, as the engine takes it: the file holds
 * any 32-bit word */
static int value_of(const oo_voice_entry *e, const attribute *a)
{
    const int32_t v = a == &ATTRIBUTES[METHOD] ? method_of(e) : get(e, a->at);
    return v < a->least ? a->least : v > a->most ? a->most : v;
}

/* why a voice cannot have a setting, NULL when it can */
static const char *not_for(const oo_voice_entry *e, const attribute *a)
{
    if ((a == &ATTRIBUTES[HEAD_SIZE] || a == &ATTRIBUTES[VOICING]) && method_of(e) == UNITS)
        return method_allowed(e, ANALYSIS) || method_allowed(e, RULE)
                   ? "is heard only with the methods analysis and rule, and this voice's method is units"
                   : "is not for this voice, which speaks from its recordings alone";
    if ((a == &ATTRIBUTES[GENDER] || a == &ATTRIBUTES[AGE]) && is_installed(e))
        return "is for voices of your own: programs know the installed ones";
    return NULL;
}

/* the list to its file, and whether it got there: 0, or 1 after saying so */
static int save(void)
{
    oo_voice_list now;
    int ok;
    oo_voice_list_sort(&g_list); /* as the engine has it, which so has nothing to write again */
    ok = oo_voice_list_write(0, &g_list);
    oo_voice_list_init(&now);
    ok = ok && oo_voice_list_read(0, &now) && oo_voice_list_same(&g_list, &now);
    oo_voice_list_clear(&now);
    if (ok) return 0;
    fprintf(stderr, "%s/PlusSettings/UserVoices.vcn could not be written.\n", oo_linux_user_folder());
    return 1;
}

/* a new voice's number: none that any voice has or had */
static int32_t new_key(void)
{
    int32_t key = g_list.f008 < FIRST_KEY ? FIRST_KEY : g_list.f008, k;
    for (k = 0; k < g_list.count; ++k)
        if (g_list.entries[k].f000 >= key) key = g_list.entries[k].f000 + 1;
    return key;
}

/* ---- voices by name ---- */

/* the voice of a language with this name, in any case, or NULL */
static oo_voice_entry *named(int language, const char *name)
{
    int32_t k;
    for (k = 0; k < g_list.count; ++k)
        if (g_list.entries[k].lang == language && !strcasecmp(text_of(g_list.entries[k].voice_name), name))
            return &g_list.entries[k];
    return NULL;
}

/* The voice the words start with, the longest name first, so that a name with
 * blanks needs no quotes: how many words it took, 0 when they name none, which
 * is said. */
static int take_voice(int language, int argc, char **argv, oo_voice_entry **e)
{
    char text[512];
    int n;
    for (n = argc; n > 0; --n) {
        sd_join(text, sizeof text, n, argv);
        *e = named(language, text);
        if (*e) return n;
    }
    fprintf(stderr, "There is no voice called %s in %s. " COMMAND " %s lists its voices.\n", argv[0],
            sd_command_language_text(language), sd_language_tag(language));
    return 0;
}

/* A name for a voice of the user's: its characters, or 0 when it cannot be one,
 * which is said. `itself` may have it already. */
static int take_name(int language, const char *text, const oo_voice_entry *itself, uint16_t out[NAME_ROOM])
{
    const oo_voice_entry *other;
    const char *p;
    for (p = text; *p; ++p)
        if ((unsigned char)*p < ' ' || *p == 0x7F) {
            fprintf(stderr, "A voice's name can have no tabs or other control characters.\n");
            return 0;
        }
    if (!text[0] || text[0] == ' ' || p[-1] == ' ') {
        fprintf(stderr, "A voice's name cannot be empty, nor start or end with a blank.\n");
        return 0;
    }
    if (oo_linux_to_utf16(text, out, NAME_ROOM) < 0) {
        fprintf(stderr, "A voice's name can have %d characters at most.\n", NAME_ROOM - 1);
        return 0;
    }
    other = named(language, text);
    if (other && other != itself) {
        fprintf(stderr, "There is a voice called %s in %s already.\n", text_of(other->voice_name),
                sd_command_language_text(language));
        return 0;
    }
    return 1;
}

static void set_name(uint16_t to[NAME_ROOM], const uint16_t *name)
{
    int k = 0;
    memset(to, 0, NAME_ROOM * sizeof *to);
    for (; k < NAME_ROOM - 1 && name[k]; ++k) to[k] = name[k];
}

/* ---- what it says ---- */

static void words_of(const oo_voice_entry *e, const attribute *a, FILE *to)
{
    int k, n = 0, said = 0;
    for (k = a->least; k <= a->most; ++k) n += a != &ATTRIBUTES[METHOD] || method_allowed(e, k);
    for (k = a->least; k <= a->most; ++k) {
        if (a == &ATTRIBUTES[METHOD] && !method_allowed(e, k)) continue;
        fprintf(to, "%s%s", !said ? "" : said == n - 1 ? " or " : ", ", a->words[k]);
        ++said;
    }
}

static void tell(const oo_voice_entry *e, const attribute *a)
{
    const oo_voice_entry *const base = installed(e->lang, base_of(e));
    const int now = value_of(e, a), first = value_of(base ? base : e, a);
    if (a->words) {
        printf("%s is %s. It is %s: ", a->name, a->words[now], a->about);
        words_of(e, a, stdout);
        printf("; %s at first.\n", a->words[first]);
    } else {
        printf("%s is %d. It is %s: %d to %d; %d at first.\n", a->name, now, a->about, a->least, a->most, first);
    }
}

static void tell_voice(const oo_voice_entry *e)
{
    int k;
    if (is_installed(e)) {
        printf("%s is an installed voice of %s.\n", text_of(e->voice_name), sd_command_language_text(e->lang));
    } else {
        printf("%s is a voice of your own in %s.\n", text_of(e->voice_name), sd_command_language_text(e->lang));
        printf("BasedOn is %s. It is the installed voice it speaks with.\n", text_of(base_of(e)));
    }
    for (k = 0; k < N_ATTRIBUTES; ++k)
        if (!not_for(e, &ATTRIBUTES[k])) tell(e, &ATTRIBUTES[k]);
}

static void list_line(const oo_voice_entry *e, int with_language)
{
    printf("%s", text_of(e->voice_name));
    if (!is_installed(e)) printf(", your own, based on %s", text_of(base_of(e)));
    if (with_language) printf(", in %s", sd_command_language_text(e->lang));
    printf("\n");
}

static int list_own(void)
{
    int32_t k;
    int own = 0;
    for (k = 0; k < g_list.count; ++k)
        if (!is_installed(&g_list.entries[k])) {
            list_line(&g_list.entries[k], 1);
            ++own;
        }
    if (!own) printf("You have no voices of your own yet. " COMMAND " --new LANGUAGE VOICE NAME makes one.\n");
    printf("%d voices are installed, in %d languages. " COMMAND " LANGUAGE lists the voices of one.\n",
           (int)g_list.count - own, sd_voices_languages());
    return 0;
}

static int usage(void)
{
    printf(COMMAND "                                  lists your own voices\n"
           COMMAND " LANGUAGE                         lists the voices of a language, such as en-US\n"
           COMMAND " LANGUAGE VOICE                   tells about one\n"
           COMMAND " LANGUAGE VOICE SETTING VALUE     changes it; it is heard from the next message on\n"
           COMMAND " LANGUAGE VOICE SETTING default   puts it back\n"
           COMMAND " --new LANGUAGE VOICE NAME        makes a voice of your own, a copy of VOICE to change\n"
           COMMAND " --delete LANGUAGE VOICE          deletes a voice of your own\n"
           "The settings are Name, BasedOn, Method, Pitch, Intonation, Gender, Age, HeadSize and Voicing.\n"
           "An installed voice keeps its name and cannot be deleted. Its method, pitch and the rest can be changed.\n");
    return 0;
}

/* ---- the commands ---- */

static int make_voice(int language, int argc, char **argv)
{
    oo_voice_entry *from, *e;
    oo_voice_entry copy;
    uint16_t name[NAME_ROOM];
    char text[512];
    int32_t key, k;
    int n, count = 0;

    n = take_voice(language, argc, argv, &from);
    if (!n) return 2;
    if (n < argc) {
        sd_join(text, sizeof text, argc - n, argv + n);
    } else {
        k = 0;
        do snprintf(text, sizeof text, "Voice %03d", (int)++k);
        while (named(language, text));
    }
    if (!take_name(language, text, NULL, name)) return 2;
    for (k = 0; k < g_list.count; ++k) count += g_list.entries[k].lang == language;
    key = new_key();
    if (count >= MOST_VOICES || key > MOST_KEY) {
        fprintf(stderr, "%s has %d voices, and there can be no more. " COMMAND " --delete deletes one of yours.\n",
                sd_command_language_text(language), count);
        return 1;
    }
    copy = *from;
    copy.f000 = (uint16_t)key;
    copy.file = copy.idle = -1;
    put(&copy, 0xE8, get(&copy, 0xE8) & ~FLAG_DEFAULT); /* the language's default voice stays the one it is */
    set_name(copy.voice_name, name);
    k = oo_voice_list_append(&g_list, &copy, 0);
    g_list.f008 = key + 1;
    e = &g_list.entries[k - 1];
    copy = *e;
    if (save()) return 1;
    tell_voice(&copy);
    printf("To hear it: spd-say -o openorpheus -l %s -y \"%s\" Hello\n", sd_language_tag(language),
           text_of(copy.voice_name));
    return 0;
}

static int delete_voice(int language, int argc, char **argv)
{
    oo_voice_entry *e;
    char name[200];
    const int n = take_voice(language, argc, argv, &e);
    if (!n) return 2;
    if (n < argc) {
        fprintf(stderr, "After the voice's name there can be nothing more, and there is %s.\n", argv[n]);
        return 2;
    }
    snprintf(name, sizeof name, "%s", text_of(e->voice_name));
    if (is_installed(e)) {
        fprintf(stderr, "%s is an installed voice, which cannot be deleted. Only voices of your own can.\n", name);
        return 2;
    }
    oo_voice_list_remove(&g_list, (int32_t)(e - g_list.entries));
    if (save()) return 1;
    printf("%s is deleted.\n", name);
    return 0;
}

/* The voice's name, or the voice it is based on: with that it takes the other
 * one's settings and method, as in Edit Voice. */
static int change_text(oo_voice_entry *e, int based_on, const char *text)
{
    const int language = e->lang;
    uint16_t name[NAME_ROOM];
    if (is_installed(e)) {
        fprintf(stderr, "%s is an installed voice, which stays as it is named and made. For a voice of your own: " COMMAND
                        " --new %s %s NAME\n",
                text_of(e->voice_name), sd_language_tag(language), text_of(e->voice_name));
        return 2;
    }
    if (based_on) {
        const oo_voice_list *const list = oo_global_installed_voices();
        const oo_voice_entry *base = NULL;
        const uint16_t key = e->f000;
        int32_t k;
        for (k = 0; k < list->count; ++k)
            if (list->entries[k].lang == language && !strcasecmp(text_of(list->entries[k].voice_name), text))
                base = &list->entries[k];
        if (!base) {
            fprintf(stderr, "BasedOn can be an installed voice of %s:\n", sd_command_language_text(language));
            for (k = 0; k < list->count; ++k)
                if (list->entries[k].lang == language) fprintf(stderr, "%s\n", text_of(list->entries[k].voice_name));
            return 2;
        }
        set_name(name, e->voice_name);
        *e = *base;
        e->header = NULL;
        e->lang_data = NULL;
        e->users = 0;
        e->file = e->idle = -1;
        e->f000 = key;
        put(e, 0xE8, get(e, 0xE8) & ~FLAG_DEFAULT);
        set_name(e->voice_name + NAME_ROOM, base->voice_name);
    } else if (!take_name(language, text, e, name)) {
        return 2;
    }
    set_name(e->voice_name, name);
    return -1;
}

static int voice_command(int language, int argc, char **argv)
{
    oo_voice_entry *e, now;
    const attribute *a = NULL;
    const char *why;
    char text[512];
    int32_t k;
    int value, r;
    const int n = take_voice(language, argc, argv, &e);
    if (!n) return 2;
    argc -= n;
    argv += n;
    if (!argc) {
        tell_voice(e);
        return 0;
    }
    sd_join(text, sizeof text, argc - 1, argv + 1);
    if (!strcasecmp(argv[0], "Name") || !strcasecmp(argv[0], "BasedOn")) {
        if (argc == 1) {
            printf("%s is %s.\n", strcasecmp(argv[0], "Name") ? "BasedOn" : "Name",
                   text_of(strcasecmp(argv[0], "Name") ? base_of(e) : e->voice_name));
            return 0;
        }
        r = change_text(e, strcasecmp(argv[0], "Name") != 0, text);
        if (r >= 0) return r;
        now = *e;
        if (save()) return 1;
        tell_voice(&now);
        return 0;
    }
    for (k = 0; k < N_ATTRIBUTES; ++k)
        if (!strcasecmp(argv[0], ATTRIBUTES[k].name)) a = &ATTRIBUTES[k];
    if (!a) {
        fprintf(stderr, "There is no voice called %s, and no setting: the settings are Name, BasedOn", argv[0]);
        for (k = 0; k < N_ATTRIBUTES; ++k)
            fprintf(stderr, "%s%s", k == N_ATTRIBUTES - 1 ? " and " : ", ", ATTRIBUTES[k].name);
        fprintf(stderr, ".\n");
        return 2;
    }
    why = not_for(e, a);
    if (why) {
        fprintf(stderr, "%s %s.\n", a->name, why);
        return 2;
    }
    if (argc == 1) {
        tell(e, a);
        return 0;
    }
    if (!strcasecmp(text, "default")) {
        const oo_voice_entry *const base = installed(e->lang, base_of(e));
        value = value_of(base ? base : e, a);
    } else if (a->words) {
        for (value = a->least; value <= a->most && strcasecmp(text, a->words[value]); ++value) {
        }
        if (value > a->most || (a == &ATTRIBUTES[METHOD] && !method_allowed(e, value))) {
            fprintf(stderr, "%s can be ", a->name);
            words_of(e, a, stderr);
            fprintf(stderr, ".\n");
            return 2;
        }
    } else if (!sd_number(text, a->least, a->most, &value)) {
        fprintf(stderr, "%s can be a number from %d to %d.\n", a->name, a->least, a->most);
        return 2;
    }
    put(e, a->at, value);
    now = *e;
    if (save()) return 1;
    if (a == &ATTRIBUTES[METHOD])
        tell_voice(&now); /* which settings there are goes by it */
    else
        tell(&now, a);
    return 0;
}

/* a language's voices, the installed ones and the user's */
static int list_language(int language)
{
    int32_t k;
    for (k = 0; k < g_list.count; ++k)
        if (g_list.entries[k].lang == language) list_line(&g_list.entries[k], 0);
    return 0;
}

int sd_voices_command(int argc, char **argv)
{
    const char *first = argc ? argv[0] : "";
    int making = 0, deleting = 0, language, r;
    uint32_t channel;

    if (!strcmp(first, "--help") || !strcmp(first, "-h")) return usage();
    making = !strcmp(first, "--new");
    deleting = !strcmp(first, "--delete");
    if (making || deleting) {
        --argc;
        ++argv;
    }
    if ((making || deleting) && argc < 2) {
        fprintf(stderr, "%s needs a language and a voice: " COMMAND " %s en-US Brad%s\n", first, first,
                making ? " My voice" : "");
        return 2;
    }
    if (!making && !deleting && first[0] == '-') {
        fprintf(stderr, "There is no command %s. " COMMAND " --help tells about the ones there are.\n", first);
        return 2;
    }
    channel = sd_command_open();
    if (!channel) return 1;
    oo_voice_list_init(&g_list);
    if (!oo_voice_list_read(0, &g_list)) {
        fprintf(stderr, "%s/PlusSettings/UserVoices.vcn could not be read.\n", oo_linux_user_folder());
        r = 1;
    } else if (!argc) {
        r = list_own();
    } else {
        language = sd_command_language(argv[0]);
        r = !language       ? 2
            : making        ? make_voice(language, argc - 1, argv + 1)
            : deleting      ? delete_voice(language, argc - 1, argv + 1)
            : argc == 1     ? list_language(language)
                            : voice_command(language, argc - 1, argv + 1);
    }
    oo_voice_list_clear(&g_list);
    sd_command_close(channel);
    return r;
}
