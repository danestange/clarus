/*
 * api/engine.c -- clarus_engine: one engine core (engine/engine.h) driven synchronously on the
 * caller's thread, with parameters, utterances, events and cancellation (include/clarus.h).
 *
 * UTTERANCES. The first push after a finish (or on a new engine) opens an utterance, and the core
 * is first brought up to date with every parameter. Inside an open utterance a push sends only
 * what the caller changed since the last push. clarus_engine_finish commits (clarus_core_commit),
 * which speaks what is held and ends with CLARUS_EV_DONE.
 *
 * WHAT THE CORE WAS TOLD. `sent_*` records the settings the core has been given, so that only
 * what differs is sent; it is kept exactly as the ECI layer keeps its own (src/eci/input.c), so
 * the same text and parameters give the same stream, and the same samples, through either
 * interface. Annotated text (and SSML, which is read into annotated text) moves the core's
 * settings: each such piece is scanned as the core will read it and the record follows what it
 * sets. A setting the record cannot follow (a relative value, a preset, a language) is marked
 * unknown and is sent again. So an inline change lasts to the end of its utterance, and the next
 * utterance starts from the parameters again.
 *
 * CANCEL. clarus_engine_cancel may come from any thread at any time. It always raises
 * `cancel_req`, which discards the open utterance at the start of the next call; and, if a call is
 * in progress (`busy`), it raises `cancel_hit` and cancels the core (clarus_core_cancel, the one
 * core call any thread may make), which makes that call return within a frame. Every call that
 * drives the core begins by taking both flags, and forgets the core (which clears the core's own
 * flag) whenever the core may have been cancelled: no cancel outlives the call it was meant for,
 * except one that races the start of the next call, which it may then stop.
 */
#include <stdlib.h>
#include <string.h>

#include "api/api_int.h"

#include "base/scratch.h"
#include "text/annot.h"
#include "text/input.h"
#include "units/units.h"

/* The control item each setting travels as. */

/* The IEEE-754 single-precision bits of v / 32768, which is exact: a 16-bit sample has at most 15
   significant bits, well within a float's 24. Built from the integer, so that no floating point is
   needed to deliver CLARUS_FORMAT_F32. */
static uint32_t f32_of_pcm16(int16_t v)
{
    uint32_t sign = v < 0 ? UINT32_C(0x80000000) : 0;
    uint32_t m = v < 0 ? (uint32_t)(-(int32_t)v) : (uint32_t)v;
    uint32_t e = 0;

    if (m == 0)
        return sign;
    while ((m >> (e + 1)) != 0)
        e++;                                    /* m lies in [2^e, 2^(e+1)) */
    /* m 2^-15 = 1.f 2^(e - 15): biased exponent e - 15 + 127, the fraction m's bits below its top */
    return sign | ((e + 112) << 23) | ((m << (23 - e)) & UINT32_C(0x7FFFFF));
}

static const uint16_t KIND[S_N] = {
    [S_RATE] = CLARUS_C_RATE,              [S_WIDEBAND] = CLARUS_C_WIDEBAND,
    [S_PRESET] = CLARUS_C_VOICE_PRESET,
    [S_GENDER] = CLARUS_C_GENDER,          [S_HEAD] = CLARUS_C_HEAD,
    [S_PITCH] = CLARUS_C_PITCH,            [S_FLUCT] = CLARUS_C_FLUCT,
    [S_ROUGH] = CLARUS_C_ROUGH,            [S_BREATH] = CLARUS_C_BREATH,
    [S_SPEED] = CLARUS_C_SPEED,            [S_VOLUME] = CLARUS_C_VOLUME,
    [S_TEXT_MODE] = CLARUS_C_TEXT_MODE,    [S_YEARS] = CLARUS_C_NUMBER_MODE,
    [S_ABBREV] = CLARUS_C_ABBREV,          [S_PHRASE_PRED] = CLARUS_C_PHRASE_PRED,
    [S_BUILTIN] = CLARUS_C_BUILTIN_DICT,   [S_PAUSE_MODE] = CLARUS_C_PAUSE_MODE,
    [S_PHONEMES] = CLARUS_C_WANT_PHONEMES, [S_ROMANISER] = CLARUS_C_ROMANISER,
    [S_CLARITY] = CLARUS_C_CLARITY
};

