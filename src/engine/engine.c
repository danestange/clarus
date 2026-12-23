/*
 * engine/engine.c -- engine lifecycle, language readiness, input ingestion, and utterance control
 * (engine/engine.h; docs/DESIGN.md).
 *
 * Contract: engine/engine.h, engine/trace.h.
 */
#include <stdlib.h>
#include <string.h>

#include "engine/engine_int.h"
#include "model/polish.h"
#include "pack/pack.h"
#include "model/feat.h"
#include "model/feat_schema.h"
#include "model/realise.h"
#include "model/voice.h"
#include "model/vstate.h"
#include "text/dict.h"
#include "text/front.h"

/* ---- the readiness rule ---------------------------------------------------------------------- */

static const clarus_lang *find_lang(uint32_t language)
{
    return clarus_lang_find(language);         /* dialect byte identifies the language */
}

/* Embedded language packs are immutable .rodata bound against the compile-time feature schema, so
   their opened clarus_langdata view is memoised per registered language on first successful open
   (0 empty, 1 being written, 2 published). A concurrent opener can use its own view while the
   first is being published. External pack_override buffers bypass this cache and are always
   validated fresh. */
enum { LANGDATA_MEMO = 32 };
static struct { atomic_int state; clarus_langdata data; } langdata_memo[LANGDATA_MEMO];

static int langdata_slot(const clarus_lang *lang)
{
    for (int i = 0; i < LANGDATA_MEMO; i++)
        if (clarus_lang_at(i) == lang)
            return i;
    return -1;
}

static int open_data(const clarus_lang *lang, const clarus_core_cfg *cfg, clarus_langdata *L)
{
    const void *bytes = NULL;
    size_t n = 0;
    bool embedded = false;
    int slot = -1;

    if (cfg != NULL && cfg->pack_override != NULL) {
        bytes = cfg->pack_override;
        n = cfg->pack_override_size;
    } else if (lang != NULL) {
        bytes = lang->pack;
        n = *lang->pack_size;
        embedded = true;
    }
    memset(L, 0, sizeof *L);
    if (bytes == NULL)
        return 0;
    if (embedded) {
        slot = langdata_slot(lang);
        if (slot >= 0 && atomic_load_explicit(&langdata_memo[slot].state, memory_order_acquire) == 2) {
            *L = langdata_memo[slot].data;
            return 0;
        }
    }
    int rc = clarus_langdata_open(L, bytes, n, clarus_feat_schema_at, NULL);
    if (rc == 0) {
        clarus_dur_bind(L);
        clarus_targets_bind(L);
        clarus_voice_bind(L);
    }
    if (rc == 0 && slot >= 0) {
        int expected = 0;

        if (atomic_compare_exchange_strong_explicit(&langdata_memo[slot].state, &expected, 1,
                                                    memory_order_acq_rel, memory_order_relaxed)) {
            langdata_memo[slot].data = *L;
            atomic_store_explicit(&langdata_memo[slot].state, 2, memory_order_release);
        }
    }
    return rc;
}

int clarus_core_embedded(const clarus_lang *lang, clarus_langdata *data)
{
    if (lang == NULL || lang->pack == NULL || lang->pack_size == NULL || data == NULL)
        return CLARUS_E_ARG;
    return open_data(lang, NULL, data);
}

/* Every module on the path that a force does not replace, asked in the order of the path. */
static int ready(const clarus_lang *lang, const clarus_langdata *L, const clarus_force *f)
{
    bool plan = f != NULL && f->plan != NULL;
    bool unit = !plan && f != NULL && f->unit != NULL;
    int rc;
    if (!plan && !unit) {
        if (lang == NULL)
            return CLARUS_E_ARG;
        if ((rc = clarus_input_ready()) != 0)
            return rc;
        if ((rc = clarus_vstate_ready(L)) != 0 || (rc = clarus_feat_ready()) != 0)
            return rc;
    }
    if (!plan && (f == NULL || f->realise == NULL) && (rc = clarus_realise_ready(L)) != 0)
        return rc;
    bool timing_free = !plan || (f->free & CLARUS_FREE_TIMING) != 0;
    if (timing_free && (f == NULL || f->timing == NULL) && (rc = clarus_dur_ready(L)) != 0)
        return rc;
    if ((f == NULL || f->f0 == NULL) && (rc = clarus_pitch_ready(L)) != 0)
        return rc;
    if ((f == NULL || f->targets == NULL) && (rc = clarus_targets_ready(L)) != 0)
        return rc;
    if ((f == NULL || f->setup == NULL) && (rc = clarus_voice_ready(L)) != 0)
        return rc;
    return 0;
}

