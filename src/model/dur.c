/*
 * model/dur.c -- stage D, segment durations. Contract: model/dur.h; shared arithmetic and nucleus
 * helpers: model/dur_int.h.
 *
 * The timing model (`model/timing` CLM section in lang/<tag>/data) supplies base lengths at speed
 * 50 and minimum floors; this file applies the fixed-point timing rules:
 *
 *   lead           rules on `local`: the transition piece at speed 50
 *   split          rules on `local`: 1 if the transition is divided in two
 *   lead.target    rules on `local` (optional): 1 if a pitch target stands at 97 % of a vowel's
 *                  undivided transition, raising the remainder after it to floor 3 ms
 *   span, tail     rules on `dur`: a consonant's own span and the release piece within it
 *   nucleus        rules on `dur`, evaluated at the nucleus head: total target duration N
 *   nucleus.scale1 ... nucleus.scale4
 *                  rules on `dur` (optional): sequential percentage scaling factors applied to
 *                  N with truncation
 *   pause.lead     rules on `local`: closing transition piece, or 0 where determined by the mark
 *                  (vowel followed by punctuation mark)
 *   pause.mark     rules on `pause`: closing transition length after a vowel
 *   pause.nominal  rules on `pause`: nominal duration of a boundary pause (pause_ms)
 *   pause.voice    rules on `pause`: silence duration inserted on a head-size change (unscaled)
 *   floor.lead, floor.piece, floor.part2
 *                  minimum transition piece, minimum interior piece (and squeeze allowance for the
 *                  vowel), and minimum second piece of a divided transition
 *   lead.stop      constant (optional): 0 if a vowel's transition after an initial voiceless stop
 *                  lies inside the nucleus (unaspirated); 1 or absent if outside (lead_outside)
 *   nucleus.members
 *                  constant (optional): 0 if post-vocalic glides/liquids stay outside the vowel
 *                  nucleus (members_out); 1 or absent if included (as in US English)
 *
 * Speed scaling: each piece scales as floor(d * P / 100), where P is v_speed. Divided transitions
 * scale whole before halving; nucleus totals scale before subtracting scaled fixed pieces,
 * squeezing fixed pieces if crowded. Voice-change pauses are unscaled.
 *
 * Known omission: emphasis scaling on a pause's silence is not applied separately (other pieces
 * inherit emphasis via local features). The 3 ms floor after a pitch target in a vowel's lead is
 * applied when `lead.target` is set, without subtracting that raise from the vowel interior. A
 * vowel's transition lies outside its nucleus after a voiceless stop opening the syllable unless
 * `lead.stop` puts it inside; squeezed nucleus pieces are re-floored; transitions scaled to 1 ms
 * do not split; syllable-final `l` in an unstressed pre-pausal syllable keeps its speed-50
 * interior; and vowels with glottal or /h/ onsets place their transition outside the nucleus.
 */
#include <string.h>

#include "base/scratch.h"
#include "model/dur.h"
#ifdef CLARUS_STYLE
#include "model/style.h"
#endif
#include "model/dur_int.h"

/* ---- arithmetic ------------------------------------------------------------------------------- */

int32_t clarus_dur_scale(int32_t d, int32_t pct)
{
    if (d <= 0 || pct <= 0)
        return 0;
    return (int32_t)clarus_sdiv64((int64_t)d * pct, 100);
}

static void shrink(int32_t *p, int n, int32_t t)
{
    int64_t sum = 0;

    for (int i = 0; i < n; i++)
        sum += p[i];
    if (sum <= 0)
        return;
    int64_t f = clarus_sdiv64(1000 * (int64_t)t, sum);
    for (int i = 0; i < n; i++)
        p[i] = (int32_t)clarus_sdiv64((int64_t)p[i] * f + 500, 1000);
}

void clarus_dur_squeeze(int32_t *p, int n, int32_t np, int32_t m)
{
    int64_t t = 0;

    for (int i = 0; i < n; i++)
        t += p[i];
    if (t <= 0 || n <= 0)
        return;
    int64_t q = clarus_sdiv64(100 * (int64_t)np, t);
    shrink(p, n, (int32_t)clarus_sdiv64(t * q, 100));
    int64_t t1 = 0;
    for (int i = 0; i < n; i++)
        t1 += p[i];
    shrink(p, n, (int32_t)(t1 - m));
}

/* ---- the sounds ------------------------------------------------------------------------------- */

static uint32_t klass(const clarus_langdata *L, const clarus_seg *g)
{
    if (g->kind != CLARUS_SEG_PHONE)
        return CLARUS_CL_PAUSE;
    return g->sound < L->inv.nsound ? L->inv.sound[g->sound].klass : (uint32_t)CLARUS_CL_NONE;
}

static uint32_t feats(const clarus_langdata *L, const clarus_seg *g)
{
    return g->kind == CLARUS_SEG_PHONE && g->sound < L->inv.nsound ? L->inv.sound[g->sound].feat : 0;
}

static bool is_vowel(uint32_t c)
{
    return c == CLARUS_CL_VOWEL || c == CLARUS_CL_DIPHTHONG;
}

int32_t clarus_dur_head(const clarus_langdata *L, const clarus_stretch *s, uint32_t a, uint32_t b)
{
    for (uint32_t i = a; i < b && i < s->nseg; i++)
        if (is_vowel(klass(L, &s->seg[i])))
            return (int32_t)i;
    return -1;
}