/* The setting a parameter is, or -1 (CLARUS_PARAM_SAMPLE_FORMAT is the API's own). */
static int setting_of(clarus_param p)
{
    switch (p) {
    case CLARUS_PARAM_GENDER:             return S_GENDER;
    case CLARUS_PARAM_HEAD_SIZE:          return S_HEAD;
    case CLARUS_PARAM_PITCH:              return S_PITCH;
    case CLARUS_PARAM_PITCH_RANGE:        return S_FLUCT;
    case CLARUS_PARAM_ROUGHNESS:          return S_ROUGH;
    case CLARUS_PARAM_BREATHINESS:        return S_BREATH;
    case CLARUS_PARAM_RATE:               return S_SPEED;
    case CLARUS_PARAM_VOLUME:             return S_VOLUME;
    case CLARUS_PARAM_TEXT_MODE:          return S_TEXT_MODE;
    case CLARUS_PARAM_READ_YEARS:         return S_YEARS;
    case CLARUS_PARAM_ABBREVIATIONS:      return S_ABBREV;
    case CLARUS_PARAM_BUILTIN_DICTIONARY: return S_BUILTIN;
    case CLARUS_PARAM_CLARITY:            return S_CLARITY;
    case CLARUS_PARAM_PHONEME_EVENTS:     return S_PHONEMES;
    case CLARUS_PARAM_SAMPLE_RATE:        return S_RATE;
    case CLARUS_PARAM_WIDEBAND:           return S_WIDEBAND;
    case CLARUS_PARAM_SAMPLE_FORMAT:      break;
    case CLARUS_PARAM_PAUSE_SCALE:        break;
    }
    return -1;
}

/* ---- settings ----------------------------------------------------------------------------------- */

static void load_voice(clarus_engine *e, const clarus_voice *v)
{
    e->v[S_PRESET] = (int32_t)v->index + 1;
    e->v[S_GENDER] = v->gender;
    e->v[S_HEAD] = v->head_size;
    e->v[S_PITCH] = v->pitch;
    e->v[S_FLUCT] = v->pitch_range;
    e->v[S_ROUGH] = v->roughness;
    e->v[S_BREATH] = v->breathiness;
    e->v[S_SPEED] = v->rate;
    e->v[S_VOLUME] = v->volume;
    e->voice = v;
}

/* What a new engine has, and a reset one: the language's default voice, the defaults of utt/ctl.h
   (which are the ECI defaults), 11,025 Hz, 16-bit samples. */
static void defaults(clarus_engine *e, const api_lang *l)
{
    memset(e->v, 0, sizeof e->v);
    e->v[S_RATE] = CLARUS_DEF_RATE_HZ;
    e->v[S_WIDEBAND] = 0;
    e->v[S_TEXT_MODE] = CLARUS_DEF_TEXT_MODE;
    e->v[S_YEARS] = CLARUS_DEF_NUMBER_MODE;
    e->v[S_ABBREV] = CLARUS_DEF_ABBREVIATIONS;
    e->v[S_PHRASE_PRED] = CLARUS_DEF_PHRASE_PRED;
    e->v[S_BUILTIN] = CLARUS_DEF_BUILTIN_DICT;
    e->v[S_PAUSE_MODE] = CLARUS_DEF_PAUSE_MODE;
    e->v[S_PHONEMES] = CLARUS_DEF_WANT_PHONEMES;
    e->v[S_ROMANISER] = CLARUS_DEF_ROMANISER;
    e->v[S_CLARITY] = CLARUS_DEF_CLARITY;
    e->pause_scale = 100;
    load_voice(e, &l->voice[0]);
    e->format = CLARUS_FORMAT_S16;
    e->lang = l;
}

/*
 * The core is in `language` and has been told nothing else: a new engine, a reset, a change of
 * language. A language of the standard lineage is then sent everything with the next input; one
 * of the later lineage starts silently in its first voice at the defaults and is sent only what
 * differs (src/eci/input.c, eci_sent_begin).
 */
static void sent_begin(clarus_engine *e, uint32_t language)
{
    const api_lang *l = api_lang_by_id(language);

    memset(e->sent_v, 0, sizeof e->sent_v);
    e->sent_lang = language;
    e->sent_known = 0;
    if (l != NULL && l->later) {
        const clarus_voice *v = &l->voice[0];

        e->sent_v[S_RATE] = CLARUS_DEF_RATE_HZ;
        e->sent_v[S_PRESET] = 1;
        e->sent_v[S_GENDER] = v->gender;
        e->sent_v[S_HEAD] = v->head_size;
        e->sent_v[S_PITCH] = v->pitch;
        e->sent_v[S_FLUCT] = v->pitch_range;
        e->sent_v[S_ROUGH] = v->roughness;
        e->sent_v[S_BREATH] = v->breathiness;
        e->sent_v[S_SPEED] = v->rate;
        e->sent_v[S_VOLUME] = v->volume;
        e->sent_v[S_TEXT_MODE] = CLARUS_DEF_TEXT_MODE;
        e->sent_v[S_YEARS] = CLARUS_DEF_NUMBER_MODE;
        e->sent_v[S_ABBREV] = CLARUS_DEF_ABBREVIATIONS;
        e->sent_v[S_PHRASE_PRED] = CLARUS_DEF_PHRASE_PRED;
        e->sent_v[S_BUILTIN] = CLARUS_DEF_BUILTIN_DICT;
        e->sent_v[S_PAUSE_MODE] = CLARUS_DEF_PAUSE_MODE;
        e->sent_v[S_PHONEMES] = CLARUS_DEF_WANT_PHONEMES;
        e->sent_v[S_ROMANISER] = CLARUS_DEF_ROMANISER;
        e->sent_v[S_CLARITY] = CLARUS_DEF_CLARITY;
        e->sent_known = S_ALL;
    }
}

