"""Test sd_openorpheus, the Speech Dispatcher module, without Speech Dispatcher.

    python3 tests/speechd_module.py build/linux/sd_openorpheus [--wav FOLDER]

Runs the module as the server does and speaks its protocol on its pipes: the
start, the settings, the voice lists, messages with marks and breaks, stop,
pause, characters, keys, capitals, wrong input and the end. Checks every reply
and event, how soon sound and silence come, and that each message ends once.

Then what a person changes while it runs, with the module's own commands: the
settings, voices of their own and their own pronunciations, each heard in the
next message; and every language and voice. With libopenorpheus.so beside the
module, its sound is compared with the library's.

With --wav it keeps each message's sound, to listen to. The times it measures go
into a file beside the module, sd_openorpheus.times.txt.

Standard library only.
"""
import argparse
import array
import os
import queue
import re
import statistics
import subprocess
import sys
import tempfile
import threading
import time

# How many times longer than usual an answer may take. A package that is built on
# a busy computer allows more: how fast the computer happens to be must not
# decide whether it can be installed.
SLOW = float(os.environ.get('OPENORPHEUS_SLOW', '1'))
import wave

FAILED = []
TIMES = []

# One sentence in each language, by the tag its voices are listed with
SENTENCES = {
    'en-US': 'Good morning, how are you today?',
    'el-GR': 'Καλημέρα, τι κάνετε σήμερα;',
    'nl-NL': 'Goedemorgen, hoe gaat het vandaag met u?',
    'fr-FR': 'Bonjour, comment allez-vous aujourd’hui ?',
    'es-ES': 'Buenos días, ¿cómo está usted hoy?',
    'hu-HU': 'Jó reggelt, hogy van ma?',
    'hr-HR': 'Dobro jutro, kako ste danas?',
    'it-IT': 'Buongiorno, come sta oggi?',
    'ro-RO': 'Bună dimineața, ce mai faceți astăzi?',
    'cs-CZ': 'Dobré ráno, jak se dnes máte?',
    'en-GB': 'Good morning, how are you today?',
    'da-DK': 'Godmorgen, hvordan har du det i dag?',
    'sv-SE': 'God morgon, hur mår du i dag?',
    'nb-NO': 'God morgen, hvordan har du det i dag?',
    'pl-PL': 'Dzień dobry, jak się pan dzisiaj miewa?',
    'de-DE': 'Guten Morgen, wie geht es Ihnen heute?',
    'es-419': 'Buenos días, ¿cómo están ustedes hoy?',
    'pt-BR': 'Bom dia, como você está hoje?',
    'ms-MY': 'Selamat pagi, apa khabar hari ini?',
    'zh-CN': '早上好，你今天好吗？',
    'hi-IN': 'सुप्रभात, आज आप कैसे हैं?',
    'pt-PT': 'Bom dia, como está hoje?',
    'fi-FI': 'Hyvää huomenta, mitä teille kuuluu tänään?',
    'lt-LT': 'Labas rytas, kaip jums šiandien sekasi?',
    'cy-GB': 'Bore da, sut ydych chi heddiw?',
    'zh-HK': '早晨，你今日好嗎？',
}

# The library's sound for a text with a voice, on the standard output
LIBRARY = '''
import ctypes, os, sys, time
from ctypes import c_int32, c_uint32, c_uint16, c_int16, POINTER, byref
lib = ctypes.CDLL(sys.argv[1])
class Lang(ctypes.Structure):
    _fields_ = [('id', c_int32), ('name', c_uint16 * 64), ('ver', c_uint16 * 4)]
class Voice(ctypes.Structure):
    _fields_ = [('name', c_uint16 * 64), ('pitch', c_int32), ('scale', c_int32), ('gender', c_int16), ('age', c_int16),
                ('flags', c_uint32), ('uid', c_uint32)]
class Param(ctypes.Structure):
    _fields_ = [('text', c_uint32), ('phon', c_uint32), ('kind', c_int32), ('value', c_int32)]
sound = bytearray()
@ctypes.CFUNCTYPE(c_uint32, c_uint32, POINTER(c_int16), c_uint32, ctypes.c_void_p, c_uint32)
def audio(channel, pcm, n, marks, n_marks):
    sound.extend(ctypes.string_at(pcm, 2 * n))
    return 0
channel, n = c_uint32(), c_int32()
langs, voices = POINTER(Lang)(), POINTER(Voice)()
assert lib.TTSOpen(byref(channel), 1, audio) == 0
assert lib.TTSGetLangs(byref(n), byref(langs)) == 0
language = [langs[k].id for k in range(n.value)].index(1)
assert lib.TTSGetVoices(channel, 1, byref(n), byref(voices)) == 0
voice = [''.join(map(chr, voices[k].name)).split(chr(0))[0] for k in range(n.value)].index(sys.argv[2])
text = sys.argv[3].encode('utf-16-le')
params = (Param * 2)((0, 0, 12, language), (0, 0, 7, voice))
assert lib.TTSSpeak(channel, 2, params, len(text) // 2, (c_uint16 * (len(text) // 2)).from_buffer_copy(text)) == 0
status = (c_int32 * 2)(1, 0)
end = time.monotonic() + 30
while status[0] and time.monotonic() < end:
    time.sleep(0.01)
    assert lib.TTSReadStatus(channel, status) == 0
assert lib.TTSClose(channel) == 0
assert lib.TTSCloseDown() == 0
os.fstat(0)  # the program's own files are still open
sys.stdout.buffer.write(bytes(sound))
'''


def check(what, ok, detail=''):
    print(f"{'pass' if ok else 'FAIL'}  {what}" + (f": {detail}" if detail else ''))
    if not ok:
        FAILED.append(what)


