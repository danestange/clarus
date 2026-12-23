/*
 * engine/engine_int.h -- the engine's own state, shared by its three files and its unit tests.
 *
 *   engine.c   the door: making and ending, readiness, input, settings, stopping, utterances
 *   drive.c    the driver (docs/DESIGN.md): one stretch, in stage execution order
 *   out.c      the synthesiser driver, delivery to the sink with marks cut in at exact samples,
 *              and the end of an utterance
 *
 * Layer 6. Private to src/engine (docs/DESIGN.md).
 */
#ifndef CLARUS_ENGINE_INT_H
#define CLARUS_ENGINE_INT_H

#include <stdatomic.h>

#include "base/arena.h"
#include "base/scratch.h"
#include "engine/engine.h"
#include "engine/trace.h"
#include "lang/lang.h"
#include "lang/langdata.h"
#include "model/dur.h"
#include "model/feat.h"
#include "model/pitch.h"
#include "model/targets.h"
#include "resample/resample.h"
#include "resample/wide.h"
#include "seam/framegen.h"
#include "seam/marks.h"
#include "seam/track.h"
#include "synth/synth.h"
#include "text/input.h"
#include "utt/utt.h"

/* Compile-time fault-injection switch (-DCLARUS_ENGINE_PLANT=N) for regression check validation; 0 in
   normal builds. */
#ifndef CLARUS_ENGINE_PLANT
#define CLARUS_ENGINE_PLANT 0
#endif

enum {
    CLARUS_ENG_ARENA_FIRST = 64 * 1024,        /* the unit arena's first block                       */
    CLARUS_ENG_ARENA_CAP   = 64 * 1024 * 1024, /* its hard cap: CLARUS_E_LIMIT beyond                   */
    CLARUS_ENG_MARKS_MAX   = 64,               /* marks a force may place before one segment          */
    CLARUS_ENG_F0_MAX      = 64,               /* F0 points one syllable or one segment may settle    */
    CLARUS_ENG_REC         = 24,               /* the 24-byte phoneme callback record                 */
    CLARUS_ENG_LANGS_MAX   = 32                /* dictionary sets in force, one a language            */
};

/* What a placed mark stands for: clarus_mark.ref indexes these. Names and records are in mkbuf. */
typedef struct clarus_mkrec {
    uint8_t  kind;          /* clarus_core_ev_kind: CLARUS_EV_INDEX, _PHONEME, _STRING, _AUDIO */
    int32_t  value;
    uint32_t off, len;      /* in mkbuf */
} clarus_mkrec;

struct clarus_core {
    clarus_core_cfg         cfg;
    const clarus_force       *force;           /* cfg.force; NULL in the library                     */
    const clarus_tap         *tap;
    bool                   plan_forced;     /* stages B and C come from a file                    */
    bool                   unit_forced;     /* stage B comes from a file                          */

    /* the language in force */
    uint32_t               language;
    const clarus_lang        *lang;            /* NULL only in a forced plan for a language the build
                                               lacks                                              */
    clarus_langdata           L;
    bool                   have_L;
    clarus_lang_state        *lst;
    clarus_lang_env           env;
    bool                   use_feat;        /* the carry is computed (FEAT is written and asked)  */
    bool                   use_vstate;
    bool                   pron_only;       /* text analysis is a stub: only units whose words all
                                               have phones are spoken (engine.h, ONE EXCEPTION)   */

    /* input */
    clarus_input             *in;              /* NULL when stage B is forced                        */
    clarus_text_state         ts;
    clarus_buf                text;            /* recoding at the door                               */
    struct clarus_dictset    *dict[CLARUS_ENG_LANGS_MAX];
    uint32_t               dict_lang[CLARUS_ENG_LANGS_MAX];

    /* settings that are not the voice's */
    int32_t                out_rate;
    bool                   wideband;
    bool                   want_phonemes;
    int32_t                pause_scale;     /* percent scaling boundary pauses; 100 the model's own */
    clarus_out_kind           out_kind;
    clarus_voice_state        voice;           /* the voice in force, as settings and annotations left it */

    /* carried */
    int                    carry;
    uint32_t               carry_lang;      /* the language of the last stretch that spoke a word */

    /* stopping */
    atomic_int             cancel;
    bool                   stopped;         /* the sink asked to stop, or a cancel was seen       */
    int                    err;             /* an error met inside the frame generator's sink     */

