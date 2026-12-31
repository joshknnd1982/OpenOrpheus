/*
 * speaker.c - a message spoken: the engine's channel, the sound it hands over
 * on its own thread, and the thread that sends that sound and the message's
 * events to Speech Dispatcher.
 *
 * The engine's thread only puts each block in a queue, so it never waits for
 * the server, which stops reading while it has enough sound. When the queue
 * holds a second the engine keeps its block and offers it again. The sender's
 * thread takes the blocks out, cuts them at the index marks, and says what is
 * there: a mark, a break's silence, the end.
 *
 * What is heard comes as soon as it can: the engine hands over a message's first
 * sound in small buffers, the silence before it is not sent, and silence after
 * a sound is held back until more sound follows, so that a message ends soon
 * after its last sound. Silence is what the engine makes no sound in: the soft
 * start of an f or an h, which NVDA's player on Windows cuts below 31, is sent.
 *
 * A message is over when its end's mark has come and the engine no longer says
 * it is talking, as it does until it has handed over the last block.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "module.h"

#include "engine/channel.h"
#include "engine/engine.h"
#include "engine/globals.h"
#include "engine/output.h"
#include "linux_platform.h"
#include "platform.h"

#define METHOD_CALLBACK 1
#define MARK_INDEX 2       /* a mark's type in the callback */
#define ERR_BUSY 15        /* the engine held the channel for 50 ms: ask again */
#define BUSY_TRIES 40
#define QUEUE_MS 1000      /* the sound the queue holds before the engine must wait */
#define HURRY_MS 200       /* of a message's start the engine makes at once, not a buffer at each of its ticks */
#define START_MS 5         /* the sound there must be before the first is sent */
#define FIRST_SAMPLES 256  /* the engine's buffers for as long, and the most in a message's first event */
#define TAIL_MS 40         /* the silence left after a message's last sound */
#define HOLD_MS 2000       /* the most silence held back */
#define SILENCE 2          /* at full volume a sample no louder than this is silence: the engine's own is all 0 */
#define SEND_SAMPLES 4096  /* the most in one event, to which they double from the first */
#define QUIET_MS 100       /* nothing from the engine for so long: it is asked whether it still talks */
#define LOST_MS 3000       /* the engine says nothing of a message it took: it is over */
#define FIRST_GROUP 0x10000

typedef struct block {
    struct block *next;
    int32_t samples, n_marks;
    oo_mark *marks; /* after the samples, in the same memory */
    int16_t pcm[];
} block;

typedef enum ending { GOING_ON, ENDED, STOPPED, PAUSED } ending;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_t sender;
    int sending; /* the sender's thread runs */
    int open;    /* the engine does, with a channel */
    uint32_t channel, rate;
    uint32_t next_group;
    sd_utterance *u; /* the message being said, until its last event is sent */
    int go;          /* the reply is sent: its events may follow */
    int dropping;    /* what the engine hands over is not wanted */
    int whole;       /* the message's end is in the queue, or was */
    int stop, pause, quit;
    block *first, **last;
    int32_t queued;
    int32_t had; /* the sound the engine handed over at the message's start */
} g = {.lock = PTHREAD_MUTEX_INITIALIZER, .next_group = FIRST_GROUP};

static struct timespec in_ms(int ms)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_nsec += (long)ms * 1000000;
    t.tv_sec += t.tv_nsec / 1000000000;
    t.tv_nsec %= 1000000000;
    return t;
}

static int32_t samples_in(int ms) { return (int32_t)((int64_t)g.rate * ms / 1000); }

/* ---- the engine's thread ---- */

