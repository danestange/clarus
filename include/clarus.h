/*
 * clarus.h -- the Clarus text-to-speech C API.
 *
 * This is the one header a program includes to use libclarus. It is self-contained (C99 types
 * only), C++-safe, and every name it declares begins with `clarus_` or `CLARUS_`.
 *
 *     #include <clarus.h>
 *
 *     static int on_event(void *user, const clarus_event *ev)
 *     {
 *         if (ev->type == CLARUS_EVENT_AUDIO)
 *             fwrite(ev->samples, sizeof(int16_t), ev->sample_count, (FILE *)user);
 *         return CLARUS_CONTINUE;
 *     }
 *
 *     clarus_engine *engine;
 *     if (clarus_engine_new("en-US", &engine) == CLARUS_OK) {
 *         clarus_engine_set_handler(engine, on_event, stdout);
 *         clarus_engine_speak(engine, "Hello, world.", CLARUS_NUL_TERMINATED, 0);
 *         clarus_engine_free(engine);
 *     }
 *
 * THE MODEL
 *
 *   An engine (clarus_engine) turns UTF-8 text into 16-bit or floating-point mono PCM. It speaks
 *   one language at a time, with one voice: eight voice parameters (gender, head size, pitch,
 *   pitch range, roughness, breathiness, rate, volume) that start as one of the language's
 *   built-in voices and can each be changed. Reading parameters (spelling, years, abbreviations,
 *   clarity ...) decide how text is read; output parameters choose the sample rate and format.
 *
 *   Synthesis is synchronous and push-based. clarus_engine_speak() returns once the whole text
 *   has been spoken; while it runs, the engine calls your event handler, on the calling thread,
 *   with every piece of audio and every mark, phoneme and sound cue, in stream order. A mark is
 *   delivered after exactly the samples that precede it, and each event carries its position in
 *   the utterance (`offset`, in samples), so marks can be aligned to audio sample-exactly.
 *
 *   For text that arrives in pieces (a stream from a network or a language model), use
 *   clarus_engine_push_text() / clarus_engine_push_mark() and close the utterance with
 *   clarus_engine_finish(). Every complete sentence is spoken as soon as it has been pushed;
 *   only the unfinished tail waits for more text or for the finish.
 *
 * THREADS
 *
 *   The library never starts a thread and holds no global mutable state that a call can observe.
 *   An engine may be used from any thread, but by one thread at a time. Different engines are
 *   fully independent and may be used concurrently. The single exception is
 *   clarus_engine_cancel(), which may be called from any thread at any moment: it makes the
 *   call in progress on the engine return CLARUS_ERR_CANCELLED within a few milliseconds. A
 *   typical screen reader runs synthesis on a worker thread and cancels from its main thread.
 *
 *   Calls that change an engine made from inside its own event handler fail with
 *   CLARUS_ERR_BUSY (getters and clarus_engine_cancel() are allowed). To stop from the handler,
 *   return CLARUS_STOP.
 *
 *   Synthesis runs on the calling thread and uses up to 256 KiB of its stack. Default thread
 *   stacks are larger on the usual platforms; a thread you create for synthesis with a stack
 *   size of its own needs at least that much.
 *
 * TEXT
 *
 *   All text, in and out, is UTF-8: input text, SSML, dictionary keys and values, mark names,
 *   phoneme symbols and transcriptions. Malformed UTF-8 in input is read as U+FFFD. Text lengths
 *   are byte counts; pass CLARUS_NUL_TERMINATED for a NUL-terminated string.
 *
 *   By default the text is read as plain text: every character is read as written. With
 *   CLARUS_INPUT_ANNOTATIONS the engine obeys backquote annotations in the text (pauses,
 *   emphasis, inline voice changes, pronunciations such as `[.1hE.0lo]; docs/NOTATION.md). With
 *   CLARUS_INPUT_SSML the text is an SSML 1.1 document (<speak>, <break>, <mark>, <prosody>,
 *   <say-as>, <phoneme>, <emphasis>, <audio>, <voice>, xml:lang ...).
 *
 *   Inline changes made by annotations or SSML last until the end of the utterance. Parameters
 *   set through this API are what every utterance starts from, and clarus_engine_get_param()
 *   always answers with what was set through the API.
 *
 * ERRORS
 *
 *   Every call that can fail returns a clarus_status: CLARUS_OK (0) or a negative error code.
 *   clarus_status_string() describes it. On failure an output pointer (a handle, a string) is set
 *   to NULL and any other output is left as it was. A NULL engine, dictionary or required pointer
 *   argument is CLARUS_ERR_INVALID_ARGUMENT, never a crash. Functions returning pointers return
 *   NULL on failure.
 *
 * MEMORY
 *
 *   Strings and buffers the library allocates for you are released with clarus_free(). Pointers
 *   to clarus_language and clarus_voice records are to static data and are valid for as long as
 *   the library is loaded. Pointers inside a clarus_event are valid only during the handler call.
 *
 * ABI
 *
 *   libclarus.so.1 (clarus.dll on Windows). Symbols are versioned by the soname: within major
 *   version 1, functions are only added, enumerations only gain values, and structures the
 *   library hands out (clarus_event, clarus_language, clarus_voice) only gain members at the
 *   end. Compare clarus_version() with CLARUS_VERSION to detect a library older than the header.
 *
 * The legacy ECI interface (eci.h, libeci.so.1) is available as a deprecated, opt-in build
 * (`zig build -Deci`); it is not needed to use this API and will be removed in a future release.
 */