/* The language's own open. A language of the shared front end whose text analysis is still a stub
   (its ready hook answers CLARUS_E_NOSYS) is opened without asking the hook, and *pron_only says the
   engine speaks only units whose every word has phones (engine/engine.h, ONE EXCEPTION). */
static int open_reader(const clarus_lang *lang, const clarus_langdata *L, const clarus_lang_env *env,
                       clarus_lang_state **st, bool *pron_only)
{
    *st = NULL;
    *pron_only = false;
    if (lang->ops->open == NULL)
        return 0;
    int rc = lang->ops->open(lang, L, env, st);
    if (rc == CLARUS_E_NOSYS && lang->ops == &clarus_front_lang_ops) {
        *st = NULL;
        rc = clarus_front_open_any(lang, L, env, st);
        *pron_only = rc == 0;
    }
    return rc;
}

void clarus_core_release(void)
{
    for (int i = 0; i < LANGDATA_MEMO; i++)
        atomic_store_explicit(&langdata_memo[i].state, 0, memory_order_release);
#ifdef CLARUS_POLISH
    clarus_polish_release();
#endif
    clarus_pack_release();
}

int clarus_core_probe(uint32_t language)
{
    return clarus_core_probe_data(language, NULL);
}

int clarus_core_probe_data(uint32_t language, clarus_langdata *data)
{
    const clarus_lang *lang = find_lang(language);
    if (lang == NULL)
        return CLARUS_E_ARG;
    clarus_langdata local;
    if (data == NULL)
        data = &local;
    int rc = open_data(lang, NULL, data);
    if (rc == 0)
        rc = ready(lang, data, NULL);
    /* The language's own reader has a say too (its ready hook, text/front.h): it is opened as
       lang_open opens it, and closed again, so that the probe and clarus_core_create agree. */
    if (rc == 0) {
        clarus_lang_env env;
        clarus_lang_state *st = NULL;
        bool pron_only;
        memset(&env, 0, sizeof env);
        rc = open_reader(lang, data, &env, &st, &pron_only);
        if (rc == 0 && st != NULL && lang->ops->close != NULL)
            lang->ops->close(st);
    }
    return rc;
}

/* ---- making and ending ----------------------------------------------------------------------- */

static bool env_cancelled(void *ctx) { return clarus_eng_cancelled(ctx); }

/* The caller's set in force for the language in hand. It holds the caller's encoding: the key
   goes out to it and the translation comes back in (engine/engine.h, ENCODINGS). */
static int env_dict(void *ctx, int volume, const uint8_t *key, size_t n, clarus_buf *out)
{
    clarus_core *e = ctx;
    for (int i = 0; i < CLARUS_ENG_LANGS_MAX; i++) {
        if (e->dict[i] == NULL || e->dict_lang[i] != (e->language & ~0xFF00u))
            continue;
        unsigned volumes = e->L.inv.facts != NULL ? e->L.inv.facts->dict_volumes : 0xFu;
        clarus_buf k = CLARUS_BUF_INIT, t = CLARUS_BUF_INIT;
        /* A set that holds UTF-8 (one made through include/clarus.h, or any set of a UTF-8
           language) is spoken to in UTF-8; any other in the language's public encoding. */
        bool utf8 = clarus_dictset_encoding(e->dict[i]) == CLARUS_ENC_UTF8_MAPPED;
        int rc = utf8 ? clarus_recode_out_utf8(&e->L, key, n, &k) : clarus_recode_out(&e->L, key, n, &k);
        if (rc >= 0) {
            int got = clarus_dictset_get(e->dict[i], volume, volumes, k.p, k.len, &t);
            rc = got == CLARUS_DICT_OK ? 1 : got == CLARUS_DICT_NOMEM ? CLARUS_E_NOMEM : 0;
        }
        if (rc > 0 && clarus_recode_in(&e->L, t.p, t.len, utf8, out) < 0)
            rc = CLARUS_E_NOMEM;
        clarus_buf_free(&k);
        clarus_buf_free(&t);
        return rc;
    }
    return 0;
}

static void lang_close(clarus_core *e)
{
    if (e->lang != NULL && e->lst != NULL && e->lang->ops->close != NULL)
        e->lang->ops->close(e->lst);
    e->lst = NULL;
}