class Module:
    def __init__(self, path, env=None):
        self.p = subprocess.Popen([path, 'openorpheus.conf'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, env=env)
        self.q = queue.Queue()
        self.errors = []
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=lambda: self.errors.extend(self.p.stderr), daemon=True).start()

    def _read(self):
        """Each reply or event whole: lines `NNN-...` up to one `NNN ...`."""
        lines = []
        while True:
            line = self.p.stdout.readline()
            if not line:
                self.q.put((time.monotonic(), None))
                return
            if line.startswith(b'705-AUDIO\0'):
                line = line[:-1]  # the sound is escaped, so it has no line's end of its own
                lines.append(line)
                continue
            lines.append(line.rstrip(b'\n'))
            if line[3:4] == b' ':
                self.q.put((time.monotonic(), lines))
                lines = []

    def send(self, s):
        self.p.stdin.write(s if isinstance(s, bytes) else s.encode())
        self.p.stdin.flush()

    def get(self, timeout=10):
        return self.q.get(timeout=timeout)

    def reply(self, timeout=10):
        got = self.get(timeout)[1]
        return got[-1].decode() if got else None

    def ask(self, command, data=None):
        """A command, and with `data` its lines after the first reply."""
        self.send(command + '\n')
        if data is None:
            return self.reply()
        first = self.reply()
        self.send(data + '\n.\n')
        return first, self.reply()

    def set(self, **kv):
        base = dict(pitch=0, pitch_range=0, rate=0, volume=100, punctuation_mode='none', spelling_mode='off',
                    cap_let_recogn='none', voice='male1', language='en-US', synthesis_voice='NULL')
        base.update(kv)
        return self.ask('SET', '\n'.join(f'{k}={v}' for k, v in base.items()))

    def events(self, timeout=20, on_event=None):
        """A message's events up to its end: [(time, name, detail)] and its sound."""
        out, pcm, rate = [], array.array('h'), 0
        while True:
            t, lines = self.get(timeout)
            if lines is None:
                out.append((t, 'GONE', ''))
                return out, pcm, rate
            code = lines[-1][:3].decode()
            if code == '705':
                fields = dict(x[4:].split(b'=', 1) for x in lines[:-2])
                raw = lines[-2][len(b'705-AUDIO\0'):]
                data, k = bytearray(), 0
                parts = raw.split(b'\x7d')
                data += parts[0]
                for part in parts[1:]:
                    data.append(part[0] ^ 0x20)
                    data += part[1:]
                n = int(fields[b'num_samples'])
                self.channels = int(fields[b'num_channels'])
                if len(data) != 2 * n * self.channels or fields[b'bits'] != b'16' or self.channels not in (1, 2):
                    out.append((t, 'BAD AUDIO', f'{len(data)} bytes for {n} samples'))
                rate = int(fields[b'sample_rate'])
                pcm.frombytes(bytes(data))
                out.append((t, 'audio', n))
            else:
                name = {'700': 'mark', '701': 'begin', '702': 'end', '703': 'stop', '704': 'pause'}.get(code, code)
                out.append((t, name, lines[0][4:].decode() if len(lines) > 1 else ''))
                if on_event:
                    on_event(out[-1])
                if name in ('end', 'stop', 'pause'):
                    return out, pcm, rate


def names(events):
    return [e[1] + (':' + e[2] if e[1] == 'mark' else '') for e in events if e[1] != 'audio']


def measured(what, ms):
    """Times of one kind, in milliseconds, for the file and the screen."""
    line = f'{what}: {statistics.median(ms):.1f} ms, at most {max(ms):.1f} ms, of {len(ms)}'
    TIMES.append(line)
    print('time  ' + line)
    return max(ms) / SLOW


def difference(a, b):
    """How different two sounds are: 0 the same, about 1 nothing in common."""
    n = min(len(a), len(b))
    if not n:
        return 0 if len(a) == len(b) else 1
    apart = sum((x - y) ** 2 for x, y in zip(a, b)) + sum(x * x for x in a[n:]) + sum(x * x for x in b[n:])
    return apart / max(1, sum(x * x for x in a) + sum(x * x for x in b))


def trailing_silence(pcm):
    n = 0
    while n < len(pcm) and abs(pcm[-1 - n]) <= 2:
        n += 1
    return n


def run(module, env, *words):
    """One of the module's commands: its exit code, what it says and its errors."""
    p = subprocess.run([module, *words], env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=60)
    return p.returncode, p.stdout.decode(), p.stderr.decode()


def expect(module, env, words, code, out='', err=''):
    """A command run, with its exit code and a part of what it says and of its errors; an error is on one side alone."""
    c, o, e = run(module, env, *words)
    ok = c == code and out in o and err in e and bool(o) == (code == 0) and bool(e) == (code != 0)
    ok = ok and not any(ch in o + e for ch in '\t|│─')
    check(' '.join(words) or 'no words', ok, f'exit {c}: {(o + e).strip()}')
    return o


def test_library(module, env, sound):
    """The module's sound is the library's, sample for sample, but for silence at its ends."""
    library = os.path.join(os.path.dirname(os.path.abspath(module)), 'libopenorpheus.so')
    if not os.path.exists(library):
        print('skip  the library is not beside the module')
        return
    # soft sounds at the ends too, at full volume and a tenth of it: only silence is cut
    texts = [('Hello. This is a test, with a second part.', 100)] + [
        (text, volume) for text in ('Fish.', 'He.', 'Thin.', 'Half.', 'Cat.', 'This.') for volume in (100, 10)]
    with tempfile.TemporaryDirectory() as folder:
        for voice in ('Brad', 'Lucy', 'Brad Compact'):
            for text, volume in texts:
                p = subprocess.run([sys.executable, '-c', LIBRARY, library, voice, text], capture_output=True, timeout=60,
                                   env=dict(env, XDG_CONFIG_HOME=folder))
                theirs = array.array('h', [int(v * volume / 100) for v in array.array('h', p.stdout)])
                cut = 2 * volume // 100
                start = next((k for k, v in enumerate(theirs) if abs(v) > cut), 0)
                m = Module(module, dict(env, XDG_CONFIG_HOME=folder))  # a new one: its random numbers start as theirs
                m.ask('INIT')
                m.set(synthesis_voice=voice, volume=2 * volume - 100)
                m.ask('SPEAK', f'<speak>{text}</speak>')
                ours = m.events()[1]
                m.ask('QUIT')
                rest = theirs[start + len(ours):]
                check(f"{voice}'s sound is the library's: {text} at {volume} %", len(ours) > 2205 and
                      ours == theirs[start:start + len(ours)] and max(map(abs, rest), default=0) <= cut,
                      f'{len(ours)} samples of {len(theirs)}, {start} and {len(rest)} of silence left out '
                      + p.stderr.decode()[-300:])