#ifndef CLARUS_H
#define CLARUS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- version ----------------------------------------------------------------------------------- */

#define CLARUS_VERSION_MAJOR 1
#define CLARUS_VERSION_MINOR 0
#define CLARUS_VERSION_PATCH 0

/* The version as one number, (major << 16) | (minor << 8) | patch, comparable with < and >. */
#define CLARUS_MAKE_VERSION(major, minor, patch) \
    (((uint32_t)(major) << 16) | ((uint32_t)(minor) << 8) | (uint32_t)(patch))
#define CLARUS_VERSION \
    CLARUS_MAKE_VERSION(CLARUS_VERSION_MAJOR, CLARUS_VERSION_MINOR, CLARUS_VERSION_PATCH)

/* ---- linkage ----------------------------------------------------------------------------------- */

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(CLARUS_BUILDING_LIBRARY)
#    define CLARUS_API __declspec(dllexport)
#  elif defined(CLARUS_STATIC)
#    define CLARUS_API
#  else
#    define CLARUS_API __declspec(dllimport)
#  endif
#elif defined(CLARUS_BUILDING_LIBRARY) && defined(__GNUC__)
#  define CLARUS_API __attribute__((visibility("default")))
#else
#  define CLARUS_API
#endif

/* A text length meaning "up to the terminating NUL". */
#define CLARUS_NUL_TERMINATED ((size_t)-1)

/* ---- status codes ------------------------------------------------------------------------------ */

typedef enum clarus_status {
    CLARUS_OK                   =  0,
    CLARUS_ERR_INVALID_ARGUMENT = -1,   /* an argument is NULL, out of range or malformed          */
    CLARUS_ERR_OUT_OF_MEMORY    = -2,
    CLARUS_ERR_UNSUPPORTED      = -3,   /* the language, voice or feature is not in this build     */
    CLARUS_ERR_BUSY             = -4,   /* not allowed now: an utterance is open, or the call was
                                           made from inside the engine's own event handler        */
    CLARUS_ERR_CANCELLED        = -5,   /* clarus_engine_cancel() or the handler stopped the call  */
    CLARUS_ERR_NOT_FOUND        = -6,   /* no such dictionary entry                                */
    CLARUS_ERR_IO               = -7,   /* a file could not be read or written                     */
    CLARUS_ERR_SYNTHESIS        = -8,   /* text was given but no part of it could be spoken        */
    CLARUS_ERR_INTERNAL         = -9    /* a bug in the library; the engine remains usable         */
} clarus_status;