static int lang_open(clarus_core *e, uint32_t language)
{
    const clarus_lang *lang = find_lang(language);
    clarus_langdata L;
    int rc;
    if (lang == NULL && !e->plan_forced)
        return CLARUS_E_ARG;
    if ((rc = open_data(lang, &e->cfg, &L)) != 0)
        return rc;
    if ((rc = ready(lang, &L, e->force)) != 0)
        return rc;
    clarus_lang_state *st = NULL;
    bool opens = !e->plan_forced && !e->unit_forced, pron_only = false;
    /* A language keeps the data it is opened with (the shared front end holds a pointer to it), so
       it is opened on e->L and never on this function's copy, which is gone when it returns. It is
       asked first on the copy, so that a refusal leaves the language in force as it was. */
    if (opens) {
        if ((rc = open_reader(lang, &L, &e->env, &st, &pron_only)) != 0)
            return rc;
        if (st != NULL && lang->ops->close != NULL)
            lang->ops->close(st);
        st = NULL;
    }
    lang_close(e);
    e->lang = lang;
    e->L = L;
    e->have_L = lang != NULL || e->cfg.pack_override != NULL;
    e->language = language;
    e->pron_only = false;
    if (opens && (rc = open_reader(lang, &e->L, &e->env, &st, &pron_only)) != 0) {
        e->lang = NULL;                 /* only an allocation can fail here: it answered 0 above */
        return rc;
    }
    e->lst = st;
    e->pron_only = pron_only;
    return 0;
}

static void fresh_settings(clarus_core *e)
{
    e->ts.text_mode = CLARUS_DEF_TEXT_MODE;
    e->ts.number_mode = CLARUS_DEF_NUMBER_MODE;
    e->ts.abbreviations = CLARUS_DEF_ABBREVIATIONS;
    e->ts.phrase_prediction = CLARUS_DEF_PHRASE_PRED;
    e->ts.builtin_dict = CLARUS_DEF_BUILTIN_DICT;
    e->ts.pause_mode = CLARUS_DEF_PAUSE_MODE;
    e->ts.romaniser = CLARUS_DEF_ROMANISER;
    e->ts.clarity = CLARUS_DEF_CLARITY;
    e->want_phonemes = CLARUS_DEF_WANT_PHONEMES;
    e->out_rate = CLARUS_DEF_RATE_HZ;
    e->wideband = false;
    e->pause_scale = 100;
    e->out_kind = CLARUS_OUT_SPEECH;
    e->mark_sr = CLARUS_DEF_RATE_HZ;
    e->carry = CLARUS_CARRY_BEFORE;
    e->carry_lang = 0;
}

static void fini(clarus_core *e)
{
    lang_close(e);
    clarus_input_destroy(e->in);
    clarus_arena_destroy(e->arena);
    clarus_eng_out_fini(e);
    clarus_buf_free(&e->text);
    e->in = NULL;
    e->arena = NULL;
}

static int init(clarus_core *e, const clarus_core_cfg *cfg, uint32_t language)
{
    memset(e, 0, sizeof *e);
    e->cfg = *cfg;
    e->force = cfg->force;
    e->tap = cfg->tap;
    e->plan_forced = e->force != NULL && e->force->plan != NULL;
    e->unit_forced = !e->plan_forced && e->force != NULL && e->force->unit != NULL;
    e->use_feat = !e->plan_forced && !e->unit_forced;
    e->use_vstate = !e->plan_forced && !e->unit_forced;
    e->env.ctx = e;
    e->env.dict = env_dict;
    e->env.cancelled = env_cancelled;
    atomic_init(&e->cancel, 0);
    fresh_settings(e);
    int rc = lang_open(e, language);
    /* A forced run with a language at hand keeps the voice state too: it is the voice a forced
       stretch is spoken in when no force says otherwise (engine/trace.h, clarus_force.voice). */
    if (rc == 0 && !e->use_vstate && e->have_L && clarus_vstate_ready(&e->L) == 0)
        e->use_vstate = true;
    if (rc == 0 && e->use_vstate)
        rc = clarus_vstate_init(&e->L, CLARUS_RESAMPLE_IN_RATE, &e->voice);
    if (rc == 0 && !e->plan_forced && !e->unit_forced)
        rc = clarus_input_create(&e->in);
    if (rc == 0)
        rc = clarus_arena_create(&e->arena, CLARUS_ENG_ARENA_FIRST, CLARUS_ENG_ARENA_CAP);
    if (rc == 0)
        rc = clarus_eng_out_init(e);
    if (rc != 0)
        fini(e);
    return rc;
}