def test_languages(all_voices, voices, say):
    """A sentence in each language in that language, and every voice."""
    check('a sentence for each language', {v[1] for v in all_voices} == set(SENTENCES), f'{len(SENTENCES)} languages')
    first = []
    for tag, text in SENTENCES.items():
        message = f'<speak>{text}</speak>'
        r, ev, pcm, rate, t = say(message, language=tag)
        first.append(1000 * (next((e[0] for e in ev if e[1] == 'audio'), t + 9) - t))
        listed = voices(tag)[0]
        ok = names(ev) == ['begin', 'end'] and 0.7 * rate < len(pcm) < 6 * rate and max(map(abs, pcm)) > 3000
        # an English voice has other sounds for it, or none for its letters
        english = say(message, language='en-US')[2]
        apart = difference(pcm, english)
        check(f'{tag}', ok and bool(listed) and (tag == 'en-US' or (apart > 0.3 and len(english) != len(pcm))),
              f'{len(pcm) / max(rate, 1):.1f} s, {len(listed)} voices, {apart:.2f} from US English, {first[-1]:.0f} ms')
    measured('first sound in a language just chosen', first)
    first, silent = [], []
    for name, tag, variant in all_voices:
        r, ev, pcm, rate, t = say('<speak>1</speak>', language=tag, synthesis_voice=name)
        first.append(1000 * (next((e[0] for e in ev if e[1] == 'audio'), t + 9) - t))
        if names(ev) != ['begin', 'end'] or len(pcm) < rate // 20 or max(map(abs, pcm)) < 1000:
            silent.append(f'{name} in {tag}')
    check('every voice speaks', not silent, f'{len(all_voices)} voices' + ''.join(', not ' + s for s in silent))
    measured('first sound of a voice just chosen', first)


def test_ssml(sound):
    """What a program changes inside a message."""
    text = 'One two three.'
    plain = sound(text)
    for change in ("prosody rate='200%'", "prosody pitch='+50%'", "prosody pitch='x-low'", "prosody volume='50'",
                   "prosody range='x-low'", "voice name='Lucy'"):
        got = sound(f"<{change}>{text}</{change.split()[0]}>")
        check(f'<{change}>', difference(plain, got) > 0.2, f'{difference(plain, got):.3f} apart')
    check('  as before after it', sound(text) == plain)


def test_times(m, say, long_text):
    """How soon a message is heard, ends and stops, and what is sent of silence."""
    sizes, tails, sets, late = [], [], [], []
    for kind, voice in (('recorded', 'Brad'), ('compact', 'Brad Compact'), ('synthetic', 'Synthetic Dave')):
        first = []
        for k in range(24):
            t = time.monotonic()
            m.set(synthesis_voice=voice)
            sets.append(1000 * (time.monotonic() - t))
            t = time.monotonic()
            m.ask('SPEAK', f"<speak>{('Button', 'Link', 'Please', 'Check box')[k % 4]} {k}.</speak>")
            ev, pcm, rate = m.events()
            sent = [e for e in ev if e[1] == 'audio']
            first.append(1000 * (sent[0][0] - t))
            sizes.append(sent[0][2])
            tails.append(1000 * trailing_silence(pcm) / rate)
            heard = 0
            for at, _, n in sent:  # each piece comes before the ones before it have been heard
                late.append(1000 * (at - sent[0][0] - heard / rate))
                heard += n
        check(f'the first sound of a {kind} voice is soon', measured(f'first sound of a message, a {kind} voice', first) < 60)
    check('the first event is small', max(sizes) <= 256, f'at most {max(sizes)} samples')
    check('little silence after the last sound', max(tails) <= 50, f'at most {max(tails):.0f} ms')
    check('the sound comes faster than it is heard', max(late) < 20 * SLOW, f'at most {max(late):.0f} ms late')
    check('SET takes no time', measured('SET with nothing changed', sets) < 20)
    stops = []
    for k in range(30):
        m.set(synthesis_voice='Brad' if k % 2 else 'NULL')
        m.ask('SPEAK', long_text)
        time.sleep(0.011 * k)
        t = time.monotonic()
        m.send('STOP\n')
        stops.append(1000 * (m.events()[0][-1][0] - t))
    check('a stop is at once', measured('STOP to its answer', stops) < 50)
    again = []
    for k in range(20):  # a key held down: each message stops the one before it
        m.set()
        m.ask('SPEAK', long_text)
        time.sleep(0.03)
        t = time.monotonic()
        m.send('STOP\n')
        m.events()
        m.set()
        m.ask('SPEAK', f'<speak>Item {k}.</speak>')
        ev = m.events()[0]
        again.append(1000 * (next(e[0] for e in ev if e[1] == 'audio') - t))
    check('the next message is soon after a stop', measured('STOP to the first sound of the next message', again) < 150)


