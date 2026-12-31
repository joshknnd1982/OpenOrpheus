/*
 * exceptions.c - the user's own pronunciations from a terminal, by
 * `sd_openorpheus --exceptions`, which the command openorpheus-exceptions runs:
 * what OpenOExn, the exceptions editor, is on Windows
 * (platform/windows/openoexn), with its rules, its checks, its files and its
 * text form.
 *
 * A rule is a text, what is said in its place, and where in a word it holds. A
 * language's are its Lexicon/NNNNN.exc (docs/formats.md), which the engine reads
 * as it starts; the module sees the file change and starts it again (changes.c).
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
#include <sys/stat.h>
#include <unistd.h>

#include "module.h"

#include "engine/pending.h"
#include "engine/voicedata.h"
#include "engine/voicefile.h"
#include "linux_platform.h"
#include "text/rules.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define COMMAND "openorpheus-exceptions"

enum { ANYWHERE, BEGINNING, END, WHOLE, N_PLACES };
static const char *const PLACES[N_PLACES] = {"anywhere", "beginning", "end", "whole"};
static const char LETTERS[N_PLACES + 1] = "ABEW"; /* in the text form */
static const char *const SAID_PLACES[N_PLACES] = {"anywhere in a word", "at a word's beginning", "at a word's end",
                                                  "as a whole word"};

enum { MOST_TARGET = 59, MOST_REPLACEMENT = 249 }; /* the editor's own limits */
enum { ROOM = 512 };                               /* the file's: a length is at most 0x1FF */
enum { COUNT = 0xE800, AT_EDGE = 0xE720, LIST_END = 0xE7FF }; /* the file's marks */

typedef struct rule {
    uint16_t target[ROOM], replacement[ROOM];
    int place;
} rule;

static struct {
    rule *all;
    int count, room;
} g_rules;

static int g_language;
static const oo_language_data *g_data; /* the language's characters and rules, in the engine */

/* ---- texts ---- */