/* A short description of a status, such as "the utterance was cancelled", for messages to people.
   Never NULL. */
CLARUS_API const char *clarus_status_string(clarus_status status);

/* ---- the library ------------------------------------------------------------------------------- */

/* The version of the library that is loaded, as CLARUS_VERSION would write it. */
CLARUS_API uint32_t    clarus_version(void);

/* The same as text: "1.0.0". */
CLARUS_API const char *clarus_version_string(void);

/* Releases memory the library allocated for the caller (transcriptions, dictionary values).
   NULL is allowed. */
CLARUS_API void        clarus_free(void *ptr);

/* ---- languages and voices ---------------------------------------------------------------------- */

typedef struct clarus_language {
    const char *tag;            /* BCP 47 language tag: "en-US", "de-DE", "zh-TW"                 */
    const char *name;           /* in English: "English (United States)"                         */
    const char *native_name;    /* in the language itself: "Deutsch (Deutschland)"               */
    size_t      voice_count;    /* built-in voices (clarus_language_voice)                       */
} clarus_language;

/* A built-in voice: a named starting point for the eight voice parameters. */
typedef struct clarus_voice {
    const clarus_language *language;
    size_t      index;          /* its position in the language's list                           */
    const char *id;             /* stable and unique within the language: "adult-female-1"       */
    const char *name;           /* for people: "Adult Female 1"                                  */
    int32_t     gender;         /* the voice's values of the eight voice parameters (clarus_param) */
    int32_t     head_size;
    int32_t     pitch;
    int32_t     pitch_range;
    int32_t     roughness;
    int32_t     breathiness;
    int32_t     rate;
    int32_t     volume;
} clarus_voice;

/* How many languages this build can speak; the first is the default. */
CLARUS_API size_t clarus_language_count(void);

/* The index-th language, or NULL past the end. */
CLARUS_API const clarus_language *clarus_language_get(size_t index);

/*
 * The language a tag names, or NULL. NULL or "" names the default language. Matching is
 * case-insensitive, accepts '_' for '-', ignores a ".UTF-8" or "@modifier" suffix, and falls
 * back sensibly: first the exact tag; then a regional variant to its nearest relative
 * ("en-AU" -> en-GB, "es-AR" -> es-MX, "zh-HK" -> zh-TW, "zh-Hans" -> zh-CN); then the first
 * language with the same primary subtag ("de" -> de-DE). The compact tags of the command-line
 * tools ("enus", "dede") are accepted too.
 */
CLARUS_API const clarus_language *clarus_language_find(const char *tag);

/* The index-th built-in voice of a language (0 is its default voice), or NULL. */
CLARUS_API const clarus_voice *clarus_language_voice(const clarus_language *language, size_t index);

/* The built-in voice with this id ("adult-female-1") or name ("Adult Female 1", case-insensitive),
   or NULL. */
CLARUS_API const clarus_voice *clarus_language_find_voice(const clarus_language *language,
                                                          const char *id_or_name);

/* ---- parameters -------------------------------------------------------------------------------- */

/*
 * The engine's parameters, each an integer. Values outside a parameter's range are refused with
 * CLARUS_ERR_INVALID_ARGUMENT; clarus_param_range() tells the range. A change applies to text
 * pushed after it, even inside an open utterance, except the two output parameters, which can
 * change only between utterances.
 */