/* Each timing program supplies the first twelve outputs. The rest are
   optional. Nucleus percentages apply in order, stopping at the first
   absent factor. These slots are private to the stage and independent
   of both the pack's output order and diagnostic entry numbers. */
enum timing_output {
    D_LEAD, D_SPLIT, D_SPAN, D_TAIL, D_NUCLEUS,
    D_PAUSE_LEAD, D_PAUSE_MARK, D_PAUSE_NOMINAL, D_PAUSE_VOICE,
    D_FLOOR_LEAD, D_FLOOR_PIECE, D_FLOOR_PART2,
    D_LEAD_TARGET, D_LEAD_STOP, D_NUCLEUS_MEMBERS, D_SPEED, D_SPEED_UNIT,
    D_SCALE1, D_SCALE2, D_SCALE3, D_SCALE4
};

static const char timing_name[][16] = {
    [D_LEAD] = "lead", [D_SPLIT] = "split", [D_SPAN] = "span", [D_TAIL] = "tail", [D_NUCLEUS] = "nucleus",
    [D_PAUSE_LEAD] = "pause.lead", [D_PAUSE_MARK] = "pause.mark", [D_PAUSE_NOMINAL] = "pause.nominal",
    [D_PAUSE_VOICE] = "pause.voice", [D_FLOOR_LEAD] = "floor.lead", [D_FLOOR_PIECE] = "floor.piece",
    [D_FLOOR_PART2] = "floor.part2", [D_LEAD_TARGET] = "lead.target", [D_LEAD_STOP] = "lead.stop",
    [D_NUCLEUS_MEMBERS] = "nucleus.members", [D_SPEED] = "speed", [D_SPEED_UNIT] = "speed.unit",
    [D_SCALE1] = "nucleus.scale1", [D_SCALE2] = "nucleus.scale2",
    [D_SCALE3] = "nucleus.scale3", [D_SCALE4] = "nucleus.scale4"
};

void clarus_dur_bind(clarus_langdata *L)
{
    const clarus_clm *m = &L->model[CLARUS_MODEL_TIMING];
    _Static_assert(CLARUS_COUNT(timing_name) == CLARUS_COUNT(L->timing_output), "one slot per timing output");
    L->bound_timing = NULL;
    if (!L->has_model[CLARUS_MODEL_TIMING])
        return;
    for (size_t i = 0; i < CLARUS_COUNT(timing_name); i++) {
        int id = clarus_clm_find(m, timing_name[i]);
        if (id >= UINT8_MAX)
            return;                         /* a larger pack can still use name lookup */
        L->timing_output[i] = id < 0 ? 0 : (uint8_t)(id + 1);
    }
    L->bound_timing = m->blob;
}

CLARUS_NOINLINE static int timing_id(const clarus_langdata *L, enum timing_output slot)
{
    const clarus_clm *m = &L->model[CLARUS_MODEL_TIMING];
    if (L->bound_timing && L->bound_timing == m->blob)
        return (int)L->timing_output[slot] - 1;
    return clarus_clm_find(m, timing_name[slot]);
}

static int32_t model_const(const clarus_langdata *L, enum timing_output slot, int32_t dflt)
{
    const clarus_clm *m = &L->model[CLARUS_MODEL_TIMING];
    int32_t v = dflt;
    int o;

    if (!L->has_model[CLARUS_MODEL_TIMING] || (o = timing_id(L, slot)) < 0 ||
        clarus_clm_int(m, o, clarus_feat_zero, &v, NULL) != 0)
        return dflt;
    return v;
}

/* Does the model say that a vowel's transition after a voiceless stop opening its syllable is
   inside the nucleus? Its constant `lead.stop` is 0 for that; 1, or no such output, keeps it
   outside, as US English's aspiration does. In Polish and Italian, whose stops are not aspirated,
   the nucleus total scales as one quantity at other speeds only with that transition counted in. */
static bool stop_lead_inside(const clarus_langdata *L)
{
    return model_const(L, D_LEAD_STOP, 1) == 0;
}

/* Whether a post-vocalic glide or liquid in the same syllable belongs to the vowel's nucleus
   (true in US English). When `nucleus.members` is 0 (e.g. Polish and Latin American Spanish), the
   nucleus ends at the transition into the glide or liquid, which is timed by its own consonant
   span (and syllable-final `l` before a pause scales normally). Absent or 1 means included. */
static bool members_out(const clarus_langdata *L)
{
    return model_const(L, D_NUCLEUS_MEMBERS, 1) == 0;
}

/* Whether the head vowel's transition lies outside its nucleus. */
static bool lead_outside(const clarus_langdata *L, const clarus_stretch *s, uint32_t h)
{
    const clarus_seg *g = &s->seg[h];

    /* Folded glottal and /h/ onsets place the transition outside the nucleus. */
    if (h == 0 || clarus_dur_h_folded(g) || g->onset == CLARUS_ONSET_GLOTTAL)
        return true;
    const clarus_seg *p = &s->seg[h - 1];
    if (p->kind != CLARUS_SEG_PHONE)
        return true;                                /* the 1 ms after a pause */
    /* Voiceless transition when preceded by a voiceless stop that begins the vowel's syllable. */
    return klass(L, p) == CLARUS_CL_STOP && !(feats(L, p) & CLARUS_FT_VOICED) && p->syl == g->syl &&
           g->syl < s->nsyl && s->syl[g->syl].seg0 == h - 1 && !stop_lead_inside(L);
}