static size_t length(const uint16_t *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static int compare(const uint16_t *a, const uint16_t *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return (int)*a - (int)*b;
}

/* a text for the screen, in one of two places so that a line can have two */
static const char *text_of(const uint16_t *s)
{
    static char texts[2][4 * ROOM];
    static int next;
    char *const out = texts[next = !next];
    if (oo_linux_to_utf8(s, out, sizeof texts[0]) < 0) out[0] = 0;
    return out;
}

/* A character of the language's, as its rules know it (a letter's capital, a
 * straight apostrophe for a curly one), or 0 when it has none such: those the
 * editor takes, which are TTSGetCharSet's of all four kinds. */
static uint16_t folded(uint16_t c)
{
    const oo_char_table *const t = &g_data->chars[0];
    uint32_t k;
    if (c < ' ') return 0;
    for (k = 0; k < t->count; ++k) {
        const uint8_t *const e = t->entries + 6 * (size_t)k;
        if ((uint16_t)(e[0] | e[1] << 8) == c) {
            const uint16_t as = (uint16_t)(e[2] | e[3] << 8);
            return !((e[4] | e[5] << 8) & 0x381) ? 0 : as ? as : c;
        }
    }
    return 0;
}

/* a text's characters as the rules know them; the first that is none of the
 * language's, or NULL */
static const uint16_t *fold(const uint16_t *s, uint16_t *out)
{
    for (; *s; ++s) {
        *out = folded(*s);
        if (!*out++) return s;
    }
    *out = 0;
    return NULL;
}

static void not_a_character(FILE *to, const uint16_t *c)
{
    uint16_t one[3] = {c[0], 0, 0};
    if (c[0] >= 0xD800 && c[0] < 0xDC00) one[1] = c[1];
    if (c[0] < ' ')
        fprintf(to, "the character U+%04X is none of %s's", c[0], sd_language_name(g_language));
    else
        fprintf(to, "the character %s is none of %s's", text_of(one), sd_language_name(g_language));
}

/* ---- the rules ---- */

static int add_rule(const uint16_t *target, const uint16_t *replacement, int place)
{
    rule *r;
    if (g_rules.count == g_rules.room) {
        const int room = g_rules.room ? 2 * g_rules.room : 64;
        rule *const all = (rule *)realloc(g_rules.all, (size_t)room * sizeof *all);
        if (!all) {
            fprintf(stderr, "There is not enough memory.\n");
            return 0;
        }
        g_rules.all = all;
        g_rules.room = room;
    }
    r = &g_rules.all[g_rules.count++];
    memcpy(r->target, target, (length(target) + 1) * sizeof *target);
    memcpy(r->replacement, replacement, (length(replacement) + 1) * sizeof *replacement);
    r->place = place;
    return 1;
}

static void remove_rule(int k)
{
    memmove(&g_rules.all[k], &g_rules.all[k + 1], (size_t)(--g_rules.count - k) * sizeof *g_rules.all);
}

/* the rule for a text at a place, -1 when there is none */
static int find_rule(const uint16_t *target, int place)
{
    int k;
    for (k = 0; k < g_rules.count; ++k)
        if (g_rules.all[k].place == place && !compare(g_rules.all[k].target, target)) return k;
    return -1;
}

static int by_target(const void *a, const void *b)
{
    const rule *const x = (const rule *)a, *const y = (const rule *)b;
    const int c = compare(x->target, y->target);
    return c ? c : x->place - y->place;
}

static void tell_rule(const rule *r)
{
    printf("%s, %s, is said ", text_of(r->target), SAID_PLACES[r->place]);
    printf("%s\n", r->replacement[0] ? text_of(r->replacement) : "as nothing");
}

/* ---- the exceptions file ---- */

static int file_name(int language, char path[PATH_MAX])
{
    const char *const folder = oo_linux_user_folder();
    return folder && (size_t)snprintf(path, PATH_MAX, "%s/Lexicon/%05d.exc", folder, language) < PATH_MAX;
}

typedef struct bytes {
    uint8_t *data;
    size_t count, room;
    int failed; /* no memory */
} bytes;

static void put(bytes *b, const void *data, size_t n)
{
    if (b->count + n > b->room) {
        const size_t room = (b->count + n) * 2;
        uint8_t *const more = (uint8_t *)realloc(b->data, room);
        if (!more) {
            b->failed = 1;
            return;
        }
        b->data = more;
        b->room = room;
    }
    memcpy(b->data + b->count, data, n);
    b->count += n;
}

static void put16(bytes *b, uint32_t v)
{
    const uint8_t two[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put(b, two, 2);
}

static void put32(bytes *b, uint32_t v)
{
    put16(b, v);
    put16(b, v >> 16);
}

static void put_text(bytes *b, const uint16_t *s, size_t n)
{
    size_t k;
    for (k = 0; k < n; ++k) put16(b, s[k]);
}

static void set32(bytes *b, size_t at, uint32_t v)
{
    int k;
    for (k = 0; k < 4 && !b->failed; ++k) b->data[at + (size_t)k] = (uint8_t)(v >> 8 * k);
}

static void align(bytes *b)
{
    while (b->count & 3 && !b->failed) put(b, "", 1);
}

static uint32_t get16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | get16(p + 2) << 16; }

/* a file whole: 0, or the system's error */
static int file_read(const char *path, bytes *b)
{
    uint8_t part[4096];
    size_t n;
    int e;
    FILE *const f = fopen(path, "re");
    memset(b, 0, sizeof *b);
    if (!f) return errno;
    while ((n = fread(part, 1, sizeof part, f)) != 0) put(b, part, n);
    e = ferror(f) ? errno ? errno : EIO : b->failed ? ENOMEM : 0;
    fclose(f);
    if (e) free(b->data);
    return e;
}

/* a file written, which has its name only once it is whole: 0, or the system's error */
static int file_write(const char *path, const bytes *b)
{
    char temporary[PATH_MAX + 8];
    FILE *f;
    int e = 0;
    snprintf(temporary, sizeof temporary, "%s.new", path);
    f = fopen(temporary, "we");
    if (!f) return errno;
    if (b->count && fwrite(b->data, 1, b->count, f) != b->count) e = errno ? errno : EIO;
    if (fclose(f) && !e) e = errno;
    if (!e && rename(temporary, path)) e = errno;
    if (e) unlink(temporary);
    return e;
}

/* The common header's words: the format's name, the language's number and the
 * kind of file, each in 16-bit characters */
static void header_text(bytes *b, size_t at, const char *s)
{
    for (; *s && !b->failed; ++s, at += 2) b->data[at] = (uint8_t)*s;
}

/* The rules as the editor writes them: the first characters, sorted, and each
 * one's rules by place, whole words first, those of a place in the list's order
 * backwards, so that of two texts that start alike the longer one is found. */
static int rules_write(void)
{
    static const uint8_t zeros[0x94];
    char path[PATH_MAX], folder[PATH_MAX], number[8];
    uint16_t *firsts;
    bytes b = {0};
    size_t table, rules;
    int groups = 0, k, g, place, e;

    if (!file_name(g_language, path)) return 1;
    if (!g_rules.count) {
        if (!unlink(path) || errno == ENOENT) return 0;
        fprintf(stderr, "%s could not be deleted: %s\n", path, strerror(errno));
        return 1;
    }
    qsort(g_rules.all, (size_t)g_rules.count, sizeof *g_rules.all, by_target);
    firsts = (uint16_t *)malloc((size_t)g_rules.count * sizeof *firsts);
    if (!firsts) {
        fprintf(stderr, "There is not enough memory.\n");
        return 1;
    }
    for (k = 0; k < g_rules.count; ++k)
        if (!groups || firsts[groups - 1] != g_rules.all[k].target[0]) firsts[groups++] = g_rules.all[k].target[0];

    put(&b, zeros, sizeof zeros); /* the header, two words of 0, and the places of what follows */
    header_text(&b, 4, "OrpheusExns");
    snprintf(number, sizeof number, "%05d", g_language);
    header_text(&b, 0x24, number);
    header_text(&b, 0x34, "exn");
    if (!b.failed) {
        b.data[0x74] = 3;
        b.data[0x76] = 6;
    }
    set32(&b, 0x84, 0x94);
    put32(&b, (uint32_t)groups);
    put_text(&b, firsts, (size_t)groups);
    align(&b);
    table = b.count;
    for (g = 0; g < groups; ++g) put32(&b, 0);
    rules = b.count;
    set32(&b, 0x8C, (uint32_t)rules);
    for (g = 0; g < groups; ++g) {
        set32(&b, table + 4 * (size_t)g, (uint32_t)(b.count - rules));
        for (place = WHOLE; place >= ANYWHERE; --place)
            for (k = g_rules.count - 1; k >= 0; --k) {
                const rule *const r = &g_rules.all[k];
                const size_t n = length(r->target) - 1, m = length(r->replacement);
                if (r->place != place || r->target[0] != firsts[g]) continue;
                if (place == BEGINNING || place == WHOLE) put16(&b, AT_EDGE);
                put16(&b, (uint32_t)(COUNT + n));
                put_text(&b, r->target + 1, n);
                if (place == END || place == WHOLE) put16(&b, AT_EDGE);
                put16(&b, (uint32_t)(COUNT + m));
                put_text(&b, r->replacement, m);
            }
        put16(&b, LIST_END);
    }
    align(&b);
    set32(&b, 0, (uint32_t)b.count);
    free(firsts);

    snprintf(folder, sizeof folder, "%s/Lexicon", oo_linux_user_folder());
    oo_linux_make_folder(folder);
    e = b.failed ? ENOMEM : file_write(path, &b);
    free(b.data);
    if (!e) return 0;
    fprintf(stderr, "%s could not be written: %s\n", path, strerror(e));
    return 1;
}

/* One rule's target or replacement at *at, with a mark before it for a word's
 * edge: 0 when the file ends in it or it is none */
static int part_read(const bytes *b, size_t *at, uint16_t *out, int *edge)
{
    uint32_t w, k;
    *edge = 0;
    if (*at + 2 > b->count) return 0;
    w = get16(b->data + *at);
    *at += 2;
    if (w == AT_EDGE) {
        *edge = 1;
        if (*at + 2 > b->count) return 0;
        w = get16(b->data + *at);
        *at += 2;
    }
    if (w < COUNT || w - COUNT >= ROOM - 1 || *at + 2 * (size_t)(w - COUNT) > b->count) return 0;
    for (k = 0; k < w - COUNT; ++k, *at += 2) {
        out[k] = (uint16_t)get16(b->data + *at);
        if (!out[k]) return 0;
    }
    out[k] = 0;
    return 1;
}

/* A language's rules read, checked as the editor checks them: 0 when there are
 * none or they are read, 1 when the file is none of its files, or damaged, which
 * is said. */
static int rules_read(int language)
{
    static const char name[] = "OrpheusExns";
    char path[PATH_MAX];
    bytes b;
    size_t at, index, k;
    uint32_t groups;
    int e, ok;

    g_rules.count = 0;
    if (!file_name(language, path)) return 1;
    e = file_read(path, &b);
    if (e == ENOENT || e == ENOTDIR) return 0;
    if (e) {
        fprintf(stderr, "%s could not be read: %s\n", path, strerror(e));
        return 1;
    }
    ok = b.count >= 0x98 && get32(b.data) == b.count && (int16_t)get16(b.data + 0x74) <= 3;
    for (k = 0; ok && k < sizeof name; ++k) ok = get16(b.data + 4 + 2 * k) == (uint32_t)name[k];
    if (ok) {
        index = get32(b.data + 0x84);
        at = get32(b.data + 0x8C);
        ok = !get32(b.data + 0x7C) && !get32(b.data + 0x80) && !get32(b.data + 0x88) && !get32(b.data + 0x90) &&
             index >= 0x94 && index + 4 <= b.count && at >= 0x94 && at <= b.count;
        groups = ok ? get32(b.data + index) : 0;
        ok = ok && groups <= (b.count - index - 4) / 2;
        for (k = 0; ok && k < groups;) {
            uint16_t target[ROOM], replacement[ROOM];
            int first, last;
            target[0] = (uint16_t)get16(b.data + index + 4 + 2 * k);
            if (at + 2 <= b.count && get16(b.data + at) == LIST_END) { /* the character's last rule was before */
                at += 2;
                ++k;
                continue;
            }
            ok = target[0] && part_read(&b, &at, target + 1, &first) && part_read(&b, &at, replacement, &last) &&
                 add_rule(target, replacement, (first ? BEGINNING : 0) + (last ? END : 0));
        }
    }
    free(b.data);
    if (!ok) {
        fprintf(stderr, "%s is damaged, or no file of pronunciations. It is left as it is.\n", path);
        return 1;
    }
    qsort(g_rules.all, (size_t)g_rules.count, sizeof *g_rules.all, by_target);
    return 0;
}

/* ---- the phonemes ---- */

/* The names and the engine's codes are the language's own rules for names in a
 * text, `[_AE] = "a"` among those for text to phonemes. An example word is the
 * language's .phm file's, which most languages have. */
typedef struct phoneme {
    uint16_t name[8], code[8];
} phoneme;

static phoneme *g_phonemes;
static int g_n_phonemes;

static void phonemes_load(void)
{
    const oo_rule_table *const t = &g_data->rules[2];
    int32_t k;
    uint32_t off;
    oo_rule_parts parts;
    const oo_rule_parts *p;
    if (g_phonemes || !t->keys1) return;
    k = oo_key_search((const uint16_t *)(const void *)t->keys1, '_', t->count1);
    if (k >= t->count1) return;
    off = get32(t->words1 + 4 * (size_t)k);
    if (off == 0xFFFFFFFFu) return;
    for (p = oo_rule_split((const uint16_t *)(const void *)(t->part[3] + off), &parts); p;
         p = oo_rule_split(parts.after2, &parts)) {
        phoneme *more, *q;
        /* a name's rule holds wherever the name is: it has nothing before the text or after it */
        if (p->rule + 1 != p->part1 || p->after1 + 1 != p->part2 || p->n1 < 1 || p->n1 > 6 || p->n2 < 1 || p->n2 > 7)
            continue;
        more = (phoneme *)realloc(g_phonemes, (size_t)(g_n_phonemes + 1) * sizeof *more);
        if (!more) return;
        g_phonemes = more;
        q = &g_phonemes[g_n_phonemes++];
        memset(q, 0, sizeof *q);
        q->name[0] = '_';
        memcpy(q->name + 1, p->part1, (size_t)p->n1 * sizeof *q->name);
        memcpy(q->code, p->part2, (size_t)p->n2 * sizeof *q->code);
    }
}

static int starts_with(const uint16_t *s, const uint16_t *start)
{
    while (*start && *s == *start) {
        ++s;
        ++start;
    }
    return !*start;
}

/* the longest name, or code, that a text starts with */
static const phoneme *phoneme_at(const uint16_t *s, int by_code)
{
    const phoneme *best = NULL;
    size_t most = 0;
    int k;
    for (k = 0; k < g_n_phonemes; ++k) {
        const uint16_t *const is = by_code ? g_phonemes[k].code : g_phonemes[k].name;
        if (starts_with(s, is) && length(is) > most) {
            best = &g_phonemes[k];
            most = length(is);
        }
    }
    return best;
}

/* The .phm file's bytes from 0x80 to 0x9F that its examples have, in the
 * Windows characters they are written in; the others are as in Unicode */
static uint16_t windows_character(uint8_t c)
{
    switch (c) {
    case 0x82: return 0x201A;
    case 0x8C: return 0x0152;
    case 0x91: return 0x2018;
    case 0x92: return 0x2019;
    case 0x93: return 0x201C;
    case 0x94: return 0x201D;
    case 0x9C: return 0x0153;
    default: return c;
    }
}

/* a phoneme's example, 0 when the language has no file or it is not in it */
static int example_of(const bytes *file, const uint16_t *name, char *out, size_t size)
{
    const uint8_t *p = file->data, *const end = p + file->count;
    const int utf8 = file->count >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3);
    if (utf8) p += 3;
    while (p < end) {
        const uint8_t *const line = p, *stop = (const uint8_t *)memchr(p, '\n', (size_t)(end - p));
        const uint8_t *comma;
        uint16_t text[128];
        size_t n = 0;
        if (!stop) stop = end;
        p = stop < end ? stop + 1 : end;
        if (stop > line && stop[-1] == '\r') --stop;
        comma = (const uint8_t *)memchr(line, ',', (size_t)(stop - line));
        if (!comma || (size_t)(comma - line) != length(name)) continue;
        while (line + n < comma && line[n] == name[n]) ++n;
        if (line + n < comma) continue;
        comma = (const uint8_t *)memchr(comma + 1, ',', (size_t)(stop - comma - 1));
        if (!comma) continue;
        ++comma;
        if (utf8) {
            snprintf(out, size, "%.*s", (int)(stop - comma), (const char *)comma);
            return stop > comma;
        }
        for (n = 0; comma < stop && n < 127; ++comma) text[n++] = windows_character(*comma);
        text[n] = 0;
        return n && oo_linux_to_utf8(text, out, size) > 0;
    }
    return 0;
}

