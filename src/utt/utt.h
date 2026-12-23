/*
 * utt/utt.h -- the utterance representation: one clarus_stretch per stretch of speech.
 *
 * A stretch is a maximal run of frames on one millisecond clock starting at 0 (normally one
 * sentence with its closing pause). In this engine an analysis unit and a stretch coincide: a
 * language's text analysis yields one clarus_stretch per spoken stretch.
 *
 * Hierarchy: phrases, words, syllables, two-piece segments (transition + interior), and sparse
 * breakpoint targets, linked via indices rather than synchronization tiers; only segments and
 * points carry time. A syllable belongs to the word in which it ends, and in French liaisons may
 * start with a segment whose `word` lies in the preceding word (clarus_seg.link), so a segment's
 * word need not match its syllable's word and a word may have zero syllables of its own.
 *
 * Field annotations:
 *   [o]  observable: exported in level/trace files (segments --detail / streams) and consumed
 *        by acoustic models;
 *   [r]  emitted in phoneme reports (eciGeneratePhonemes);
 *   [d]  derived from [o] fields by shared engine/level code (populated identically for native
 *        stretches and stretches loaded from segment trace files);
 *   [p]  private to the engine; never exported or read as a model feature;
 *   [a]  text-analysis metadata (e.g. closed-class/verb word class) not carried by level files.
 * Acoustic stages (model/) may read only [o], [d], and [a] fields, ensuring forced-level runs
 * see the exact same stage inputs as free runs (docs/DESIGN.md).
 *
 * Category/level codes (w_type, w_step, w_emph, p_type, p_nuclear, p_phrase, p_boundary,
 * w_accent, w_break, p_break) are resolved symbolically via the language's "codes" pack section
 * (pack/schema.h clarus_pk_code; text/front.h clarus_front_code) rather than hardcoded magic numbers.
 *
 * Who fills what:
 *   text analysis (a language, S1 to S5)   phrase, word, syl, phone, brk, ctl, close
 *   engine driver on unit handoff          voice[] and word->voice via model/vstate.h;
 *                                          brk.voided; word->carry via clarus_feat_carry
 *   realisation (model/realise.h)          seg: sound, of, onset, kind, stress, positions; syl.seg0
 *   realisation (closing pause)            seg.final: plan's last segment (clarus_realise_close)
 *   timing (model/dur.h)                   seg: start, dur, lead, fold, tail; boundary brk.ms
 *   intonation, targets (model/)           point log via engine driver on observed or forced runs
 *   engine driver during execution         setup[], seg.setup, seg.flush, first_seg, progress
 *
 * Layer 2.
 */
#ifndef CLARUS_UTT_H
#define CLARUS_UTT_H

#include "base/base.h"
#include "base/arena.h"
#include "pack/schema.h"
#include "seam/frame.h"
#include "utt/ctl.h"

#define CLARUS_NONE      0xFFFFu   /* "no index": a pause's syllable and word, an absent break ...   */
#define CLARUS_OF_INSERTED 0xFFFEu /* clarus_seg.of: the sound stands for no phoneme (printed `inserted`) */

enum { CLARUS_POS_ONLY = 0, CLARUS_POS_FIRST, CLARUS_POS_MID, CLARUS_POS_LAST };        /* printed only/first/mid/last */
/* Printed -, h, glottal, hh. CLARUS_ONSET_HH marks the Finnish doubled-h onset where two 'h' sounds
   occur sequentially and the first has no standalone segment. */
enum { CLARUS_ONSET_NONE = 0, CLARUS_ONSET_H, CLARUS_ONSET_GLOTTAL, CLARUS_ONSET_HH };
enum { CLARUS_SEG_PHONE = 0, CLARUS_SEG_PAUSE, CLARUS_SEG_CLOSING_PAUSE };

/* ---- the voice in force ---------------------------------------------------------------------- */

/* Engine-side working voice state at a stream position (independent of ECI parameter getters,
   since inline annotations update this without altering getters). */