int clarus_core_create(const clarus_core_cfg *cfg, clarus_core **out)
{
    if (out == NULL)
        return CLARUS_E_ARG;
    *out = NULL;
    if (cfg == NULL || cfg->sink == NULL)
        return CLARUS_E_ARG;
    clarus_core *e = calloc(1, sizeof *e);
    if (e == NULL)
        return CLARUS_E_NOMEM;
    clarus_scratch *scratch;
    int rc = clarus_scratch_create(&scratch, CLARUS_SCRATCH_BYTES);
    if (rc != 0) {
        free(e);
        return rc;
    }
    clarus_scratch *previous = clarus_scratch_enter(scratch);
    rc = init(e, cfg, cfg->language);
    clarus_scratch_leave(previous);
    if (rc != 0) {
        clarus_scratch_destroy(scratch);
        free(e);
        return rc;
    }
    e->scratch = scratch;
    *out = e;
    return 0;
}

void clarus_core_destroy(clarus_core *e)
{
    if (e == NULL)
        return;
    clarus_scratch *scratch = e->scratch, *previous = clarus_scratch_enter(scratch);

    for (int i = 0; i < CLARUS_ENG_LANGS_MAX; i++)
        clarus_dictset_release(e->dict[i]);
    fini(e);
    clarus_scratch_leave(previous);
    clarus_scratch_destroy(scratch);
    free(e);
}

/* ---- the sink and stopping ------------------------------------------------------------------- */

bool clarus_eng_cancelled(clarus_core *e)
{
    return e->stopped || atomic_load_explicit(&e->cancel, memory_order_relaxed) != 0;
}

int clarus_eng_emit(clarus_core *e, const clarus_core_event *ev)
{
    if (e->stopped)
        return CLARUS_E_CANCELLED;
    if (e->cfg.sink(e->cfg.sink_ctx, ev) != 0) {
        e->stopped = true;
        return CLARUS_E_CANCELLED;
    }
    return 0;
}

void clarus_core_cancel(clarus_core *e)
{
    if (e != NULL)
        atomic_store(&e->cancel, 1);
}

static void core_forget(clarus_core *e)
{
    if (e == NULL)
        return;
    if (e->in != NULL)
        clarus_input_clear(e->in);
    clarus_eng_out_forget(e);
    clarus_arena_reset(e->arena);
    if (e->lang != NULL && e->lst != NULL && e->lang->ops->forget != NULL)
        e->lang->ops->forget(e->lst);
    e->carry = CLARUS_CARRY_BEFORE;
    e->spoke = false;
    e->took = false;
    e->gave_up = 0;
    e->reported = false;
    e->stopped = false;
    e->err = 0;
    e->out_kind = CLARUS_OUT_SPEECH;
    atomic_store(&e->cancel, 0);
}

static int core_renew(clarus_core *e, uint32_t language)
{
    if (e == NULL)
        return CLARUS_E_ARG;
    clarus_core *t = calloc(1, sizeof *t);
    if (t == NULL)
        return CLARUS_E_NOMEM;
    int rc = init(t, &e->cfg, language);    /* the engine is unchanged if this fails */
    if (rc != 0) {
        free(t);
        return rc;
    }
    fini(t);
    free(t);
    struct clarus_dictset *dict[CLARUS_ENG_LANGS_MAX];
    uint32_t dict_lang[CLARUS_ENG_LANGS_MAX];
    memcpy(dict, e->dict, sizeof dict);
    memcpy(dict_lang, e->dict_lang, sizeof dict_lang);
    clarus_core_cfg cfg = e->cfg;
    /* init clears the struct. The scratch stack belongs to the engine
       for its entire lifetime, including a failed reinitialization. */
    clarus_scratch *scratch = e->scratch;
    fini(e);
    rc = init(e, &cfg, language);
    e->scratch = scratch;
    memcpy(e->dict, dict, sizeof dict);
    memcpy(e->dict_lang, dict_lang, sizeof dict_lang);
    return rc;
}

uint32_t clarus_core_language(const clarus_core *e) { return e != NULL ? e->language : 0; }

int clarus_core_carry(const clarus_core *e) { return e != NULL ? e->carry : 0; }

bool clarus_core_holding(const clarus_core *e)
{
    return e != NULL && e->in != NULL && !clarus_input_empty(e->in);
}

