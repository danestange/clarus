/*
 * engine/engine.h -- the engine core: the only door between the ECI layer and everything below.
 *
 * An clarus_core is the whole engine for one instance: input filtering, the languages in use,
 * the shared stages, tracks, frame generator, mark scheduler, synthesiser and rate conversion. It
 * is SYNCHRONOUS and SINGLE-THREADED: it has no thread, takes no lock and reads no clock. It does
 * its work inside clarus_core_put_ctl, clarus_core_put_text and clarus_core_commit and hands every
 * result to a sink before it returns. Its output is a deterministic function of the sequence of
 * calls made on it and of nothing else, letting tests and tools drive individual stages directly.
 *
 * The ECI layer (src/eci) wraps one engine in the instance's worker thread; everything the
 * published interface says about threads, refusals, modes, the callback protocol, units and
 * getters lives above this header, and nothing below it knows what an ECIHand is.
 *
 * Threading contract: every function here except clarus_core_cancel is called by ONE THREAD AT A
 * TIME. Which thread is the caller's affair, and it need not always be the same one: the ECI
 * layer makes an engine on the thread that called eciNew, lets the instance's worker make every
 * call while the worker exists, and takes the engine back (to renew or destroy it) only when the
 * worker has acknowledged that it is idle or has been joined. That hand-over, with a memory
 * barrier in it, is the whole of the rule. clarus_core_cancel may be called from any thread at any
 * moment.
 *
 * ORDER OF WORK. Stage execution order is fixed because track state, mark positions, and
 * time anchors depend on when each segment is realised and requested:
 *
 *   for each unit the language hands over (lang/lang.h next_unit; one unit is one stretch):
 *       number it: utt, index, and first_seg, the count of segments of the run so far
 *       resolve the voice: apply the unit's voice settings in order (model/vstate.h), giving
 *           every word the voice state in force for it; void a head-size break whose setting
 *           repeats the head size in force
 *       give every word its carry (model/feat.h clarus_feat_carry) from the engine's carried value
 *       if the output is the phoneme report (clarus_core_begin): write its report, hand over the
 *           marks it holds, in order, and go on to the next unit; nothing below runs
 *       for word k in order:
 *           realise words k, k+1, k+2 if not yet realised            (model/realise.h); with the
 *               last word, at once, the pauses after it and the closing pause (clarus_realise_close)
 *           the set-up of every segment so realised (utt.h clarus_seg.setup has the rule: a pause
 *               keeps the set-up in force before it; what is requested before the stretch's first
 *               word takes that word's; a linking consonant takes the next word's)
 *           for each pause due before the word, in order: place the marks among the word's
 *               control items that stand before the item that made the pause, if an annotation or
 *               a change of voice made it; time it (clarus_dur_pause); append the pitch targets it
 *               settles (clarus_pitch_pause) and then its points (model/targets.h); place its own
 *               silent mark; request it
 *           place the marks of the word's control items that are left, at its first segment
 *           for each syllable of word k:
 *               settle its pieces, and the lead of the first segment after it    (clarus_dur_syllable)
 *               append the pitch targets it settles                   (clarus_pitch_syllable)
 *               for each segment of the syllable:
 *                   append its points to the 27 tracks                (model/targets.h)
 *                   place a phoneme mark
 *                   request [start, end) under the segment's set-up   (seam/framegen.h)
 *                       frames -> synthesiser -> samples -> sink, marks cut in at exact samples
 *       the pauses after the last word and the closing pause, each as a pause above (marks that
 *           stand before an annotation that made one of them fall where it begins); the last
 *           request is final; then the marks still left after the last word, which fall at the
 *           end of the stretch (seam/marks.h: E and G are the stretch's end; clarus_marks_stretch is
 *           not called until the next stretch's first request)
 *       the engine's carried value becomes what the stretch's last syllable left
 *
 * Five ordering invariants verified directly by unit tests (tests/unit/t_engine_schedule.c):
 *
 * The closing pause is realised with the last word and its closing piece is settled with the last
 * syllable, because the last speech segment writes points up to the end of that piece.
 *
 * A mark falls before the next thing whose count of input characters passes it (utt/ctl.h): a
 * word's first segment, or a pause an annotation or a change of voice makes (e.g. `One `,
 * index 1, `` `p300 two. `` reports the mark at the pause start rather than after the pause,
 * whereas a mark before a comma's pause falls at the pause's end).
 *
 * A change of set-up takes hold at the first sound of the word, never at a pause before it:
 * in `` One, `vg1 two three. `` and `` One `p300 `vg1 two three. `` the pause row has no flush
 * and the first sound of `two` has it; in `` `p300 `vg1 One two. `` nothing flushes at all.
 *
 * Pauses that meet are requested one after another, each with its own lead and mark.
 *
 * A point rejected by the track store (seam/track.h: earlier than the last explicitly written
 * point or out of 16-bit range) does not fail the unit. When any tap or force is installed the
 * driver keeps the complete point log, including CLARUS_PT_REFUSED and diagnostic rule numbers.
 * Private playback feeds the same tracks without retaining a second copy of their points.
 *
 * The same order applies in a forced run. A force hook supplies a stage's output while preserving
 * exact scheduling boundaries (engine/trace.h): words are counted as realised two ahead of the
 * spoken word, forced leads follow CLARUS_SEG_LEAD_FINAL, and forced piece timings populate at
 * syllable/pause schedule points. Extracted features therefore carry identical horizon and "not
 * yet" values in both forced and free runs.
 *
 * CLARUS_E_NOSYS / CLARUS_E_DATA readiness check at engine creation:
 *
 *   clarus_core_create probes every module on the path -- clarus_input_ready, language open,
 *   clarus_vstate_ready, clarus_feat_ready, clarus_realise_ready, clarus_dur_ready, clarus_pitch_ready,
 *   clarus_targets_ready, clarus_voice_ready, plus track/framegen/marks/synth creation -- and fails on
 *   the first non-zero status (CLARUS_E_NOSYS or CLARUS_E_DATA).
 *
 * Exception for stubbed text analysis: if a language built on text/front.h returns CLARUS_E_NOSYS
 * solely from its `ready` hook while all other stages are ready, clarus_core_create and
 * clarus_core_probe still succeed via clarus_front_open_any in pronunciation-annotation-only mode:
 * units whose every word has inline pronunciation annotations (`[...]) speak normally, while units
 * needing lexical analysis are abandoned like any failed unit.
 *
 * Any stage replaced via cfg.force skips the corresponding readiness check, allowing isolated
 * stage testing without upstream modules. Inside a run, stage errors abandon only the current unit.
 *
 * THE SYNTHESISER DRIVER. Engine translation of clarus_framegen events to synthesiser calls
 * (docs/DESIGN.md):
 *
 *   new engine, clarus_core_renew,        create: a new synthesiser, nothing carried
 *     a change of language
 *   CLARUS_FG_OPEN                          configure, if not yet configured or any of the nine
 *                                        settings changed or wideband state toggled; then open
 *                                        (an open refused because already open changes nothing
 *                                        and is ignored)
 *   CLARUS_FG_FRAME                         frame (the companion first when wideband is in effect)
 *   CLARUS_FG_HOLD                          nothing
 *   CLARUS_FG_SETUP                         if any of the nine settings differs: configure, then
 *                                        open, with no close between; otherwise nothing
 *   CLARUS_FG_REQUEST                       set_volume
 *   CLARUS_FG_FINISHED                      close
 *   CLARUS_FG_DROPPED                       no synthesiser call
 *   a cancel with a stretch open         close
 *
 * configure is omitted when settings haven't changed so the noise generators run continuously
 * across stretches and utterances.
 *
 * SAMPLES AND MARKS. The synthesiser delivers 32-bit values at its own rate (8000 or 11025 Hz).
 * At an output rate of 8000 or 11025 Hz a sample is the low sixteen bits of the value
 * (clarus_wrap16), and marks are counted in that stream: clarus_marks_place receives the synthesiser's
 * rate and clarus_marks_advance the samples of each frame. Above 11025 Hz the 32-bit values pass
 * through the rate converter (resample/resample.h), marks remain counted in the 11,025 Hz
 * stream, and a mark before sample n maps to output sample ceil(n * R / 11025) (clarus_resample_map).
 * With wideband active (parameter 32 on and rate > 11025 Hz), marks are counted in the 22,050 Hz
 * stream (rate 22050, advancing 2 positions per 11,025 Hz sample) and mapped via
 * ceil(n2 * R / 22050). Running clarus_marks at 22,050 Hz keeps integer truncation exact.
 * At the end of an utterance, queued marks drain first, then the converter's tail flushes, then
 * CLARUS_EV_DONE fires.
 *
 * PERSISTENT ENGINE STATE across stretches and utterances (verified by unit tests):
 *
 *   synthesiser noise state         until next configure; reset by clarus_core_renew and
 *                                   language change; preserved by clarus_core_forget
 *   carry (model/feat.h)            overwritten by every stretch that speaks a word; reset to
 *                                   CLARUS_CARRY_BEFORE on clarus_core_forget (stop),
 *                                   clarus_core_renew, or a spoken stretch in a different
 *                                   language; preserved across empty utterances, marks, or
 *                                   settings-only changes
 *   voice state                     until changed by settings; reset by clarus_core_renew
 *   reading settings                same
 *   dictionary sets in force        replaced via clarus_core_set_dict; survive forget and renew
 *
 * ENCODINGS. Text arrives and mark/phoneme/report strings leave in the language's ECI encoding:
 * the engine converts at this boundary in both directions (text/input.h clarus_recode_in and
 * clarus_recode_out), operating internally in the language's own byte alphabet (or UTF-8 when
 * CLARUS_TX_UTF8 is supplied).
 *
 * Layer 6.
 */