typedef struct clarus_voice_state {
    int32_t v[8];           /* gender, head size, pitch baseline, pitch fluctuation, roughness,
                               breathiness, speed, volume; engine units                            */
    int32_t base[8];        /* in-text preset base used by relative and named voice annotations    */
    int32_t preset;         /* 1..8                                                                */
    int32_t work[9];        /* [o] working parameters indexed by CLARUS_VW_* (v_gender .. v_volume)
                               consumed by acoustic stages. work[CLARUS_VW_SPEED] is integer P%. In
                               later-lineage languages v_pitch and v_volume use fixed-point
                               scale CLARUS_VW_FRAC (10,000)                                          */
    int32_t rate_hz;        /* the synthesiser's rate in force: 8000 or 11025                      */
    uint8_t fresh;          /* later lineage: pitch has not yet been explicitly set since creation,
                               so the engine's own starting pitch applies (model/vstate.c)         */
    uint8_t frac;           /* [d] 1: work[CLARUS_VW_PITCH] and work[CLARUS_VW_VOLUME] are held times
                               CLARUS_VW_FRAC, as in a later-lineage language. The level files'
                               writer prints the two as decimal fractions when this is set or the
                               language's facts say CLARUS_LF_LATER_LINEAGE; the reader sets it, so
                               that a file read with no language at hand is written back as it was */
} clarus_voice_state;

enum {                      /* clarus_voice_state.work: the tool's columns in its order */
    CLARUS_VW_GENDER = 0,      /* v_gender                                              */
    CLARUS_VW_HEAD,            /* v_head                                                */
    CLARUS_VW_PITCH,           /* v_pitch: tenths of a hertz                            */
    CLARUS_VW_RANGE,           /* v_range                                               */
    CLARUS_VW_ROUGH,           /* v_rough                                               */
    CLARUS_VW_BREATH,          /* v_breath                                              */
    CLARUS_VW_SPEED,           /* v_speed: per cent                                     */
    CLARUS_VW_GAIN,            /* v_gain: the part of the volume applied as a gain      */
    CLARUS_VW_VOLUME,          /* v_volume: the part applied as an output multiplier    */
    CLARUS_VW_N
};
#define CLARUS_VW_FRAC 10000   /* scale of v_pitch and v_volume in a later-lineage language */

/* ---- what text analysis produces ------------------------------------------------------------- */

typedef struct clarus_phrase {             /* an intonational phrase */
    uint16_t word0, nword;              /* [d] its words                                           */
    int16_t  type;                      /* [o] p_type: the kind of phrase                          */
    int16_t  nuclear;                   /* [o] p_nuclear                                           */
    int16_t  tone;                      /* [o] p_phrase: the phrase tone                           */
    int16_t  boundary;                  /* [o] p_boundary                                          */
    int16_t  brk;                       /* [o] p_break: the break index at its end                 */
    uint8_t  final_tone;                /* [p] a phrase-final tone annotation: CLARUS_C_PHRASE_TONE's value, or 0 */
    uint8_t  reserved;
} clarus_phrase;

enum {                                  /* clarus_word.flags */
    CLARUS_W_PRON    = 1u << 0,            /* its phones came from a pronunciation annotation          */
    CLARUS_W_LETTER  = 1u << 1,            /* a letter or digit said by name                           */
    CLARUS_W_ACCENT2_ZERO = 1u << 2        /* accent2 holds an explicit 0 (e.g. Japanese literal readout
                                           of a rejected annotation) rather than an unset "-"; preserves
                                           formatting fidelity on round-trip                       */
};

/* clarus_word.wclass, in an order a model may cut with one threshold: nothing known, a word of a
   closed class (articles, pronouns, prepositions and the like), any other word, a verb. Values
   4 to 31 are a language's own finer kinds, named in its lang/<family>/src (French's are
   lang/fr/src/fr.h, FL_WC_*, and keep 1 to 3 their meaning here); CLARUS_WC_N is the limit. */
enum { CLARUS_WC_NONE = 0, CLARUS_WC_FUNCTION, CLARUS_WC_CONTENT, CLARUS_WC_VERB, CLARUS_WC_N = 32 };