def test_settings(module, env, home, everybody, m, say, sound):
    own = os.path.join(home, 'openorpheus', 'settings.conf')
    check('no settings file until something is set', not os.path.exists(own))
    c, out, err = run(module, env, '--options')
    check('--options', c == 0 and not err and out.splitlines() == [
        'SampleRate\twords\t0\t4\t3\t8000,11025,16000,22050,44100', 'SoundEffectsVolume\tnumber\t0\t100\t40\t',
        'ExactSynthesis\twords\t0\t1\t0\tno,yes', 'WordPause\tnumber\t0\t1000\t0\t',
        'PhrasePause\tnumber\t0\t2000\t250\t', 'BassLift\tnumber\t-100\t100\t0\t',
        'HighLift\tnumber\t-100\t100\t0\t', 'Balance\tnumber\t-100\t100\t0\t',
        'SkimReadingLevel\tnumber\t0\t8\t0\t',
        'Spelling\twords\t0\t6\t0\tnothing,digits,blanks,signs,stops,punctuation,everything',
        'Anomalies\twords\t0\t1\t1\tno,yes', 'Exceptions\twords\t0\t1\t1\tno,yes'], repr(out))
    text = 'Hello there, this is a test.'
    before, again = sound(text), sound(text)
    noise = difference(before, again)
    print(f'      the same message twice is {noise:.4f} apart')
    changes = []

    def change(*words, code=0, out='', err=''):
        expect(module, env, ('--settings',) + words, code, out, err)
        t = time.monotonic()
        r = m.set(synthesis_voice='Brad')
        changes.append(1000 * (time.monotonic() - t))
        if r != ('203 OK RECEIVING SETTINGS', '203 OK SETTINGS RECEIVED'):
            check('SET after a change', False, str(r))

    out = expect(module, env, ('--settings',), 0, 'SampleRate is 22050.')
    check('  a line for each setting', len(out.splitlines()) == 12, f'{len(out.splitlines())} lines')
    expect(module, env, ('--settings', '--help'), 0, 'openorpheus-settings SETTING VALUE')
    for value in ('8000', '11025', '16000', '44100', '22050'):
        change('SampleRate', value, out=f'SampleRate is {value}.')
        r, ev, pcm, rate, t = say(f'<speak>{text}</speak>', synthesis_voice='Brad')
        seconds, usual = len(pcm) / max(rate, 1), len(before) / 22050
        check(f'  {value} is heard', rate == int(value) and abs(seconds - usual) < 0.05,
              f'{rate} Hz, {seconds:.2f} s, usually {usual:.2f} s')

    def beep():
        with_it, without = (say('B', 'CHAR', cap_let_recogn=c, synthesis_voice='Brad')[2] for c in ('icon', 'none'))
        return max(map(abs, with_it[:len(with_it) - len(without)]), default=0)
    peaks = []
    for value in ('0', '20', '40', '100'):
        change('SoundEffectsVolume', value, out=f'SoundEffectsVolume is {value}.')
        peaks.append(beep())
    check('  each is heard', peaks[0] < peaks[1] < peaks[2] < peaks[3], f'the beep at its loudest: {peaks}')
    change('ExactSynthesis', 'yes', out='ExactSynthesis is yes.')
    exact = sound(text)
    check('  it is heard', difference(before, exact) > 2 * noise + 0.02, f'{difference(before, exact):.3f} apart')
    change('SampleRate', '44100', code=2, err='only while ExactSynthesis is no')
    change('ExactSynthesis', 'default', out='ExactSynthesis is no.')
    change('SampleRate', '44100')
    change('ExactSynthesis', 'yes', code=2, err='only while SampleRate is 22050 or less')

    # everybody's file, and the person's own before it
    change('--reset', out='what it was at first')
    after = sound(text)
    check('  the sound is what it was', len(after) == len(before) and difference(before, after) <= 1.5 * noise + 0.001,
          f'{difference(before, after):.4f} apart')
    check('  and so is the beep', abs(beep() - peaks[2]) < 200)
    change('--system', 'SampleRate', '16000', out='SampleRate is 16000.')
    check('  it is in the folder for everybody', 'Sample Rate = 16000' in open(os.path.join(everybody, 'settings.conf')).read())
    check('  it is heard', say('<speak>One.</speak>')[3] == 16000)
    change('SampleRate', '11025')
    check('  your own is heard before it', say('<speak>One.</speak>')[3] == 11025)
    change('--system', 'SampleRate', '8000', out='Your own settings have 11025')
    change('--reset', out='for everybody on this computer')
    check('  without your own, everybody\'s is heard', say('<speak>One.</speak>')[3] == 8000)
    change('--system', '--reset', out='what it was at first')
    check('  the first one again', say('<speak>One.</speak>')[3] == 22050)

    # by hand, as before there was a command
    with open(own, 'w') as f:
        f.write('# mine\nSample Rate = 44100\nSomething = 1\n')
    m.set()
    check('a file written by hand is heard', say('<speak>One.</speak>')[3] == 44100)
    change('Sample Rate', '22050', out='SampleRate is 22050.')
    check('  its other lines stay', open(own).read() == '# mine\nSomething = 1\nSample Rate = 22050\n', repr(open(own).read()))
    change('samplerate', '96000', code=2, err='SampleRate can be 8000, 11025, 16000, 22050 or 44100.')
    change('SoundEffectsVolume', '101', code=2, err='SoundEffectsVolume can be a number from 0 to 100.')
    change('ExactSynthesis', 'maybe', code=2, err='ExactSynthesis can be no or yes.')
    change('Speed', code=2, err='There is no setting called Speed.')
    change('--reset')

    # what goes with each message: each value heard, and gone again with the default
    text = 'Dr. Smith paid $12.50 for 3 books, twice: that was a good price for the old man (see page 45).'
    before = sound(text)
    for name, values in (('WordPause', ('100', '1000')), ('PhrasePause', ('0', '1000', '2000')),
                         ('BassLift', ('-100', '50', '100')), ('HighLift', ('-100', '50', '100')),
                         ('SkimReadingLevel', ('1', '4', '8')), ('Anomalies', ('no',)),
                         ('Spelling', ('digits', 'blanks', 'signs', 'stops', 'punctuation', 'everything'))):
        sounds = {'default': before}
        for value in values:
            change(name, value, out=f'{name} is {value}.')
            got = sound(text)
            same = [v for v, s in sounds.items() if difference(s, got) < 0.0005]
            check(f'  {name} {value} is heard', not same, f'{len(got) / 22050:.2f} s, ' + (
                f'the same as {same}' if same else f"{difference(before, got):.4f} apart"))
            sounds[value] = got
        change(name, 'default')
        check(f'  {name} is as before', sound(text) == before)
    rule = ('--exceptions', 'en-US', '--add', 'books', 'apples')
    expect(module, env, rule, 0)
    said = sound(text)
    change('Exceptions', 'no', out='Exceptions is no.')
    check('  Exceptions no leaves them out', said != before and sound(text) == before)
    change('Exceptions', 'default')
    expect(module, env, ('--exceptions', 'en-US', '--remove', 'books'), 0)
    for value, left, right in (('50', 50, 100), ('-100', 100, 0)):
        change('Balance', value, out=f'Balance is {value}.')
        got = sound(text)
        check(f'  Balance {value} is heard', m.channels == 2 and
              list(got[::2]) == [int(v * left / 100) for v in before] and
              list(got[1::2]) == [int(v * right / 100) for v in before], f'{m.channels} channels, {len(got) // 2} samples')
    change('Balance', 'default')
    check('  one channel again', sound(text) == before and m.channels == 1)
    change('PhrasePause', '1000')
    got = sound('One.')
    check('  the pause is there after a message too', 900 <= 1000 * trailing_silence(got) / 22050 <= 1300,
          f'{1000 * trailing_silence(got) / 22050:.0f} ms')
    change('PhrasePause', '2001', code=2, err='PhrasePause can be a number from 0 to 2000.')
    change('BassLift', '-101', code=2, err='BassLift can be a number from -100 to 100.')
    change('Spelling', 'letters', code=2, err='Spelling can be nothing, digits,')
    change('--reset')
    # five languages' rules know no words to leave out, as the command says
    sentences = dict(SENTENCES)
    sentences.update({'it-IT': 'Il libro degli amici è con lei nello studio.', 'fi-FI': 'Jos me olemme kotona, hän on siis yksin.',
                      'pt-BR': 'O menino me diz que os livros estão à venda.', 'pt-PT': 'O menino me diz que os livros estão à venda.'})
    whole = {tag: len(sound(s, language=tag, synthesis_voice='NULL')) for tag, s in sentences.items()}
    change('SkimReadingLevel', '8', out='The rules of Greek, Croatian, Danish, Polish and Mandarin know no such words')
    part = {tag: len(sound(s, language=tag, synthesis_voice='NULL')) for tag, s in sentences.items()}
    change('--reset')
    # a synthetic voice's length varies by some samples from one time to the next
    unread = [tag for tag in sentences if part[tag] > 0.98 * whole[tag]]
    check('  SkimReadingLevel is heard but in five languages', sorted(unread) == ['da-DK', 'el-GR', 'hr-HR', 'pl-PL', 'zh-CN'],
          f'not in {unread}; ' + ', '.join(f'{tag} {part[tag] / whole[tag]:.2f}' for tag in sentences))
    os.unlink(own)
    m.set()
    measured('SET after a change, with the engine started again', changes)