int clarus_dur_nucleus(const clarus_langdata *L, const clarus_stretch *s, uint32_t a, uint32_t b,
                    uint32_t h, clarus_dur_piece *out)
{
    int n = 0;
    const clarus_seg *g = &s->seg[h];

    (void)a;
    if (!lead_outside(L, s, h)) {
        out[n].seg = h;
        out[n++].kind = g->fold > 0 ? CLARUS_DUR_PC_SECOND : CLARUS_DUR_PC_LEAD;
    }
    uint32_t j = h + 1;
    bool liquids = !members_out(L);
    for (; j < b && j < s->nseg && n + 3 < CLARUS_DUR_PIECES_MAX; j++) {
        uint32_t c = klass(L, &s->seg[j]);
        if (!((liquids && (c == CLARUS_CL_GLIDE || c == CLARUS_CL_LIQUID)) ||
              (is_vowel(c) && s->seg[j].of == g->of)))
            break;
        out[n].seg = j;
        out[n++].kind = CLARUS_DUR_PC_LEAD;
        out[n].seg = j;
        out[n++].kind = CLARUS_DUR_PC_SPAN;
    }
    if (j < s->nseg) {
        const clarus_seg *x = &s->seg[j];
        if (x->kind == CLARUS_SEG_PHONE && x->phrase == g->phrase) {
            if (!is_vowel(klass(L, x))) {
                out[n].seg = j;
                out[n++].kind = CLARUS_DUR_PC_LEAD;
            } else if (x->fold > 0) {
                out[n].seg = j;
                out[n++].kind = CLARUS_DUR_PC_FOLD;
            }
        }
    }
    return n;
}

int32_t clarus_dur_piece_len(const clarus_stretch *s, const clarus_dur_piece *p)
{
    const clarus_seg *g = &s->seg[p->seg];

    switch (p->kind) {
    case CLARUS_DUR_PC_LEAD:   return g->lead;
    case CLARUS_DUR_PC_FOLD:   return g->fold;
    case CLARUS_DUR_PC_SECOND: return g->lead - g->fold;
    default:                return g->dur - g->lead;
    }
}

/* ---- the model -------------------------------------------------------------------------------- */

static int ask(const clarus_langdata *L, enum timing_output slot, const int32_t *vec, int32_t *v)
{
    const clarus_clm *m = &L->model[CLARUS_MODEL_TIMING];
    int o = timing_id(L, slot);

    if (o < 0 || clarus_clm_int(m, o, vec, v, NULL) < 0)
        return CLARUS_E_DATA;
    return 0;
}

int clarus_dur_ready(const clarus_langdata *L)
{
    if (L == NULL || !L->has_model[CLARUS_MODEL_TIMING])
        return CLARUS_E_DATA;
    for (int i = D_LEAD; i <= D_FLOOR_PART2; i++)
        if (timing_id(L, i) < 0)
            return CLARUS_E_DATA;
    return 0;
}

void clarus_dur_begin(clarus_dur_state *st)
{
    memset(st, 0, sizeof *st);
}

/* The floors are constants: asked with any vector. */
typedef struct floors { int32_t lead, piece, part2; } floors;

static int get_floors(const clarus_langdata *L, floors *f)
{
    int rc;

    if ((rc = ask(L, D_FLOOR_LEAD, clarus_feat_zero, &f->lead)) != 0 ||
        (rc = ask(L, D_FLOOR_PIECE, clarus_feat_zero, &f->piece)) != 0 ||
        (rc = ask(L, D_FLOOR_PART2, clarus_feat_zero, &f->part2)) != 0)
        return rc;
    return 0;
}

CLARUS_NOINLINE static int32_t speed_of(const clarus_stretch *s, const clarus_seg *g)
{
    if (g->voice < s->nvoice)
        return s->voice[g->voice].work[CLARUS_VW_SPEED];
    return s->nvoice > 0 ? s->voice[0].work[CLARUS_VW_SPEED] : 100;
}

static int32_t no_less_than(int32_t v, int32_t f)
{
    return v < f ? f : v;
}

static void show(const clarus_feat_watch *w, const clarus_stretch *s, int set, uint32_t item,
                 const int32_t *vec)
{
    int n = 0;

    if (w != NULL && w->vector != NULL) {
        (void)clarus_feat_schema((clarus_featset)set, &n);
        w->vector(w->ctx, s, set, item, vec, n);
    }
}

typedef struct ctx {
    const clarus_langdata   *L;
    clarus_stretch          *s;
    clarus_dur_state        *st;
    const clarus_dur_given  *given;
    const clarus_feat_watch *watch;
    floors                fl;
    int                   speed;    /* the model's form `speed`, or -1 (see scale)                */
    int32_t               unit;     /* timing rules express lengths in 1 ms / unit                */
} ctx;

/* Scales base duration d by speed percentage P: floor(d * P / 100) for standard languages, or
   the timing model's closed-form `speed` expression (with fixed-point `speed.unit`) when present
   for later-lineage models. Always returns whole milliseconds. */
static int32_t scale(const ctx *c, int32_t d, int32_t P)
{
    int32_t args[2] = { d, P }, v;

    if (c->speed < 0)
        return clarus_dur_scale(d, P);
    if (d <= 0 || P <= 0 ||
        clarus_clm_form(&c->L->model[CLARUS_MODEL_TIMING], c->speed, args, 2, &v) != CLARUS_E_OK || v < 0)
        return 0;
    return v;
}