/* One interface item into the stream. A setting the core will not take is not an error of the
   stream (as in the ECI layer). */
static int put_item(clarus_engine *e, const clarus_ctl *c)
{
    int rc = clarus_core_put_ctl(e->core, c);

    return rc == CLARUS_E_ARG ? 0 : rc;
}

static int send_ctl(clarus_engine *e, int kind, int32_t value)
{
    clarus_ctl c;

    memset(&c, 0, sizeof c);
    c.kind = (uint16_t)kind;
    c.form = CLARUS_F_ABS;
    c.value = value;
    c.src_len = clarus_annot_setting_len(kind, CLARUS_F_ABS, value);
    return put_item(e, &c);
}

/* resend_all's item list, on the scratch stack (base/scratch.h). */
struct resend_tmp {
    clarus_ctl items[64];
};

static int resend_all_with(clarus_engine *e, const api_lang *l, struct resend_tmp *t)
{
    clarus_resend st;
    clarus_ctl *items = t->items;
    int n, rc;

    memset(&st, 0, sizeof st);
    st.preset = e->v[S_PRESET];
    for (int k = 0; k < 8; k++)
        st.voice[k] = e->v[S_VOICE0 + k];
    st.rate_hz = e->v[S_RATE];
    st.wideband = (uint8_t)e->v[S_WIDEBAND];
    st.text_mode = (uint8_t)e->v[S_TEXT_MODE];
    st.number_mode = (uint8_t)e->v[S_YEARS];
    st.abbreviations = (uint8_t)e->v[S_ABBREV];
    st.phrase_prediction = (uint8_t)e->v[S_PHRASE_PRED];
    st.builtin_dict = (uint8_t)e->v[S_BUILTIN];
    st.pause_mode = (uint8_t)e->v[S_PAUSE_MODE];
    st.want_phonemes = (uint8_t)e->v[S_PHONEMES];
    st.romaniser = (uint8_t)e->v[S_ROMANISER];
    st.clarity = (uint8_t)e->v[S_CLARITY];
    n = clarus_annot_resend(&l->data, &st, items, (int)CLARUS_COUNT(t->items));
    if (n < 0)
        return n;
    for (int i = 0; i < n; i++)
        if ((rc = put_item(e, &items[i])) != 0)
            return rc;
    memcpy(e->sent_v, e->v, sizeof e->sent_v);
    e->sent_known = S_ALL;
    return 0;
}

/* Everything, in the one order clarus_annot_resend gives. */
static int resend_all(clarus_engine *e, const api_lang *l)
{
    size_t mark = clarus_scratch_mark();
    struct resend_tmp *t = CLARUS_SCRATCH_NEW(struct resend_tmp, 1);
    int rc = t != NULL ? resend_all_with(e, l, t) : CLARUS_E_NOMEM;

    clarus_scratch_release(mark);
    return rc;
}

/*
 * Brings the core's settings up to date ahead of the next input: in full when an utterance
 * opens, else what the caller changed since the last push. The language first; then, for the
 * standard lineage, a full resend when one is due; otherwise each setting that differs.
 */
static int sync(clarus_engine *e, bool opening)
{
    const api_lang *l;
    uint32_t mask;
    int rc;

    if ((opening || e->lang_dirty) && e->lang->id != e->sent_lang) {
        if ((rc = send_ctl(e, CLARUS_C_LANGUAGE, (int32_t)e->lang->id)) != 0)
            return rc;
        /* The core keeps its settings on a switch. Later languages only receive
           the differences, so compare against the settings actually sent. */
        if (e->lang->later)
            e->sent_lang = e->lang->id;
        else
            sent_begin(e, e->lang->id);
    }
    e->lang_dirty = false;
    l = api_lang_by_id(e->sent_lang);
    if (l == NULL)
        l = e->lang;
    if (!l->later && (e->resend || (opening && e->sent_known != S_ALL))) {
        e->resend = false;
        e->dirty = 0;
        return resend_all(e, l);
    }
    e->resend = false;
    mask = opening ? S_ALL : e->dirty;
    e->dirty = 0;
    for (int i = 0; i < S_N; i++) {
        uint32_t bit = 1u << i;

        if (i == S_PRESET || (mask & bit) == 0)
            continue;
        if ((e->sent_known & bit) != 0 && e->sent_v[i] == e->v[i])
            continue;
        if ((rc = send_ctl(e, KIND[i], e->v[i])) != 0)
            return rc;
        e->sent_v[i] = e->v[i];
        e->sent_known |= bit;
    }
    return 0;
}