def test_voices(module, env, voices, sound, say):
    text = 'Hello there, this is a test.'
    noise = difference(sound(text), sound(text))

    def command(*words, code=0, out='', err=''):
        return expect(module, env, ('--voices',) + words, code, out, err)

    def like(a, b):
        return len(a) == len(b) and difference(a, b) <= 1.5 * noise + 0.001

    def heard(what, a, b):
        check(f'  {what} is heard', difference(a, b) > 2 * noise + 0.02, f'{difference(a, b):.3f} apart, {noise:.4f} usually')

    listed = voices('en-US')[0]
    command(out='You have no voices of your own yet.')
    command('--help', out='openorpheus-voices --new')
    out = command('en-US')
    check('  the voices the server is told', sorted(out.splitlines()) == sorted(v[0] for v in listed))
    brad = sound(text)
    command('--new', 'en-US', 'Brad', 'My', 'voice', out='My voice is a voice of your own in en-US, US English.')
    check('  it is in LIST VOICES', [v for v in voices('en-US')[0] if v not in listed] == [['My voice', 'en-US', 'none']],
          str([v for v in voices('en-US')[0] if v not in listed]))
    copy = sound(text, synthesis_voice='My voice')
    check('  it speaks as Brad does', like(copy, brad), f'{difference(copy, brad):.4f} apart')
    check('  the voice for US English is still the same',
          difference(sound(text, synthesis_voice='NULL'), sound(text, synthesis_voice='My voice')) > 0.3)
    command('--new', 'en-US', 'Brad', 'my voice', code=2, err='There is a voice called My voice')
    command('en-US', 'My voice', 'HeadSize', '20', code=2, err='only with the methods analysis and rule')
    for name, value, back in (('Pitch', '180', 'default'), ('Intonation', '0', 'default'), ('Method', 'rule', 'units'),
                              ('Method', 'analysis', None)):
        command('en-US', 'My voice', name, value, out=f'{name} is {value}.')
        heard(f'{name} {value}', copy, sound(text, synthesis_voice='My voice'))
        if back:
            command('en-US', 'My voice', name, back)
    copy = sound(text, synthesis_voice='My voice')
    noise = max(noise, difference(copy, sound(text, synthesis_voice='My voice')))
    for name, value in (('HeadSize', '30'), ('HeadSize', '-30'), ('Voicing', '20')):
        command('en-US', 'My voice', name, value, out=f'{name} is {value}.')
        heard(f'{name} {value}', copy, sound(text, synthesis_voice='My voice'))
        command('en-US', 'My voice', name, 'default')
    noise = difference(brad, sound(text))
    command('en-US', 'My voice', 'Method', 'default', out='Method is units.')
    command('en-US', 'My voice', 'BasedOn', 'Lucy', out='BasedOn is Lucy.')
    check('  it speaks as Lucy does', like(sound(text, synthesis_voice='My voice'), sound(text, synthesis_voice='Lucy')))
    command('en-US', 'My voice', 'Name', 'Renée 2', out='Renée 2 is a voice of your own')
    check('  the new name is in LIST VOICES, and the old one is not',
          {v[0] for v in voices('en-US')[0]} - {v[0] for v in listed} == {'Renée 2'})
    renamed = sound(text, synthesis_voice='Renée 2')
    command('en-US', 'Renée 2', 'Pitch', '300', out='Pitch is 300.')
    renamed = sound(text, synthesis_voice='Renée 2')

    # its gender and age are for the kinds of voice a program asks for
    for name, value, kind in (('Gender', 'female', 'female2'), ('Gender', 'male', 'male2'), ('Age', 'child', 'child_male')):
        command('en-US', 'Renée 2', name, value, out=f'{name} is {value}.')
        got = sound(text, synthesis_voice='NULL', voice=kind)
        check(f'  a program that asks for {kind} gets it', like(got, renamed), f'{difference(got, renamed):.4f} apart')
    command('en-US', 'Renée 2', 'Gender', 'other', code=2, err='Gender can be neutral, female or male.')
    command('en-US', 'Renée 2', 'Pitch', '20', code=2, err='Pitch can be a number from 50 to 500.')
    command('en-US', 'Renée 2', 'Speed', '20', code=2, err='no setting')
    command('en-US', 'Renée 2', 'BasedOn', 'Carol', code=2, err='BasedOn can be an installed voice of en-US')
    command(out='Renée 2, your own, based on Lucy, in en-US, US English')

    # an installed voice changed, and as it was
    command('en-US', 'Brad', 'Pitch', '200', out='Pitch is 200.')
    heard("Brad's pitch", brad, sound(text))
    command('en-US', 'Brad', 'Pitch', 'default')
    check('  Brad is as before', like(sound(text), brad), f'{difference(sound(text), brad):.4f} apart')
    command('en-US', 'Brad', 'Name', 'Bradley', code=2, err='is an installed voice')
    command('--delete', 'en-US', 'Brad', code=2, err='cannot be deleted')
    command('--new', 'de-DE', 'Nobody', code=2, err='There is no voice called Nobody in de-DE, German.')
    command('--new', 'ja', 'Brad', code=2, err='There is no language called ja.')
    command('--new', 'en-GB', 'Alan', out='Voice 001 is a voice of your own in en-GB, UK English.')
    check('  it speaks', len(sound(text, language='en-GB', synthesis_voice='Voice 001')) > 22050)
    command('--delete', 'en-GB', 'Voice', '001', out='Voice 001 is deleted.')
    command('--delete', 'en-US', 'Renée 2', out='Renée 2 is deleted.')
    check('  the voices are the installed ones again', voices('en-US')[0] == listed)
    check('  a program that still asks for it is answered', len(sound(text, synthesis_voice='Renée 2')) > 11025)