static int take(ctx *c, uint32_t i, int want)
{
    clarus_seg *g = &c->s->seg[i];
    clarus_ms lead = g->lead, fold = g->fold, dur = g->dur, tail = g->tail;
    int rc = c->given->lengths(c->given->ctx, c->s, i, want, &lead, &fold, &dur, &tail);

    if (rc < 0)
        return rc;
    g->lead = lead;
    g->fold = fold;
    if (want == CLARUS_DUR_ALL) {
        g->dur = dur;
        g->tail = tail;
    }
    return 0;
}

/* Additional lead time added when a pitch target falls in the undivided transition of vowel i
   (at floor(0.97 * d)), raising the remainder after it to floor.part2. Whether a target occurs
   there is indicated by the timing model's optional `lead.target` rules. */
static int32_t target_raise(const ctx *c, const int32_t *loc, int32_t d)
{
    const clarus_clm *m = &c->L->model[CLARUS_MODEL_TIMING];
    int o = timing_id(c->L, D_LEAD_TARGET);
    int32_t on = 0;

    if (o < 0 || clarus_clm_int(m, o, loc, &on, NULL) < 0 || !on)
        return 0;
    int32_t a = (int32_t)clarus_sdiv64((int64_t)d * 97, 100);
    return a + no_less_than(d - a, c->fl.part2) - d;
}

#ifdef CLARUS_STYLE
/* Apply the same adjustment when the nucleus recomputes a lead to
   distinguish the raw length from a minimum or a target raise. */
static int32_t style_lead(const ctx *c, const clarus_seg *g, int32_t d)
{
    if (g->syl < c->s->nsyl)
        return clarus_style_eval(clarus_style_program, CLARUS_STYLE_LEAD, c->s->syl[g->syl].stress, d);
    return d;
}
#endif

/* Use a short comma before a reporting clause, before speed scaling.
   Explicit and supplied pauses bypass the model. */
static int nominal_pause(const ctx *c, uint32_t i, const clarus_break *b, const int32_t *vec, int32_t *ms)
{
    int rc = ask(c->L, D_PAUSE_NOMINAL, vec, ms);
    if (!rc && *ms > 50 && !b->in_phrase && b->text[0] == ',' && i > 0) {
        uint32_t next = (uint32_t)c->s->seg[i - 1].phrase + 1;
        if (next < c->s->nphrase && clarus_us_tag(c->L, c->s->phrase[next].nuclear))
            *ms = 50;
    }
    return rc;
}

/* lead_of's feature vectors, on the scratch stack (base/scratch.h). */
struct lead_tmp {
    int32_t vec[CLARUS_FEAT_MAX];
    int32_t loc[CLARUS_FEAT_MAX];
};

static int lead_of_with(ctx *c, uint32_t i, bool final, struct lead_tmp *t)
{
    clarus_seg *g = &c->s->seg[i];
    int32_t *vec = t->vec;
    int rc;

    if (i == 0 && !clarus_dur_h_folded(g)) {           /* the first sound of a stretch has none */
        g->lead = g->fold = 0;
    } else if (g->kind != CLARUS_SEG_PHONE) {
        clarus_break *b = g->brk < c->s->nbrk ? &c->s->brk[g->brk] : NULL;
        int32_t *loc = t->loc;
        clarus_feat_local(c->L, c->s, i, loc);
        show(c->watch, c->s, CLARUS_FS_LOCAL, i, loc);
        clarus_feat_pause(c->L, c->s, i, c->st, vec);
        show(c->watch, c->s, CLARUS_FS_PAUSE, i, vec);
        if (b != NULL && b->pause == CLARUS_PAUSE_BOUNDARY && b->ms == CLARUS_MS_MODEL) {
            int32_t ms = 0;
            if (c->given != NULL && c->given->nominal != NULL)
                rc = c->given->nominal(c->given->ctx, c->s, i, &ms);
            else
                rc = nominal_pause(c, i, b, vec, &ms);
            if (rc < 0)
                return rc;
            b->ms = ms < 0 ? 0 : ms;
        }
        if (c->given != NULL) {
            if ((rc = take(c, i, CLARUS_DUR_LEAD)) < 0)
                return rc;
        } else {
            int32_t d;
            if ((rc = ask(c->L, D_PAUSE_LEAD, loc, &d)) != 0)
                return rc;
            if (d == 0 && (rc = ask(c->L, D_PAUSE_MARK, vec, &d)) != 0)
                return rc;
            if (b == NULL || b->pause != CLARUS_PAUSE_VOICE)
                d = scale(c, d, speed_of(c->s, g));
            g->lead = no_less_than(d, c->fl.lead);
            g->fold = 0;
        }
    } else {
        clarus_feat_local(c->L, c->s, i, vec);
        show(c->watch, c->s, CLARUS_FS_LOCAL, i, vec);
        if (c->given != NULL) {
            if ((rc = take(c, i, CLARUS_DUR_LEAD)) < 0)
                return rc;
        } else {
            int32_t d, two;
            if ((rc = ask(c->L, D_LEAD, vec, &d)) != 0 || (rc = ask(c->L, D_SPLIT, vec, &two)) != 0)
                return rc;
#ifdef CLARUS_STYLE
            d = style_lead(c, g, d);
#endif
            d = scale(c, d, speed_of(c->s, g));
            /* a transition scaled to 1 ms or less is kept as a single piece */
            if (two && d > 1) {
                g->fold = no_less_than(d / 2, c->fl.lead);
                g->lead = g->fold + no_less_than(d - d / 2, c->fl.part2);
            } else {
                g->fold = 0;
                g->lead = no_less_than(d, c->fl.lead);
                if (is_vowel(klass(c->L, g)))
                    g->lead += target_raise(c, vec, g->lead);
            }
        }
    }
    g->timed |= CLARUS_SEG_LEAD_SET;
    if (final)
        g->timed |= CLARUS_SEG_LEAD_FINAL;
    return 0;
}