static int list_phonemes(void)
{
    char path[PATH_MAX], example[512];
    bytes file;
    int k, no_file;
    snprintf(path, sizeof path, "%s/Language/%05d/%05d.phm", oo_linux_data_folder(), g_language, g_language);
    no_file = file_read(path, &file) != 0;
    if (!g_n_phonemes) printf("%s has no names for phonemes.\n", sd_command_language_text(g_language));
    for (k = 0; k < g_n_phonemes; ++k) {
        const phoneme *const p = &g_phonemes[k];
        if (!no_file && example_of(&file, p->name, example, sizeof example))
            printf("%s, %s\n", text_of(p->name), example);
        else
            printf("%s\n", text_of(p->name));
    }
    if (no_file)
        printf("There are no example words for this language's phonemes. " COMMAND
               " %s --phonemes WORD tells how a word is said with them.\n",
               sd_language_tag(g_language));
    else
        free(file.data);
    return 0;
}

/* The phonemes the engine says a text with, by their names, as the editor's
 * Default button gives them: without the user's own pronunciations. */
static int text_phonemes(uint32_t channel, const uint16_t *text)
{
    const oo_tts_param params[3] = {
        {0, 0, P_LANGUAGE, oo_language_index(g_language)}, {0, 0, P_VOICE, 0}, {0, 0, P_EXCEPTIONS, 0}};
    uint16_t *grammar = NULL, *phonemes = NULL, *prosody = NULL;
    const uint16_t *c;
    int said = 0;
    const int32_t r = oo_tts_ttp(channel, 3, params, (uint32_t)length(text), text, &grammar, &phonemes, &prosody);
    if (r) {
        fprintf(stderr, "The engine could not tell (error %d).\n", (int)r);
        return 1;
    }
    for (c = phonemes; c && *c;) {
        const phoneme *const p = phoneme_at(c, 1);
        if (p) {
            printf("%s", text_of(p->name));
            said = 1;
        }
        c += p ? length(p->code) : 1;
    }
    puts(said ? "" : "The engine says nothing for it.");
    return 0;
}