static uint32_t OO_STDCALL on_audio(uint32_t channel, int16_t *pcm, uint32_t n, oo_mark *marks, uint32_t n_marks)
{
    block *b;
    uint32_t k;
    uint32_t kept = 0;
    (void)channel;
    pthread_mutex_lock(&g.lock);
    if (!g.u || g.dropping || g.quit) {
        /* not wanted */
    } else if (g.queued > samples_in(QUEUE_MS)) {
        kept = 1;
    } else if ((b = (block *)malloc(sizeof *b + n * sizeof *pcm + 8 + n_marks * sizeof *marks)) != NULL) {
        b->next = NULL;
        b->samples = (int32_t)n;
        b->n_marks = 0;
        b->marks = (oo_mark *)(((uintptr_t)(b->pcm + n) + 7) & ~(uintptr_t)7);
        if (n) memcpy(b->pcm, pcm, n * sizeof *pcm);
        for (k = 0; k < n_marks; ++k) {
            if (marks[k].type != MARK_INDEX) continue;
            b->marks[b->n_marks++] = marks[k];
            if ((uint32_t)marks[k].value >= g.u->actions[g.u->n_actions - 1].group) g.whole = 1;
        }
        *g.last = b;
        g.last = &b->next;
        g.queued += b->samples;
        if (g.had < samples_in(HURRY_MS)) {
            g.had += b->samples;
            oo_plat_engine_post(OO_MSG_TICK, 0);
        }
        pthread_cond_broadcast(&g.changed);
    }
    pthread_mutex_unlock(&g.lock);
    return kept;
}

/* with the lock */
static void queue_clear(void)
{
    while (g.first) {
        block *const b = g.first;
        g.first = b->next;
        free(b);
    }
    g.last = &g.first;
    g.queued = 0;
}

/* The engine holds the channel while it makes sound, so this waits for it. */
static int engine_talking(void)
{
    int32_t status[2] = {1, 0};
    return oo_tts_read_status(g.channel, status) ? 1 : status[0] != 0;
}

/* ---- the sender's thread ---- */

static int stopping(void)
{
    int r;
    pthread_mutex_lock(&g.lock);
    r = g.stop || g.quit;
    pthread_mutex_unlock(&g.lock);
    return r;
}

static int32_t g_most; /* samples in the next event */

/* A sample's bytes, with a line's end and the escape itself escaped */
static size_t put_sample(char *out, size_t at, int16_t v)
{
    const uint8_t *const p = (const uint8_t *)&v;
    int k;
    for (k = 0; k < 2; ++k) {
        if (p[k] == '\n' || p[k] == 0x7D) {
            out[at++] = 0x7D;
            out[at++] = (char)(p[k] ^ 0x20);
        } else {
            out[at++] = (char)p[k];
        }
    }
    return at;
}

/* Sound as an event of the server's: its format in lines, then the samples. With
 * the user's balance there are two channels, each as loud as the engine's own
 * device makes it on Windows. */
static void send_samples(const int16_t *pcm, int32_t n)
{
    static char out[256 + 8 * SEND_SAMPLES];
    const int balance = sd_settings_always()->balance;
    const int left = balance > 0 ? 100 - balance : 100, right = balance < 0 ? 100 + balance : 100;
    while (n > 0 && !stopping()) {
        const int32_t part = n > g_most ? g_most : n;
        const uint16_t one = 1;
        int32_t k;
        size_t at = (size_t)snprintf(out, 256,
                                     "705-bits=16\n705-num_channels=%d\n705-sample_rate=%u\n705-num_samples=%d\n"
                                     "705-big_endian=%d\n705-AUDIO",
                                     balance ? 2 : 1, (unsigned)g.rate, (int)part, *(const uint8_t *)&one ? 0 : 1);
        out[at++] = 0;
        for (k = 0; k < part; ++k) {
            if (!balance) {
                at = put_sample(out, at, pcm[k]);
            } else {
                at = put_sample(out, at, (int16_t)(pcm[k] * left / 100));
                at = put_sample(out, at, (int16_t)(pcm[k] * right / 100));
            }
        }
        memcpy(out + at, "\n705 AUDIO\n", 11);
        sd_send_bytes(out, at + 11);
        pcm += part;
        n -= part;
        if (g_most < SEND_SAMPLES) g_most *= 2;
    }
}

static void send_silence(int ms)
{
    static const int16_t silence[SEND_SAMPLES];
    int32_t n = samples_in(ms);
    while (n > 0 && !stopping()) {
        send_samples(silence, n > SEND_SAMPLES ? SEND_SAMPLES : n);
        n -= SEND_SAMPLES;
    }
}

/* A mark or a break of the message's. A pause comes at a mark of the server's
 * own, after a sentence: from there it goes on later. */