/* The lead of segment i (and, for a boundary pause, its nominal length). */
static int lead_of(ctx *c, uint32_t i, bool final)
{
    size_t mark = clarus_scratch_mark();
    struct lead_tmp *t = CLARUS_SCRATCH_NEW(struct lead_tmp, 1);
    int rc = t != NULL ? lead_of_with(c, i, final, t) : CLARUS_E_NOMEM;

    clarus_scratch_release(mark);
    return rc;
}

/* Returns true when segment i is an `l` in an unstressed syllable nucleus followed directly by a
   pause; such segments preserve their unscaled speed-50 interior duration. */
bool clarus_dur_l_unscaled(const clarus_langdata *L, const clarus_stretch *s, uint32_t i)
{
    const clarus_seg *g = &s->seg[i];

    if (klass(L, g) != CLARUS_CL_LIQUID || !(feats(L, g) & CLARUS_FT_LATERAL) || i == 0 ||
        g->syl >= s->nsyl || members_out(L))
        return false;
    const clarus_syl *y = &s->syl[g->syl];
    uint32_t e = (uint32_t)y->seg0 + y->nseg;          /* a coda after the `l` does not matter
                                                          (`giggles`, `wobbled` before a pause) */
    if (y->stress != 0 || e >= s->nseg || s->seg[e].kind == CLARUS_SEG_PHONE)
        return false;
    int32_t h = clarus_dur_head(L, s, y->seg0, i);
    if (h < 0)
        return false;
    for (uint32_t j = (uint32_t)h + 1; j < i; j++) {         /* inside the nucleus */
        uint32_t c = klass(L, &s->seg[j]);
        if (!(c == CLARUS_CL_GLIDE || c == CLARUS_CL_LIQUID || is_vowel(c)))
            return false;
    }
    return true;
}

/* Step 2: a consonant's own span, with its tail. */
static int span_of(ctx *c, uint32_t i)
{
    clarus_seg *g = &c->s->seg[i];
    int32_t vec[CLARUS_FEAT_MAX];
    int rc;

    clarus_feat_dur(c->L, c->s, i, c->st, vec);
    show(c->watch, c->s, CLARUS_FS_DUR, i, vec);
    if (c->given != NULL) {
        if ((rc = take(c, i, CLARUS_DUR_ALL)) < 0)
            return rc;
    } else {
        int32_t sp, tl, P = speed_of(c->s, g);
        if ((rc = ask(c->L, D_SPAN, vec, &sp)) != 0 || (rc = ask(c->L, D_TAIL, vec, &tl)) != 0)
            return rc;
        if (tl > 0 && tl < sp) {
            int32_t closure = no_less_than(scale(c, sp - tl, P), c->fl.piece);
            g->tail = no_less_than(scale(c, tl, P), c->fl.piece);
            g->dur = g->lead + closure + g->tail;
        } else {
            bool is_enus = c->L != NULL && c->L->inv.facts != NULL && c->L->inv.facts->id == 0x00010000u;
            bool l_unscaled = clarus_dur_l_unscaled(c->L, c->s, i) && !(is_enus && P < 37);
            int32_t span = no_less_than(scale(c, sp, l_unscaled ? 100 : P), c->fl.piece);

            /* Keep short voiced sounds on the frame clock without changing settled leads. */
            if (is_enus && g->syl < c->s->nsyl) {
                uint32_t ck = klass(c->L, g);
                const clarus_syl *y = &c->s->syl[g->syl];
                int32_t min_span = c->L->inv.facts->period_ms - g->lead;

                /* Syllabic L is timed as a consonant. At high speeds it and its coda
                   (the z in "samples") can each fall between frames. Give each a period. */
                if (ck == CLARUS_CL_SYLLABIC ||
                    (i > y->seg0 && klass(c->L, &c->s->seg[i - 1]) == CLARUS_CL_SYLLABIC)) {
                    span = no_less_than(span, min_span);
                } else if (ck == CLARUS_CL_GLIDE || ck == CLARUS_CL_LIQUID ||
                           (ck == CLARUS_CL_NASAL && P < 37)) {
                    int32_t h = clarus_dur_head(c->L, c->s, y->seg0, y->seg0 + y->nseg);

                    if (h >= 0 && i < (uint32_t)h) {
                        if (ck == CLARUS_CL_NASAL) {
                            if (min_span > sp)
                                min_span = sp;
                            if (span < min_span)
                                span = min_span;
                        } else {
                            int32_t want_span = sp < 6 ? sp : no_less_than(scale(c, 16, P), 6);

                            if (want_span > sp)
                                want_span = sp;
                            if (span < want_span)
                                span = want_span;
                        }
                    }
                }
            }
            g->tail = 0;
            g->dur = g->lead + span;
        }
    }
    g->timed |= CLARUS_SEG_LEAD_SET | CLARUS_SEG_LEAD_FINAL | CLARUS_SEG_DUR_SET;
    return 0;
}