typedef struct clarus_word {
    uint16_t phrase;                    /* [o]                                                      */
    uint16_t syl0, nsyl;                /* [d] its syllables: those that end in it. nsyl is 0 for a
                                           word all of whose sounds are carried over into the next
                                           word's first syllable (clarus_seg.link)                     */
    int16_t  accent;                    /* [o] w_accent: language word accent level                 */
    int16_t  type;                      /* [o] w_type                                               */
    int16_t  step;                      /* [o] w_step                                               */
    int16_t  emph;                      /* [o] w_emph: the emphasis an annotation asked for         */
    int16_t  brk;                       /* [o] w_break: strength of the break allowed after it      */
    int8_t   level;                     /* [r] the mark the report prints before it: -1 for `00,
                                           0, 1 (nothing printed), 2, 3, 4                         */
    uint8_t  flags;                     /* [p] CLARUS_W_*                                              */
    uint8_t  shape;                     /* [p] accent shape asked for by annotation, or 0           */
    uint8_t  after[16];                 /* [r] what the report prints after it: punctuation, zero-
                                           terminated ("." "," "..." and so on), or empty          */
    uint16_t ctl0, nctl;                /* [p] the control items that stand between the word before
                                           and this one, in the order of the stream: marks, in-stream
                                           voice settings, reading settings, and the items that made
                                           the pauses below. Where a mark among them falls is
                                           utt/ctl.h's rule: before a pause that an annotation or a
                                           change of voice makes if the mark stands before the item
                                           that made it (clarus_break.ctl), otherwise before the word's
                                           first segment                                            */
    uint16_t brk_before;                /* [p] index of the first pause due before this word; it has
                                           nbrk_before of them, brk[brk_before ...], each a segment
                                           of its own in that order. Meaningless when the count is 0 */
    uint16_t voice;                     /* [d] index into voice[]: the voice in force for it, set by
                                           the driver when the unit is handed over; the working
                                           numbers there are [o]                                    */
    uint8_t  carry;                     /* [d] clarus_carry (model/feat.h): where the syllable spoken
                                           just before this word stood in its own phrase, whichever
                                           phrase, stretch or utterance that was                    */
    uint8_t  wclass;                    /* [a] CLARUS_WC_*: the word's class as our text analysis sees
                                           it; CLARUS_WC_NONE where the language fills nothing          */
    uint8_t  nbrk_before;               /* [p] pauses before this word. Adjacent pauses stay separate
                                           rows (`One, `p300 two.` emits boundary 150 then `p300;
                                           `One `p300 `p200 two.` emits two annotation pauses).
                                           When an annotation pause precedes punctuation (`One `p300,
                                           two.` or `One two `p300.`), text analysis emits only the
                                           annotation pause.                                        */
    int16_t  accent2;                   /* [o] w_accent2: the second level number of a Japanese
                                           word; 0 in the other languages (printed as a hyphen)     */
    int32_t  chars;                     /* [o] chars: cumulative input characters consumed up to the
                                           end of this word's token (control items contribute their
                                           src_len); CLARUS_NO_CHARS on non-final words of a multi-word
                                           expansion                                                */
    int32_t  chars_src;                 /* [o] chars_src: the same count made in the text as the
                                           caller wrote it, before a script converter (Japanese; a
                                           two-byte character counts one, and 0 is a count like any
                                           other). CLARUS_NO_CHARS in every other language, and that is
                                           what clarus_stretch_add_word leaves here                    */
    uint32_t src_off, src_len;          /* [p] where its token stood in the unit's input; diagnostics */
} clarus_word;

#define CLARUS_NO_CHARS (-1)               /* clarus_word.chars and chars_src, clarus_break.chars and
                                           chars_src: printed as a hyphen */

typedef struct clarus_syl {
    uint16_t word;                      /* [o] the word in which it ends (the `word` column of its
                                           last sound)                                              */
    uint16_t phone0, nphone;            /* [r] its phones                                           */
    uint16_t seg0, nseg;                /* [d] its segments, once realised                          */
    uint8_t  stress;                    /* [o] syll_stress: 0 none, 1 primary, 2 secondary, 3 Mandarin */
    uint8_t  tone;                      /* [r] pitch accent (Japanese) or lexical tone (Mandarin), else 0 */
} clarus_syl;

enum {                                  /* clarus_phone.flags */
    CLARUS_PH_LATENT = 1u << 0             /* a latent liaison consonant (printed with an underscore)  */
};

typedef struct clarus_phone {              /* one symbol of the report, after phrase-level phonology   */
    uint16_t ph;                        /* [r] phoneme id: index into the language's "phonemes"     */
    uint16_t syl;                       /* [r]                                                      */
    uint8_t  flags;                     /* [p] CLARUS_PH_*                                             */
    uint8_t  reserved[3];
} clarus_phone;

/* A pause the text asks for. Text analysis records where and why; realisation turns each into a
   pause segment and timing gives it its pieces.

   Acoustic stages read only the three observable pause fields: kind (`pause`), pre-speed target
   duration (`pause_ms`), and source punctuation/annotation text (`pause_text`). The finer
   clarus_break_kind is private ([p]) to text analysis and report formatting. */