static int core_set_dict(clarus_core *e, uint32_t language, struct clarus_dictset *set)
{
    if (e == NULL)
        return CLARUS_E_ARG;
    if (set != NULL)
        language = clarus_dictset_language(set);
    language &= ~0xFF00u;               /* the code-set byte is not part of a language's identity */
    if (find_lang(language) == NULL)
        return CLARUS_E_ARG;
    int slot = -1;
    for (int i = 0; i < CLARUS_ENG_LANGS_MAX; i++)
        if (e->dict[i] != NULL && e->dict_lang[i] == language)
            slot = i;
    for (int i = 0; i < CLARUS_ENG_LANGS_MAX && slot < 0; i++)
        if (e->dict[i] == NULL)
            slot = i;
    if (slot < 0)
        return CLARUS_E_LIMIT;
    if (set != NULL)
        clarus_dictset_retain(set);
    clarus_dictset_release(e->dict[slot]);
    e->dict[slot] = set;
    e->dict_lang[slot] = language;
    return 0;
}

/* ---- settings -------------------------------------------------------------------------------- */

static bool is_voice(int kind)
{
    return (kind >= CLARUS_C_VOICE_PRESET && kind <= CLARUS_C_VOLUME) ||
           (kind >= CLARUS_C_GENDER && kind <= CLARUS_C_BREATH);
}

/* Language change: unknown or unready languages leave current language unchanged. The
   synthesiser instance is recreated at the next open (docs/DESIGN.md). */
static int change_language(clarus_core *e, uint32_t language)
{
    if (language == e->language)
        return 0;
    if (!e->plan_forced && clarus_core_probe(language) != 0)
        return CLARUS_E_ARG;
    int rc = lang_open(e, language);
    if (rc != 0)
        return rc;
    if (e->use_vstate && (rc = clarus_vstate_relang(&e->L, &e->voice)) != 0)
        return rc;
    e->need_create = true;
    return 0;
}

void clarus_eng_set_pause_scale(clarus_core *e, int32_t pct)
{
    if (e != NULL)
        e->pause_scale = pct >= 50 && pct <= 250 ? pct : 100;
}

int clarus_eng_setting(clarus_core *e, const clarus_ctl *c)
{
    int rc;
    switch (c->kind) {
    case CLARUS_C_RATE:
        if ((rc = clarus_eng_set_output(e, c->value, e->wideband)) != 0)
            return rc;
        if (e->use_vstate && (rc = clarus_vstate_apply(&e->L, &e->voice, c)) < 0)
            return rc;
        if (!e->configured)
            e->mark_sr = c->value == 8000 ? 8000 : CLARUS_RESAMPLE_IN_RATE;
        return 0;
    case CLARUS_C_WIDEBAND:
        return clarus_eng_set_output(e, e->out_rate, c->value != 0);
    case CLARUS_C_WANT_PHONEMES:
        e->want_phonemes = c->value != 0;
        return 0;
    case CLARUS_C_LANGUAGE:
        return change_language(e, (uint32_t)c->value);
    case CLARUS_C_TEXT_MODE:    e->ts.text_mode = (uint8_t)c->value; return 0;
    case CLARUS_C_NUMBER_MODE:  e->ts.number_mode = (uint8_t)c->value; return 0;
    case CLARUS_C_ABBREV:       e->ts.abbreviations = (uint8_t)c->value; return 0;
    case CLARUS_C_PHRASE_PRED:  e->ts.phrase_prediction = (uint8_t)c->value; return 0;
    case CLARUS_C_BUILTIN_DICT: e->ts.builtin_dict = (uint8_t)c->value; return 0;
    case CLARUS_C_PAUSE_MODE:   e->ts.pause_mode = (uint8_t)c->value; return 0;
    case CLARUS_C_ROMANISER:    e->ts.romaniser = (uint8_t)c->value; return 0;
    case CLARUS_C_CLARITY:      e->ts.clarity = (uint8_t)c->value; return 0;
    default:
        if (is_voice(c->kind) && e->use_vstate) {
            rc = clarus_vstate_apply(&e->L, &e->voice, c);
            return rc < 0 ? rc : 0;
        }
        return 0;
    }
}

/* ---- input ----------------------------------------------------------------------------------- */

