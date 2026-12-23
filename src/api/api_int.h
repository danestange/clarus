/*
 * api/api_int.h -- the library API's own declarations. Private to src/api.
 *
 * The API (include/clarus.h) is a thin, synchronous layer over the engine core (engine/engine.h):
 * a clarus_engine owns one clarus_core and calls it on the caller's thread. It adds what the core
 * leaves to its caller: languages and voices by name, parameters that persist between utterances,
 * UTF-8 at every boundary, SSML, a cancel that is safe from any thread, and events with sample
 * offsets. It starts no thread and holds no lock, except the one that builds the table of
 * languages once.
 *
 * Settings reach the core as control items (utt/ctl.h) placed ahead of the text they govern,
 * exactly as the ECI layer sends them (src/eci/input.c): a full resend (text/annot.h
 * clarus_annot_resend) for a language of the standard lineage when the engine is new, reset, or
 * after a cancel or a change of built-in voice, and only what differs otherwise. The same calls
 * therefore produce the same samples through either interface.
 *
 * Layer 8, beside src/eci; the two never see each other.
 */
#ifndef CLARUS_API_INT_H
#define CLARUS_API_INT_H

#include <stdatomic.h>

#include "clarus.h"

#include "base/base.h"
#include "engine/engine.h"
#include "lang/catalog.h"
#include "lang/lang.h"
#include "lang/langdata.h"
#include "text/annot.h"
#include "text/dict.h"
#include "utt/ctl.h"

enum { API_VOICES = CLARUS_CATALOG_VOICES };

/* ---- languages (library.c) --------------------------------------------------------------------- */

/* One language of the build. `pub` comes first: a const clarus_language * the API hands out is
   the address of an api_lang. */
typedef struct api_lang {
    clarus_language    pub;
    const clarus_lang *lang;            /* the registry's entry                                     */
    clarus_langdata    data;            /* its pack, opened                                         */
    uint32_t           id;              /* the language word, code-set byte zero                    */
    bool               later;           /* CLARUS_LF_LATER_LINEAGE                                  */
    char               tag[16];         /* storage for pub.tag when derived from the compact tag    */
    clarus_voice       voice[API_VOICES];
} api_lang;

/* Internal users receive an opened language. The public listing and
   tag lookup use only the immutable catalog in library.c. */
const api_lang *api_lang_of(const clarus_language *pub);  /* NULL if pub is not one of ours        */
const api_lang *api_lang_by_id(uint32_t id);              /* code-set byte ignored; NULL if none   */
const api_lang *api_lang_find(const char *tag);           /* clarus_language_find's rule          */
/* Catalog IDs excluding any failed opens, up to cap. */
size_t          api_lang_ids(uint32_t *ids, size_t cap);

/* ---- conversions (text.c) ---------------------------------------------------------------------- */

/* The length of a text argument: n, or strlen when n is CLARUS_NUL_TERMINATED. */
size_t api_length(const char *text, size_t n);

/* Appends s[0..n) to *out with every ill-formed UTF-8 sequence replaced by U+FFFD. 0 or
   CLARUS_E_NOMEM. */
int    api_utf8_clean(const uint8_t *s, size_t n, clarus_buf *out);

/* Appends the annotated UTF-8 text that an SSML document reads as (ssml/ssml.h), for an engine
   in `language` speaking built-in voice `preset` (1..8) at `volume`. 0 or CLARUS_E_NOMEM; a
   document the reader refuses reads as nothing. */
int    api_ssml(const api_lang *language, int preset, int volume, const uint8_t *doc, size_t n,
                clarus_buf *out);

/* A core error as a status. */
clarus_status api_status(int rc);

/* ---- engines (engine.c) ------------------------------------------------------------------------ */

/* The settings, in the order the ECI layer sends them (src/eci/eci_int.h ECI_S_*): the same order
   gives the same stream. Three (phrase prediction, pause mode, romaniser) are not offered by this
   API and stay at their defaults. */
enum {
    S_RATE = 0, S_WIDEBAND, S_PRESET,
    S_GENDER, S_HEAD, S_PITCH, S_FLUCT, S_ROUGH, S_BREATH, S_SPEED, S_VOLUME,
    S_TEXT_MODE, S_YEARS, S_ABBREV, S_PHRASE_PRED, S_BUILTIN, S_PAUSE_MODE, S_PHONEMES,
    S_ROMANISER, S_CLARITY,
    S_N
};
#define S_VOICE0 S_GENDER
#define S_ALL    ((1u << S_N) - 1)

struct clarus_engine {
    clarus_core        *core;
    const api_lang     *lang;           /* the language the next text is read in                    */
    const clarus_voice *voice;          /* the built-in voice last loaded                           */
    int32_t             v[S_N];         /* the parameters as the caller set them                    */
    int32_t             pause_scale;    /* CLARUS_PARAM_PAUSE_SCALE (not an ECI setting)           */
    int32_t             format;         /* clarus_sample_format                                     */
    clarus_event_fn     handler;
    void               *user;

    /* What the core has been told: language, and the settings whose bit is in `known`. */
    uint32_t            sent_lang;
    uint32_t            sent_known;
    int32_t             sent_v[S_N];
    bool                resend;         /* a full resend is due with the next input                 */
    uint32_t            dirty;          /* settings changed through the API in the open utterance   */
    bool                lang_dirty;     /* the language was changed through the API, likewise       */
    bool                annotated;      /* the open utterance has had annotated text (or SSML)      */

    bool                open;           /* an utterance is open                                     */
    bool                in_call;        /* a call is in progress on the engine (re-entrance guard)  */
    atomic_int          busy;           /* in_call, as other threads see it                         */
    atomic_int          cancel_req;     /* clarus_engine_cancel since the last call began           */
    atomic_int          cancel_hit;     /* ... and it cancelled the core during a call              */

    /* The utterance being delivered. */
    uint64_t            offset;         /* samples delivered                                        */
    uint32_t            utt_rate;
    int32_t             utt_format;
    uint32_t           *fbuf;           /* conversion to CLARUS_FORMAT_F32: the floats' bits        */
    size_t              fcap;
    clarus_buf          name;           /* a mark's or a phoneme's name as UTF-8                    */
    clarus_buf         *report;         /* the transcription, while clarus_engine_phonemize runs    */
    bool                stopped;        /* the handler answered CLARUS_STOP                         */
    int                 core_err;       /* an error met inside the sink                             */
};

#endif /* CLARUS_API_INT_H */
