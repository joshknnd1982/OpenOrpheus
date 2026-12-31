/*
 * module.h - OpenOrpheus's output module for Speech Dispatcher: what its
 * files share. module.c speaks the protocol, voices.c chooses a voice,
 * text.c makes a message into the engine's text and parameters, speaker.c has
 * the engine speak it and sends its sound, and changes.c sees when the user
 * changed what the engine read as it started. The same program has the commands
 * by which the user changes it: settings.c, uservoices.c and exceptions.c
 * (docs/linux.md).
 */
#ifndef OO_SPEECHD_MODULE_H
#define OO_SPEECHD_MODULE_H

#include <stddef.h>
#include <stdint.h>

#include "engine/api.h"

/* The engine's parameters (docs/api.md) */
enum {
    P_SPEED = 0,
    P_PITCH = 1,
    P_SPELLING = 2,
    P_SKIM = 3,
    P_WORD_PAUSE = 5,
    P_PHRASE_PAUSE = 6,
    P_VOICE = 7,
    P_VOLUME = 8,
    P_BALANCE = 9,
    P_BASS = 10,
    P_HIGH = 11,
    P_LANGUAGE = 12,
    P_SOUND = 13,
    P_MARK = 14,
    P_EXCEPTIONS = 15,
    P_ANOMALIES = 16,
    P_PROSODY_SCALE = 17
};

/* ---- voices.c ---- */

typedef struct sd_voice {
    int language;       /* the engine's number for it: 1 is US English */
    int language_index; /* parameter 12 */
    int index;          /* parameter 7 */
    int kind;           /* which voice it is, the same number in every language; from 0x8000 a user's own */
    int pitch;          /* its own, in Hz */
    int prosody;        /* its own prosody scale */
    int is_default;     /* its language's default voice */
    int is_female;
    int gender;         /* as its settings have it: 0 neutral, 1 a woman's, 2 a man's */
    int is_child;
    char name[200];     /* UTF-8 */
} sd_voice;

/* The words a language has for a capital letter and for a space. */
typedef struct sd_words {
    const char *capital;
    int after; /* the word goes after the letter */
    const char *space;
} sd_words;

/* The engine's voices, asked of a channel: how many. */
int sd_voices_load(uint32_t channel);
int sd_voices_count(void);
const sd_voice *sd_voices_get(int k);
int sd_voices_languages(void); /* how many languages they are in */

/* The k-th language there can be, by the engine's number for it; 0 after the last. */
int sd_language_number(int k);
/* A language's tag, as it is listed: "en-US". */
const char *sd_language_tag(int language);
/* Its name in English: "US English". */
const char *sd_language_name(int language);
/* The tag for a list of every language: the system's own for the language that
 * speaks it ("es-MX" for Latin American Spanish on a Mexican system), as
 * clients compare the two. */
const char *sd_language_listed(int language);
const sd_words *sd_language_words(int language);

/* The installed language a tag asks for ("es-MX" is Latin American Spanish),
 * or 0 when there is none. */
int sd_language_match(const char *tag);

/* The voice a client's settings ask for: a language's tag, a voice's name and
 * one of Speech Dispatcher's kinds ("male1"), each NULL when it is not set. */
const sd_voice *sd_voice_choose(const char *language, const char *name, const char *type);

/* A voice in another language: the same one there, or that language's default. */
const sd_voice *sd_voice_in(const sd_voice *v, int language);

/* The voice of a name, in the language when it has one of it; NULL when there is none. */
const sd_voice *sd_voice_named(const char *name, int language);

/* ---- text.c ---- */

typedef enum sd_type { SD_TEXT, SD_CHAR, SD_KEY, SD_ICON } sd_type;
typedef enum sd_capitals { SD_CAPITALS_NONE, SD_CAPITALS_SPELL, SD_CAPITALS_ICON } sd_capitals;

/* What a client set, as Speech Dispatcher gives it: -100 to 100, 0 the
 * voice's own, but for the volume, whose 100 is all of it. */