enum {                      /* clarus_break.pause: observable pause classes */
    CLARUS_PAUSE_BOUNDARY = 1, /* `boundary`: phrase or stretch end */
    CLARUS_PAUSE_ANNOTATION,   /* `annotation`: explicit pause annotation (including mode `p1) */
    CLARUS_PAUSE_VOICE         /* `voice`: head-size change in mid-sentence */
};

enum { CLARUS_PAUSE_TEXT_N = 24 };     /* clarus_break.text: 23 bytes and a zero */

typedef enum clarus_break_kind {
    CLARUS_BK_COMMA = 1,       /* a comma-class mark inside the stretch                                */
    CLARUS_BK_SEMICOLON,       /* closes the stretch; continuation melody                              */
    CLARUS_BK_SENTENCE,        /* full stop, question mark, exclamation mark, colon: closes the stretch */
    CLARUS_BK_COMMIT,          /* the end of committed input with no punctuation                        */
    CLARUS_BK_SETTING,         /* a closing setting in mid-sentence                                     */
    CLARUS_BK_FORCED,          /* the forced close of an over-long unit                                 */
    CLARUS_BK_ANNOT,           /* a pause annotation                                                    */
    CLARUS_BK_HEAD_SIZE,       /* the short pause a changed head size inserts                           */
    CLARUS_BK_PREDICTED,       /* a predicted phrase break                                              */
    CLARUS_BK_MODE             /* minimal `p1 pause inserted by pause mode 2 (ECI parameter 33)       */
} clarus_break_kind;

typedef struct clarus_break {
    uint8_t  kind;          /* [p] clarus_break_kind                                                    */
    uint8_t  pause;         /* [o] `pause`: CLARUS_PAUSE_*                                              */
    uint8_t  in_phrase;     /* [o] 1: the pause lies inside the phrase around it (seen of a pause
                               annotation, a change of head size and a predicted break); 0: it lies
                               between phrases or ends the stretch                                  */
    uint8_t  voided;        /* [d] set by the engine driver on an CLARUS_BK_HEAD_SIZE break whose
                               setting repeated the head size in force: no pause is emitted.
                               Realisation skips voided breaks.                                      */
    uint16_t phrase;        /* [o] the phrase it lies in when in_phrase, else CLARUS_NONE               */
    uint16_t after_word;    /* [p] the word it follows, or CLARUS_NONE at the start of the stretch      */
    uint16_t ctl;           /* [p] the control item that made it (a pause or head-size annotation),
                               an index into ctl[], or CLARUS_NONE. It is also where the pause stands
                               in the order of the stream: the marks before it among its word's
                               items (or the items after the last word) fall where it begins        */
    uint16_t reserved;
    int32_t  ms;            /* [o] `pause_ms`: the length meant, in milliseconds before the speed is
                               applied. For an annotation pause, the annotation's number, which
                               text analysis writes. For a boundary pause it is a length, a number
                               that defines sound, and so it is nowhere in a language's code or
                               tables: text analysis leaves CLARUS_MS_MODEL and stage D fills it from
                               the timing model's measured output for the boundary's context
                               (model/dur.h, clarus_dur_pause), before the pause is timed. A stretch
                               read from a file has the file's number. 0 where the tool prints a
                               hyphen (a `voice` pause)                                             */
    int32_t  chars;         /* [o] `chars` of the pause's row, or CLARUS_NO_CHARS                       */
    int32_t  chars_src;     /* [o] `chars_src` of the pause's row (Japanese), or CLARUS_NO_CHARS, which
                               is what clarus_stretch_add_break leaves here                            */
    uint8_t  text[CLARUS_PAUSE_TEXT_N];
                            /* [o] `pause_text`: the mark or the annotation standing there, zero-
                               terminated; empty where the tool prints a hyphen. The longest the
                               tool can print is a pause annotation with a ten-digit number, twelve
                               bytes; anything longer is cut                                        */
} clarus_break;

#define CLARUS_MS_MODEL (-1)   /* clarus_break.ms of a boundary pause before stage D has given it its length */

/* Why the stretch ends. */
typedef enum clarus_close_kind {
    CLARUS_CLOSE_SENTENCE = 1, CLARUS_CLOSE_SEMICOLON, CLARUS_CLOSE_COMMIT, CLARUS_CLOSE_SETTING, CLARUS_CLOSE_FORCED
} clarus_close_kind;