    /* counting */
    uint32_t               commits;         /* the utterance in hand is commits + 1               */
    uint32_t               stretch_no, seg_no;
    bool                   spoke;           /* anything was requested in the utterance in hand    */
    bool                   took;            /* a unit was taken up in the utterance in hand       */
    int                    gave_up;         /* the first error a unit of the utterance in hand was
                                               abandoned with; 0 if none (engine.h, clarus_core_commit) */
    bool                   reported;        /* a unit of the utterance in hand was reported whole in
                                               CLARUS_OUT_PHONEMES (which delivers no sample)        */

    /* behind the seam */
    clarus_arena             *arena;
    clarus_scratch           *scratch;        /* the thread's scratch stack during each call (base/scratch.h) */
    clarus_tracks            *tracks;
    clarus_framegen          *gen;
    clarus_marks             *marks;
    clarus_synth             *synth;
    clarus_wide              *wide;
    bool                   configured, last_wide, need_create;
    clarus_synth_cfg          last_cfg;
    clarus_resample          *rs;
    int32_t                rs_rate;
    bool                   rs_wide;
    clarus_ms                 E;               /* end t1 of the last request (mark reference time)   */
    int32_t                mark_sr;         /* the synthesiser's rate the next mark is counted at  */

    /* delivery */
    int32_t               *raw;   size_t raw_cap;
    int32_t               *wraw;  size_t wraw_cap;
    int16_t               *fifo;  size_t fifo_n, fifo_cap;
    int64_t                out_n;           /* output samples handed to the sink in the utterance */
    clarus_buf                mkbuf;
    clarus_mkrec             *mk;    size_t nmk, cap_mk;

    /* the stretch in hand */
    clarus_stretch           *s;
    int32_t                period;
    uint32_t               frame0;          /* frames of the run before the stretch's first       */
    uint32_t               frame_no;        /* frames of the run                                  */
    int32_t                (*voice_frames)[CLARUS_FRAME_N]; /* optional, on the stretch clock */
    size_t                   nvoice_frames;
    clarus_ms                *ftime; size_t nftime, cap_ftime;
    bool                   flushed;
    clarus_ms                 clock;           /* forced timing: where the next segment starts       */
    clarus_dur_state          dst;
    clarus_seg               *plan_len;        /* a forced plan's own lengths, in the unit arena     */
    int32_t               *plan_ms;         /* its boundary pauses' lengths, held back (watched)  */
    clarus_feat_watch         watch;           /* the tap's features hook as the stages' watch       */
    clarus_dur_given          given;
    bool                   dur_watched;     /* forced timing given to stage D, which is watched   */
    bool                   pitch_watched;   /* forced F0 shown to stage E (clarus_pitch_observe)     */
    bool                   targets_watched; /* forced points: stage F's features computed first   */
    bool                   carried;         /* the stretch in hand has its carry                  */
    uint32_t               f0_taken;        /* the segment whose forced F0 the pitch step took    */
    clarus_setup              last_su;         /* setup of the preceding synthesiser request         */
    bool                   have_last_su;
    clarus_pitch_state        pst;
    clarus_point              pts[CLARUS_TARGETS_MAX];
    clarus_ctl                mctl[CLARUS_ENG_MARKS_MAX];
};

/* engine.c */
int  clarus_eng_setting(clarus_core *e, const clarus_ctl *c);         /* a setting takes effect now      */
bool clarus_eng_cancelled(clarus_core *e);
int  clarus_eng_emit(clarus_core *e, const clarus_core_event *ev);

/* drive.c */
int  clarus_eng_speak(clarus_core *e, clarus_stretch *s);             /* one stretch, start to end       */

/* out.c */
int  clarus_eng_out_init(clarus_core *e);                          /* seam, synthesiser, buffers      */
void clarus_eng_out_fini(clarus_core *e);
int  clarus_eng_set_output(clarus_core *e, int32_t rate, bool wideband);
bool clarus_eng_wide(const clarus_core *e);                        /* the wideband voice in effect    */
int  clarus_eng_fg_sink(void *ctx, const clarus_fg_event *ev);
int  clarus_eng_place(clarus_core *e, int kind, bool silent, int32_t value, const uint8_t *data,
                   size_t n);                                  /* place mark at E/G position      */
int  clarus_eng_end_utterance(clarus_core *e);                     /* drain, tail, CLARUS_EV_DONE        */
void clarus_eng_out_forget(clarus_core *e);                        /* a stop: nothing is emitted      */

#endif /* CLARUS_ENGINE_INT_H */