typedef enum clarus_param {
    /* -- the voice: set all eight at once with clarus_engine_set_voice() -- */
    CLARUS_PARAM_GENDER             = 0,    /* 0 male, 1 female                                    */
    CLARUS_PARAM_HEAD_SIZE          = 1,    /* 0..100: vocal tract size; larger is deeper          */
    CLARUS_PARAM_PITCH              = 2,    /* 0..100: baseline pitch, about 40..422 Hz            */
    CLARUS_PARAM_PITCH_RANGE        = 3,    /* 0..100: intonation; 0 is a monotone                 */
    CLARUS_PARAM_ROUGHNESS          = 4,    /* 0..100                                              */
    CLARUS_PARAM_BREATHINESS        = 5,    /* 0..100                                              */
    CLARUS_PARAM_RATE               = 6,    /* 0..250: speaking rate, about 70..1297 words a minute
                                               (50 is about 176)                                   */
    CLARUS_PARAM_VOLUME             = 7,    /* 0..100                                              */

    /* -- reading -- */
    CLARUS_PARAM_TEXT_MODE          = 16,   /* clarus_text_mode; default CLARUS_TEXT_NORMAL        */
    CLARUS_PARAM_READ_YEARS         = 17,   /* 1 (default): a four-digit number that could be a year
                                               is read as one ("1984": nineteen eighty-four)       */
    CLARUS_PARAM_ABBREVIATIONS      = 18,   /* 1: expand abbreviations from the language's
                                               abbreviation list; 0 (default): read them as written */
    CLARUS_PARAM_BUILTIN_DICTIONARY = 19,   /* 1 (default): use the language's built-in exception
                                               dictionary                                          */
    CLARUS_PARAM_CLARITY            = 20,   /* 0 (default) natural; 1 crisp consonants (no glottal
                                               stops, cross-word flaps or dropped /h/); 2 full
                                               clarity (no flapping at all), for very fast speech  */
    CLARUS_PARAM_PHONEME_EVENTS     = 21,   /* 1: deliver CLARUS_EVENT_PHONEME; 0 (default)        */
    CLARUS_PARAM_PAUSE_SCALE        = 22,   /* 50..250: percent of the language's own boundary
                                               pauses (comma, phrase, sentence); 100 (default)
                                               leaves them as the rules give them; explicit
                                               annotations (`p300) and SSML <break> are not scaled */

    /* -- output: between utterances only -- */
    CLARUS_PARAM_SAMPLE_RATE        = 32,   /* hertz: 8000, or 11025..48000; default 11025. Rates
                                               above 11025 are made by a fixed-point resampler     */
    CLARUS_PARAM_SAMPLE_FORMAT      = 33,   /* clarus_sample_format; default CLARUS_FORMAT_S16     */
    CLARUS_PARAM_WIDEBAND           = 34    /* 1: add the high band the 11,025 Hz synthesiser does
                                               not make, at sample rates above 11025; 0 (default) */
} clarus_param;

typedef enum clarus_text_mode {
    CLARUS_TEXT_NORMAL          = 0,        /* read words as words                                 */
    CLARUS_TEXT_SPELL           = 1,        /* spell every word letter by letter                   */
    CLARUS_TEXT_SPELL_ALL       = 2,        /* spell, and name every punctuation mark too          */
    CLARUS_TEXT_PHONETIC        = 3         /* spell with the phonetic alphabet ("alpha, bravo")   */
} clarus_text_mode;

typedef enum clarus_sample_format {
    CLARUS_FORMAT_S16           = 0,        /* int16_t, native byte order                          */
    CLARUS_FORMAT_F32           = 1         /* float in [-1, 1)                                    */
} clarus_sample_format;

/* The smallest and largest value a parameter accepts (either pointer may be NULL). */
CLARUS_API clarus_status clarus_param_range(clarus_param param, int32_t *min, int32_t *max);

/* ---- events ------------------------------------------------------------------------------------ */

typedef enum clarus_event_type {
    CLARUS_EVENT_AUDIO          = 1,        /* samples, sample_count                               */
    CLARUS_EVENT_MARK           = 2,        /* a mark was reached: id, name                        */
    CLARUS_EVENT_PHONEME        = 3,        /* a phoneme begins: name, mouth (opt-in:
                                               CLARUS_PARAM_PHONEME_EVENTS)                        */
    CLARUS_EVENT_SOUND          = 4,        /* an SSML <audio> clip is due: name is its src; play it
                                               here                                                */
    CLARUS_EVENT_END            = 5         /* the utterance is complete; nothing follows          */
} clarus_event_type;