typedef struct sd_settings {
    int rate, pitch, pitch_range, volume;
    int spelling;
    sd_capitals capitals;
    char type[32], language[64], name[200];
} sd_settings;

typedef enum sd_action_kind { SD_MARK, SD_BREAK, SD_END } sd_action_kind;

typedef struct sd_action {
    uint32_t group; /* the engine's index mark it waits for: several can share one */
    sd_action_kind kind;
    int ms;         /* a break's length */
    char *name;     /* a mark's */
} sd_action;

/* A message as the engine takes it. */
typedef struct sd_utterance {
    uint16_t *text;
    uint32_t count, room;
    oo_tts_param *params;
    uint32_t n_params, params_room;
    sd_action *actions; /* in the text's order; the last is SD_END */
    uint32_t n_actions, actions_room;
    int volume;         /* the lowest it is said with, in percent */
    int failed; /* no memory */
} sd_utterance;

/* `first` is the number its first index mark gets; the marks after it get the
 * numbers that follow. NULL when there is no memory. */
sd_utterance *sd_utterance_new(const char *data, sd_type type, const sd_settings *settings, uint32_t first);
void sd_utterance_free(sd_utterance *u);

/* ---- speaker.c ---- */

/* The engine started and a channel opened, its voices loaded: 0, or why not. */
const char *sd_speaker_open(void);
/* The message said: 0 when the engine took it. Its events and its sound go out
 * once sd_speaker_go is called, after the reply that must come before them. */
int sd_speaker_say(const char *data, sd_type type, const sd_settings *settings);
/* Before a message: the engine started again if the user changed its settings,
 * voices or exceptions since it started. Nothing is done while one is said. */
void sd_speaker_renew(void);
void sd_speaker_go(void);
void sd_speaker_stop(void);
void sd_speaker_pause(void);
void sd_speaker_close(void);

/* ---- changes.c ---- */

/* The files the engine reads as it starts looked at, before its start and after
 * it; then whether any of them has changed. */
void sd_files_before(void);
void sd_files_after(void);
int sd_files_changed(void);

/* ---- settings.c ---- */

/* What the user has set that goes with each message, whatever program it is
 * from: parameters of the engine's that are not as it has them. */
typedef struct sd_always {
    int count;
    int kinds[8], values[8];
    int spelling;  /* parameter 2's bits for what is always spelled */
    int balance;   /* -100 to 100 */
    int own_pause; /* the pause after a phrase is the user's, and so is the one after a message */
} sd_always;

/* The files read, as the engine starts; then what they had. */
void sd_settings_load(void);
const sd_always *sd_settings_always(void);

/* ---- the commands: settings.c, uservoices.c, exceptions.c ---- */

/* `sd_openorpheus --settings ...`, --options, --voices ... and --exceptions ...,
 * with what follows that word; their exit code: 0, 1 when it could not be done,
 * 2 when it was asked for wrongly. */
int sd_settings_command(int argc, char **argv);
int sd_options_command(void);
int sd_voices_command(int argc, char **argv);
int sd_exceptions_command(int argc, char **argv);

/* A number within its limits as a whole: 0 when the text is none. */
int sd_number(const char *text, int least, int most, int *value);
/* Words joined by a blank each, as many as there is room for. */
void sd_join(char *out, size_t size, int argc, char **argv);

/* The engine started for a command, without sound, and its voices and languages
 * loaded; the lists of voices are then as the module's start would leave them.
 * The channel, or 0 when it did not start, which is said. Nobody else changes
 * the user's files until it is closed. */
uint32_t sd_command_open(void);
void sd_command_close(uint32_t channel);

/* The language a command names by its tag, its number or its English name: its
 * number, or 0 when there is none, which is said. */
int sd_command_language(const char *text);
/* `en-US, US English` */
const char *sd_command_language_text(int language);

/* ---- module.c ---- */

/* Lines to Speech Dispatcher, whole: no other thread's come between. */
void sd_send(const char *format, ...) __attribute__((format(printf, 1, 2)));
void sd_send_bytes(const void *data, size_t n);
void sd_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