/* a line for each name in a rule's replacement that is no phoneme's */
static void check_names(const uint16_t *replacement)
{
    uint16_t text[ROOM];
    const uint16_t *c;
    if (fold(replacement, text)) return;
    for (c = text; *c;) {
        const phoneme *const p = *c == '_' ? phoneme_at(c, 0) : NULL;
        if (*c == '_' && !p) {
            uint16_t name[8] = {0};
            int k;
            for (k = 0; k < 4 && c[k] && c[k] != ' ' && (!k || c[k] != '_'); ++k) name[k] = c[k];
            printf("%s is no phoneme of %s's, so it is said as text. " COMMAND " %s --phonemes lists them.\n",
                   text_of(name), sd_language_name(g_language), sd_language_tag(g_language));
        }
        c += p ? length(p->name) : 1;
    }
}

/* ---- the commands ---- */

static int usage(void)
{
    printf(COMMAND "                                    lists the languages with pronunciations of your own\n"
           COMMAND " LANGUAGE                           lists those of a language, such as en-US\n"
           COMMAND " LANGUAGE --add TEXT SAID [WHERE]   has TEXT said as SAID, from the next message on\n"
           COMMAND " LANGUAGE --remove TEXT [WHERE]     takes a pronunciation away\n"
           COMMAND " LANGUAGE --import FILE             adds the ones in a text file\n"
           COMMAND " LANGUAGE --export FILE             writes them to a new text file\n"
           COMMAND " LANGUAGE --phonemes                lists the language's phonemes\n"
           COMMAND " LANGUAGE --phonemes WORD           tells which ones the engine says a word with\n"
           "WHERE is whole for a whole word, as it is when you leave it out, or beginning, end or anywhere, "
           "for a part of a word.\n"
           "A TEXT or SAID of several words goes in quotes. SAID can have phonemes by their names, such as _AE.\n"
           "A line of a text file is the text, what is said, and W, B, E or A for where, with tabs between, "
           "as the exceptions editor on Windows writes it.\n");
    return 0;
}