static ending act(const sd_action *a)
{
    int pause;
    if (stopping()) return STOPPED;
    if (a->kind == SD_BREAK) {
        send_silence(a->ms);
        return GOING_ON;
    }
    sd_send("700-%s\n700 INDEX MARK\n", a->name);
    pthread_mutex_lock(&g.lock);
    pause = g.pause;
    pthread_mutex_unlock(&g.lock);
    return pause && !strncmp(a->name, "__spd_", 6) ? PAUSED : GOING_ON;
}

/* The silence since the last sound, with the marks and breaks at their places in
 * it, held back until more sound follows it or the message ends. The sender's
 * thread's alone. */
static struct {
    int16_t *pcm;
    int32_t count, room;
    struct {
        const sd_action *action;
        int32_t at;
    } *actions;
    int32_t n_actions, actions_room;
} g_held;

static int hold_samples(const int16_t *pcm, int32_t n)
{
    if (g_held.count + n > samples_in(HOLD_MS)) return 0;
    if (g_held.count + n > g_held.room) {
        const int32_t room = (g_held.count + n) * 2;
        int16_t *const more = (int16_t *)realloc(g_held.pcm, (size_t)room * sizeof *more);
        if (!more) return 0;
        g_held.pcm = more;
        g_held.room = room;
    }
    memcpy(g_held.pcm + g_held.count, pcm, (size_t)n * sizeof *pcm);
    g_held.count += n;
    return 1;
}

static int hold_action(const sd_action *a)
{
    if (g_held.n_actions == g_held.actions_room) {
        const int32_t room = g_held.actions_room * 2 + 16;
        void *const more = realloc(g_held.actions, (size_t)room * sizeof *g_held.actions);
        if (!more) return 0;
        g_held.actions = more;
        g_held.actions_room = room;
    }
    g_held.actions[g_held.n_actions].action = a;
    g_held.actions[g_held.n_actions++].at = g_held.count;
    return 1;
}

/* What is held sent: all of it, or at the message's end the silence's first
 * `most` samples, with every mark and break. */
static ending release(int32_t most)
{
    const int32_t count = g_held.count, n = g_held.n_actions;
    ending e = GOING_ON;
    int32_t from = 0, k;
    g_held.count = g_held.n_actions = 0;
    for (k = 0; k <= n && e == GOING_ON; ++k) {
        const int32_t to = k < n ? g_held.actions[k].at : count;
        const int32_t part = to - from > most ? most : to - from;
        send_samples(g_held.pcm + from, part);
        most -= part;
        from = to;
        if (k < n) e = act(g_held.actions[k].action);
    }
    return e;
}

static int32_t g_silence; /* a sample no louder than this is silence, at the message's volume */

static int is_silence(int16_t v) { return v <= g_silence && v >= -g_silence; }

/* Sound of the message's from the engine: what is silence at its end is held
 * back, and what is silence before the first sound is not sent at all. */
static ending send_sound(const int16_t *pcm, int32_t n, int *audible)
{
    ending e = GOING_ON;
    int32_t end = n;
    if (!*audible)
        while (n && is_silence(*pcm)) {
            ++pcm;
            --n;
            --end;
        }
    while (end && is_silence(pcm[end - 1])) --end;
    if (end) {
        *audible = 1;
        e = release(g_held.count);
        if (e != GOING_ON) return e;
        send_samples(pcm, end);
    }
    if (end < n && !hold_samples(pcm + end, n - end)) {
        e = release(g_held.count);
        if (e == GOING_ON) send_samples(pcm + end, n - end);
    }
    return e;
}

/* What the engine's mark `group` stands for */
static ending actions(const sd_utterance *u, uint32_t *next, uint32_t group, int *end_seen)
{
    while (*next < u->n_actions && u->actions[*next].group <= group) {
        const sd_action *const a = &u->actions[(*next)++];
        ending e = GOING_ON;
        if (a->kind == SD_END) {
            *end_seen = 1;
        } else if (!(g_held.count || g_held.n_actions) || !hold_action(a)) {
            e = release(g_held.count);
            if (e == GOING_ON) e = act(a);
        }
        if (e != GOING_ON) return e;
    }
    return GOING_ON;
}