def test_exceptions(module, env, home, sound):
    lexicon = os.path.join(home, 'openorpheus', 'Lexicon', '00001.exc')

    def command(*words, code=0, out='', err=''):
        return expect(module, env, ('--exceptions',) + words, code, out, err)
    noise = difference(sound('banana'), sound('banana'))

    def like(a, b):
        return abs(len(a) - len(b)) <= 0.02 * len(b) and difference(a, b) <= 1.5 * noise + 0.02
    words = ('zor', 'zorkle', 'glizor', 'glizorkle')
    before = {w: sound(w) for w in words}
    command(out='You have no pronunciations of your own yet.')
    command('--help', out='openorpheus-exceptions LANGUAGE --add')
    command('en-US', out='has no pronunciations of your own')
    for place, said, changed in (('whole', 'as a whole word', 1), ('beginning', "at a word's beginning", 2),
                                 ('end', "at a word's end", 2), ('anywhere', 'anywhere in a word', 4)):
        command('en-US', '--add', 'zor', 'banana', place, out=f'ZOR, {said}, is said banana')
        now = {w: sound(w) for w in words}
        got = {w for w in words if not like(now[w], before[w])}
        expected = {'whole': {'zor'}, 'beginning': {'zor', 'zorkle'}, 'end': {'zor', 'glizor'}, 'anywhere': set(words)}[place]
        check(f'  it is heard {said}', got == expected, f'{sorted(got)} changed')
        check('  as what it is said', like(now['zor'], sound('banana')), f"{difference(now['zor'], sound('banana')):.3f} apart")
        command('en-US', '--remove', 'zor', out=f'The pronunciation of ZOR {said} is removed.')
    check('no rules, no file', not os.path.exists(lexicon))
    check('  and the sound is what it was', all(like(sound(w), before[w]) for w in words))

    # phonemes
    out = command('en-US', '--phonemes', out='_AE, BAG')
    check('  one a line', len(out.splitlines()) >= 70, f'{len(out.splitlines())} lines')
    hello = command('en-US', '--phonemes', 'hello').strip()
    check('  a word in phonemes', re.fullmatch(r'(_[^_\s]+)+', hello) is not None, hello)
    command('en-US', '--add', 'zor', hello, out=f'is said {hello}')
    got = sound('zor')
    check('  phonemes are heard', not like(got, before['zor']) and abs(len(got) - len(sound('hello'))) < 0.15 * len(got),
          f"{difference(got, sound('hello')):.3f} from hello")
    command('en-US', '--add', 'zor', 'banana', code=2, err='has a pronunciation already')
    command('en-US', '--phonemes', 'photographer', out='_')
    was = sound('photographer')
    command('en-US', '--add', 'ographer', '_AA_G_R_A_F_ER', 'end', out="OGRAPHER, at a word's end, is said _AA_G_R_A_F_ER")
    check('  a part of a word in phonemes', difference(sound('photographer'), was) > 0.1)
    command('en-US', '--remove', 'ographer')
    command('en-US', '--add', 'zor', 'apple', 'anywhere')
    command('en-US', '--remove', 'zor', code=2, err='ZOR has 2 pronunciations.')
    command('en-US', '--add', 'glizor', '_CB', out='_CB is no phoneme of US English')
    for tag in SENTENCES:
        c, o, e = run(module, env, '--exceptions', tag, '--phonemes')
        lines = [x for x in o.splitlines() if x.startswith('_')]
        if c or e or len(lines) < 40:
            check(f'the phonemes of {tag}', False, f'exit {c}, {len(lines)} {e}')

    # its text form, out and in again
    listed = command('en-US', out='ZOR, anywhere in a word, is said apple')
    check('  a line each', len(listed.splitlines()) == 3, listed)
    text = os.path.join(home, 'rules.txt')
    command('en-US', '--export', text, out='3 pronunciations are written')
    kept = open(text, 'rb').read()
    check('  as the editor writes them', kept == f'GLIZOR\t_CB\tW\r\nZOR\tapple\tA\r\nZOR\t{hello}\tW\r\n'.encode(), repr(kept))
    command('en-US', '--export', text, code=2, err='There is a file called')
    for words_ in (('glizor',), ('zor', 'A'), ('zor', 'whole word')):
        command('en-US', '--remove', *words_)
    command('en-US', '--export', os.path.join(home, 'none.txt'), code=1, err='no pronunciations of yours to export')
    command('en-US', '--import', text, out='3 pronunciations are imported.')
    check('  the same list', command('en-US') == listed)
    with open(text, 'wb') as f:
        f.write(b'zor\tbanana\tW\r\ncaf\\00e9\tcoffee\tB\r\nnot a rule\r\nx\\zz\ty\tA\r\n\tq\tW\r\nglizor\tbanana\tQ\r\n')
    out = command('en-US', '--import', text, out='3 pronunciations are imported.\n2 of them took the place')
    check('  what is wrong is left out, and said', [x.split(' is left')[0] for x in out.splitlines()[:3]] ==
          ['Line 3', 'Line 4', 'Line 5'], out)
    check('  it is heard', like(sound('zor'), sound('banana')) and like(sound('glizor'), sound('banana')))
    with open(text, 'wb') as f:
        f.write('\ufeffcrème\tsoup\tW\n'.encode())
    command('en-US', '--import', text, out='1 pronunciation is imported.')
    command('en-US', '--import', os.path.join(home, 'none.txt'), code=1, err='could not be read')

    command('en-US', '--add', '', 'x', code=2, err='TEXT cannot be empty')
    command('en-US', '--add', 'x' * 60, 'x', code=2, err='59 characters at most')
    command('en-US', '--add', 'x', 'y' * 250, code=2, err='249 characters at most')
    command('en-US', '--add', '早', 'x', code=2, err="the character 早 is none of US English's")
    command('en-US', '--add', 'x', 'y', 'middle', code=2, err='WHERE can be whole, beginning, end or anywhere')
    command('en-US', '--add', 'x', code=2, err='--add needs a text and what is said for it')
    command('en-US', '--remove', 'x', code=2, err='There is no pronunciation of yours for X')
    command('en-US', '--fly', code=2, err='not --fly')
    command('--add', 'x', 'y', code=2, err='First comes the language')
    command('tlh', '--add', 'x', 'y', code=2, err='There is no language called tlh.')

    # another language's, in its own letters, and a file that is damaged
    was = sound('Γεια', language='el-GR', synthesis_voice='NULL')
    command('el-GR', '--add', 'γεια', 'καλημέρα')
    check('  it is heard', len(sound('Γεια', language='el-GR', synthesis_voice='NULL')) > 1.2 * len(was))
    out = command(out='el-GR, Greek, has 1 of your own.')
    check('  each language with some', out.startswith('en-US, US English, has 5 of your own.'), out)
    with open(lexicon, 'r+b') as f:
        f.write(b'damaged')
    c, o, e = run(module, env, '--exceptions', 'en-US', '--add', 'x', 'y')
    check('a damaged file is left alone', c == 1 and 'is damaged' in e and open(lexicon, 'rb').read(7) == b'damaged', e.strip())
    check('  and the voice still speaks', len(sound('zor')) > 2205)
    os.unlink(lexicon)
    command('el-GR', '--remove', 'ΓΕΙΑ')