static int read_place(int argc, char **argv, int *place)
{
    char text[64];
    int k;
    if (!argc) return 1;
    sd_join(text, sizeof text, argc, argv);
    if (!strcasecmp(text, "whole word")) strcpy(text, PLACES[WHOLE]);
    for (k = 0; k < N_PLACES; ++k)
        if (!strcasecmp(text, PLACES[k]) || (strlen(text) == 1 && !strncasecmp(text, &LETTERS[k], 1))) {
            *place = k;
            return 1;
        }
    fprintf(stderr, "WHERE can be whole, beginning, end or anywhere, not %s. A text of several words goes in quotes.\n",
            text);
    return 0;
}

/* a command's text as the rules know it, 0 when it is none, which is said */
static int read_target(const char *text, uint16_t out[ROOM])
{
    uint16_t raw[ROOM];
    const uint16_t *wrong;
    if (oo_linux_to_utf16(text, raw, MOST_TARGET + 1) < 0) {
        fprintf(stderr, "TEXT can have %d characters at most.\n", MOST_TARGET);
        return 0;
    }
    if (!text[strspn(text, " ")]) {
        fprintf(stderr, "TEXT cannot be empty.\n");
        return 0;
    }
    wrong = fold(raw, out);
    if (!wrong) return 1;
    fprintf(stderr, "TEXT cannot be %s: ", text);
    not_a_character(stderr, wrong);
    fprintf(stderr, ".\n");
    return 0;
}