static ending say(const sd_utterance *u)
{
    uint32_t next = 0;
    int end_seen = 0, started = 0, audible = 0, idle_ms = 0;

    g_most = FIRST_SAMPLES;
    g_silence = SILENCE * u->volume / 100;
    g_held.count = g_held.n_actions = 0;
    for (;;) {
        ending e = GOING_ON;
        block *b;
        int32_t from = 0, k;

        pthread_mutex_lock(&g.lock);
        while (!g.stop && !g.quit) {
            const int ms = end_seen ? 1 : QUIET_MS;
            struct timespec until;
            int r;
            if (g.first && (started || g.whole || g.queued >= samples_in(START_MS))) break;
            until = in_ms(ms);
            r = pthread_cond_timedwait(&g.changed, &g.lock, &until);
            if (!r) continue;
            idle_ms += ms;
            /* nothing came for a while: is there more to come? */
            pthread_mutex_unlock(&g.lock);
            r = engine_talking();
            pthread_mutex_lock(&g.lock);
            if (r) {
                idle_ms = 0;
                continue;
            }
            if (g.first) {
                started = 1; /* a message shorter than what is waited for */
            } else if (end_seen || idle_ms >= LOST_MS) {
                pthread_mutex_unlock(&g.lock);
                e = release(sd_settings_always()->own_pause ? g_held.count : samples_in(TAIL_MS));
                return e == GOING_ON ? ENDED : e;
            }
        }
        if (g.stop || g.quit) {
            pthread_mutex_unlock(&g.lock);
            return STOPPED;
        }
        b = g.first;
        g.first = b->next;
        if (!g.first) g.last = &g.first;
        g.queued -= b->samples;
        pthread_mutex_unlock(&g.lock);
        started = 1;
        idle_ms = 0;

        for (k = 0; k <= b->n_marks && e == GOING_ON; ++k) {
            int32_t to = k < b->n_marks ? b->marks[k].pos : b->samples;
            if (to > b->samples) to = b->samples;
            if (to > from) {
                e = send_sound(b->pcm + from, to - from, &audible);
                from = to;
            }
            if (e == GOING_ON && k < b->n_marks) e = actions(u, &next, (uint32_t)b->marks[k].value, &end_seen);
        }
        free(b);
        if (e != GOING_ON) return e;
    }
}

static void *sender(void *unused)
{
    (void)unused;
    for (;;) {
        ending e;
        sd_utterance *u;
        pthread_mutex_lock(&g.lock);
        while (!g.quit && !(g.u && g.go)) pthread_cond_wait(&g.changed, &g.lock);
        if (g.quit) {
            pthread_mutex_unlock(&g.lock);
            return NULL;
        }
        u = g.u;
        pthread_mutex_unlock(&g.lock);

        sd_send("701 BEGIN\n");
        e = say(u);

        pthread_mutex_lock(&g.lock);
        if (g.stop) e = STOPPED;
        g.dropping = 1; /* until the next message */
        queue_clear();
        pthread_mutex_unlock(&g.lock);
        /* a stop's mute is the reader's (sd_speaker_stop) */
        if (e == PAUSED) oo_tts_mute(g.channel);

        pthread_mutex_lock(&g.lock);
        queue_clear();
        g.u = NULL;
        g.go = g.stop = g.pause = 0;
        pthread_cond_broadcast(&g.changed);
        pthread_mutex_unlock(&g.lock);
        sd_utterance_free(u);
        sd_send(e == ENDED ? "702 END\n" : e == PAUSED ? "704 PAUSE\n" : "703 STOP\n");
    }
}

/* ---- the reader's thread: the server's commands ---- */

/* The engine started and a channel opened, with the settings, the voices and the
 * exceptions as their files have them now. Nobody else changes the files
 * meanwhile: the engine writes the lists of voices anew if it must. */
static const char *engine_open(void)
{
    const char *const folder = oo_linux_user_folder();
    oo_wave_format f;
    int32_t r;
    int lock;

    if (folder) oo_linux_make_folder(folder);
    lock = oo_linux_lock(folder);
    sd_files_before();
    sd_settings_load();
    r = oo_tts_open(&g.channel, METHOD_CALLBACK, on_audio);
    sd_files_after();
    oo_linux_unlock(lock);
    if (r == 8) return "There are no voices: OpenOrpheus's share/openorpheus folder is not where it looks for it";
    if (r) return "The engine did not start";
    g.open = 1;
    memset(&f, 0, sizeof f);
    if (oo_tts_get_wave_format(g.channel, &f) || !f.rate) f.rate = 22050;
    g.rate = f.rate;
    return sd_voices_load(g.channel) ? NULL : "The engine has no voices";
}