/* nucleus_of's feature vectors, on the scratch stack (base/scratch.h). */
struct nucleus_tmp {
    int32_t vec[CLARUS_FEAT_MAX];
    int32_t lv[CLARUS_FEAT_MAX];        /* a piece's local features, in either branch below */
};

static int nucleus_of_with(ctx *c, uint32_t a, uint32_t b, uint32_t h, struct nucleus_tmp *tmp)
{
    clarus_stretch *s = c->s;
    clarus_seg *g = &s->seg[h];
    int32_t *vec = tmp->vec;
    int rc;

    clarus_feat_dur(c->L, s, h, c->st, vec);
    show(c->watch, s, CLARUS_FS_DUR, h, vec);
    if (c->given != NULL) {
        if ((rc = take(c, h, CLARUS_DUR_ALL)) < 0)
            return rc;
    } else {
        int32_t N, len[CLARUS_DUR_PIECES_MAX], span[CLARUS_DUR_PIECES_MAX];
        clarus_dur_piece pc[CLARUS_DUR_PIECES_MAX];
        if ((rc = ask(c->L, D_NUCLEUS, vec, &N)) != 0)
            return rc;
        /* Apply optional sequential percentage factors (`nucleus.scale1` .. `nucleus.scale4`) in
           whole milliseconds with truncation between steps. */
        for (int k = D_SCALE1; k <= D_SCALE4; k++) {
            int32_t pct;
            int id = timing_id(c->L, k);
            if (id < 0)
                break;
            if (clarus_clm_int(&c->L->model[CLARUS_MODEL_TIMING], id, vec, &pct, NULL) < 0)
                return CLARUS_E_DATA;
            /* Evaluate percentage factors at whole-millisecond granularity before unit scaling. */
            N = c->unit * clarus_dur_scale(N / c->unit, pct);
        }
#ifdef CLARUS_STYLE
        if (g->syl < s->nsyl)
            N = clarus_style_eval(clarus_style_program, CLARUS_STYLE_NUCLEUS, s->syl[g->syl].stress, N);
#endif
        int32_t np = scale(c, N, speed_of(s, g)), t = 0, inner;
        int n = clarus_dur_nucleus(c->L, s, a, b, h, pc);
        for (int k = 0; k < n; k++) {
            len[k] = clarus_dur_piece_len(s, &pc[k]);
            span[k] = s->seg[pc[k].seg].dur - s->seg[pc[k].seg].lead;
            t += len[k];
        }
        /* Floor adjustments on divided transitions (floor.part2) and vowel lead target raises do
           not shrink the vowel interior: subtract those increments back out before computing `inner`
           so the vowel retains its unraised duration. */
        int32_t traw = t;
        for (int k = 0; k < n; k++)
            if (pc[k].kind == CLARUS_DUR_PC_SECOND && len[k] == c->fl.part2) {
                int32_t *lv = tmp->lv, d;
                clarus_feat_local(c->L, s, pc[k].seg, lv);
                if (ask(c->L, D_LEAD, lv, &d) == 0) {
#ifdef CLARUS_STYLE
                    d = style_lead(c, &s->seg[pc[k].seg], d);
#endif
                    d = scale(c, d, speed_of(s, &s->seg[pc[k].seg]));
                    if (d - d / 2 < len[k])
                        traw -= len[k] - no_less_than(d - d / 2, c->fl.lead);
                }
            } else if (pc[k].kind == CLARUS_DUR_PC_LEAD && s->seg[pc[k].seg].fold == 0 &&
                       is_vowel(klass(c->L, &s->seg[pc[k].seg]))) {
                /* Exclude the target raise added to a vowel lead from the vowel interior budget. */
                int32_t *lv = tmp->lv, d;
                clarus_feat_local(c->L, s, pc[k].seg, lv);
                if (ask(c->L, D_LEAD, lv, &d) == 0) {
#ifdef CLARUS_STYLE
                    d = style_lead(c, &s->seg[pc[k].seg], d);
#endif
                    d = no_less_than(scale(c, d, speed_of(s, &s->seg[pc[k].seg])), c->fl.lead);
                    /* Only a longer piece can include a positive target raise. */
                    if (len[k] > d && len[k] == d + target_raise(c, lv, d))
                        traw -= len[k] - d;
                }
            }
        bool enus = c->L != NULL && c->L->inv.facts != NULL && c->L->inv.facts->id == 0x00010000u;
        bool shrunk = false;
        int32_t lead_trim = 0;

        if (!enus) {
            if (traw <= np)
                inner = no_less_than(np - traw, c->fl.piece);
            else {
                clarus_dur_squeeze(len, n, np, c->fl.piece);
                shrunk = true;
            }
        } else {
            int32_t p_pct = speed_of(s, g);
            int32_t want_inner = no_less_than(scale(c, g->stress > 0 ? 35 : 20, p_pct), 6);
            bool ext_lead = n == 0 || pc[0].seg != h ||
                            (pc[0].kind != CLARUS_DUR_PC_LEAD && pc[0].kind != CLARUS_DUR_PC_SECOND);
            bool can_trim_lead = !(g->timed & CLARUS_SEG_LEAD_FINAL) ||
                                 (g->syl < s->nsyl && h > s->syl[g->syl].seg0);
            int32_t cur_inner = traw <= np ? no_less_than(np - traw, c->fl.piece) : c->fl.piece;

            /* When external lead (voiceless stop aspiration in the same syllable) leaves too
               little voiced interior on a crowded nucleus, shift excess lead into inner while
               preserving dur and never altering a previously finalized cross-syllable lead. */
            if (ext_lead && can_trim_lead && g->fold == 0 && cur_inner < want_inner) {
                int32_t keep_lead = no_less_than(g->lead / 2, no_less_than(scale(c, 15, p_pct), 4));
                if (g->lead > keep_lead) {
                    int32_t need = want_inner - cur_inner;
                    lead_trim = g->lead - keep_lead;
                    if (lead_trim > need)
                        lead_trim = need;
                    g->lead -= lead_trim;
                }
            }

            int32_t rem_inner = want_inner - lead_trim;
            if (rem_inner < c->fl.piece)
                rem_inner = c->fl.piece;

            int32_t sum_min = 0;
            for (int k = 0; k < n; k++) {
                sum_min += pc[k].kind == CLARUS_DUR_PC_SPAN ? c->fl.piece :
                           pc[k].kind == CLARUS_DUR_PC_SECOND ? c->fl.part2 : c->fl.lead;
            }
            int32_t m_sq = rem_inner;
            if (np > sum_min && m_sq > np - sum_min)
                m_sq = np - sum_min;
            if (m_sq < c->fl.piece)
                m_sq = c->fl.piece;

            if (traw > np && n > 0 && np > 0) {
                clarus_dur_squeeze(len, n, np, m_sq);
                shrunk = true;
            } else if (traw > np - m_sq && n > 0 && traw > 0 && np > m_sq) {
                int32_t f = (1000 * (np - m_sq)) / traw;
                for (int k = 0; k < n; k++)
                    len[k] = (len[k] * f + 500) / 1000;
                shrunk = true;
            } else {
                int32_t rem = np > traw ? np - traw : c->fl.piece;
                inner = no_less_than(no_less_than(rem, c->fl.piece) + lead_trim, 6);
            }
        }
        if (shrunk) {
            int32_t used = 0;
            for (int k = 0; k < n; k++) {
                clarus_seg *x = &s->seg[pc[k].seg];
                /* re-apply duration floors after the squeeze */
                len[k] = no_less_than(len[k], pc[k].kind == CLARUS_DUR_PC_SPAN ? c->fl.piece :
                                  pc[k].kind == CLARUS_DUR_PC_SECOND ? c->fl.part2 : c->fl.lead);
                used += len[k];
                switch (pc[k].kind) {
                case CLARUS_DUR_PC_LEAD:   x->lead = len[k]; break;
                case CLARUS_DUR_PC_FOLD:   x->lead = len[k] + (x->lead - x->fold); x->fold = len[k]; break;
                case CLARUS_DUR_PC_SECOND: x->lead = x->fold + len[k]; break;
                default:                   span[k] = len[k]; break;
                }
            }
            for (int k = 0; k < n; k++) {
                clarus_seg *x = &s->seg[pc[k].seg];
                if (pc[k].seg != h && (x->timed & CLARUS_SEG_DUR_SET))
                    x->dur = x->lead + span[k];
            }
            if (!enus) {
                inner = c->fl.piece;
            } else {
                int32_t rem = np > used ? np - used : c->fl.piece;
                inner = no_less_than(rem + lead_trim, 6);
            }
        }
        g->tail = 0;
        g->dur = g->lead + inner;
    }
    g->timed |= CLARUS_SEG_LEAD_SET | CLARUS_SEG_LEAD_FINAL | CLARUS_SEG_DUR_SET;
    return 0;
}