/* The shape of the mouth during a phoneme, for lip-sync and talking heads; each 0..255. */
typedef struct clarus_mouth {
    uint8_t height;
    uint8_t width;
    uint8_t upturn;
    uint8_t jaw_open;
    uint8_t teeth_upper;                    /* upper teeth visible                                 */
    uint8_t teeth_lower;                    /* lower teeth visible                                 */
    uint8_t tongue;                         /* tongue position                                     */
    uint8_t lip_tension;
} clarus_mouth;

typedef struct clarus_event {
    clarus_event_type type;
    uint32_t     sample_rate;               /* the rate the utterance is spoken at, hertz          */
    uint64_t     offset;                    /* samples of this utterance delivered before the
                                               event: where it falls in the audio                  */

    /* CLARUS_EVENT_AUDIO */
    const void  *samples;                   /* sample_count samples of CLARUS_PARAM_SAMPLE_FORMAT:
                                               const int16_t * or const float *                    */
    size_t       sample_count;

    /* CLARUS_EVENT_MARK, CLARUS_EVENT_PHONEME, CLARUS_EVENT_SOUND */
    int32_t      id;                        /* MARK: the number of a numbered mark
                                               (clarus_engine_push_mark); 0 else                   */
    const char  *name;                      /* MARK: the name of a named mark (SSML <mark>), or NULL
                                               for a numbered one. PHONEME: the phoneme's symbol,
                                               "_" for silence. SOUND: the clip's source. UTF-8.   */

    /* CLARUS_EVENT_PHONEME */
    clarus_mouth mouth;
} clarus_event;

/* What an event handler answers. */
enum {
    CLARUS_CONTINUE = 0,
    CLARUS_STOP     = 1                     /* abandon the utterance: the call in progress returns
                                               CLARUS_ERR_CANCELLED                                */
};

/*
 * Receives every event of an engine, on the thread that called into the engine, in stream order.
 * It may block (that is how a slow consumer paces synthesis). Return CLARUS_CONTINUE, or
 * CLARUS_STOP to abandon the utterance.
 */
typedef int (*clarus_event_fn)(void *user, const clarus_event *event);

/* ---- engines ----------------------------------------------------------------------------------- */

typedef struct clarus_engine clarus_engine;

/*
 * Makes an engine for a language (a tag as clarus_language_find takes it; NULL for the default
 * language), with the language's default voice and every other parameter at its default.
 * Cheap: language data is compiled into the library, shared and never copied.
 * CLARUS_ERR_UNSUPPORTED if no language of this build matches the tag.
 */
CLARUS_API clarus_status clarus_engine_new(const char *language, clarus_engine **engine);

/* Frees an engine and everything it holds. NULL is allowed. Not while a call is in progress on
   it: cancel, and let that call return first. */
CLARUS_API void clarus_engine_free(clarus_engine *engine);

/* Where the engine's events go. With no handler (the default) audio is synthesized and dropped. */
CLARUS_API clarus_status clarus_engine_set_handler(clarus_engine *engine, clarus_event_fn handler,
                                                   void *user);

/*
 * Makes the engine as new for its current language: no input, the language's default voice and
 * every parameter at its default. The handler and the dictionaries in use are kept.
 */
CLARUS_API clarus_status clarus_engine_reset(clarus_engine *engine);

/* -- language and voice -- */

/* The language the engine speaks. */
CLARUS_API const clarus_language *clarus_engine_language(const clarus_engine *engine);

/*
 * Switches to another language (a tag, as clarus_language_find takes it) for text pushed from
 * now on. The eight voice parameters are kept as they are; call clarus_engine_set_voice() to
 * take one of the new language's own voices. CLARUS_ERR_UNSUPPORTED if no language matches.
 */
CLARUS_API clarus_status clarus_engine_set_language(clarus_engine *engine, const char *language);

/*
 * Loads a built-in voice: its eight values become the voice parameters, and it becomes the base
 * that relative inline changes (SSML <prosody>, `vs+10) work from. A voice of another language
 * switches the engine to that language as well.
 */
