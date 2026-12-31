# OpenOrpheus on Linux

On Linux, OpenOrpheus speaks through Speech Dispatcher, the service that Orca and other programs use for speech. It is one of Speech Dispatcher's output modules, `sd_openorpheus`, with the whole engine inside it. There is also a library, `libopenorpheus.so`, for programs that want to use the engine themselves. Both have the same voices and languages as on Windows, and the same sound, sample for sample.

It needs Speech Dispatcher 0.11 or later, because it sends its sound through the server, which earlier versions do not offer to modules.

## Building and installing it

You need a C compiler, CMake 3.25 or later and Python 3. On Debian and Ubuntu they are the packages `build-essential`, `cmake` and `python3`. From the repository's folder:

```
cmake --preset linux
cmake --build --preset linux
cmake --install build/linux
```

This installs it for you only, in `~/.local`, and needs no administrator's password. Speech Dispatcher looks for a user's own modules in `~/.local/libexec/speech-dispatcher-modules`, the voices go to `~/.local/share/openorpheus`, and the commands below to `~/.local/bin`, where most systems' terminals find them once you log in again.

To install it for everyone on the computer, give the folder the system's programs are in. The module then goes to the folder Speech Dispatcher was built with, which its package for developers names (`libspeechd-dev` on Debian and Ubuntu, with `pkg-config`), and `-DOO_SPEECHD_MODULES=FOLDER` gives another:

```
cmake --preset linux -DCMAKE_INSTALL_PREFIX=/usr
cmake --build --preset linux
sudo cmake --install build/linux
```

Speech Dispatcher finds the module the next time it starts, so log out and in again. It needs no configuration, unless your `speechd.conf` has `AddModule` lines: then only the modules listed there are used, and this one needs its line too:

```
AddModule "openorpheus" "sd_openorpheus" "openorpheus.conf"
```

There is no `openorpheus.conf`, and Speech Dispatcher does not mind.

## Using it

In Orca's preferences, choose `openorpheus` as the speech synthesizer, and then a language and a voice. To make it the synthesizer of every program that does not ask for one, copy `/etc/speech-dispatcher/speechd.conf` to `~/.config/speech-dispatcher/speechd.conf`, which then takes its place for you, and add the line `DefaultModule openorpheus`. To hear it from a terminal:

```
spd-say -o openorpheus "Hello there."
spd-say -o openorpheus -l es-MX "Hola, buenos días."
spd-say -o openorpheus -y Brad "This is Brad."
spd-say -o openorpheus -L
```

The last one lists its voices.

The rate and the pitch reach the engine's whole ranges in even steps. The rate goes from a tenth of the normal speed to ten times it, and the pitch from 50 Hz to 500 Hz, with each voice's own pitch in the middle. The pitch range goes from a level voice to the liveliest there is, with the voice's own setting in the middle.

A voice's name can be the same in several languages, so a program's choice is read together with its language. Changing only the language keeps the same voice, as in the NVDA add-on, or takes the language's default where it has no such voice. Choosing a voice by name gives that voice even if the program left another language set. Speech Dispatcher's general kinds of voice work too: `male1` is the language's default voice (or its first man, where the default is a woman), and the others are the nearest there is.

A language is matched by its country where OpenOrpheus has more than one form of it: `es-ES` is Castilian and every other Spanish is Latin American, `en-US`, `en-CA` and `en-PH` are US English and every other English is UK, `pt-BR` is Brazilian and every other Portuguese is European, and Chinese in Hong Kong and Macau is Cantonese. A language given without a country takes your system's, if that is its language. The voices for your system's language are listed under its country, `es-MX` on a Mexican system for instance, so that programs which look for that country find them. For a language OpenOrpheus does not have, it speaks your system's language, or US English.

Speech Dispatcher itself reads punctuation and symbols, by the level a program asks for. Capital letters can be announced with a word or with the engine's beep, whichever the program asks for.

## Settings

The voices, rate, pitch and the rest are the program's to set, in Orca's preferences for instance. What `OpenOConfig.exe` and the exceptions editor do on Windows, three commands do here, in a terminal: `openorpheus-settings`, `openorpheus-voices` and `openorpheus-exceptions`. They say one thing a line, in words, and each tells how it is used with `--help`. What you change is heard in the next message: nothing needs to start again.