/* ---- following annotations ---------------------------------------------------------------------- */

#define VOICE_BITS (((1u << 8) - 1) << S_VOICE0)

typedef struct mirror_ctx {
    clarus_engine *e;
    uint32_t       language;
} mirror_ctx;

static void note(clarus_engine *e, int s, int32_t value)
{
    e->sent_v[s] = value;
    e->sent_known |= 1u << s;
}

/* One item the core will read from the text: the record follows it as the ECI layer's does, and
   forgets what it cannot follow. */
static void mirror_seen(void *ctx, const clarus_ctl *c)
{
    static const int32_t top[8] = { 1, 100, 100, 100, 100, 100, 250, 100 };
    mirror_ctx *mc = ctx;
    clarus_engine *e = mc->e;
    int s = -1;

    if (c->kind == CLARUS_C_LANGUAGE) {
        if (api_lang_by_id((uint32_t)c->value) == NULL)
            return;                     /* the core will not switch either */
        e->sent_lang = (uint32_t)c->value & 0xFFFF00FFu;
        e->sent_known = 0;              /* what the core keeps across a switch is its own affair */
        mc->language = (uint32_t)c->value;
        return;
    }
    for (int i = 0; i < S_N; i++)
        if (KIND[i] == c->kind) {
            s = i;
            break;
        }
    if (s < 0)
        return;                         /* a mark, a pronunciation, a pause: no setting */
    switch (s) {
    case S_PRESET:
        /* The core takes the preset's voice: the record of voice 0 no longer holds. */
        note(e, S_PRESET, c->value);
        e->sent_known &= ~VOICE_BITS;
        return;
    case S_TEXT_MODE:
    case S_YEARS:
        note(e, s, c->value);
        return;
    case S_ABBREV:
    case S_PHRASE_PRED:
        note(e, s, c->value != 0);
        return;
    default:
        break;
    }
    if (s >= S_VOICE0 && s < S_VOICE0 + 8 && c->form == CLARUS_F_ABS) {
        int k = s - S_VOICE0;
        int32_t v = c->value > top[k] ? top[k] : c->value;

        if (clarus_units_engine_ok(k, v))
            note(e, s, v);
        return;                         /* out of range: the core ignores it too */
    }
    e->sent_known &= ~(1u << s);
}

/* Follows the settings annotated text s[0..n) gives the core, from the language it starts in. */
static void mirror(clarus_engine *e, const uint8_t *s, size_t n)
{
    mirror_ctx mc = { e, e->sent_lang };
    size_t off = 0;

    while (off < n) {
        const api_lang *l = api_lang_by_id(mc.language);
        clarus_annot_env env;
        size_t used;

        if (l == NULL)
            return;
        env.lang = &l->data;
        env.real_world_units = false;
        used = clarus_annot_observe(&env, s + off, n - off, mirror_seen, &mc);
        if (used == 0 || used >= n - off)
            return;
        off += used;                    /* past a language item, taken or (like the core) not */
    }
}

/* ---- calls, cancels and the end of a call ------------------------------------------------------- */

/* The utterance in hand is gone: the core drops what it holds and its cancel flag is cleared. */
static void drop(clarus_engine *e)
{
    clarus_core_forget(e->core);
    atomic_store(&e->cancel_req, 0);
    atomic_store(&e->cancel_hit, 0);
    if (e->annotated) {
        /* Annotations the core read before it stopped are not in the record: trust none of it. */
        e->sent_lang = clarus_core_language(e->core) & 0xFFFF00FFu;
        e->sent_known = 0;
    }
    e->open = false;
    e->annotated = false;
    e->resend = true;           /* after a stop the ECI layer sends everything again too */
    e->dirty = 0;
    e->lang_dirty = false;
    e->stopped = false;
    e->core_err = 0;
    e->report = NULL;
}

/* The start of a call that drives the core. CLARUS_ERR_BUSY from inside the engine's handler;
   CLARUS_ERR_CANCELLED if a cancel since the last call discarded the open utterance. */
static clarus_status enter(clarus_engine *e)
{
    bool hit, req;

    if (e->in_call)
        return CLARUS_ERR_BUSY;
    e->in_call = true;
    atomic_store(&e->busy, 1);
    hit = atomic_exchange(&e->cancel_hit, 0) != 0;
    req = atomic_exchange(&e->cancel_req, 0) != 0;
    if (hit)
        clarus_core_forget(e->core);    /* the core may hold a cancel from a call that has ended */
    if (req && e->open) {
        drop(e);
        atomic_store(&e->busy, 0);
        e->in_call = false;
        return CLARUS_ERR_CANCELLED;
    }
    return CLARUS_OK;
}

static void leave(clarus_engine *e)
{
    atomic_store(&e->busy, 0);
    e->in_call = false;
}