static int core_begin(clarus_core *e, clarus_out_kind kind)
{
    if (e == NULL || (kind != CLARUS_OUT_SPEECH && kind != CLARUS_OUT_PHONEMES))
        return CLARUS_E_ARG;
    if (clarus_core_holding(e) || e->spoke)
        return CLARUS_E_STATE;
    e->out_kind = kind;
    return 0;
}

static int place_ctl_mark(clarus_core *e, const clarus_ctl *c)
{
    if (c->kind == CLARUS_C_MARK_INDEX)
        return clarus_eng_place(e, CLARUS_EV_INDEX, false, c->value, NULL, 0);
    return clarus_eng_place(e, c->kind == CLARUS_C_MARK_STRING ? CLARUS_EV_STRING : CLARUS_EV_AUDIO, false, 0,
                         c->ptr, c->len);
}

static bool fatal(int rc) { return rc == CLARUS_E_CANCELLED || rc == CLARUS_E_NOMEM; }

/* A unit is abandoned with `rc`: the utterance remembers the first such error, which is what
   clarus_core_commit answers if no unit of the utterance delivered anything. */
static void note_abandoned(clarus_core *e, int rc)
{
    if (e->gave_up == 0)
        e->gave_up = rc;
}

/* Was every word of the stretch given by a pronunciation annotation (engine/engine.h, ONE
   EXCEPTION)? A word with no syllable is one the language's own reading should have pronounced; a
   word the language did pronounce while its ready hook still answers NOSYS (its words package
   merged before its phrasing) is not given either: its phrase is a stub's. */
static bool pron_given(const clarus_stretch *s)
{
    for (uint32_t w = 0; w < s->nword; w++)
        if (s->word[w].nsyl == 0 || (s->word[w].flags & CLARUS_W_PRON) == 0)
            return false;
    return true;
}

/*
 * Flush leading marks that follow an already-completed sentence before more text commits
 * (`Hello there. `, mark, `Second sentence here` puts the mark outside tail_ctl0 of unit 1).
 * Emits all leading marks through the last mark across intervening whitespace / CLARUS_C_CHUNK_END
 * items so marks arrive before commit. Does not fire before the first unit or in CLARUS_OUT_PHONEMES.
 */
static bool blank(const clarus_unit_in *ui, size_t j)
{
    const clarus_item *it = &ui->item[j];
    if (it->is_ctl)
        return it->ctl.kind == CLARUS_C_CHUNK_END;
    for (size_t b = j == 0 ? ui->first_byte : 0; b < it->len; b++)
        if (ui->text[it->off + b] != ' ')
            return false;
    return true;
}

static int lead_marks(clarus_core *e, const clarus_unit_in *ui)
{
    if (!e->took || e->out_kind != CLARUS_OUT_SPEECH)
        return 0;
    size_t k = 0;                           /* the items through the run's last mark */
    for (size_t j = 0; j < ui->nitem; j++) {
        const clarus_item *it = &ui->item[j];
        if (it->is_ctl && clarus_ctl_is_mark(it->ctl.kind))
            k = j + 1;
        else if (!blank(ui, j))
            break;
    }
    for (size_t j = 0; j < k; j++) {
        const clarus_item *it = &ui->item[j];
        if (!it->is_ctl || !clarus_ctl_is_mark(it->ctl.kind))
            continue;
        int rc = place_ctl_mark(e, &it->ctl);
        if (rc != 0) {
            clarus_input_consume(e->in, j + 1, 0);
            return rc;
        }
    }
    if (k != 0)
        clarus_input_consume(e->in, k, 0);
    return 0;
}

/* Consume and speak all complete units (or all remaining text when `complete` is true);
   abandoned units skip ahead to the next unit. */