static int add_command(int argc, char **argv)
{
    uint16_t target[ROOM], replacement[ROOM], unused[ROOM];
    const uint16_t *wrong;
    int place = WHOLE, k;
    if (argc < 2) {
        fprintf(stderr, "--add needs a text and what is said for it: " COMMAND " %s --add TEXT SAID\n",
                sd_language_tag(g_language));
        return 2;
    }
    if (!read_target(argv[0], target)) return 2;
    if (oo_linux_to_utf16(argv[1], replacement, MOST_REPLACEMENT + 1) < 0) {
        fprintf(stderr, "SAID can have %d characters at most.\n", MOST_REPLACEMENT);
        return 2;
    }
    wrong = fold(replacement, unused);
    if (wrong) {
        fprintf(stderr, "SAID cannot be %s: ", argv[1]);
        not_a_character(stderr, wrong);
        fprintf(stderr, ".\n");
        return 2;
    }
    if (!read_place(argc - 2, argv + 2, &place)) return 2;
    k = find_rule(target, place);
    if (k >= 0) {
        fprintf(stderr, "%s, %s, has a pronunciation already: ", text_of(target), SAID_PLACES[place]);
        fprintf(stderr, "%s. To change it, remove it first.\n", text_of(g_rules.all[k].replacement));
        return 2;
    }
    if (!add_rule(target, replacement, place) || rules_write()) return 1;
    tell_rule(&g_rules.all[find_rule(target, place)]);
    check_names(replacement);
    return 0;
}

static int remove_command(int argc, char **argv)
{
    uint16_t target[ROOM];
    int place = -1, k, found = -1, n = 0;
    if (!argc) {
        fprintf(stderr, "--remove needs the text: " COMMAND " %s --remove TEXT\n", sd_language_tag(g_language));
        return 2;
    }
    if (!read_target(argv[0], target) || !read_place(argc - 1, argv + 1, &place)) return 2;
    for (k = 0; k < g_rules.count; ++k)
        if (!compare(g_rules.all[k].target, target) && (place < 0 || g_rules.all[k].place == place)) {
            found = k;
            ++n;
        }
    if (!n) {
        fprintf(stderr, "There is no pronunciation of yours for %s%s%s in %s.\n", text_of(target), place < 0 ? "" : " ",
                place < 0 ? "" : SAID_PLACES[place], sd_command_language_text(g_language));
        return 2;
    }
    if (n > 1) {
        fprintf(stderr, "%s has %d pronunciations. Say which one, with whole, beginning, end or anywhere after it.\n",
                text_of(target), n);
        return 2;
    }
    place = g_rules.all[found].place;
    remove_rule(found);
    if (rules_write()) return 1;
    printf("The pronunciation of %s %s is removed.\n", text_of(target), SAID_PLACES[place]);
    return 0;
}

/* ---- the text form ---- */