/* What a core call's result means for the caller. A non-zero result means the core dropped what
   it had (a cancel, the handler's stop, no memory): it is forgotten and the utterance ends. */
static clarus_status after(clarus_engine *e, int rc)
{
    clarus_status st;

    if (rc == 0)
        return CLARUS_OK;
    st = e->core_err != 0 ? api_status(e->core_err)
       : rc == CLARUS_E_CANCELLED ? CLARUS_ERR_CANCELLED : api_status(rc);
    drop(e);
    return st;
}

/* Opens an utterance if none is open; brings the settings up to date either way. */
static int prepare(clarus_engine *e)
{
    bool opening = !e->open;

    if (opening) {
        e->open = true;
        e->annotated = false;
        e->offset = 0;
        e->utt_rate = (uint32_t)e->v[S_RATE];
        e->utt_format = e->format;
        e->stopped = false;
        e->core_err = 0;
    }
    return sync(e, opening);
}

/* ---- events ------------------------------------------------------------------------------------- */

static int deliver(clarus_engine *e, const clarus_event *ev)
{
    if (e->handler == NULL)
        return 0;
    if (e->handler(e->user, ev) != CLARUS_CONTINUE) {
        e->stopped = true;
        return 1;
    }
    return 0;
}

/* Bytes of the language's own alphabet as UTF-8, into e->name. `public_enc`: the core has
   already put them in the language's public encoding (the phoneme report). */
static int name_utf8(clarus_engine *e, uint32_t language, const uint8_t *s, size_t n, bool public_enc,
                     clarus_buf *out)
{
    const api_lang *l = api_lang_by_id(language);
    int enc = l != NULL ? l->data.inv.facts->encoding : CLARUS_ENC_CP1252;

    (void)e;
    if (l == NULL || enc == CLARUS_ENC_CONVERTER || (public_enc && enc == CLARUS_ENC_UTF8_MAPPED))
        return clarus_buf_append(out, s, n);
    return clarus_recode_out_utf8(&l->data, s, n, out);
}

static int fail(clarus_engine *e, int rc)
{
    if (e->core_err == 0)
        e->core_err = rc;
    return 1;
}

static int sink(void *ctx, const clarus_core_event *cev)
{
    clarus_engine *e = ctx;
    clarus_event ev;
    uint32_t language = clarus_core_language(e->core);
    int rc;

    memset(&ev, 0, sizeof ev);
    ev.sample_rate = e->utt_rate;
    ev.offset = e->offset;
    switch (cev->kind) {
    case CLARUS_EV_SAMPLES:
        if (cev->n == 0 || e->report != NULL)
            return 0;
        ev.type = CLARUS_EVENT_AUDIO;
        ev.sample_count = cev->n;
        ev.samples = cev->pcm;
        if (e->utt_format == CLARUS_FORMAT_F32) {
            if (e->fcap < cev->n) {
                uint32_t *f = realloc(e->fbuf, cev->n * sizeof *f);

                if (f == NULL)
                    return fail(e, CLARUS_E_NOMEM);
                e->fbuf = f;
                e->fcap = cev->n;
            }
            for (size_t i = 0; i < cev->n; i++)
                e->fbuf[i] = f32_of_pcm16(cev->pcm[i]);
            ev.samples = e->fbuf;
        }
        e->offset += cev->n;
        return deliver(e, &ev);

    case CLARUS_EV_INDEX:
        ev.type = CLARUS_EVENT_MARK;
        ev.id = cev->value;
        return deliver(e, &ev);

    case CLARUS_EV_STRING:
    case CLARUS_EV_AUDIO: {
        static const char begin[] = "BEGIN_AUDIO:";
        const uint8_t *s = cev->data;
        size_t n = cev->n;

        if (cev->kind == CLARUS_EV_AUDIO && n >= sizeof begin - 1 && memcmp(s, begin, sizeof begin - 1) == 0) {
            s += sizeof begin - 1;
            n -= sizeof begin - 1;
        }
        clarus_buf_clear(&e->name);
        if (clarus_buf_reserve(&e->name, 1) != 0 || name_utf8(e, language, s, n, false, &e->name) != 0)
            return fail(e, CLARUS_E_NOMEM);
        ev.type = cev->kind == CLARUS_EV_STRING ? CLARUS_EVENT_MARK : CLARUS_EVENT_SOUND;
        ev.name = (const char *)e->name.p;
        return deliver(e, &ev);
    }

    case CLARUS_EV_PHONEME: {
        const uint8_t *rec = cev->data;
        size_t n = 0;

        if (cev->n < 22 || e->report != NULL)
            return 0;
        language = (uint32_t)rec[10] | (uint32_t)rec[11] << 8 | (uint32_t)rec[12] << 16 | (uint32_t)rec[13] << 24;
        while (n < 4 && rec[n] != 0)
            n++;
        clarus_buf_clear(&e->name);
        if (n == 1 && rec[0] == 0xA4)
            rc = clarus_buf_append(&e->name, "_", 1);       /* the pause */
        else
            rc = clarus_buf_reserve(&e->name, 1) != 0 ? CLARUS_E_NOMEM : name_utf8(e, language, rec, n, false, &e->name);
        if (rc != 0)
            return fail(e, CLARUS_E_NOMEM);
        ev.type = CLARUS_EVENT_PHONEME;
        ev.name = (const char *)e->name.p;
        ev.mouth.height = rec[14];
        ev.mouth.width = rec[15];
        ev.mouth.upturn = rec[16];
        ev.mouth.jaw_open = rec[17];
        ev.mouth.teeth_upper = rec[18];
        ev.mouth.teeth_lower = rec[19];
        ev.mouth.tongue = rec[20];
        ev.mouth.lip_tension = rec[21];
        return deliver(e, &ev);
    }

    case CLARUS_EV_REPORT:
        if (e->report != NULL && name_utf8(e, language, cev->data, cev->n, true, e->report) != 0)
            return fail(e, CLARUS_E_NOMEM);
        return 0;

    case CLARUS_EV_DONE:
        if (e->report != NULL)
            return 0;
        ev.type = CLARUS_EVENT_END;
        return deliver(e, &ev);

    case CLARUS_EV_CUT:
        return 0;
    }
    return 0;
}