static int take_up(clarus_core *e, bool complete)
{
    if (e->in == NULL)
        return 0;
    if (e->lang == NULL || e->lang->ops->next_unit == NULL)
        return CLARUS_E_STATE;
    for (;;) {
        if (clarus_eng_cancelled(e))
            return CLARUS_E_CANCELLED;
        clarus_unit_in ui;
        memset(&ui, 0, sizeof ui);
        ui.item = clarus_input_items(e->in, &ui.nitem, &ui.text, &ui.first_byte);
        if (ui.nitem == 0)
            return 0;
        ui.complete = complete;
        ui.ts = e->ts;
        ui.utt = e->commits + 1;
        ui.index = e->stretch_no;
        clarus_unit_out uo;
        memset(&uo, 0, sizeof uo);
        clarus_arena_reset(e->arena);
        int rc = e->lang->ops->next_unit(e->lst, &ui, e->arena, &uo);
        if (rc == 0)
            return complete ? 0 : lead_marks(e, &ui);
        e->took = true;
        if (rc < 0 && uo.items == 0 && uo.bytes == 0)
            uo.items = 1;                   /* never stall on a unit the language gives up on */
        clarus_input_consume(e->in, uo.items, uo.bytes);
        if (fatal(rc))
            return rc;
        if (rc < 0) {
            note_abandoned(e, rc);
            continue;
        }
        e->ts = uo.ts;
        bool refused = uo.stretch != NULL && e->pron_only && !pron_given(uo.stretch);
        for (size_t k = 0; k < uo.npending; k++) {
            const clarus_ctl *c = &uo.pending_ctl[k];
            rc = clarus_ctl_is_mark(c->kind) ? place_ctl_mark(e, c) : clarus_eng_setting(e, c);
            if (fatal(rc))
                return rc;
        }
        /* Text analysis is a stub (phoneme-only overrides): skip synthesis, but dispatch marks
           and settings in order so caller callbacks stay synchronized. */
        if (refused) {
            const clarus_stretch *s = uo.stretch;
            for (uint32_t k = 0; k < s->nctl; k++) {
                const clarus_ctl *c = &s->ctl[k];
                rc = clarus_ctl_is_mark(c->kind) ? place_ctl_mark(e, c) : clarus_eng_setting(e, c);
                if (fatal(rc))
                    return rc;
            }
            if (s->has_closing && fatal(rc = clarus_eng_setting(e, &s->closing)))
                return rc;
        } else if (uo.stretch != NULL) {
            uo.stretch->pause_scale = (uint16_t)e->pause_scale;
            rc = clarus_eng_speak(e, uo.stretch);
            if (fatal(rc))
                return rc;
            if (rc != 0)
                note_abandoned(e, rc);
            else if (e->out_kind == CLARUS_OUT_PHONEMES)
                e->reported = true;
            if (uo.stretch->has_closing && fatal(rc = clarus_eng_setting(e, &uo.stretch->closing)))
                return rc;
        }
    }
}

static int core_put_ctl(clarus_core *e, const clarus_ctl *c)
{
    if (e == NULL || c == NULL || c->kind >= CLARUS_C_KIND_N)
        return CLARUS_E_ARG;
    if (clarus_eng_cancelled(e))
        return CLARUS_E_CANCELLED;
    if (c->kind == CLARUS_C_LANGUAGE && !e->plan_forced && clarus_core_probe((uint32_t)c->value) != 0)
        return CLARUS_E_ARG;
    if (e->in == NULL) {                    /* stage B is forced: a setting acts at once */
        if (clarus_ctl_is_mark(c->kind))
            return 0;                       /* marks come from the force */
        return clarus_eng_setting(e, c);
    }
    int rc = clarus_input_ctl(e->in, c);
    return rc != 0 ? rc : take_up(e, false);
}

static int core_put_text(clarus_core *e, const uint8_t *bytes, size_t n, unsigned flags)
{
    if (e == NULL || (bytes == NULL && n != 0))
        return CLARUS_E_ARG;
    if (clarus_eng_cancelled(e))
        return CLARUS_E_CANCELLED;
    if (e->in == NULL)
        return 0;                           /* a forced run takes no text */
    while (n > 0) {
        /* Recode UTF-8/CP1252 chunks at the boundary; clarus_input_text reports consumed bytes in
           recoded space (caller bytes when encoding is identity). */
        clarus_buf_clear(&e->text);
        int rc = clarus_recode_in(&e->L, bytes, n, (flags & CLARUS_TX_UTF8) != 0, &e->text);
        if (rc < 0)
            return rc;
        size_t used = 0;
        int mode = clarus_input_text_mode(e->in, e->ts.text_mode);
        unsigned cs = (flags & CLARUS_TX_UNICODE) != 0 && e->L.inv.facts != NULL && e->L.inv.facts->encoding == CLARUS_ENC_CONVERTER
                    ? (unsigned)CLARUS_CS_UTF8 : (e->language >> 8) & 0xFFu;
        rc = clarus_input_text(e->in, &e->L, cs, e->text.p, e->text.len, flags, mode, &used);
        if (rc != 0)
            return rc;
        if (used >= e->text.len)
            break;
        size_t nitem, fb;
        const uint8_t *tx;
        const clarus_item *it = clarus_input_items(e->in, &nitem, &tx, &fb);
        if (nitem != 0 && it[nitem - 1].is_ctl && it[nitem - 1].ctl.kind == CLARUS_C_LANGUAGE) {
            uint32_t to = (uint32_t)it[nitem - 1].ctl.value;
            if (clarus_core_probe(to) != 0) {
                clarus_input_drop_language(e->in);
            } else {
                if (fatal(rc = take_up(e, false)))
                    return rc;
                if (change_language(e, to) != 0)
                    clarus_input_drop_language(e->in);
            }
        }
        if (used == 0 || used > n)
            break;
        bytes += used;
        n -= used;
    }
    return take_up(e, false);
}