/* ---- what the acoustic stages add ------------------------------------------------------------ */

typedef struct clarus_seg {                /* what one request to the frame generator covers           */
    /* realisation (L3) */
    uint16_t sound;                     /* [o] sound id: index into the language's "sounds"; the
                                           pause is CLARUS_SOUND_PAUSE                                 */
    uint16_t of;                        /* [o] the phoneme id this sound is a part or a variant of,
                                           CLARUS_OF_INSERTED, or CLARUS_NONE where nothing was noted     */
    uint8_t  onset;                     /* [o] CLARUS_ONSET_*: a sound folded into its lead            */
    uint8_t  kind;                      /* [d] CLARUS_SEG_*                                            */
    uint8_t  stress;                    /* [o] the stress digit the sound carries                   */
    uint8_t  syl_pos, word_pos, phrase_pos;     /* [o] CLARUS_POS_*: where the segment stands among
                                           the segments of its syllable, word and phrase. A pause in
                                           a phrase is one of the phrase's segments and has a
                                           phrase_pos; a position in a unit the segment is not in
                                           means nothing and is left 0                              */
    uint16_t syl, word, phrase;         /* [o] CLARUS_NONE on a pause (a pause in a phrase keeps it)   */
    uint16_t brk;                       /* [p] for a pause: its clarus_break; else CLARUS_NONE            */
    uint16_t voice;                     /* [d] index into voice[]: its word's. A pause is inside no
                                           voice span (the tool prints nine hyphens); it is given
                                           the voice of the last sound before it, whose speed scales
                                           its silence, or the first word's when it begins the
                                           stretch                                                  */
    uint16_t setup;                     /* [d] index into setup[]: setup used for this segment.
                                           Pauses keep the active setup before them so mid-sentence
                                           voice changes after a pause flush on the following word's
                                           first sound; initial pauses take the first word's setup
                                           so nothing flushes initially; `link` segments take the
                                           following word's setup.                                  */
    /* timing (L4): whole milliseconds on the stretch's clock. `lead` is the pre-interior transition
       piece (plus any two-piece fold); `dur` is total segment duration; `tail` is release length. */
    clarus_ms   start;                     /* [o] start_ms                                             */
    clarus_ms   dur;                       /* [o] dur_ms: the sum of its pieces                        */
    clarus_ms   lead;                      /* [o] lead_ms: everything before the sound's own span      */
    clarus_ms   fold;                      /* [o] first part of a two-piece lead, or 0 for single-piece.
                                           Distinct from CLARUS_ONSET_H (folded /h/ leads are usually
                                           single-piece, whereas two-piece leads occur in vowel-vowel
                                           or liquid/glide transitions such as "away"); split logic
                                           is owned by stage D (model/dur.h)                        */
    clarus_ms   tail;                      /* [o] the second piece of the sound's own span, 0 when it
                                           has one: where a stop's release begins                   */
    uint8_t  timed;                     /* [p] CLARUS_SEG_LEAD_SET, CLARUS_SEG_LEAD_FINAL, CLARUS_SEG_DUR_SET */
    uint8_t  flush;                     /* [o] its request flushed the frames owed (set-up change)  */
    uint8_t  final;                     /* [o] the last segment of the stretch                      */
    uint8_t  link;                      /* [d] 1: segment belongs to a syllable ending in a later
                                           word (e.g. French liaison `Les amis`, `Avec elle`,
                                           `n'est`). Derived from seg.word != syl.word (or set by
                                           realisation / level reader). When the next word changes
                                           voice setup, the flush occurs on the syllable's linked
                                           initial segment before the voice columns switch.         */
    uint32_t point0, npoint;            /* [d] the points appended for it: a span of log[]          */
} clarus_seg;

enum {
    CLARUS_SEG_LEAD_SET   = 1u << 0,       /* lead holds a value                                        */
    CLARUS_SEG_LEAD_FINAL = 1u << 1,       /* ... and it will not change. A lead is settled with the
                                           syllable before it (model/dur.h) and is final from then
                                           on, with one exception that is a matter of the schedule
                                           and has nothing to do with `fold`: the lead of a segment
                                           that begins a word and has an /h/ folded into it
                                           (CLARUS_ONSET_H, word_pos first or only) is lengthened when
                                           its own word is taken up, and nothing may be anchored at
                                           its end before that. The flag follows that rule in every
                                           run, forced ones included: a lead taken from a file is
                                           final exactly when a computed one would be               */
    CLARUS_SEG_DUR_SET    = 1u << 2        /* dur, fold and tail settled                                */
};