/* ---- making and ending -------------------------------------------------------------------------- */

clarus_status clarus_engine_new(const char *language, clarus_engine **engine)
{
    const api_lang *l;
    clarus_engine *e;
    clarus_core_cfg cfg;
    int rc;

    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    *engine = NULL;
    l = api_lang_find(language);
    if (l == NULL)
        return CLARUS_ERR_UNSUPPORTED;
    e = calloc(1, sizeof *e);
    if (e == NULL)
        return CLARUS_ERR_OUT_OF_MEMORY;
    memset(&cfg, 0, sizeof cfg);
    cfg.language = l->id;
    cfg.sink = sink;
    cfg.sink_ctx = e;
    rc = clarus_core_create(&cfg, &e->core);
    if (rc != 0 || e->core == NULL) {
        free(e);
        return rc == CLARUS_E_NOMEM ? CLARUS_ERR_OUT_OF_MEMORY : CLARUS_ERR_UNSUPPORTED;
    }
    atomic_init(&e->cancel_req, 0);
    atomic_init(&e->cancel_hit, 0);
    atomic_init(&e->busy, 0);
    defaults(e, l);
    sent_begin(e, l->id);
    *engine = e;
    return CLARUS_OK;
}

void clarus_engine_free(clarus_engine *engine)
{
    if (engine == NULL)
        return;
    clarus_core_destroy(engine->core);
    free(engine->fbuf);
    clarus_buf_free(&engine->name);
    free(engine);
}

clarus_status clarus_engine_set_handler(clarus_engine *engine, clarus_event_fn handler, void *user)
{
    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if (engine->in_call)
        return CLARUS_ERR_BUSY;
    engine->handler = handler;
    engine->user = user;
    return CLARUS_OK;
}

clarus_status clarus_engine_reset(clarus_engine *engine)
{
    clarus_status st;
    int rc;

    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    st = enter(engine);
    if (st == CLARUS_ERR_CANCELLED)
        st = enter(engine);     /* the cancel discarded what a reset discards anyway */
    if (st != CLARUS_OK)
        return st;
    rc = clarus_core_renew(engine->core, engine->lang->id);
    if (rc != 0) {
        leave(engine);
        return api_status(rc);
    }
    atomic_store(&engine->cancel_req, 0);
    atomic_store(&engine->cancel_hit, 0);
    defaults(engine, engine->lang);
    clarus_eng_set_pause_scale(engine->core, engine->pause_scale);
    sent_begin(engine, engine->lang->id);
    engine->open = false;
    engine->annotated = false;
    engine->resend = false;
    engine->dirty = 0;
    engine->lang_dirty = false;
    leave(engine);
    return CLARUS_OK;
}

/* ---- language, voice, parameters ----------------------------------------------------------------- */

const clarus_language *clarus_engine_language(const clarus_engine *engine)
{
    return engine != NULL ? &engine->lang->pub : NULL;
}

static void switch_language(clarus_engine *e, const api_lang *l)
{
    if (l != e->lang) {
        e->lang = l;
        e->lang_dirty = true;
    }
}

clarus_status clarus_engine_set_language(clarus_engine *engine, const char *language)
{
    const api_lang *l;

    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if (engine->in_call)
        return CLARUS_ERR_BUSY;
    l = api_lang_find(language);
    if (l == NULL)
        return CLARUS_ERR_UNSUPPORTED;
    switch_language(engine, l);
    return CLARUS_OK;
}