`openorpheus-settings` lists the engine's own settings and what they are now, `openorpheus-settings SampleRate 44100` changes one, `openorpheus-settings SampleRate default` puts it back, and `openorpheus-settings --reset` all of them:

- `SampleRate` is how many samples a second the sound has: 8000, 11025, 16000, 22050 or 44100. The default is 22050.
- `SoundEffectsVolume` is how loud the beep for a capital letter is, in percent. The default is 40.
- `ExactSynthesis` is `yes` to have it speak as the original engine does, without the improvements. The default is `no`. The original has no 44100, so the two do not go together.

The others are the engine's parameters that a program can give it on Windows and that Speech Dispatcher has no word for. They hold for every program that speaks through it:

- `WordPause` is how long it stops after each word, from 0 to 1000 milliseconds. The default is 0.
- `PhrasePause` is how long it stops at the end of a sentence, from 0 to 2000 milliseconds, half of it at a comma. The default is 250. That is at the normal speed, and faster speech has shorter pauses. The pause after a message's last sentence is cut short, so that the next message starts soon, but one you set yourself stays whole.
- `BassLift` and `HighLift` make the low and the high sounds stronger, or weaker below 0, from -100 to 100. The default is 0.
- `Balance` has it speak more from one side, from -100, the left alone, to 100, the right alone. The default is 0.
- `SkimReadingLevel` leaves out words that matter less, from 0, which reads everything, to 8, which reads the least. The default is 0. The rules of Greek, Croatian, Danish, Polish and Mandarin know no such words, so there it reads everything.
- `Spelling` is what it always says one at a time or by its name, even when a program does not ask for it: `digits`, `blanks` (and commas), `signs`, `stops` (what ends a sentence), `punctuation` (the last three) or `everything`, letters too. The default is `nothing`. With any other, numbers are read a digit at a time.
- `Anomalies` is `no` to have numbers, amounts and abbreviations read a character at a time and not as words. The default is `yes`.
- `Exceptions` is `no` to leave your own pronunciations out, without deleting them. The default is `yes`.

With `--system` before the rest, and `sudo`, a change is for everyone on the computer. Each person's own settings go before those.

The settings are lines of `~/.config/openorpheus/settings.conf`, and of `/etc/openorpheus/settings.conf` for everyone, text files that do not exist until something is set. You can write them yourself too. A line is a name, an equals sign and a value, and a line that starts with `#` is ignored. The names are the ones of `OpenOrpheus.dll`'s registry values (`docs/standalone.md`), `Sample Rate = 44100`, `Sound Effects Volume = 40` and `ExactSynthesis = 1` for instance, and for the rest the command's own with blanks between the words, `Phrase Pause = 400`. The library reads only the first three, as its programs give it the parameters themselves.

What OpenOConfig has and these do not would do nothing here: the sound's device and its muting are Speech Dispatcher's, and "Speech On/Off" is never read by the original engine. Of the engine's parameters the interpolation speed is left out, which it never uses. To hear a voice, `spd-say` takes the place of the Test buttons.

## Your own voices

A voice of your own is an installed one with another name, and with another pitch, intonation or way of being made. `openorpheus-voices en-US` lists the voices of a language, and this makes one from Brad and changes it:

```
openorpheus-voices --new en-US Brad Deep Brad
openorpheus-voices en-US Deep Brad Pitch 70
spd-say -o openorpheus -y "Deep Brad" "This is my own voice."
```

It is in the list Speech Dispatcher gives to programs at once. A program that has the list already sees it when it asks for it again. `openorpheus-voices en-US Deep Brad` tells all its settings, which are those of OpenOConfig's Edit Voice dialog:

- `Name`, and `BasedOn`, the installed voice it speaks with.
- `Method` is `units`, the voice's recordings, or `analysis` or `rule`, two kinds of synthesis. A voice has only those its file is made for.
- `Pitch` is from 50 to 500 Hz, and `Intonation` from 0, a level voice, to 100.
- `HeadSize`, from -50 to 50, and `Voicing`, from 0, a whisper, to 100, change the voices made by analysis and rule.
- `Gender` and `Age` do not change the sound. They say which voice programs get that ask Speech Dispatcher for a kind of voice and not for a name: `female2`, `female3`, `male2` and `male3` are your own first and second woman's and man's voice, and `child_female` and `child_male` a voice of yours that is a baby, a toddler or a child. `male1` and `female1` stay the installed ones.

The method, pitch, intonation, head size and voicing of an installed voice can be changed too, and `default` as the value puts one back. `openorpheus-voices --delete en-US Deep Brad` deletes a voice of your own. The dialog's voicing pulse is left out, because the engine never uses it: no voice sounds different for it, on Windows either.

The voices are kept in `~/.config/openorpheus/PlusSettings/UserVoices.vcn`, the file of the Windows version, with its format (`docs/formats.md`).

## Your own pronunciations

`openorpheus-exceptions` has a word, a part of a word or several words said as you want them, in one language:

```
openorpheus-exceptions en-US --add nginx "engine x"
openorpheus-exceptions en-US --add ographer _AA_G_R_A_F_ER end
openorpheus-exceptions en-US
openorpheus-exceptions en-US --remove nginx
```

After what is said comes where in a word it holds: `whole` for a whole word, which it is when you leave it out, `beginning`, `end` or `anywhere`. The third command lists the ones there are. As in the editor on Windows, a text has 59 characters at most and what is said 249, all of them characters of the language, and capitals make no difference.

What is said can have phonemes, by their names. `openorpheus-exceptions en-US --phonemes` lists the language's, with an example word for each in the languages whose files have them, and `openorpheus-exceptions en-US --phonemes photographer` tells which ones the engine says a word with, to start from.

`--export FILE` writes a language's to a text file, and `--import FILE` adds those of one, in the editor's own text form: the text, what is said, and `W`, `B`, `E` or `A` for where, with tabs between, a line each. A file can also be written by hand in UTF-8. Lines that are no pronunciation are left out, and it says which and why.

They are kept in `~/.config/openorpheus/Lexicon`, a file a language, with the format of the Windows version, so a file from `%APPDATA%\OpenOrpheus\Lexicon` works here and the other way round.

## The library

`libopenorpheus.so` has the same functions as `OpenOrpheus.dll`, declared in `include/openorpheus/openorpheus.h` and described in `docs/api.md`. Link with `-lopenorpheus`. The differences are:

- There is no internal audio device. A channel is opened with the callback method (`TTSM_CALLBACK`), and `TTSOpen` with `TTSM_INTERNAL` returns `TTS_NO_AUDIO`.
- `TTSConfig` and `TTSDialog` do nothing: the commands above take the place of the configuration program.
- Text is UTF-16 as on Windows, `uint16_t`, not Linux's `wchar_t`.

Both the library and the module look for the voices in these places, in this order: the folder the environment variable `OPENORPHEUS_DATA` names, the folder the library or the module is in, `share/openorpheus` in that folder and each folder above it, `openorpheus` in `$XDG_DATA_HOME` and `~/.local/share`, and `openorpheus` in the system's folders of data (`$XDG_DATA_DIRS`, `/usr/local/share` and `/usr/share`). So a build folder works as it is, and so does a copy of the installed folders anywhere.

## An archive for other computers

`platform/linux/build_package.py` makes `build/linux-package/OpenOrpheus-Linux.tar.gz`, with programs ready made for 64-bit PCs, 64-bit ARM computers and 32-bit PCs, the voices, and an installer, `install.sh`, for one user or for everyone (`--system`). It runs on Windows as well as on Linux, and needs only Python and Zig's C compiler (`pip install ziglang`), which builds for all of them, against glibc 2.28 (2018), so that older distributions can run the programs too.

## How it is made