#ifndef CLARUS_ENGINE_H
#define CLARUS_ENGINE_H

#include "base/base.h"
#include "utt/ctl.h"

typedef struct clarus_core clarus_core;
struct clarus_dictset;     /* text/dict.h */
struct clarus_lang;        /* lang/lang.h */
struct clarus_langdata;    /* lang/langdata.h */

/* ---- output: events to a sink ---------------------------------------------------------------- */

typedef enum clarus_core_ev_kind {
    CLARUS_EV_SAMPLES = 0, /* pcm[0..n): signed 16-bit samples at the output rate. The engine chooses
                           the chunking (about a frame at a time); it never depends on, and the
                           concatenated samples never vary with, anything the sink does.           */
    CLARUS_EV_INDEX,       /* an index mark has been reached: value is the caller's number            */
    CLARUS_EV_PHONEME,     /* a phoneme has been reached: data[0..24) is the 24-byte phoneme
                           record, ready to copy                                                 */
    CLARUS_EV_STRING,      /* a named mark: data[0..n) is its name, in the caller's encoding          */
    CLARUS_EV_AUDIO,       /* an audio marker: data[0..n) is its name, in the caller's encoding       */
    CLARUS_EV_CUT,         /* silent mark boundary: flush caller's partial buffer                   */
    CLARUS_EV_REPORT,      /* data[0..n): the next bytes of the phoneme report, in the caller's
                           encoding (CLARUS_OUT_PHONEMES only). A unit's bytes are emitted when the
                           unit is taken up, from clarus_core_put_text or clarus_core_commit         */
    CLARUS_EV_DONE         /* everything one clarus_core_commit committed has been emitted: the end of
                           the utterance. The stream is cut here.                                  */
} clarus_core_ev_kind;