def test_commands(module, env):
    expect(module, env, ('--help',), 0, 'openorpheus-settings --help')
    nowhere = {k: v for k, v in env.items() if k not in ('XDG_CONFIG_HOME', 'HOME')}
    c, o, e = run(module, nowhere, '--settings', 'SampleRate', '8000')
    check('no folder to write to', c == 1 and 'could not be written' in e or 'There is no folder' in e, f'exit {c}: {e.strip()}')
    with open('/dev/full', 'w') as full:
        c = subprocess.run([module, '--options'], env=env, stdout=full, stdin=subprocess.DEVNULL).returncode
    check('a full disk is no success', c == 1, f'exit {c}')
    # two at once: neither's change is lost
    both = [subprocess.Popen([module, '--exceptions', 'fr-FR', '--add', w, 'oui'], env=env, stdout=subprocess.DEVNULL)
            for w in ('un', 'deux', 'trois', 'quatre')]
    codes = [p.wait(60) for p in both]
    out = run(module, env, '--exceptions', 'fr-FR')[1]
    check('commands at the same time', codes == [0] * 4 and len(out.splitlines()) == 4, f'{codes}, {len(out.splitlines())} rules')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('module')
    ap.add_argument('--wav')
    args = ap.parse_args()
    home = tempfile.TemporaryDirectory()
    everybody = tempfile.TemporaryDirectory()
    env = dict(os.environ, XDG_CONFIG_HOME=home.name, OPENORPHEUS_ETC=everybody.name, LANG='en_US.UTF-8')
    env.pop('LC_ALL', None)
    env.pop('LC_MESSAGES', None)

    t0 = time.monotonic()
    m = Module(args.module, env)
    kept = [0]

    def say(text, command='SPEAK', **settings):
        m.set(**settings)
        t = time.monotonic()
        replies = m.ask(command, text)
        events, pcm, rate = m.events() if replies[1] == '200 OK SPEAKING' else ([], array.array('h'), 0)
        if args.wav and pcm:
            os.makedirs(args.wav, exist_ok=True)
            kept[0] += 1
            with wave.open(os.path.join(args.wav, f'{kept[0]:02d}.wav'), 'wb') as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(rate)
                w.writeframes(pcm.tobytes())
        return replies, events, pcm, rate, t

    def sound(text, **settings):
        """A message's sound, said by Brad unless the settings say otherwise, once every reply is right. How a
        phrase begins depends on how the two before it ended, so the same two are said before each."""
        settings.setdefault('synthesis_voice', 'Brad')
        for _ in range(2):
            say('<speak>Yes.</speak>', **settings)
        replies, events, pcm, rate, t = say(f'<speak>{text}</speak>', **settings)
        if names(events) != ['begin', 'end']:
            check(f'a message of {text}', False, f'{replies} {names(events)}')
        return pcm

    r = m.ask('INIT')
    check('INIT', r == '299 OK LOADED SUCCESSFULLY', f'{r}, {1000 * (time.monotonic() - t0):.0f} ms after the start')
    r = m.ask('AUDIO', 'audio_output_method=server')
    check('AUDIO through the server', r == ('207 OK RECEIVING AUDIO SETTINGS', '203 OK AUDIO INITIALIZED'), str(r))
    r = m.ask('LOGLEVEL', 'log_level=3')
    check('LOGLEVEL', r == ('207 OK RECEIVING LOGLEVEL SETTINGS', '203 OK LOGLEVEL SET'), str(r))
    r = m.set()
    check('SET', r == ('203 OK RECEIVING SETTINGS', '203 OK SETTINGS RECEIVED'), str(r))
    check('SET with a value it cannot have', m.ask('SET', 'rate=400')[1] == '303 ERROR INVALID PARAMETER OR VALUE')
    check('SET without a value', m.ask('SET', 'rate')[1] == '302 ERROR BAD SYNTAX')
    check('an unknown command', m.ask('FLY') == '300 ERR UNKNOWN COMMAND')

    def voices(what=''):
        m.send(('LIST VOICES ' + what).strip() + '\n')
        got = m.get()[1]
        return [x[4:].decode().split('\t') for x in got[:-1]], got[-1].decode()
    all_voices, r = voices()
    check('LIST VOICES', r == '200 OK VOICE LIST SENT' and all(len(v) == 3 for v in all_voices),
          f'{len(all_voices)} voices, {len({v[1] for v in all_voices})} languages')
    check('no name twice in a language', len({(v[0].lower(), v[1]) for v in all_voices}) == len(all_voices))
    for asked, tag in (('en-US', 'en-US'), ('en', 'en-US'), ('es-MX', 'es-MX'), ('es-ES', 'es-ES'), ('pt', 'pt-BR')):
        got, r = voices(asked)
        check(f'LIST VOICES {asked}', bool(got) and {v[1] for v in got} == {tag}, f'{len(got)} voices, all {tag}')
    check('LIST VOICES of a language there is none for', voices('ja')[1] == '304 CANT LIST VOICES')

    r, ev, pcm, rate, t = say('<speak>Hello.<mark name="__spd_0"/> This is <mark name="x&amp;y"/>a test.</speak>')
    check('a message', names(ev) == ['begin', 'mark:__spd_0', 'mark:x&y', 'end'] and len(pcm) > rate, str(names(ev)))
    first = next(e[0] for e in ev if e[1] == 'audio')
    check('its sound comes soon', first - t < 0.15 * SLOW, f'{1000 * (first - t):.0f} ms after SPEAK')
    check('it starts without silence', max(abs(x) for x in pcm[:rate // 100]) > 31)

    r, ev, pcm, rate, t = say('<speak>Hello.<mark name="__spd_0"/> This is a test.</speak>')
    r, ev, pcm2, rate, t = say('<speak>Hello.<mark name="__spd_0"/> <break time="500ms"/>This is a test.</speak>')
    check('a break', abs(len(pcm2) - len(pcm) - rate // 2) < rate // 20, f'{1000 * (len(pcm2) - len(pcm)) // rate} ms longer')

    r, ev, pcm, rate, t = say('<speak></speak>')
    check('an empty message', r[1] == '200 OK SPEAKING' and names(ev) == ['begin', 'end'], str((r, names(ev))))
    r, ev, pcm, rate, t = say('<speak>  <mark name="a"/> </speak>')
    check('a message of marks alone', names(ev) == ['begin', 'mark:a', 'end'], str(names(ev)))
    m.send('SPEAK\n')
    m.reply()
    m.send('.\n')
    check('no message at all', m.reply() == '301 ERROR CANT SPEAK')
    r, ev, pcm, rate, t = say('..A line that starts with a dot.')
    check('a line that starts with a dot', names(ev) == ['begin', 'end'] and len(pcm) > rate, str(names(ev)))
    check('two lines for a character', say('a\nb', 'CHAR')[0][1] == '305 DATA MORE THAN ONE LINE')

    for command, text in (('CHAR', 'a'), ('CHAR', 'space'), ('CHAR', 'ñ'), ('KEY', 'control_a'), ('KEY', 'space'),
                          ('KEY', 'Return'), ('SOUND_ICON', 'message')):
        r, ev, pcm, rate, t = say(text, command)
        check(f'{command} {text}', names(ev) == ['begin', 'end'] and len(pcm) > rate // 20,
              f'{1000 * len(pcm) // max(rate, 1)} ms of sound')
    lengths = [len(say('B', 'CHAR', cap_let_recogn=c)[2]) for c in ('none', 'spell', 'icon')]
    check('capitals', lengths[1] > lengths[0] and lengths[2] > lengths[0], f'none, spell, icon: {lengths}')
    lengths = [len(say('<speak>cat</speak>', spelling_mode=c)[2]) for c in ('off', 'on')]
    check('spelling', lengths[1] > 1.5 * lengths[0], str(lengths))
    lengths = [len(say('<speak>One two three four five six.</speak>', rate=c)[2]) for c in (-50, 0, 50, 100)]
    check('rates', lengths[0] > lengths[1] > lengths[2] > lengths[3], str(lengths))
    peaks = [max(abs(x) for x in say('<speak>One two three.</speak>', volume=c)[2] or [0]) for c in (-50, 0, 100)]
    check('volumes', peaks[0] < peaks[1] < peaks[2], str(peaks))

    long_text = '<speak>' + ' '.join(f'This is sentence number {k}.<mark name="__spd_{k}"/>' for k in range(200)) + '</speak>'
    late = []
    for wait in (0.0, 0.01, 0.05, 0.3, 1.0):
        m.set()
        m.ask('SPEAK', long_text)
        time.sleep(wait)
        t = time.monotonic()
        m.send('STOP\n')
        ev, pcm, rate = m.events()
        late.append(1000 * (ev[-1][0] - t))
        check(f'STOP after {1000 * wait:.0f} ms', ev[-1][1] == 'stop', f'{late[-1]:.0f} ms, {len(pcm)} samples')
        r, ev, pcm, rate, t = say('<speak>After it.</speak>')
        check('  the next message', names(ev) == ['begin', 'end'], str(names(ev)))
    check('stops are quick', max(late) < 100 * SLOW, f'at most {max(late):.0f} ms')

    m.set()
    m.ask('SPEAK', long_text)
    time.sleep(0.05)
    m.send('PAUSE\n')
    ev, pcm, rate = m.events()
    check('PAUSE at a mark', ev[-1][1] == 'pause' and ev[-2][1] == 'mark' and ev[-2][2].startswith('__spd_'),
          str(names(ev)[-2:]))
    m.send('STOP\nPAUSE\n')  # with nothing said: no events
    r, ev, pcm, rate, t = say('<speak>Still here.</speak>')
    check('STOP and PAUSE with nothing said', names(ev) == ['begin', 'end'], str(names(ev)))

    # what a screen reader does: each message stopped by the next
    t, ends = time.monotonic(), []
    for k in range(60):
        m.set(rate=30)
        m.ask('SPEAK', f'<speak>Item {k} of a long list of items.</speak>')
        time.sleep(0.02 * (k % 5))
        m.send('STOP\n')
        ends.append(m.events()[0][-1][1])
    check('60 messages stopped by the next', set(ends) <= {'stop', 'end'} and len(ends) == 60,
          f'{time.monotonic() - t:.1f} s')

    test_library(args.module, env, sound)
    test_languages(all_voices, voices, say)
    test_times(m, say, long_text)
    test_ssml(sound)
    test_settings(args.module, env, home.name, everybody.name, m, say, sound)
    test_voices(args.module, env, voices, sound, say)
    test_exceptions(args.module, env, home.name, sound)
    test_commands(args.module, env)

    m.set()
    m.ask('SPEAK', long_text)
    t = time.monotonic()
    m.send('QUIT\n')
    while m.get()[1] is not None:
        pass
    code = m.p.wait(5)
    check('QUIT while it speaks', code == 0, f'exit {code}, {1000 * (time.monotonic() - t):.0f} ms')
    m2 = Module(args.module, env)
    m2.ask('INIT')
    m2.p.stdin.close()
    check('the server gone', m2.p.wait(5) == 0)
    check('nothing in the log', not m.errors, b''.join(m.errors).decode(errors='replace'))
    with open(os.path.join(os.path.dirname(os.path.abspath(args.module)), 'sd_openorpheus.times.txt'), 'w') as f:
        f.write(''.join(line + '\n' for line in TIMES))
    print(f"{len(FAILED)} failed" if FAILED else 'all passed')
    return 1 if FAILED else 0


if __name__ == '__main__':
    sys.exit(main())