/* The marks of a forced utterance that stand after everything it requested. */
static int forced_tail_marks(clarus_core *e)
{
    if (e->force == NULL || e->force->marks == NULL)
        return 0;
    int n = 0;
    int rc = e->force->marks(e->force->ctx, NULL, 0, e->mctl, CLARUS_ENG_MARKS_MAX, &n);
    for (int k = 0; rc >= 0 && k < n; k++)
        rc = place_ctl_mark(e, &e->mctl[k]);
    return rc < 0 ? rc : 0;
}

static int core_commit(clarus_core *e, unsigned flags)
{
    (void)flags;                            /* CLARUS_CM_MORE reserved */
    if (e == NULL)
        return CLARUS_E_ARG;
    if (clarus_eng_cancelled(e))
        return CLARUS_E_CANCELLED;
    int rc = 0;
    if (e->plan_forced || e->unit_forced) {
        /* A forced run stops at the first fault: the fault is the run's answer. */
        for (;;) {
            clarus_arena_reset(e->arena);
            clarus_stretch *s = NULL;
            rc = e->plan_forced ? e->force->plan(e->force->ctx, e->commits + 1, e->arena, &s)
                                : e->force->unit(e->force->ctx, e->commits + 1, e->arena, &s);
            if (rc <= 0 || s == NULL)
                break;
            if ((rc = clarus_eng_speak(e, s)) != 0)
                break;
        }
        if (rc == 0)
            rc = forced_tail_marks(e);
    } else {
        rc = take_up(e, true);
    }
    if (rc == CLARUS_E_CANCELLED || e->stopped)
        return CLARUS_E_CANCELLED;
    /* An utterance in which a unit was abandoned and nothing was delivered was a text the engine
       could not speak: its caller is told, after the end of the utterance has been reported, so
       that the sink hears its last event and the engine speaks the next utterance (engine.h). */
    int failed = (e->gave_up != 0 && !e->spoke && !e->reported) ? e->gave_up : 0;
    int rc2 = clarus_eng_end_utterance(e);
    e->commits++;
    e->spoke = false;
    e->took = false;
    e->gave_up = 0;
    e->reported = false;
    e->out_kind = CLARUS_OUT_SPEECH;
    clarus_arena_reset(e->arena);
    if (rc2 != 0)
        return rc2;
    if (e->plan_forced || e->unit_forced || rc == CLARUS_E_NOMEM)
        return rc;
    return failed;
}

/* ---- the entry points: each runs on the engine's scratch stack (base/scratch.h) ------------- */

int clarus_core_put_ctl(clarus_core *e, const clarus_ctl *c)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_put_ctl(e, c);

    clarus_scratch_leave(previous);
    return rc;
}

int clarus_core_set_dict(clarus_core *e, uint32_t language, struct clarus_dictset *set)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_set_dict(e, language, set);

    clarus_scratch_leave(previous);
    return rc;
}

int clarus_core_put_text(clarus_core *e, const uint8_t *bytes, size_t n, unsigned flags)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_put_text(e, bytes, n, flags);

    clarus_scratch_leave(previous);
    return rc;
}

int clarus_core_commit(clarus_core *e, unsigned flags)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_commit(e, flags);

    clarus_scratch_leave(previous);
    return rc;
}

int clarus_core_begin(clarus_core *e, clarus_out_kind kind)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_begin(e, kind);

    clarus_scratch_leave(previous);
    return rc;
}

void clarus_core_forget(clarus_core *e)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);

    core_forget(e);
    clarus_scratch_leave(previous);
}

int clarus_core_renew(clarus_core *e, uint32_t language)
{
    clarus_scratch *previous = clarus_scratch_enter(e != NULL ? e->scratch : NULL);
    int rc = core_renew(e, language);

    clarus_scratch_leave(previous);
    return rc;
}