/* Step 3: the nucleus headed by h. */
static int nucleus_of(ctx *c, uint32_t a, uint32_t b, uint32_t h)
{
    size_t mark = clarus_scratch_mark();
    struct nucleus_tmp *t = CLARUS_SCRATCH_NEW(struct nucleus_tmp, 1);
    int rc = t != NULL ? nucleus_of_with(c, a, b, h, t) : CLARUS_E_NOMEM;

    clarus_scratch_release(mark);
    return rc;
}

static int open_ctx(ctx *c, const clarus_langdata *L, clarus_stretch *s, clarus_dur_state *st,
                    const clarus_dur_given *given, const clarus_feat_watch *watch)
{
    c->L = L;
    c->s = s;
    c->st = st;
    c->given = given;
    c->watch = watch;
    c->fl.lead = c->fl.piece = c->fl.part2 = 0;
    c->speed = -1;
    c->unit = 1;
    if (given != NULL)
        return 0;
    c->speed = timing_id(L, D_SPEED);
    if (c->speed >= 0) {
        c->unit = model_const(L, D_SPEED_UNIT, 0);
        if (c->unit < 1)
            return CLARUS_E_DATA;          /* a form of the speed needs the unit of the lengths */
    }
    return get_floors(L, &c->fl);
}

int clarus_dur_syllable(const clarus_langdata *L, clarus_stretch *s, uint32_t syl, clarus_dur_state *st,
                     const clarus_dur_given *given, const clarus_feat_watch *watch)
{
    ctx c;
    int rc;

    if (L == NULL || s == NULL || st == NULL || syl >= s->nsyl)
        return CLARUS_E_ARG;
    const clarus_syl *y = &s->syl[syl];
    uint32_t a = y->seg0, b = (uint32_t)y->seg0 + y->nseg;
    if (y->nseg == 0 || b > s->nseg || a != st->next_seg ||
        (b == s->nseg && s->words_realised < s->nword))
        return CLARUS_E_STATE;
    if ((rc = open_ctx(&c, L, s, st, given, watch)) != 0)
        return rc;
    /* 1. the leads, and the lead after the syllable */
    for (uint32_t i = a; i < b; i++) {
        const clarus_seg *g = &s->seg[i];
        if ((g->timed & CLARUS_SEG_LEAD_SET) && (g->timed & CLARUS_SEG_LEAD_FINAL))
            continue;
        if ((rc = lead_of(&c, i, true)) != 0)
            return rc;
    }
    if (b < s->nseg && (rc = lead_of(&c, b, !clarus_dur_lead_waits(&s->seg[b]))) != 0)
        return rc;
    /* 2. the consonants' spans, each flagged as it is written; 3. the nucleus */
    int32_t h = clarus_dur_head(L, s, a, b);
    for (uint32_t i = a; i < b; i++)
        if ((int32_t)i != h && (rc = span_of(&c, i)) != 0)
            return rc;
    if (h >= 0 && (rc = nucleus_of(&c, a, b, (uint32_t)h)) != 0)
        return rc;
    /* The l of unstressed US "xl" belongs to the nucleus. Its span can
       shrink again in step 3. As for syllabic L, keep it and its coda
       (the z in "samples") on the frame clock even at the fastest rates. */
    if (given == NULL && L->inv.facts != NULL && L->inv.facts->id == 0x00010000u &&
        y->stress == 0 && h >= 0 && (uint32_t)h + 1 < b &&
        (feats(L, &s->seg[h]) & CLARUS_FT_REDUCED) && (feats(L, &s->seg[h + 1]) & CLARUS_FT_LATERAL)) {
        uint32_t l = (uint32_t)h + 1;
        s->seg[l].dur = no_less_than(s->seg[l].dur, L->inv.facts->period_ms);
        if (l + 1 < b)
            s->seg[l + 1].dur = no_less_than(s->seg[l + 1].dur, L->inv.facts->period_ms);
    }
    for (uint32_t i = a; i < b; i++) {
        s->seg[i].start = st->clock;
        st->clock += s->seg[i].dur;
    }
    st->next_seg = b;
    return 0;
}