clarus_status clarus_engine_set_voice(clarus_engine *engine, const clarus_voice *voice)
{
    const api_lang *l;

    if (engine == NULL || voice == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    l = api_lang_of(voice->language);
    if (l == NULL || voice->index >= API_VOICES || &l->voice[voice->index] != voice)
        return CLARUS_ERR_INVALID_ARGUMENT;     /* not a record of ours */
    if (engine->in_call)
        return CLARUS_ERR_BUSY;
    switch_language(engine, l);
    load_voice(engine, voice);
    engine->resend = true;
    for (int k = 0; k < 8; k++)
        engine->dirty |= 1u << (S_VOICE0 + k);
    return CLARUS_OK;
}

const clarus_voice *clarus_engine_voice(const clarus_engine *engine)
{
    return engine != NULL ? engine->voice : NULL;
}

clarus_status clarus_engine_set_param(clarus_engine *engine, clarus_param param, int32_t value)
{
    int32_t lo, hi;
    int s;

    if (engine == NULL || clarus_param_range(param, &lo, &hi) != CLARUS_OK || value < lo || value > hi)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if (param == CLARUS_PARAM_SAMPLE_RATE && value != 8000 && value < 11025)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if (engine->in_call)
        return CLARUS_ERR_BUSY;
    if (param == CLARUS_PARAM_SAMPLE_RATE || param == CLARUS_PARAM_SAMPLE_FORMAT || param == CLARUS_PARAM_WIDEBAND) {
        if (engine->open)
            return CLARUS_ERR_BUSY;
        if (param == CLARUS_PARAM_SAMPLE_FORMAT) {
            engine->format = value;
            return CLARUS_OK;
        }
    }
    if (param == CLARUS_PARAM_PAUSE_SCALE) {
        engine->pause_scale = value;
        clarus_eng_set_pause_scale(engine->core, value);
        return CLARUS_OK;
    }
    s = setting_of(param);
    engine->v[s] = value;
    engine->dirty |= 1u << s;
    return CLARUS_OK;
}

clarus_status clarus_engine_get_param(const clarus_engine *engine, clarus_param param, int32_t *value)
{
    int s;

    if (engine == NULL || value == NULL || clarus_param_range(param, NULL, NULL) != CLARUS_OK)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if (param == CLARUS_PARAM_SAMPLE_FORMAT) {
        *value = engine->format;
        return CLARUS_OK;
    }
    if (param == CLARUS_PARAM_PAUSE_SCALE) {
        *value = engine->pause_scale;
        return CLARUS_OK;
    }
    s = setting_of(param);
    *value = engine->v[s];
    return CLARUS_OK;
}

/* ---- speaking ------------------------------------------------------------------------------------ */

/* The text as the core is to read it, into *out: UTF-8 made well-formed, or an SSML document read
   into annotated text. The core flags in *tx. */
static int input_text(clarus_engine *e, const char *text, size_t length, unsigned flags, clarus_buf *out,
                      unsigned *tx)
{
    const uint8_t *s = (const uint8_t *)text;
    size_t n = api_length(text, length);

    if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) {     /* a byte order mark */
        s += 3;
        n -= 3;
    }
    *tx = CLARUS_TX_UTF8 | CLARUS_TX_UNICODE;
    if ((flags & CLARUS_INPUT_SSML) != 0) {
        *tx |= CLARUS_TX_ANNOT;
        return api_ssml(e->lang, e->v[S_PRESET], e->v[S_VOLUME], s, n, out);
    }
    if ((flags & CLARUS_INPUT_ANNOTATIONS) != 0)
        *tx |= CLARUS_TX_ANNOT;
    return api_utf8_clean(s, n, out);
}

static bool valid_flags(unsigned flags)
{
    return (flags & ~(unsigned)(CLARUS_INPUT_ANNOTATIONS | CLARUS_INPUT_SSML)) == 0 &&
           flags != (CLARUS_INPUT_ANNOTATIONS | CLARUS_INPUT_SSML);
}

/* Text into the open utterance (opened if need be), the record following its annotations. */
static int feed(clarus_engine *e, const clarus_buf *in, unsigned tx)
{
    int rc = prepare(e);

    if (rc != 0 || in->len == 0)
        return rc;
    if ((tx & CLARUS_TX_ANNOT) != 0)
        e->annotated = true;
    rc = clarus_core_put_text(e->core, in->p, in->len, tx);
    if (rc == 0 && (tx & CLARUS_TX_ANNOT) != 0)
        mirror(e, in->p, in->len);
    return rc;
}

/* push_text with the call already entered. */
static clarus_status push_text(clarus_engine *e, const char *text, size_t length, unsigned flags)
{
    clarus_buf in = CLARUS_BUF_INIT;
    unsigned tx;
    int rc;

    if (input_text(e, text, length, flags, &in, &tx) != 0) {
        clarus_buf_free(&in);
        return CLARUS_ERR_OUT_OF_MEMORY;
    }
    rc = feed(e, &in, tx);
    clarus_buf_free(&in);
    return after(e, rc);
}