typedef struct clarus_core_event {
    clarus_core_ev_kind    kind;
    const int16_t *pcm;         /* CLARUS_EV_SAMPLES; valid during the call                           */
    const uint8_t *data;        /* record, name or report bytes; valid during the call             */
    size_t         n;           /* samples or bytes                                                */
    int32_t        value;       /* CLARUS_EV_INDEX                                                    */
} clarus_core_event;

/*
 * The sink receives every event in order, on the thread that called the engine. A mark event
 * arrives after exactly the samples that precede it: the sink that counts the samples it has been
 * given knows the mark's offset in the stream. The sink may block; that is how a slow caller paces
 * the engine. A non-zero return abandons everything in hand, exactly as clarus_core_cancel does.
 */
typedef int (*clarus_core_sink)(void *ctx, const clarus_core_event *ev);

/* ---- making and ending ----------------------------------------------------------------------- */

struct clarus_tap;         /* engine/trace.h; tools and tests only */
struct clarus_force;

typedef struct clarus_core_cfg {
    uint32_t language;                  /* a language of the build (code-set byte allowed where the
                                           language takes one)                                     */
    clarus_core_sink sink;
    void    *sink_ctx;
    /* tools and tests only; all NULL in the library */
    const void             *pack_override;      /* use these bytes as the language's pack ...      */
    size_t                  pack_override_size; /* ... (a pack compiled outside the image)         */
    const struct clarus_tap   *tap;                /* observe each level as it comes into being       */
    const struct clarus_force *force;              /* replace a stage's output with rows from a file  */
} clarus_core_cfg;

/*
 * Can an engine be made for `language`: the readiness rule above, asked without making anything.
 * 0, CLARUS_E_ARG (no such language in the build), CLARUS_E_NOSYS, CLARUS_E_DATA. The ECI layer uses it
 * where it must know before it has an instance.
 */