enum { CLARUS_PT_POINT = 0, CLARUS_PT_HOLD, CLARUS_PT_REFUSED };     /* printed point / hold / refused */

typedef struct clarus_point {              /* one breakpoint, in the order appended (L5)               */
    clarus_ms   t;                         /* [o] time_ms                                              */
    int32_t  v;                         /* [o] value                                                */
    uint8_t  track;                     /* [o] clarus_track_id                                         */
    uint8_t  kind;                      /* [o] CLARUS_PT_*                                             */
    uint16_t seg;                       /* [o] `seg`: the first segment requested after the point
                                           was appended; CLARUS_NONE if the stretch had no further one */
    uint32_t rule;                      /* [p] which model entry produced it; printed as an extra
                                           column for diagnosis, never compared                     */
} clarus_point;

/* ---- the stretch ------------------------------------------------------------------------------ */

typedef struct clarus_stretch {
    clarus_arena       *arena;             /* everything below lives here; released when the stretch has
                                           been spoken                                              */
    clarus_phrase      *phrase;   uint32_t nphrase, cap_phrase;
    clarus_word        *word;     uint32_t nword,   cap_word;
    clarus_syl         *syl;      uint32_t nsyl,    cap_syl;
    clarus_phone       *phone;    uint32_t nphone,  cap_phone;
    clarus_break       *brk;      uint32_t nbrk,    cap_brk;
    clarus_ctl         *ctl;      uint32_t nctl,    cap_ctl;
    clarus_seg         *seg;      uint32_t nseg,    cap_seg;
    clarus_point       *log;      uint32_t nlog,    cap_log;
    clarus_voice_state *voice;    uint32_t nvoice,  cap_voice;    /* voice[0] is in force at its start */
    clarus_setup       *setup;    uint32_t nsetup,  cap_setup;

    uint16_t tail_ctl0, ntail_ctl;      /* [p] control items after the last word: a mark here lands
                                           at the end of the stretch                                */
    uint16_t brk_final;                 /* [p] the break that closes the stretch                    */
    uint8_t  close;                     /* [p] clarus_close_kind                                       */
    uint8_t  has_closing;               /* [p] 1 if `closing` holds a setting                       */
    uint16_t pause_scale;               /* [p] percent (50..250) scaling rule-derived boundary
                                           pause silences; 100 unless the engine driver sets it     */
    clarus_ctl  closing;                   /* [p] the setting that closed the stretch, to be applied
                                           before the next one                                      */
    uint8_t  carry_in;                  /* [d] clarus_carry: what the last syllable spoken before this
                                           stretch left (model/feat.h)                              */
    uint8_t  carry_out;                 /* [d] what its own last syllable leaves                    */
    uint8_t  omit_point_log;            /* private playback can omit the L5 log and rule numbers    */
    uint32_t utt;                       /* utterance number, from 1 (the level files' `utt`)        */
    uint32_t index;                     /* stretch number over the run, from 0 (`stretch`)          */
    uint32_t first_seg;                 /* the number over the run of its segment 0 (`seg`): how many
                                           segments the stretches before it had. Set by whoever
                                           numbers the run: the engine driver when it takes the
                                           stretch up, the level files' reader. The level files
                                           print a segment, and the `seg` and `seg_at` of a point,
                                           as first_seg + the index within the stretch              */
    /* the driver's progress */
    uint32_t words_realised;            /* [p] words 0..words_realised-1 have their segments        */
    uint32_t segs_requested;            /* [p] segments 0..segs_requested-1 have been requested     */
} clarus_stretch;

/* An empty stretch in the arena. 0 or CLARUS_E_NOMEM / CLARUS_E_LIMIT. */
int clarus_stretch_new(clarus_arena *a, clarus_stretch **out);

/* Builders. Each appends one zero-filled element, growing the array in the arena, and returns its
   index (>= 0) or CLARUS_E_NOMEM / CLARUS_E_LIMIT. The caller fills the element in. Indices are stable;
   element pointers are not (an append may move the array). One member does not start at nought:
   chars_src of a word and of a break starts as CLARUS_NO_CHARS, which is what every language but
   one leaves there. An array indexed through sixteen-bit members holds at most CLARUS_NONE - 1
   elements (CLARUS_E_LIMIT beyond), so that no index is ever CLARUS_NONE or CLARUS_OF_INSERTED. */