CLARUS_API clarus_status clarus_engine_set_voice(clarus_engine *engine, const clarus_voice *voice);

/* The built-in voice most recently loaded (the language's default voice at first). */
CLARUS_API const clarus_voice *clarus_engine_voice(const clarus_engine *engine);

/* -- parameters -- */

CLARUS_API clarus_status clarus_engine_set_param(clarus_engine *engine, clarus_param param,
                                                 int32_t value);
CLARUS_API clarus_status clarus_engine_get_param(const clarus_engine *engine, clarus_param param,
                                                 int32_t *value);

/* -- speaking -- */

/* Flags for the text functions. */
enum {
    CLARUS_INPUT_ANNOTATIONS = 1u << 0,     /* obey backquote annotations in the text              */
    CLARUS_INPUT_SSML        = 1u << 1      /* the text is one complete SSML document (annotations
                                               in it are obeyed); not with the flag above         */
};

/*
 * Speaks one utterance: synthesizes the text and returns when every event of it, ending with
 * CLARUS_EVENT_END, has been delivered to the handler. The same as push_text then finish.
 * CLARUS_OK; CLARUS_ERR_CANCELLED; CLARUS_ERR_SYNTHESIS (nothing could be spoken; END was still
 * delivered); CLARUS_ERR_BUSY if an utterance begun with push_text is open.
 */
CLARUS_API clarus_status clarus_engine_speak(clarus_engine *engine, const char *text,
                                             size_t length, unsigned flags);

/*
 * Adds text to the open utterance, opening one if none is open, and speaks every complete
 * sentence of it now (events are delivered during the call). Text that may continue is held for
 * the next push or the finish. With CLARUS_INPUT_SSML, the text must be a whole document.
 */
CLARUS_API clarus_status clarus_engine_push_text(clarus_engine *engine, const char *text,
                                                 size_t length, unsigned flags);

/* Adds a numbered mark at this point of the open utterance (opening one if none is open). A
   CLARUS_EVENT_MARK with this id is delivered when the audio reaches it. */
CLARUS_API clarus_status clarus_engine_push_mark(clarus_engine *engine, int32_t id);

/*
 * Ends the open utterance: speaks what is held, delivers the remaining events and
 * CLARUS_EVENT_END. With no utterance open it does nothing and returns CLARUS_OK. Returns as
 * clarus_engine_speak does.
 */
CLARUS_API clarus_status clarus_engine_finish(clarus_engine *engine);

/*
 * Stops the engine. Thread-safe and asynchronous-safe: may be called from any thread, including
 * the event handler, at any time. The call in progress on the engine, if any, returns
 * CLARUS_ERR_CANCELLED within a few milliseconds of audio; the open utterance, if any, is
 * discarded (the next push or finish returns CLARUS_ERR_CANCELLED once to say so). A cancel
 * made while the engine is idle with no utterance open has no effect. Never blocks.
 */
CLARUS_API void clarus_engine_cancel(clarus_engine *engine);

/*
 * The phonetic transcription of a text, as the engine would speak it, instead of audio: the
 * phonemes in the notation of docs/NOTATION.md with stress, syllables and phrase boundaries.
 * No audio is made and the handler receives only the marks. *phonemes is a NUL-terminated UTF-8
 * string to be freed with clarus_free(). CLARUS_ERR_BUSY if an utterance is open.
 */
CLARUS_API clarus_status clarus_engine_phonemize(clarus_engine *engine, const char *text,
                                                 size_t length, unsigned flags, char **phonemes);

/* ---- pronunciation dictionaries ---------------------------------------------------------------- */

/*
 * A user dictionary: entries that change how words of one language are read. An engine uses at
 * most one dictionary per language (clarus_engine_use_dict) and looks words up in it before its
 * own rules. A dictionary may be shared by any number of engines, and may be changed while in
 * use, from any thread: lookups always see a consistent table.
 */
typedef struct clarus_dict clarus_dict;