int  clarus_core_probe(uint32_t language);

/* The same probe, optionally retaining its checked view of the embedded pack in data.
   The view is usable only on success and borrows its pointers until clarus_core_release. */
int  clarus_core_probe_data(uint32_t language, struct clarus_langdata *data);

/* Open only the embedded pack of a registered language. Metadata readers can inspect
   the checked view before deciding whether to probe the stages and the text reader. */
int  clarus_core_embedded(const struct clarus_lang *lang, struct clarus_langdata *data);

/* Lets go of the language data every engine has opened, which lasts as long as the process
   otherwise (the languages' unpacked packs, clarus_pack_release): for a library unloaded while its
   process goes on, such as a kernel module (port/linux-kernel/clarus_kernel.h). No engine may
   remain, and none may be made while this runs; one made after opens the data again. */
void clarus_core_release(void);

/*
 * Makes an engine in the state of a new instance: no input, nothing carried, the language's fresh
 * voice, the reading settings and the output rate of utt/ctl.h's CLARUS_DEF_* (the initial
 * defaults, which later-lineage languages rely on until explicitly changed), output kind
 * CLARUS_OUT_SPEECH. It is cheap: language data is const and shared, and tables are not built per
 * instance.
 * 0, CLARUS_E_ARG (no such language in the build), CLARUS_E_NOMEM, and by the readiness rule
 * CLARUS_E_NOSYS (a module on the path is still a stub) or CLARUS_E_DATA (the language's pack is
 * malformed, or lacks what a stage that is not forced needs; a well-formed empty pack is not
 * malformed, it is only empty). On failure *out is NULL and nothing is left behind.
 */
int  clarus_core_create(const clarus_core_cfg *cfg, clarus_core **out);

/* Frees everything, queued input included, and releases the dictionary sets in force. NULL
   allowed. Not while another call is in progress on another thread: cancel first and let that
   call return. */
void clarus_core_destroy(clarus_core *e);

/* ---- input ------------------------------------------------------------------------------------ */

/*
 * What the input from here to the next commit is to become. An engine is made in CLARUS_OUT_SPEECH
 * and returns to it after every clarus_core_commit; a caller requesting a phoneme report must
 * call clarus_core_begin before the first item of that utterance, since complete units are spoken
 * as they arrive inside clarus_core_put_text.
 *
 * In CLARUS_OUT_PHONEMES every unit, as it is taken up, has its report emitted (CLARUS_EV_REPORT) and
 * the marks it holds reported in order, and nothing else is done with it: no segment is
 * realised, nothing is synthesised, no sample and no phoneme reply is emitted, and the carry and
 * the synthesiser's state are as they were. Settings in the stream take effect on the voice and
 * the reading settings as in speech, since they decide how later words are read.
 * 0; CLARUS_E_STATE if the engine holds input or is in the middle of an utterance; CLARUS_E_ARG.
 */
typedef enum clarus_out_kind {
    CLARUS_OUT_SPEECH = 0,         /* samples, marks, phoneme replies                                 */
    CLARUS_OUT_PHONEMES            /* the phoneme report and the marks                                */
} clarus_out_kind;

int  clarus_core_begin(clarus_core *e, clarus_out_kind kind);

/*
 * A setting or a mark at this point of the input (utt/ctl.h). The payload is copied. The item
 * joins the stream; it takes effect where it stands. It may cause complete units ahead of it to be
 * taken up, as clarus_core_put_text does.
 *
 * A change of language (CLARUS_C_LANGUAGE), by this call or lexed out of the text, to an unknown
 * or unready language leaves the current language unchanged and speaks nothing for it. Via this
 * call it returns CLARUS_E_ARG; in text it is ignored and subsequent text uses the active language.
 * The ECI layer checks clarus_core_probe before mirroring parameter 9 so getters stay aligned.
 * 0, CLARUS_E_ARG (an unknown kind, such a language, a value outside the setting's range),
 * CLARUS_E_NOMEM, CLARUS_E_CANCELLED.
 */
int  clarus_core_put_ctl(clarus_core *e, const clarus_ctl *c);

/*
 * The dictionary set in force for a language. `set` is retained for its language
 * (clarus_dictset_language), releasing any prior set. With set NULL, `language` clears that
 * language's dictionary set. Words resolve against whatever set is active when the unit is
 * analysed, and the engine retains the set for as long as needed regardless of caller handle
 * lifetime.
 * 0 or CLARUS_E_ARG (no such language).
 */
