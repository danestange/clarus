# The Clarus C API

`libclarus` is Clarus's programming interface: one header, [include/clarus.h](../include/clarus.h), and one shared library, `libclarus.so.1` (`clarus.dll` on Windows). This guide walks through it. The header is the reference: every function is documented where it is declared.

The older ECI interface (`eci.h`, `libeci.so.1`) is deprecated. It is built only with `zig build -Deci`, and [Moving from ECI](#moving-from-eci) maps it onto this API.

## At a glance

- **Text is UTF-8** in every language, in and out: input text, SSML, dictionary entries, mark names, phoneme symbols, transcriptions.
- **Synthesis is synchronous and push-based.** You call `clarus_engine_speak()`. The engine calls your event handler on your thread with audio, marks, phonemes and the end of the utterance, then returns.
- **Marks are sample-exact.** Every event says how many samples of the utterance came before it.
- **One call is thread-safe:** `clarus_engine_cancel()`, from anywhere, at any time. Everything else is one engine, one thread at a time. Separate engines are fully independent.
- **Every fallible call returns a `clarus_status`**: `CLARUS_OK` (0) or a negative error.
- **No threads, no files, no global settings.** The library starts no threads and reads no files at run time (language data is compiled in). Nothing one engine does changes another.

## Building and linking

```sh
zig build               # zig-out/lib/libclarus.so.1, zig-out/bin/clarus, tools
zig build test -Dwerror # everything, tested
```

Compile against `include/` and link `libclarus`:

```sh
cc -Iinclude docs/examples/hello.c -o hello -Lzig-out/lib -lclarus -Wl,-rpath,"$PWD/zig-out/lib"
./hello | play -t raw -r 11025 -e signed -b 16 -c 1 -
```

The library exports exactly the 39 functions of the header, with versioned symbols (`CLARUS_1`). Within major version 1, functions are only added, enums only gain values, and the structures the library hands out (`clarus_event`, `clarus_language`, `clarus_voice`) only gain members at the end. `clarus_version()` reports the loaded library, to compare with `CLARUS_VERSION` from the header.

## A first program

[docs/examples/hello.c](examples/hello.c) in full:

```c
#include <stdint.h>
#include <stdio.h>

#include "clarus.h"

static int on_event(void *user, const clarus_event *ev)
{
    (void)user;
    if (ev->type == CLARUS_EVENT_AUDIO)
        fwrite(ev->samples, sizeof(int16_t), ev->sample_count, stdout);
    else if (ev->type == CLARUS_EVENT_MARK)
        fprintf(stderr, "mark %s at sample %llu\n", ev->name != NULL ? ev->name : "(numbered)",
                (unsigned long long)ev->offset);
    return CLARUS_CONTINUE;
}

int main(void)
{
    clarus_engine *engine;
    clarus_status st = clarus_engine_new("en-US", &engine);

    if (st != CLARUS_OK) {
        fprintf(stderr, "hello: %s\n", clarus_status_string(st));
        return 1;
    }
    clarus_engine_set_handler(engine, on_event, NULL);
    clarus_engine_set_param(engine, CLARUS_PARAM_RATE, 60);
    st = clarus_engine_speak(engine,
                             "<speak version=\"1.1\" xml:lang=\"en-US\">"
                             "The cat sat <mark name=\"mat\"/>on the mat.</speak>",
                             CLARUS_NUL_TERMINATED, CLARUS_INPUT_SSML);
    if (st != CLARUS_OK)
        fprintf(stderr, "hello: %s\n", clarus_status_string(st));
    clarus_engine_free(engine);
    return st == CLARUS_OK ? 0 : 1;
}
```

## Languages and voices

```c
for (size_t i = 0; i < clarus_language_count(); i++) {
    const clarus_language *l = clarus_language_get(i);
    printf("%s  %s  %s\n", l->tag, l->name, l->native_name);   /* "de-DE  German (Germany)  Deutsch (Deutschland)" */
}
```

`clarus_language_find()` takes a BCP 47 tag and is forgiving:

- case does not matter, `_` may stand for `-`, and a locale suffix is ignored (`de_DE.UTF-8` finds `de-DE`);
- a region without its own language falls back to its nearest relative (`en-AU` to `en-GB`, `es-AR` to `es-MX`, `pt-PT` to `pt-BR`, `zh-HK` to `zh-TW`, `zh-Hans` to `zh-CN`);
- otherwise the primary subtag decides (`fr` finds `fr-FR`);
- `NULL` or `""` names the default language.

A language's data is unpacked the first time that language is wanted, so a program that speaks only English never pays for Japanese. Enumerating the languages unpacks all of them, which takes a second or two.

Every language has eight built-in voices (`clarus_language_voice(l, 0..7)`): `adult-male-1`, `adult-female-1`, `child-1`, `adult-male-2`, `adult-male-3`, `adult-female-2`, `elderly-female-1` and `elderly-male-1`. A `clarus_voice` carries its id, a display name and its values of the eight voice parameters. `clarus_language_find_voice(l, "adult-female-1")` finds one by id or name.

| Supported languages | | | |
|---|---|---|---|
| `en-US` English (US) | `en-GB` English (UK) | `de-DE` German | `es-ES` Spanish (Spain) |
| `es-MX` Spanish (Mexico) | `fr-FR` French | `fr-CA` French (Canada) | `it-IT` Italian |
| `pl-PL` Polish | `pt-BR` Portuguese (Brazil) | `fi-FI` Finnish | `ja-JP` Japanese |
| `ko-KR` Korean | `zh-CN` Chinese (China) | `zh-TW` Chinese (Taiwan) | |

## Engines

```c
clarus_engine *e;
clarus_engine_new("fr-FR", &e);                  /* a language and its default voice   */
clarus_engine_set_handler(e, on_event, my_state);
clarus_engine_set_voice(e, clarus_language_find_voice(clarus_engine_language(e), "adult-female-1"));
clarus_engine_set_param(e, CLARUS_PARAM_RATE, 70);
/* ... speak ... */
clarus_engine_free(e);
```

- Engines are cheap to create, since the language data is shared and never copied.
- `clarus_engine_set_language()` switches language and keeps the eight voice values.
- `clarus_engine_set_voice()` loads a built-in voice, switching language too if the voice belongs to another one.
- `clarus_engine_reset()` returns the engine to a fresh state but keeps its handler and dictionaries. That includes the intonation the engine carries from one utterance to the next, so a reset engine says a text exactly as a new one would.

## Parameters

All parameters are integers. `clarus_param_range()` gives each one's limits, and a value outside them is refused with `CLARUS_ERR_INVALID_ARGUMENT`. The API's values are what every utterance starts from: inline changes made by annotations or SSML last only until the end of the utterance. `clarus_engine_get_param()` always reports the API's value.

| Group | Parameter | Range | Notes |
|---|---|---|---|
| **Voice** | `GENDER` | 0..1 | 0 male, 1 female |
| | `HEAD_SIZE` | 0..100 | vocal tract size |
| | `PITCH` | 0..100 | baseline, about 40 to 422 Hz |
| | `PITCH_RANGE` | 0..100 | 0 is a monotone |
| | `ROUGHNESS`, `BREATHINESS` | 0..100 | |
| | `RATE` | 0..250 | 50 is about 176 words a minute |
| | `VOLUME` | 0..100 | |
| **Reading** | `TEXT_MODE` | `CLARUS_TEXT_NORMAL`, `_SPELL`, `_SPELL_ALL`, `_PHONETIC` | spell letters; name punctuation too; use the phonetic alphabet |
| | `READ_YEARS` | 0..1 | default 1: "1984" is a year |
| | `ABBREVIATIONS` | 0..1 | default 0: expand from the abbreviation table |
| | `BUILTIN_DICTIONARY` | 0..1 | default 1 |
| | `CLARITY` | 0..2 | 1: crisp consonants; 2: no flapping at all, for very fast speech |
| | `PAUSE_SCALE` | 50..250 | default 100: percent of the language's own boundary pauses (comma, phrase, sentence); explicit `` `p `` pauses and SSML `<break>` are not scaled |
| | `PHONEME_EVENTS` | 0..1 | deliver `CLARUS_EVENT_PHONEME` |
| **Output** (between utterances only) | `SAMPLE_RATE` | 8000, or 11025..48000 Hz | default 11025 |
| | `SAMPLE_FORMAT` | `CLARUS_FORMAT_S16`, `CLARUS_FORMAT_F32` | `int16_t` or `float` in [-1, 1) |
| | `WIDEBAND` | 0..1 | at rates above 11025 Hz, add the band the synthesiser does not make |

All names take the `CLARUS_PARAM_` prefix. The synthesiser runs at 8000 or 11025 Hz. Higher rates are made by a fixed-point resampler, and `WIDEBAND` adds a companion synthesiser for the band above 5.5 kHz.

## Speaking

### Whole texts

```c
clarus_status st = clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, 0);
```

The call returns once every event of the utterance, ending with `CLARUS_EVENT_END`, has reached the handler. Text lengths are byte counts, or `CLARUS_NUL_TERMINATED`.

Input flags:

- `0`: plain text, every character read as written (a backquote is just a backquote).
- `CLARUS_INPUT_ANNOTATIONS`: obey backquote annotations: pauses (`` `p300 ``), pronunciations (`` `[.1hE.0lo] ``), inline voice, pitch, rate and language changes. See [NOTATION.md](NOTATION.md).
- `CLARUS_INPUT_SSML`: the text is one SSML document: `<speak>`, `<break>`, `<mark>`, `<prosody>`, `<say-as>`, `<phoneme>`, `<emphasis>`, `<audio>`, `<voice>`, `xml:lang`. A bare `<speak>` is accepted, as is `version` 1.0 or 1.1.

### Streams

For text that arrives in pieces (from a network, a language model or a screen reader's queue), push it as it comes:

```c
clarus_engine_push_text(e, "The first sentence is spoken as soon as it", CLARUS_NUL_TERMINATED, 0);
clarus_engine_push_text(e, " is complete. The second waits", CLARUS_NUL_TERMINATED, 0);
clarus_engine_push_mark(e, 7);                        /* CLARUS_EVENT_MARK with id 7, in place */
clarus_engine_push_text(e, " for the finish.", CLARUS_NUL_TERMINATED, 0);
clarus_engine_finish(e);                              /* speaks the rest, then CLARUS_EVENT_END */
```

Each push speaks every sentence it completes before returning, and holds the unfinished tail for the next push or the finish. While an utterance is open, the output parameters and `clarus_engine_speak()` / `clarus_engine_phonemize()` are refused with `CLARUS_ERR_BUSY`.

### Events

| Event | Fields | |
|---|---|---|
| `CLARUS_EVENT_AUDIO` | `samples`, `sample_count` | `const int16_t *` or `const float *` per `SAMPLE_FORMAT` |
| `CLARUS_EVENT_MARK` | `id` or `name` | a numbered mark (`push_mark`) has an id; an SSML `<mark name>` has a name |
| `CLARUS_EVENT_PHONEME` | `name`, `mouth` | when `PHONEME_EVENTS` is 1: the phoneme's symbol (`_` for silence) and the mouth's shape, for lip-sync |
| `CLARUS_EVENT_SOUND` | `name` | an SSML `<audio src>` is due: play it here |
| `CLARUS_EVENT_END` | | the utterance is complete |

Every event also carries `sample_rate` and `offset`, the number of samples of this utterance delivered before it. A mark's `offset` is exactly where it falls in the audio. Pointers inside an event are valid only during the handler call.

The handler returns `CLARUS_CONTINUE`, or `CLARUS_STOP` to abandon the utterance; the call in progress then returns `CLARUS_ERR_CANCELLED`. The handler may block, which is how a consumer slower than real time paces synthesis. From inside the handler, calls that would change the engine return `CLARUS_ERR_BUSY`. Getters and `clarus_engine_cancel()` are allowed.

## Cancelling and threads

The usual screen-reader arrangement is synthesis on a worker thread and cancellation from the main thread:

```c
/* worker thread */
st = clarus_engine_speak(e, text, n, flags);    /* CLARUS_ERR_CANCELLED if interrupted */

/* main thread, when the user presses a key */
clarus_engine_cancel(e);
```

`clarus_engine_cancel()` never blocks, and the call in progress returns within a few milliseconds of audio. A cancel that arrives between pushes discards the open utterance: the next push or finish returns `CLARUS_ERR_CANCELLED` once to say so. A cancel made while the engine is idle has no effect.

Synthesis runs on the calling thread and needs up to 256 KiB of its stack. If you create threads with an explicit stack size, give them at least that.

## Transcriptions

```c
char *ipa;
if (clarus_engine_phonemize(e, "The cat sat.", CLARUS_NUL_TERMINATED, 0, &ipa) == CLARUS_OK) {
    puts(ipa);              /* phonemes with stress, syllables and phrase breaks: NOTATION.md */
    clarus_free(ipa);
}
```

This is what the engine would say, as phonemes instead of audio. The handler receives only the marks.

## Dictionaries

A dictionary changes how the words of one language are read. An engine uses at most one per language and looks words up in it before its own rules.

```c
clarus_dict *d;
clarus_dict_new("en-US", &d);
clarus_dict_set(d, CLARUS_DICT_WORDS, "Clarus", "`[.1klE.0r@s]");   /* a pronunciation */
clarus_dict_set(d, CLARUS_DICT_WORDS, "GNU", "guh new");          /* or other words   */
clarus_engine_use_dict(e, d);
clarus_dict_free(d);            /* the engine keeps its own reference */
```

- **Tables.** `CLARUS_DICT_WORDS` holds whole words. `ROOTS` holds stems that take the language's endings. `ABBREVIATIONS` is used with the `ABBREVIATIONS` parameter. `EXTENDED` is a second word table (Korean and Chinese). `clarus_dict_has_table()` says which tables a language has; Japanese has none.
- **Sharing and changes.** A dictionary may be shared by any number of engines and changed at any time from any thread; lookups always see a consistent table.
- **Files.** `clarus_dict_load()` and `clarus_dict_save()` read and write UTF-8 text, one `key<TAB>value` a line. A load is all or nothing.
- **Other calls.** `clarus_dict_lookup()` (free the result with `clarus_free()`), `clarus_dict_remove()`, `clarus_dict_count()` and `clarus_dict_foreach()` do what their names say.
- **Detaching.** `clarus_engine_drop_dict(e, "en-US")` stops an engine using a dictionary; `NULL` drops all of them.

## Errors

| Status | Meaning |
|---|---|
| `CLARUS_OK` | success |
| `CLARUS_ERR_INVALID_ARGUMENT` | a NULL, out-of-range or malformed argument (a NULL handle is this, never a crash) |
| `CLARUS_ERR_OUT_OF_MEMORY` | |
| `CLARUS_ERR_UNSUPPORTED` | the language, voice, table or feature is not in this build |
| `CLARUS_ERR_BUSY` | an utterance is open, or the call came from the engine's own handler |
| `CLARUS_ERR_CANCELLED` | `clarus_engine_cancel()` or the handler stopped it |
| `CLARUS_ERR_NOT_FOUND` | no such dictionary entry |
| `CLARUS_ERR_IO` | a file could not be read or written |
| `CLARUS_ERR_SYNTHESIS` | text was given but no part of it could be spoken (`CLARUS_EVENT_END` is still delivered) |
| `CLARUS_ERR_INTERNAL` | a bug in the library; the engine remains usable |

`clarus_status_string()` gives a short description for messages. On failure, an output pointer is set to NULL and other outputs are left alone.

## Moving from ECI

The engine underneath is the same. For the same request, `libclarus` produces bit-identical audio: `tests/api/t_parity.c` replays the ECI regression corpus through this API and compares every sample. The main differences:

| ECI | libclarus |
|---|---|
| `eciNew()`, `eciNewEx(dialect)` | `clarus_engine_new("en-US", &e)` |
| `eciDelete` | `clarus_engine_free` |
| `ECILanguageDialect` numbers, `eciGetAvailableLanguages` | BCP 47 tags, `clarus_language_count` / `get` / `find` |
| Windows-1252, code-page and code-set bytes per language | UTF-8 for every language |
| `eciRegisterCallback` + `eciSetOutputBuffer`; `eciSpeaking` / `eciSynchronize` polling on a hidden worker thread | `clarus_engine_set_handler`; events arrive during `speak` / `push_text` / `finish`, on your thread |
| `eciAddText` + `eciInsertIndex` + `eciSynthesize` | `clarus_engine_push_text` + `push_mark` + `finish`, or one `clarus_engine_speak` |
| `eciInputType` 1 | `CLARUS_INPUT_ANNOTATIONS` per call |
| SSML through `eciAddText` with the filter flags | `CLARUS_INPUT_SSML` per call |
| `eciStop` | `clarus_engine_cancel` (any thread) or `CLARUS_STOP` from the handler |
| `eciPause` | the handler blocks (pacing is the caller's) |
| `eciCopyVoice(e, preset, 0)` | `clarus_engine_set_voice(e, clarus_language_voice(l, preset - 1))` |
| `eciSetVoiceParam(e, 0, eciSpeed, n)` | `clarus_engine_set_param(e, CLARUS_PARAM_RATE, n)` |
| `eciSampleRate` codes 0..6 | `CLARUS_PARAM_SAMPLE_RATE` in hertz |
| `eciTextMode`, `eciNumberMode`, `eciDictionary`, `eciClarity`, `eciWideband` | `TEXT_MODE`, `READ_YEARS`, `ABBREVIATIONS` (its inverse), `CLARITY`, `WIDEBAND` |
| `eciPhonemeIndexReply` and `ECIMouthData` | `CLARUS_EVENT_PHONEME` with `name` and `mouth` |
| `eciGeneratePhonemes` | `clarus_engine_phonemize` |
| `eciNewDict`, `eciUpdateDict`, `eciLoadDict`, `eciSetDict` | `clarus_dict_new` / `set` / `load`, `clarus_engine_use_dict` (one per language) |
| `eciSetDefaultParam` (process-wide defaults) | none: each engine starts from the documented defaults |
| `eciRealWorldUnits`, `eciPhrasePrediction`, `eciPauseMode`, the romaniser | not offered |
| voices 1..16 of an instance, filters | your own records; dictionaries |