int clarus_stretch_add_phrase(clarus_stretch *s);
int clarus_stretch_add_word(clarus_stretch *s);
int clarus_stretch_add_syl(clarus_stretch *s);
int clarus_stretch_add_phone(clarus_stretch *s);
int clarus_stretch_add_break(clarus_stretch *s);
int clarus_stretch_add_ctl(clarus_stretch *s, const clarus_ctl *c);     /* copies *c and the len bytes of its
                                                                  payload into the arena (a payload
                                                                  holds no pointer: utt/ctl.h)      */
int clarus_stretch_add_seg(clarus_stretch *s);
int clarus_stretch_add_voice(clarus_stretch *s, const clarus_voice_state *v);
int clarus_stretch_add_setup(clarus_stretch *s, const clarus_setup *su);
int clarus_stretch_log_point(clarus_stretch *s, const clarus_point *p);

/*
 * The invariants, in executable form. A language's tests run this on everything the language
 * produces, and the stages after it are entitled to assume it. Each line below is one invariant;
 * the words in quotation marks are what *where receives when it is the first to fail, and
 * tests/unit/t_utt_check.c has a fixture that breaks each one and nothing else.
 *
 * level CLARUS_CHK_TEXT (after text analysis):
 *   "a count without its array"            no array is NULL while its count is not 0
 *   "phrases do not cover the words"       the phrases' word ranges follow each other from word 0
 *                                          to the last word, and none is empty
 *   "a word is not in its phrase"          word.phrase is the phrase whose range holds the word
 *   "words do not cover the syllables"     likewise the words' syllable ranges. A word's range
 *                                          may be empty: see "a segment is not in its word or
 *                                          phrase" below
 *   "a syllable is not in its word"        syl.word is the word whose range holds the syllable
 *   "syllables do not cover the phones"    likewise the syllables' phone ranges
 *   "a syllable has no phone"
 *   "a phone is not in its syllable"       phone.syl is the syllable whose range holds the phone
 *   "a phoneme is not in the inventory"    phone.ph is an index into the language's phonemes
 *   "a syllable has not one nucleus"       exactly one of its phones is one the inventory allows
 *                                          as a nucleus (CLARUS_PHF_NUCLEUS), a vowel the inventory
 *                                          flags CLARUS_PHF_SECOND that stands directly after it
 *                                          being part of that nucleus and not another (a centring
 *                                          diphthong: pack/schema.h, THE RULE OF THE NUCLEUS).
 *                                          Not asked of a language
 *                                          whose notation has no such rule: CLARUS_LF_PITCH_ACCENT
 *                                          (Japanese, where a consonant may stand alone)
 *   "a stress is not 0 to 3"               syl.stress
 *   "a level is not -1 to 4"               word.level
 *   "a control item is out of range"       a word's items, the items after the last word and the
 *                                          item a break names all lie inside ctl[]
 *   "control items are not in input order" the words' items follow each other in the order of the
 *                                          words without overlapping, and the items after the last
 *                                          word come after them all
 *   "a break index is out of range"        brk.after_word is CLARUS_NONE or a word
 *   "a word's pauses are not a run of breaks"
 *                                          a word with nbrk_before pauses has them at
 *                                          brk[brk_before .. brk_before + nbrk_before - 1]; the
 *                                          runs follow each other from break 0 in the order of the
 *                                          words, with no break between them; the breaks after the
 *                                          last run are the pauses after the last word. So the
 *                                          order of brk[] is the order of the stream
 *   "a pause does not follow the word before it"
 *                                          a break before word w has after_word w - 1 (CLARUS_NONE
 *                                          for the first word); one after the last word has the
 *                                          last word (CLARUS_NONE in a stretch with no word)
 *   "a pause's item is not among its word's"
 *                                          a break's ctl, where it has one, is among the control
 *                                          items of the word it stands before (of the items after
 *                                          the last word, for a pause after it), and along a run
 *                                          of pauses the items do not go backwards
 *   "a break and its phrase disagree"      brk.phrase is a phrase when in_phrase is set and
 *                                          CLARUS_NONE when it is not
 *   "a break has no pause kind"            brk.pause is one of CLARUS_PAUSE_*
 *   "a head-size break names no setting"   an CLARUS_BK_HEAD_SIZE break's ctl is an CLARUS_C_HEAD item
 *   "no closing break"                     brk_final is the last break of the stretch
 *   "no reason for the close"              close is one of clarus_close_kind
 *   "a closing setting and the close disagree"
 *                                          has_closing is set exactly when close is
 *                                          CLARUS_CLOSE_SETTING
 *   (Every word's voice and carry, and brk.voided, are the driver's and are in order by
 *   CLARUS_CHK_PLAN.)
 * level CLARUS_CHK_PLAN (after realisation) adds:
 *   "a syllable's segments are not a run"  every syllable that has segments has them at
 *                                          seg0..seg0+nseg-1, each naming that syllable; the runs
 *                                          are in the order of the syllables; between and around
 *                                          them stand pauses and nothing else
 *   "a pause and its sound disagree"       a pause is CLARUS_SOUND_PAUSE and nothing else is; kind is
 *                                          one of CLARUS_SEG_*
 *   "a sound is not in the inventory"      seg.sound is an index into the language's sounds
 *   "a segment's phoneme is not in the inventory"
 *                                          seg.of is a phoneme, CLARUS_OF_INSERTED or CLARUS_NONE
 *   "a segment is not in its word or phrase"
 *                                          seg.phrase is its word's phrase; seg.word is its
 *                                          syllable's word, or, for a segment with `link`, a word
 *                                          before that one. (A syllable belongs to the word in
 *                                          which it ends. Liaison languages allow syllables that
 *                                          begin in the preceding word, e.g. `Les amis` = l-e,
 *                                          z-a, m-i with z belonging to word 0, and words with no
 *                                          syllable of their own, as the `n` of `n'est`.)
 *   "a pause has a syllable or a word"     both are CLARUS_NONE on a pause
 *   "a pause and its break disagree"       a pause names a break of the stretch, with the break's
 *                                          phrase for its own; no other segment names a break
 *   "a segment was made of a voided break"
 *   "a position does not agree with the indices"
 *                                          syl_pos, word_pos and phrase_pos are only, first, mid
 *                                          or last by whether the segments before and after are of
 *                                          the same syllable, word and phrase (a pause in a phrase
 *                                          counts among the phrase's segments)
 *   "the last segment is not the one closing pause"
 *                                          exactly the last segment is CLARUS_SEG_CLOSING_PAUSE, and
 *                                          it is made of brk_final
 *   "a voice index is out of range"        every word's and every segment's voice is in voice[]
 * level CLARUS_CHK_TIMED (after timing of every segment) adds:
 *   "segments do not follow each other from 0"
 *                                          the first starts at 0 and each other one where the one
 *                                          before ended
 *   "a segment's pieces do not fit"        0 <= fold <= lead, 0 <= tail and lead + tail <= dur
 *   "a segment is not timed"               CLARUS_SEG_LEAD_SET, CLARUS_SEG_LEAD_FINAL and
 *                                          CLARUS_SEG_DUR_SET are all set: every lead is final
 *   "a segment before the last is final"   only the last segment may have `final`
 *   "a pause was timed without its length" no pause's break still holds CLARUS_MS_MODEL: stage D
 *                                          gives a boundary pause its length before it times it
 *
 * (Note: `fold > 0` does not require an onset flag -- vowel-vowel leads often have a two-piece
 * lead without any folded onset, so that is not checked as an invariant.)
 *
 * CLARUS_CHK_FROM_FILE, added to a level, says the stretch was read from a segment file
 * (levels/levels.h, clarus_lv_segments_next), and what such a file cannot show is then not asked
 * for: phones (the five phone invariants); the reason for the close and the closing setting; and,
 * where the file had no --detail columns, a break's pause kind and every voice index.
 *
 * inv is the language's inventory (pack/schema.h); NULL, or one with no phonemes or no sounds,
 * leaves out the invariants that need that part of it. Returns 0, or CLARUS_E_INTERNAL and, if
 * where is not NULL, a static string naming the first invariant that failed (CLARUS_E_ARG and
 * "not a level" for a level that is none of the three).
 */
enum { CLARUS_CHK_TEXT = 1, CLARUS_CHK_PLAN = 2, CLARUS_CHK_TIMED = 3, CLARUS_CHK_FROM_FILE = 0x100 };
int clarus_stretch_check(const clarus_inventory *inv, const clarus_stretch *s, int level, const char **where);

#endif /* CLARUS_UTT_H */