typedef enum clarus_dict_table {
    CLARUS_DICT_WORDS         = 0,  /* whole words, matched exactly: "Clarus" -> "Clarus" read as
                                       `[.1klE.0r@s]", or -> "Klarus"                             */
    CLARUS_DICT_ROOTS         = 1,  /* stems that take the language's endings ("walk" serves
                                       "walked", "walking"); not every language has one            */
    CLARUS_DICT_ABBREVIATIONS = 2,  /* abbreviations, expanded with CLARUS_PARAM_ABBREVIATIONS
                                       ("approx." -> "approximately")                             */
    CLARUS_DICT_EXTENDED      = 3   /* a second table of words, consulted after the first; for the
                                       languages that have one                                     */
} clarus_dict_table;

/* A new, empty dictionary for a language (a tag, as clarus_language_find takes it). */
CLARUS_API clarus_status clarus_dict_new(const char *language, clarus_dict **dict);

/* Releases the caller's reference. Engines using the dictionary keep it alive. NULL is allowed. */
CLARUS_API void clarus_dict_free(clarus_dict *dict);

CLARUS_API const clarus_language *clarus_dict_language(const clarus_dict *dict);

/* True if the dictionary's language has this table. */
CLARUS_API int clarus_dict_has_table(const clarus_dict *dict, clarus_dict_table table);

/*
 * Adds an entry, or replaces the entry with this exact key (case-sensitive). The value is text
 * as the reader should see it in place of the key; it may hold annotations such as a
 * pronunciation (`[...]). A key is at most 128 bytes and a value 512; longer ones are cut at a
 * character boundary. CLARUS_ERR_UNSUPPORTED if the language has no such table.
 */
CLARUS_API clarus_status clarus_dict_set(clarus_dict *dict, clarus_dict_table table,
                                         const char *key, const char *value);

/* Removes the entry with this key. CLARUS_ERR_NOT_FOUND if there was none. */
CLARUS_API clarus_status clarus_dict_remove(clarus_dict *dict, clarus_dict_table table,
                                            const char *key);

/* The value of the entry with this key, as a string to free with clarus_free().
   CLARUS_ERR_NOT_FOUND if there is none. */
CLARUS_API clarus_status clarus_dict_lookup(const clarus_dict *dict, clarus_dict_table table,
                                            const char *key, char **value);

/* How many entries a table holds. */
CLARUS_API size_t clarus_dict_count(const clarus_dict *dict, clarus_dict_table table);

/* Calls fn for every entry of a table, in the order the keys were first added; stops early when
   fn returns non-zero. The strings are valid during the call. */
typedef int (*clarus_dict_fn)(void *user, const char *key, const char *value);
CLARUS_API clarus_status clarus_dict_foreach(const clarus_dict *dict, clarus_dict_table table,
                                             clarus_dict_fn fn, void *user);

/*
 * Merges a file into a table: UTF-8 text, one entry a line, key TAB value; blank lines and lines
 * without a tab are skipped, and a key already present is replaced. All or nothing: on error the
 * table is unchanged. CLARUS_ERR_IO if the file cannot be read.
 */
CLARUS_API clarus_status clarus_dict_load(clarus_dict *dict, clarus_dict_table table,
                                          const char *path);

/* Writes a table to a file in the format clarus_dict_load() reads, replacing the file. */
CLARUS_API clarus_status clarus_dict_save(const clarus_dict *dict, clarus_dict_table table,
                                          const char *path);

/* Makes the engine look words of the dictionary's language up in this dictionary, in place of
   the one it used for that language before (if any). The engine keeps its own reference. */
CLARUS_API clarus_status clarus_engine_use_dict(clarus_engine *engine, clarus_dict *dict);

/* Stops the engine using a dictionary for a language (a tag; NULL: for every language). */
CLARUS_API clarus_status clarus_engine_drop_dict(clarus_engine *engine, const char *language);

#ifdef __cplusplus
}
#endif

#endif /* CLARUS_H */