- `platform/linux/linux.c` and `files.c` are `src/platform.h` on Linux: memory, clocks, locks and the engine's thread on POSIX threads, and files, folders and settings. The engine names files as the original does, in UTF-16 with backslashes and without regard to case, so names are converted and looked for in any case. Folders are listed in the order Windows lists them, by name, because the voices come out in that order.
- `platform/linux/exports.c` is the library's functions.
- `platform/linux/speechd/` is the module, our own code for Speech Dispatcher's protocol (a line a command on the standard input, replies, events and sound on the standard output). It uses none of Speech Dispatcher's code or libraries, so the same program works with 0.11 and later. `module.c` reads the commands, `voices.c` chooses the voice, `text.c` turns the server's SSML into the engine's text, parameters and index marks (`mark`, `break`, `say-as`, `prosody`, `voice` and `xml:lang`), and `speaker.c` has the engine speak.
- The commands are the same program, `sd_openorpheus --settings`, `--voices` and `--exceptions`, which short scripts run by their names. `settings.c`, `uservoices.c` and `exceptions.c` are they, and `commands.c` is what they share. They read and write the voices with the engine's own code, and check what they are given as OpenOConfig and OpenOExn do. A file is written whole under another name and then takes the old one's place, and a lock (`~/.config/openorpheus/.lock`) keeps two of them, or one and the module, from writing at once. `sd_openorpheus --options` lists the settings for a program that wants to offer them: a line each, with tabs between the name, `number` or `words`, the least, the most, the default and the words. For words the numbers are their places, from 0.
- The engine reads its settings, voices and exceptions as it starts. Before each message (`SET`) and before the list of voices the module looks whether one of those files is another than it was then (`changes.c`, a `stat` of each), and if so closes the engine and starts it again before it answers. So the message after a change has it, and the server notices nothing.
- The engine hands over its sound on its own thread, a block at a time. The module's callback only puts the block in a queue. Another thread sends it on, cut at the index marks, with the events between. The queue holds about a second: when it is full the engine keeps its block and offers it again.
- The first sound comes as soon as it can. For the first fifth of a second of what it says, the engine hands over a buffer once it has 256 samples, 12 ms, and not 1379 as in the original (`oo_output_small_buffers`, which only the module sets), and makes the next at once, where the original waits for its next tick. The module's first event has no more than 256 samples either. The samples are the same. The silence before a message's first sound is not sent, and silence after a sound is held back until more sound follows, so a message ends 40 ms after its last sound and the next one can start. Only silence is cut, samples of 2 at most, so the soft start of an f or an h and the soft end of a t stay.
- A stop is answered at once, whatever is still queued. Where the original engine sleeps until another thread has done something, 10 ms at a time, it wakes here as soon as that is done (`oo_plat_sleep` in `linux.c`). A pause comes at the next mark the server put after a sentence, and the server says the rest later.

## Checking it

- `tools/corpus.py` runs the 320 reference cases on Linux as on Windows, with `--harness build/linux/orpheus_harness --dll build/linux/libopenorpheus.so`. The harness is `tools/harness/linux_harness.c`, with `harness.cpp`'s options and files. All 320 are the same as `OpenOrpheus.dll`'s, with the improvements and with `--reg ExactSynthesis=1`, and with `OPENORPHEUS_DATA` naming a folder with the original's own language data they are the same as the original's (`tests/reference.tsv`). 32-bit and ARM builds give the same.
- `build/linux/speechd_test` checks which voice each language, name and kind of voice gives, and what messages become.
- `tests/speechd_module.py build/linux/sd_openorpheus` runs the module as the server does and checks its replies, events, sound, stops and pauses, a sentence in each language and every voice. It compares the module's sound with the library's, sample for sample, at full volume and at a tenth of it. While the module runs it gives the commands, and checks that each setting, each change of a voice and each kind of pronunciation is heard in the next message, and that the sound is as before once it is taken back. It leaves the times it measured, to the first sound, to a stop and for a change, in `build/linux/sd_openorpheus.times.txt`, and `cmake --install` shows them.
- `tests/linux_corpus.py build/linux` checks that the engine's own synthesis is still the original's. It runs, with `ExactSynthesis`, a quarter of the 88 reference cases that need nothing but what OpenOrpheus has not changed, and compares them with `tests/reference.tsv`; with `--all` it runs all 88.
- `ctest --test-dir build/linux` runs these three.