int  clarus_core_set_dict(clarus_core *e, uint32_t language, struct clarus_dictset *set);

/*
 * Feed text bytes in the language's ECI encoding (as passed to eciAddText or emitted by SSML).
 * flags: CLARUS_TX_ANNOT, CLARUS_TX_UTF8, CLARUS_TX_REAL (utt/ctl.h), scoped to this call. Input is
 * filtered into items (stage A; language-switch annotations re-filter remaining text under the
 * new language in the latest active text mode) and every complete unit is processed immediately;
 * any trailing unconfirmed unit is held until more input or commit.
 *
 * 0 (also when nothing was spoken because there was nothing to speak), CLARUS_E_NOMEM,
 * CLARUS_E_CANCELLED (a cancel was requested or the sink asked to stop: everything in hand was
 * dropped; call clarus_core_forget before more input).
 * A unit that a language or a stage fails on (CLARUS_E_LIMIT, CLARUS_E_INTERNAL, CLARUS_E_DATA, and
 * CLARUS_E_NOSYS from model/voice.h for a voice it cannot compute yet) is abandoned and the engine
 * goes on with the next; that is not an error of this call, but it is remembered for
 * clarus_core_commit, which tells the caller if the utterance came to nothing for it. An
 * abandoned unit leaves the carry as the last stretch spoken to its end left it.
 */
int  clarus_core_put_text(clarus_core *e, const uint8_t *bytes, size_t n, unsigned flags);

/* Flags of clarus_core_commit. */
enum {
    CLARUS_CM_MORE = 1u << 0       /* reserved flag indicating queued follow-on utterance input     */
};

/* Commit remaining buffered input, flush trailing pause/marks/converter tail, emit CLARUS_EV_DONE,
   and reset output kind to CLARUS_OUT_SPEECH. If any units were abandoned and none produced segments
   (or completed a report in CLARUS_OUT_PHONEMES), returns the first abandoned unit's error rather
   than 0 after CLARUS_EV_DONE. Empty input or utterances where at least one unit succeeded return 0.
   Forced runs return any stage error directly. */
int  clarus_core_commit(clarus_core *e, unsigned flags);

/* True if the engine holds input it has not spoken (text whose end is not confirmed, or control
   items after it). */
bool clarus_core_holding(const clarus_core *e);

/* ---- stopping and starting afresh ------------------------------------------------------------- */

/* Asks the call in progress, if any, to stop. Sets an atomic flag that the engine reads before
   every frame and once per word of text analysis; the call then returns CLARUS_E_CANCELLED within one
   frame of synthesis or one word of analysis. Safe from any thread, at any time; returns at once. */
void clarus_core_cancel(clarus_core *e);

/*
 * After a cancel, or at any idle moment: this is what a stop does. Drops all pending input, the
 * open stretch, the tracks and every queued mark; closes the synthesiser's run and forgets the
 * rate converter's history (no tail is emitted); clears the cancel flag; clears the carry to
 * CLARUS_CARRY_BEFORE, all of it, whether or not anything was being spoken (the table above). The
 * synthesiser's own state, the voice state as annotations left it, the reading settings and the
 * dictionaries in force stay. The engine is then idle and usable.
 */
void clarus_core_forget(clarus_core *e);

/*
 * Makes the engine what clarus_core_create would have made for `language`: every piece of carried
 * state is cleared, the carry included, the synthesiser is discarded and created afresh, the voice
 * and the reading settings return to the engine's defaults, so that the next utterance starts
 * identically to a fresh instance (eciReset). Dictionaries in force stay in force.
 * 0, CLARUS_E_ARG, CLARUS_E_NOSYS, CLARUS_E_DATA, CLARUS_E_NOMEM (the engine is unchanged on failure).
 */
int  clarus_core_renew(clarus_core *e, uint32_t language);

/* CLARUS_PARAM_PAUSE_SCALE: the percent (50..250) applied to the language's own boundary pause
   silences when a stretch is spoken; 100 leaves them as the timing rules give them. */
void clarus_eng_set_pause_scale(clarus_core *e, int32_t pct);

/* The language the engine will read the next text in (a language word, code-set byte included). */
uint32_t clarus_core_language(const clarus_core *e);

/* The carry as it stands (model/feat.h, clarus_carry): what the last syllable spoken left. For the
   unit tests of the table above and for the developer tools; the ECI layer has no use for it. */
int  clarus_core_carry(const clarus_core *e);

#endif /* CLARUS_ENGINE_H */