/* finish with the call already entered. */
static clarus_status finish(clarus_engine *e)
{
    int rc;

    if (!e->open)
        return CLARUS_OK;
    rc = clarus_core_commit(e->core, 0);
    if (rc == CLARUS_E_DATA || rc == CLARUS_E_INTERNAL || rc == CLARUS_E_LIMIT || rc == CLARUS_E_NOSYS) {
        /* Every unit failed; the utterance was ended and CLARUS_EVENT_END delivered. */
        e->open = false;
        return CLARUS_ERR_SYNTHESIS;
    }
    if (rc == 0)
        e->open = false;
    return after(e, rc);
}

clarus_status clarus_engine_push_text(clarus_engine *engine, const char *text, size_t length, unsigned flags)
{
    clarus_status st;

    if (engine == NULL || text == NULL || !valid_flags(flags))
        return CLARUS_ERR_INVALID_ARGUMENT;
    if ((st = enter(engine)) != CLARUS_OK)
        return st;
    st = push_text(engine, text, length, flags);
    leave(engine);
    return st;
}

clarus_status clarus_engine_push_mark(clarus_engine *engine, int32_t id)
{
    clarus_status st;
    clarus_ctl c;
    int rc;

    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if ((st = enter(engine)) != CLARUS_OK)
        return st;
    rc = prepare(engine);
    if (rc == 0) {
        memset(&c, 0, sizeof c);
        c.kind = CLARUS_C_MARK_INDEX;
        c.form = CLARUS_F_ABS;
        c.value = id;
        c.src_len = clarus_annot_setting_len(CLARUS_C_MARK_INDEX, CLARUS_F_ABS, id);
        rc = clarus_core_put_ctl(engine->core, &c);
    }
    st = after(engine, rc);
    leave(engine);
    return st;
}

clarus_status clarus_engine_finish(clarus_engine *engine)
{
    clarus_status st;

    if (engine == NULL)
        return CLARUS_ERR_INVALID_ARGUMENT;
    if ((st = enter(engine)) != CLARUS_OK)
        return st;
    st = finish(engine);
    leave(engine);
    return st;
}

clarus_status clarus_engine_speak(clarus_engine *engine, const char *text, size_t length, unsigned flags)
{
    clarus_status st;

    if (engine == NULL || text == NULL || !valid_flags(flags))
        return CLARUS_ERR_INVALID_ARGUMENT;
    if ((st = enter(engine)) != CLARUS_OK)
        return st;
    if (engine->open)
        st = CLARUS_ERR_BUSY;           /* an utterance is being pushed: finish it first */
    else if ((st = push_text(engine, text, length, flags)) == CLARUS_OK)
        st = finish(engine);
    leave(engine);
    return st;
}

void clarus_engine_cancel(clarus_engine *engine)
{
    if (engine == NULL)
        return;
    atomic_store(&engine->cancel_req, 1);
    if (atomic_load(&engine->busy) != 0) {
        atomic_store(&engine->cancel_hit, 1);
        clarus_core_cancel(engine->core);
    }
}

clarus_status clarus_engine_phonemize(clarus_engine *engine, const char *text, size_t length, unsigned flags,
                                      char **phonemes)
{
    clarus_buf in = CLARUS_BUF_INIT, report = CLARUS_BUF_INIT;
    clarus_status st;
    unsigned tx;
    int rc;

    if (phonemes != NULL)
        *phonemes = NULL;
    if (engine == NULL || text == NULL || phonemes == NULL || !valid_flags(flags))
        return CLARUS_ERR_INVALID_ARGUMENT;
    if ((st = enter(engine)) != CLARUS_OK)
        return st;
    if (engine->open) {
        leave(engine);
        return CLARUS_ERR_BUSY;
    }
    if (input_text(engine, text, length, flags, &in, &tx) != 0 || clarus_buf_reserve(&report, 1) != 0) {
        clarus_buf_free(&in);
        clarus_buf_free(&report);
        leave(engine);
        return CLARUS_ERR_OUT_OF_MEMORY;
    }
    rc = clarus_core_begin(engine->core, CLARUS_OUT_PHONEMES);
    if (rc != 0) {
        st = api_status(rc);
    } else {
        engine->report = &report;
        rc = feed(engine, &in, tx);
        st = rc != 0 ? after(engine, rc) : finish(engine);
        engine->report = NULL;
    }
    clarus_buf_free(&in);
    if (st == CLARUS_OK)
        *phonemes = (char *)report.p;   /* malloc'ed and NUL-terminated (base/arena.h): clarus_free */
    else
        clarus_buf_free(&report);
    leave(engine);
    return st;
}