static void engine_close(void)
{
    if (!g.open) return;
    oo_tts_close(g.channel);
    oo_tts_close_down();
    g.open = 0;
}

const char *sd_speaker_open(void)
{
    pthread_condattr_t a;
    const char *failed;

    g.last = &g.first;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&g.changed, &a);
    pthread_condattr_destroy(&a);
    oo_engine_load();
    oo_output_small_buffers(FIRST_SAMPLES, HURRY_MS);
    failed = engine_open();
    if (failed) return failed;
    if (pthread_create(&g.sender, NULL, sender, NULL)) return "No thread for the sound";
    g.sending = 1;
    return NULL;
}

void sd_speaker_renew(void)
{
    const char *failed;
    int busy;
    pthread_mutex_lock(&g.lock);
    busy = g.u != NULL; /* a message is still said: at the next one */
    pthread_mutex_unlock(&g.lock);
    if (busy || (g.open && !sd_files_changed())) return;
    engine_close();
    failed = engine_open();
    if (!failed) return;
    sd_log("%s", failed);
    engine_close();
}

int sd_speaker_say(const char *data, sd_type type, const sd_settings *settings)
{
    sd_utterance *u;
    int32_t r = ERR_BUSY;
    int k;

    if (!g.open) return -1;
    if (g.next_group > 0x7F000000) g.next_group = FIRST_GROUP;
    u = sd_utterance_new(data, type, settings, g.next_group);
    if (!u) return -1;
    g.next_group = u->actions[u->n_actions - 1].group + 1;

    pthread_mutex_lock(&g.lock);
    while (g.u) pthread_cond_wait(&g.changed, &g.lock); /* the last message's end */
    queue_clear();
    g.u = u;
    g.go = g.stop = g.pause = g.dropping = g.whole = 0;
    g.had = 0;
    pthread_mutex_unlock(&g.lock);

    for (k = 0; k < BUSY_TRIES && r == ERR_BUSY; ++k)
        r = oo_tts_append(g.channel, u->n_params, u->params, u->count, u->text ? u->text : (const uint16_t *)u"");
    if (!r) {
        r = ERR_BUSY;
        for (k = 0; k < BUSY_TRIES && r == ERR_BUSY; ++k) r = oo_tts_speak_append(g.channel);
    }
    if (r) {
        sd_log("the engine refused a message (error %d)", (int)r);
        pthread_mutex_lock(&g.lock);
        g.u = NULL;
        g.dropping = 1;
        queue_clear();
        pthread_mutex_unlock(&g.lock);
        oo_tts_mute(g.channel);
        sd_utterance_free(u);
        return -1;
    }
    return 0;
}

void sd_speaker_go(void)
{
    pthread_mutex_lock(&g.lock);
    g.go = 1;
    pthread_cond_broadcast(&g.changed);
    pthread_mutex_unlock(&g.lock);
}

void sd_speaker_stop(void)
{
    pthread_mutex_lock(&g.lock);
    if (!g.u) {
        pthread_mutex_unlock(&g.lock);
        return;
    }
    g.stop = g.dropping = 1;
    pthread_cond_broadcast(&g.changed);
    pthread_mutex_unlock(&g.lock);
    oo_tts_mute(g.channel);
}

void sd_speaker_pause(void)
{
    pthread_mutex_lock(&g.lock);
    if (g.u) g.pause = 1;
    pthread_mutex_unlock(&g.lock);
}

void sd_speaker_close(void)
{
    struct timespec until;
    if (!g.sending) return;
    pthread_mutex_lock(&g.lock);
    g.quit = 1;
    pthread_cond_broadcast(&g.changed);
    pthread_mutex_unlock(&g.lock);
    /* the sender's thread asks the channel things until it ends; if it is held
     * up by a server that reads no more, there is nobody to close it for */
    clock_gettime(CLOCK_REALTIME, &until);
    ++until.tv_sec;
    if (pthread_timedjoin_np(g.sender, NULL, &until)) _exit(0);
    engine_close();
    g.sending = 0;
}