int clarus_dur_pause(const clarus_langdata *L, clarus_stretch *s, uint32_t seg, clarus_dur_state *st,
                  const clarus_dur_given *given, const clarus_feat_watch *watch)
{
    ctx c;
    int rc;

    if (L == NULL || s == NULL || st == NULL || seg >= s->nseg)
        return CLARUS_E_ARG;
    clarus_seg *g = &s->seg[seg];
    if (seg != st->next_seg || g->kind == CLARUS_SEG_PHONE)
        return CLARUS_E_STATE;
    if ((rc = open_ctx(&c, L, s, st, given, watch)) != 0)
        return rc;
    if (!(g->timed & CLARUS_SEG_LEAD_SET) && (rc = lead_of(&c, seg, true)) != 0)
        return rc;
    clarus_break *b = g->brk < s->nbrk ? &s->brk[g->brk] : NULL;
    int32_t vec[CLARUS_FEAT_MAX];
    if (b != NULL && b->pause == CLARUS_PAUSE_BOUNDARY && b->ms == CLARUS_MS_MODEL) {
        int32_t ms = 0;
        clarus_feat_pause(L, s, seg, st, vec);
        if ((rc = nominal_pause(&c, seg, b, vec, &ms)) != 0)
            return rc;
        b->ms = ms < 0 ? 0 : ms;
    }
    clarus_feat_pause(L, s, seg, st, vec);
    show(watch, s, CLARUS_FS_PAUSE, seg, vec);
    if (given != NULL) {
        if ((rc = take(&c, seg, CLARUS_DUR_ALL)) < 0)
            return rc;
    } else {
        int32_t sil;
        if (b != NULL && b->pause == CLARUS_PAUSE_VOICE) {
            if ((rc = ask(L, D_PAUSE_VOICE, vec, &sil)) != 0)
                return rc;
        } else {
            /* the nominal length is whole milliseconds: in the timing unit first. The pause
               scale setting is the caller's percent of a rule-derived boundary pause (the
               language's own comma, phrase and sentence pauses); explicit annotations and
               voice-change pauses stand at their given lengths. */
            int32_t ms = b != NULL ? b->ms : 0;
            if (b != NULL && b->pause == CLARUS_PAUSE_BOUNDARY && s->pause_scale != 100)
                ms = clarus_dur_scale(ms, s->pause_scale);
            sil = no_less_than(scale(&c, ms * c.unit, speed_of(s, g)), c.fl.piece);
        }
        g->tail = 0;
        g->dur = g->lead + sil;
    }
    g->timed |= CLARUS_SEG_LEAD_SET | CLARUS_SEG_LEAD_FINAL | CLARUS_SEG_DUR_SET;
    g->start = st->clock;
    st->clock += g->dur;
    st->next_seg = seg + 1;
    if (seg + 1 < s->nseg && (rc = lead_of(&c, seg + 1, !clarus_dur_lead_waits(&s->seg[seg + 1]))) != 0)
        return rc;
    return 0;
}