static int is_utf8(const bytes *b)
{
    size_t k = 0;
    while (k < b->count) {
        const uint8_t c = b->data[k];
        const int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        int i;
        if (more < 0 || k + (size_t)more >= b->count) return 0;
        for (i = 1; i <= more; ++i)
            if ((b->data[k + (size_t)i] & 0xC0) != 0x80) return 0;
        k += (size_t)more + 1;
    }
    return 1;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* A field's text, `\xxxx`, four hexadecimal digits, a character; in a file that
 * is not UTF-8 a byte is one, as the editor has it. 0 when it is no text. */
static int field_read(const char *s, int utf8, uint16_t out[ROOM])
{
    size_t n = 0;
    while (*s) {
        if (n == ROOM - 1) return 0;
        if (*s == '\\') {
            int v = 0, k;
            for (k = 1; k <= 4; ++k) {
                if (hex_digit(s[k]) < 0) return 0;
                v = 16 * v + hex_digit(s[k]);
            }
            if (!v) return 0;
            out[n++] = (uint16_t)v;
            s += 5;
        } else if (utf8) {
            char one[5] = {*s++, 0, 0, 0, 0};
            uint16_t units[3];
            int k = 1, m;
            while (k < 4 && ((uint8_t)*s & 0xC0) == 0x80) one[k++] = *s++;
            m = oo_linux_to_utf16(one, units, 3);
            if (m < 1 || n + (size_t)m > ROOM - 1) return 0;
            memcpy(out + n, units, (size_t)m * sizeof *out);
            n += (size_t)m;
        } else {
            out[n++] = (uint8_t)*s++;
        }
    }
    out[n] = 0;
    return 1;
}

/* One line's rule: 1 when it is taken, 0 when it is left out, which is said (up
 * to a few lines of them), -1 when there is no memory */
static int import_line(char *line, int number, int utf8, int say, int *replaced)
{
    char *const said = strchr(line, '\t'), *const where = said ? strchr(said + 1, '\t') : NULL;
    uint16_t raw[ROOM], target[ROOM], replacement[ROOM], unused[ROOM];
    const uint16_t *wrong = NULL;
    const char *why = NULL;
    int place = WHOLE, k;
    if (!where || strchr(where + 1, '\t')) {
        why = "it is not a text, what is said and a letter, with tabs between";
    } else {
        *said = *where = 0;
        for (k = 0; k < N_PLACES; ++k)
            if (where[1] == LETTERS[k] && !where[2]) place = k;
        if (!line[0])
            why = "it has no text";
        else if (!field_read(line, utf8, raw) || !field_read(said + 1, utf8, replacement))
            why = "it is too long, or has a \\ without four hexadecimal digits";
        else if ((wrong = fold(raw, target)) == NULL)
            wrong = fold(replacement, unused);
    }
    if (why || wrong) {
        if (!say) return 0;
        printf("Line %d is left out: ", number);
        if (why)
            printf("%s", why);
        else
            not_a_character(stdout, wrong);
        printf(".\n");
        return 0;
    }
    k = find_rule(target, place);
    if (k >= 0) {
        remove_rule(k);
        ++*replaced;
    }
    return add_rule(target, replacement, place) ? 1 : -1;
}

static int import_command(int argc, char **argv)
{
    enum { MOST_SAID = 20 };
    bytes b;
    char *line, *end;
    int e, number = 0, taken = 0, left = 0, replaced = 0, utf8, r = 0;
    if (argc != 1) {
        fprintf(stderr, "--import needs one file's name: " COMMAND " %s --import FILE\n", sd_language_tag(g_language));
        return 2;
    }
    e = file_read(argv[0], &b);
    if (e) {
        fprintf(stderr, "%s could not be read: %s\n", argv[0], strerror(e));
        return 1;
    }
    put(&b, "", 1);
    if (b.failed) {
        free(b.data);
        fprintf(stderr, "There is not enough memory.\n");
        return 1;
    }
    --b.count;
    utf8 = is_utf8(&b);
    line = (char *)b.data + (b.count >= 3 && !memcmp(b.data, "\xEF\xBB\xBF", 3) ? 3 : 0);
    for (; *line && r >= 0; line = end) {
        const size_t n = strcspn(line, "\n");
        end = line + n + (line[n] == '\n');
        line[n] = 0;
        if (n && line[n - 1] == '\r') line[n - 1] = 0;
        ++number;
        if (!line[strspn(line, " ")]) continue;
        r = import_line(line, number, utf8, left < MOST_SAID, &replaced);
        taken += r > 0;
        left += r == 0;
    }
    free(b.data);
    if (r < 0) return 1;
    if (left > MOST_SAID) printf("%d more lines are left out.\n", left - MOST_SAID);
    if (!taken) {
        fprintf(stderr, "%s has no pronunciations to import.\n", argv[0]);
        return 1;
    }
    if (rules_write()) return 1;
    printf("%d %s imported.\n", taken, taken == 1 ? "pronunciation is" : "pronunciations are");
    if (replaced) printf("%d of them took the place of one there was.\n", replaced);
    printf("%s has %d of your own now.\n", sd_command_language_text(g_language), g_rules.count);
    return 0;
}

static void put_escaped(bytes *b, const uint16_t *s)
{
    char code[8];
    for (; *s; ++s) {
        /* the editor leaves a \ as it is, and cannot read it again */
        const int n = *s < ' ' || *s > '~' || *s == '\\' ? snprintf(code, sizeof code, "\\%04x", *s)
                                                         : snprintf(code, sizeof code, "%c", *s);
        put(b, code, (size_t)n);
    }
}

static int export_command(int argc, char **argv)
{
    struct stat st;
    bytes b = {0};
    int k, e;
    if (argc != 1) {
        fprintf(stderr, "--export needs one file's name: " COMMAND " %s --export FILE\n", sd_language_tag(g_language));
        return 2;
    }
    if (!g_rules.count) {
        fprintf(stderr, "%s has no pronunciations of yours to export.\n", sd_command_language_text(g_language));
        return 1;
    }
    if (!lstat(argv[0], &st)) {
        fprintf(stderr, "There is a file called %s already. Give a name there is no file of.\n", argv[0]);
        return 2;
    }
    for (k = 0; k < g_rules.count; ++k) {
        const rule *const r = &g_rules.all[k];
        put_escaped(&b, r->target);
        put(&b, "\t", 1);
        put_escaped(&b, r->replacement);
        put(&b, "\t", 1);
        put(&b, &LETTERS[r->place], 1);
        put(&b, "\r\n", 2);
    }
    e = b.failed ? ENOMEM : file_write(argv[0], &b);
    free(b.data);
    if (e) {
        fprintf(stderr, "%s could not be written: %s\n", argv[0], strerror(e));
        return 1;
    }
    printf("%d %s written to %s.\n", g_rules.count, g_rules.count == 1 ? "pronunciation is" : "pronunciations are", argv[0]);
    return 0;
}

/* ---- the command ---- */

static int list_languages(void)
{
    int k, language, any = 0, r = 0;
    for (k = 0; (language = sd_language_number(k)) != 0; ++k) {
        r |= rules_read(language);
        if (!g_rules.count) continue;
        printf("%s, has %d of your own.\n", sd_command_language_text(language), g_rules.count);
        any = 1;
    }
    if (any)
        printf(COMMAND " LANGUAGE lists the pronunciations of one.\n");
    else if (!r)
        printf("You have no pronunciations of your own yet. " COMMAND " LANGUAGE --add TEXT SAID adds one.\n");
    return r;
}

static int list_rules(void)
{
    int k;
    for (k = 0; k < g_rules.count; ++k) tell_rule(&g_rules.all[k]);
    if (!g_rules.count)
        printf("%s has no pronunciations of your own. " COMMAND " %s --add TEXT SAID adds one.\n",
               sd_command_language_text(g_language), sd_language_tag(g_language));
    return 0;
}

/* the language's characters and rules, which the engine loads with a voice of its */
static int language_load(void)
{
    const int32_t v = oo_voice_lookup(oo_language_index(g_language), 0, -1, oo_global_voice_list());
    g_data = v < 0 ? NULL : oo_global_voices()[v].lang_data;
    if (!g_data) {
        fprintf(stderr, "The files of %s could not be read.\n", sd_command_language_text(g_language));
        return 0;
    }
    phonemes_load();
    return 1;
}

static int language_command(uint32_t channel, int argc, char **argv)
{
    uint16_t text[ROOM];
    char word[1024];
    if (!language_load()) return 1;
    if (argc && !strcmp(argv[0], "--phonemes")) {
        if (argc == 1) return list_phonemes();
        sd_join(word, sizeof word, argc - 1, argv + 1);
        return read_target(word, text) ? text_phonemes(channel, text) : 2;
    }
    if (rules_read(g_language)) return 1;
    if (!argc) return list_rules();
    if (!strcmp(argv[0], "--add")) return add_command(argc - 1, argv + 1);
    if (!strcmp(argv[0], "--remove")) return remove_command(argc - 1, argv + 1);
    if (!strcmp(argv[0], "--import")) return import_command(argc - 1, argv + 1);
    if (!strcmp(argv[0], "--export")) return export_command(argc - 1, argv + 1);
    fprintf(stderr, "After the language there can be --add, --remove, --import, --export or --phonemes, not %s.\n",
            argv[0]);
    return 2;
}

int sd_exceptions_command(int argc, char **argv)
{
    uint32_t channel;
    int r;
    if (!argc) return list_languages();
    if (!strcmp(argv[0], "--help") || !strcmp(argv[0], "-h")) return usage();
    if (argv[0][0] == '-') {
        fprintf(stderr, "First comes the language: " COMMAND " en-US %s\n", argv[0]);
        return 2;
    }
    channel = sd_command_open();
    if (!channel) return 1;
    g_language = sd_command_language(argv[0]);
    r = g_language ? language_command(channel, argc - 1, argv + 1) : 2;
    sd_command_close(channel);
    free(g_phonemes);
    free(g_rules.all);
    return r;
}
