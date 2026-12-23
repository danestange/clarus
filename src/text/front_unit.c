/*
 * text/front_unit.c -- the unit reader of the shared front end: tokens, the two counts of the
 * forced close, character counting, end-of-unit handling, and stretch assembly.
 * Contract: text/front.h.
 *
 * The token reader takes tokens in and works on them (expands them) one at a time; N is what it has worked on, as it will be READ, and U what it has taken in and not yet
 * worked on, as written and one for the space. At the start of a unit it takes in until N + U is
 * more than CLARUS_FRONT_INTAKE; then one at a time, and only while fewer than CLARUS_FRONT_IN_HAND
 * wait. After each token worked on, if N + U is more than CLARUS_FRONT_LIMIT the unit closes after
 * that token. The end of committed input counts one when the reader runs into it.
 *
 * Character count rules (`chars`):
 *  - it counts every byte of the text as handed over, every space (a run of several counts
 *    them all) and every control item as src_len + 1;
 *  - a closing setting heads the next unit: it counts src_len + 1, twice if it was written in the
 *    text (a unit that begins with a text-route closing annotation of 5 characters begins at 12);
 *  - the last token of a piece takes the space the interface adds after it (one, if the piece
 *    did not end in a space), and the space the piece ended in if it did;
 *  - an annotation's pause has the count at the end of the annotation, without its space; one
 *    written tight against text has none;
 *  - pause mode 2 writes the smallest pause annotation before a mark (4 characters: a space,
 *    the annotation and the mark's own character count after it), so the word keeps the count
 *    it had without the mark and the annotation's pause has the count after the mark;
 *  - pause modes 1 and 2 write it at the end of a text that ends without a mark, 5 characters on
 *    from the last token's count;
 *  - a text-route closing setting preceded by white space gives that white space to the last
 *    word's count and to the closing pause's;
 *  - a forced close takes the space after its token with it: the closing pause is a pause of text
 *    ' ' one count on, and the next unit starts at the next word (a sentence end does not: the
 *    next unit counts the space as its own first character);
 *  - white space is the space alone once tidied, and a line feed directly after an unpaired byte of
 *    white space adds nothing (text/input.c); the bytes 0xA0, 0xAD and 0xFF are no separator of
 *    tokens.
 * Not established, and assumed: the count of the first word after a tail mark; what a head-size
 * annotation's pause counts at the end of a text.
 */
#include <stdio.h>

#include "text/front_int.h"

typedef struct fr_run {
    int         close;                  /* clarus_close_kind */
    bool        have_closing;
    clarus_ctl     closing;
    uint32_t    closing_c_start, closing_c_end;
    uint8_t     closing_text_route;
    uint8_t     forced_space;           /* the space after the token the unit was cut at went with it */
    uint32_t    after_item, after_off;
    uint32_t    taken, npu;
    bool        virt;
    uint32_t    virt_c_end;
    int64_t     last_text_c_end;        /* c_end of the last text token worked on, or -1 */
    uint32_t    head_n, head_c;         /* what the closing setting leaves for the next unit */
    uint32_t    first_ev_after_close;
} fr_run;

/* ---- the reader ----------------------------------------------------------------------------- */

typedef struct fr_rd {
    const clarus_unit_in *in;
    const clarus_langdata *L;
    uint32_t item, off;
    uint32_t C;
    bool     last_plain;                /* the last token taken was text with no mark after it */
    uint32_t last_c_end;
    bool     virt_done;
    uint8_t  pause_mode;
} fr_rd;

static bool rd_space(const fr_rd *r, uint8_t b) { return fr_is_space(r->L, b); }

/* The next token, or 0 at the end of what there is. */
static int rd_take(fr_rd *r, fr_tok *t)
{
    const clarus_unit_in *in = r->in;

    memset(t, 0, sizeof *t);
    for (;;) {
        const clarus_item *it;

        if (r->item >= in->nitem) {
            if (in->complete && r->pause_mode >= 1 && !r->virt_done && r->last_plain) {
                r->virt_done = true;
                t->virt = 1;
                t->u_len = FR_MODE_ANN;
                t->c_start = r->last_c_end;
                t->c_end = r->last_c_end + FR_MODE_ANN_AT_END;
                t->after_item = r->item;
                t->after_off = 0;
                return 1;
            }
            return 0;
        }
        it = &in->item[r->item];
        if (it->is_ctl) {
            uint8_t spaced;

            if (it->ctl.kind == CLARUS_C_CHUNK_END) {
                r->item++;
                r->off = 0;
                continue;
            }
            spaced = it->ctl.route == CLARUS_RT_INTERFACE || it->ctl.space_taken ? 1 : 0;
            t->ctl = &it->ctl;
            t->c_start = r->C;
            t->c_end = r->C + it->ctl.src_len;
            t->no_chars = it->ctl.route == CLARUS_RT_TEXT && !spaced && r->item + 1 < in->nitem &&
                          !in->item[r->item + 1].is_ctl;     /* tight against the text after it */
            r->C = t->c_end + spaced;
            t->u_len = it->ctl.src_len + 1;
            r->item++;
            r->off = 0;
            if (r->item < in->nitem && in->item[r->item].is_ctl && in->item[r->item].ctl.kind == CLARUS_C_CHUNK_END) {
                if (in->item[r->item].ctl.value == 0) {
                    r->C++;
                    t->c_end++;
                }
                r->item++;
            }
            t->after_item = r->item;
            t->after_off = 0;
            /* A pronunciation stands in the text as a word: the interface finds no mark after it and
               writes the pause mode's annotation, unless the pronunciation ends in a dot (measured:
               `the `[.1kAt]` closes with the short pause, `big `[.1kat.]` with the full one). */
            r->last_plain = it->ctl.kind == CLARUS_C_PRON && t->ctl->len != 0 &&
                            ((const uint8_t *)t->ctl->ptr)[t->ctl->len - 1] != '.';
            r->last_c_end = r->C;
            return 1;
        }
        {
            const uint8_t *base = in->text + it->off;
            uint32_t len = it->len, off = r->off, start, tail;

            while (off < len && rd_space(r, base[off])) {
                off++;
                r->C++;
            }
            if (off >= len) {
                r->item++;
                r->off = 0;
                continue;
            }
            start = off;
            while (off < len && !rd_space(r, base[off]))
                off++;
            t->t.s = base + start;
            t->t.len = off - start;
            t->t.body = fr_body_len(r->L, t->t.s, t->t.len);
            t->t.src_off = start;
            t->c_start = r->C;
            r->C += t->t.len;
            t->c_end = r->C;
            t->c_word_end = t->c_start + t->t.body;
            t->u_len = t->t.len + 1;
            if (r->pause_mode == 2 && t->t.body < t->t.len) {
                t->mode_ann = 1;
                t->u_len += FR_MODE_ANN;
                r->C += FR_MODE_ANN;
                t->c_end = r->C;
            }
            t->followed_by_space = off < len;
            for (tail = off; tail < len && rd_space(r, base[tail]); tail++)
                ;
            t->ws_after = tail - off;
            if (tail >= len && r->item + 1 < in->nitem && in->item[r->item + 1].is_ctl &&
                in->item[r->item + 1].ctl.kind == CLARUS_C_PRON)
                t->t.flags |= CLARUS_TK_BEFORE_PRON | (off >= len ? CLARUS_TK_TIGHT_PRON : 0u);
            if (tail >= len && r->item + 1 < in->nitem && in->item[r->item + 1].is_ctl &&
                in->item[r->item + 1].ctl.kind == CLARUS_C_CHUNK_END && in->item[r->item + 1].ctl.value == 0)
                t->ws_after = 1;            /* the space the interface puts after a piece */
            if (t->ws_after > 1)
                t->u_len += t->ws_after - 1;
            if (tail >= len && r->item + 1 < in->nitem && in->item[r->item + 1].is_ctl &&
                in->item[r->item + 1].ctl.kind == CLARUS_C_CHUNK_END) {
                r->C += (tail - off) + (in->item[r->item + 1].ctl.value == 0 ? 1u : 0u);
                t->c_end = r->C;
                t->t.flags |= CLARUS_TK_CHUNK_LAST;
                r->item += 2;
                r->off = 0;
            } else {
                r->off = off;
            }
            t->after_item = r->item;
            t->after_off = r->off;
            r->last_plain = t->t.body == t->t.len;
            r->last_c_end = r->C;
            return 1;
        }
    }
}

/* ---- a unit --------------------------------------------------------------------------------- */

typedef struct fr_q {
    fr_tok  *tok;
    uint32_t n, cap, head;
} fr_q;

/* What the unit reader holds while it reads (clarus_front.rs): the look-ahead of clarus_front_peek and
   clarus_front_consume works on it. */
struct fr_rs {
    fr_rd    rd;
    fr_q     q;
    uint32_t U;                         /* taken in and not yet worked on */
    fr_run  *res;
};

static int q_push(clarus_front *fe, fr_q *q, const fr_tok *t)
{
    q->tok = fr_grow(fe->a, q->tok, q->n, &q->cap, sizeof *q->tok);
    if (q->tok == NULL)
        return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
    q->tok[q->n++] = *t;
    return 0;
}

static bool passed_over(int rc) { return rc == CLARUS_E_NOSYS; }

static int sentence_end(clarus_front *fe, const fr_tok *t, const fr_tok *next, bool first)
{
    clarus_tok tok = t->t;
    clarus_tok nx;
    int rc;

    if (fe->stop_used && first)
        tok.len = tok.body;
    if (fe->hooks != NULL && fe->hooks->sentence_end != NULL) {
        if (next != NULL)
            nx = next->t;
        rc = fe->hooks->sentence_end(fe, &tok, next != NULL && next->ctl == NULL && !next->virt ? &nx : NULL);
        if (!passed_over(rc))
            return rc;
    }
    /* neutral: a full stop, question mark or exclamation mark followed by more text */
    {
        bool stop = false;

        for (uint32_t i = tok.body; i < tok.len; i++)
            if (tok.s[i] == '.' || tok.s[i] == '?' || tok.s[i] == '!')
                stop = true;
        if (tok.len - tok.body >= 2) {
            bool dots = true;

            for (uint32_t i = tok.body; i < tok.len; i++)
                if (tok.s[i] != '.')
                    dots = false;
            if (dots)
                stop = false;
        }
        if (!stop)
            return CLARUS_SE_NO;
        return next != NULL ? CLARUS_SE_YES : CLARUS_SE_WAIT;
    }
}

static uint32_t read_len(const clarus_front *fe, uint32_t word0)
{
    uint32_t n = 0;

    for (uint32_t i = word0; i < fe->nword; i++) {
        const fr_word *w = &fe->word[i];

        n += w->has_pron ? 1u + w->pron.nphone : (w->flags & CLARUS_EW_LETTER) ? CLARUS_FRONT_LETTER_LEN : w->n + 1u;
    }
    return n + fe->cur_marks;
}

/* A mark of exclamation or question that the language's sentence_end said ends nothing is the
   pause of a comma (EN-READER-1 item 1): the front end made it a sentence's, by its default, when
   it kept the mark with a token a dictionary replaced. Only a mark of those two characters, and
   only the breaks the token made. */
static void soften_marks(clarus_front *fe)
{
    for (uint32_t i = fe->cur_brk0; i < fe->nbrk; i++) {
        fr_break *b = &fe->brk[i];
        bool only = b->mark[0] != 0;

        for (const uint8_t *m = b->mark; *m != 0; m++)
            if (*m != '?' && *m != '!')
                only = false;
        if (only && b->kind == CLARUS_BK_SENTENCE)
            b->kind = CLARUS_BK_COMMA;
    }
}

/* Works on one token: its words and breaks are made, and N is what it will be read as. */
static int work(clarus_front *fe, const fr_tok *t, uint32_t *N, fr_run *res)
{
    int rc;

    fe->cur = t;
    fe->cur_word0 = fe->nword;
    fe->cur_c_end = t->c_end;
    fe->cur_brk0 = fe->nbrk;
    fe->ncons = 0;
    fe->cur_marks = 0;
    fe->has_len_override = false;
    fe->stop_used = false;
    if (t->virt) {
        *N += FR_MODE_ANN;
        res->virt = true;
        res->virt_c_end = t->c_end;
        fe->cur = NULL;
        return 0;
    }
    if (t->ctl != NULL) {
        rc = fr_ctl(fe, t->ctl, 0, t->no_chars ? CLARUS_NO_CHARS : (int32_t)t->c_end);
        *N += t->ctl->src_len + 1;
        fe->cur = NULL;
        return rc;
    }
    rc = fr_token(fe, &t->t, 0, 0);
    {
        /* a reading that consumed tokens (clarus_front_consume) is one piece of text to the end of the
           last of them: that token's count is the words', and what they are read as is in N already */
        const fr_tok *tl = fe->ncons != 0 ? &fe->cons[fe->ncons - 1] : t;

        if (rc == 0 && fe->nword > fe->cur_word0 && fe->word[fe->nword - 1].chars == CLARUS_NO_CHARS)
            fe->word[fe->nword - 1].chars = (int32_t)(tl->mode_ann ? tl->c_word_end : tl->c_end);
        *N += fe->has_len_override ? fe->cur_len_override : read_len(fe, fe->cur_word0);
        for (uint32_t k = 0; k <= fe->ncons; k++) {
            const fr_tok *g = k == 0 ? t : &fe->cons[k - 1];

            if (g->ws_after > 1)
                *N += g->ws_after - 1;          /* every space counts */
            if (g->mode_ann)
                *N += FR_MODE_ANN;
        }
        res->last_text_c_end = tl->c_end;
    }
    return rc;
}

/* Reads one unit's worth of tokens. 1: the unit is complete; 0: its end is not confirmed. */
static int run_in(clarus_front *fe, fr_run *res, struct fr_rs *rs)
{
    const clarus_unit_in *in = fe->in;
    uint32_t N;
    bool exhausted = false, end_counted = false, short_start = false;
    int rc;

    memset(rs, 0, sizeof *rs);
    memset(res, 0, sizeof *res);
    rs->res = res;
    res->last_text_c_end = -1;
    rs->rd.in = in;
    rs->rd.L = fe->L;
    rs->rd.item = 0;
    rs->rd.off = in->nitem != 0 && !in->item[0].is_ctl ? (uint32_t)in->first_byte : 0;
    rs->rd.C = fe->head_c;
    rs->rd.pause_mode = fe->ts.pause_mode;
    N = fe->head_n;

#define TAKE_IN() do { \
        fr_tok nt_; \
        if (rd_take(&rs->rd, &nt_)) { \
            rs->U += nt_.u_len; \
            res->taken++; \
            if ((rc = q_push(fe, &rs->q, &nt_)) != 0) \
                return rc; \
        } else { \
            exhausted = true; \
            if (in->complete) { \
                if (!end_counted) { rs->U += 1; end_counted = true; } \
            } else { \
                short_start = short_start || N + rs->U <= CLARUS_FRONT_INTAKE; \
            } \
        } \
    } while (0)

    while (N + rs->U <= CLARUS_FRONT_INTAKE && !exhausted)
        TAKE_IN();
    res->after_item = 0;
    res->after_off = rs->rd.off;

    for (;;) {
        fr_tok t;
        const fr_tok *next, *tl;
        int se;

        if (rs->q.head >= rs->q.n) {
            if (!exhausted) {
                TAKE_IN();
                continue;
            }
            if (!in->complete)
                return 0;
            res->close = CLARUS_CLOSE_COMMIT;
            res->after_item = (uint32_t)in->nitem;
            res->after_off = 0;
            break;
        }
        t = rs->q.tok[rs->q.head++];
        rs->U -= t.u_len;
        res->npu = N + rs->U;
        if (t.ctl != NULL && clarus_ctl_closes(t.ctl->kind)) {
            res->close = CLARUS_CLOSE_SETTING;
            res->have_closing = true;
            res->closing = *t.ctl;
            res->closing.ptr = NULL;
            res->closing.len = 0;
            res->closing_c_start = t.c_start;
            res->closing_c_end = t.c_end;
            res->closing_text_route = t.ctl->route == CLARUS_RT_TEXT;
            res->after_item = t.after_item;
            res->after_off = t.after_off;
            res->head_n = t.ctl->src_len + 1;
            res->head_c = (t.ctl->src_len + 1) * (t.ctl->route == CLARUS_RT_TEXT ? 2u : 1u);
            break;
        }
        if ((rc = work(fe, &t, &N, res)) != 0)
            return rc;
        tl = fe->ncons != 0 ? &fe->cons[fe->ncons - 1] : &t;
        res->after_item = tl->after_item;
        res->after_off = tl->after_off;
        if (t.ctl == NULL && !t.virt) {
            fe->prev = tl->t;
            fe->has_prev = true;
        } else {
            fe->has_prev = false;
        }
        if (fe->xclose) {
            res->close = CLARUS_CLOSE_SETTING;
            res->have_closing = true;
            res->closing = fe->xclose_ctl;
            res->closing_c_start = res->closing_c_end = tl->c_end;
            res->head_n = res->closing.src_len + 1;
            res->head_c = res->head_n;
            break;
        }
        while (rs->q.n - rs->q.head < CLARUS_FRONT_IN_HAND && !exhausted)
            TAKE_IN();
        res->npu = N + rs->U;
        next = rs->q.head < rs->q.n ? &rs->q.tok[rs->q.head] : NULL;
        if (t.ctl == NULL && !t.virt) {
            uint32_t marks = fe->cur_marks;

            /* the hook is asked of each token the reading took, in order, and the first answer
               that is not no decides; a mark it makes itself is counted in N as one made by expand */
            se = CLARUS_SE_NO;
            for (uint32_t g = 0; g <= fe->ncons && se == CLARUS_SE_NO; g++) {
                se = sentence_end(fe, g == 0 ? &t : &fe->cons[g - 1], g < fe->ncons ? &fe->cons[g] : next, g == 0);
                if (se < 0)
                    return se;
            }
            if (!fe->has_len_override)
                N += fe->cur_marks - marks;
            res->npu = N + rs->U;
            if (se == CLARUS_SE_NO)
                soften_marks(fe);
            if (se == CLARUS_SE_YES || (se == CLARUS_SE_WAIT && next == NULL && in->complete)) {
                res->close = CLARUS_CLOSE_SENTENCE;
                break;
            }
            if (se == CLARUS_SE_WAIT && next == NULL)
                return 0;
        }
        if (N + rs->U > CLARUS_FRONT_LIMIT && (in->complete || !short_start)) {
            res->close = CLARUS_CLOSE_FORCED;
            /* Forced close cuts after the trailing space of the token: its pause stands at that
               space (pause_text ' ') and the next unit begins at the next word without its own
               leading space. */
            if (tl->after_item < in->nitem && !in->item[tl->after_item].is_ctl) {
                const clarus_item *it = &in->item[tl->after_item];

                if (tl->after_off < it->len && in->text[it->off + tl->after_off] == 0x20) {
                    res->after_off = tl->after_off + 1;
                    res->forced_space = 1;
                }
            }
            break;
        }
        if (next == NULL && exhausted && !in->complete)
            return 0;
    }
#undef TAKE_IN
    (void)end_counted;
    return 1;
}

static int run(clarus_front *fe, fr_run *res)
{
    struct fr_rs rs;
    int rc;

    fe->rs = &rs;
    rc = run_in(fe, res, &rs);
    fe->rs = NULL;
    fe->cur = NULL;
    return rc;
}

/* ---- look-ahead ----------------------------------------------------------------------------- */

enum { FR_PEEK_MAX = 64 };

/* The tokens a reading may look at are those the reader would give next, whether or not it has
   taken them in (taking them in changes U, and so where a long unit is cut): the ones waiting, then
   a copy of the reader's own state read on. A control item, or the end of the text, stops it. */
int clarus_front_peek(const clarus_front *fe, int i, clarus_tok *out)
{
    const struct fr_rs *rs;
    fr_rd rd;
    uint32_t qi;

    if (fe == NULL || out == NULL || i == 0 || i < -1 || i > FR_PEEK_MAX)
        return CLARUS_E_ARG;
    rs = fe->rs;
    if (rs == NULL || fe->cur == NULL || fe->cur->ctl != NULL || fe->cur->virt || fe->depth != 0)
        return 0;
    if (i == -1) {
        if (!fe->has_prev)
            return 0;
        *out = fe->prev;
        return 1;
    }
    rd = rs->rd;
    qi = rs->q.head;
    for (int k = 1; k <= i; k++) {
        fr_tok t;

        if (qi < rs->q.n)
            t = rs->q.tok[qi++];
        else if (!rd_take(&rd, &t))
            return 0;
        if (t.ctl != NULL || t.virt)
            return 0;
        if (k == i) {
            *out = t.t;
            return 1;
        }
    }
    return 0;
}

int clarus_front_consume(clarus_front *fe, unsigned n)
{
    struct fr_rs *rs;
    clarus_tok last;
    uint32_t old_end, new_end;

    if (fe == NULL)
        return CLARUS_E_ARG;
    if (n == 0)
        return 0;
    rs = fe->rs;
    if (n > FR_PEEK_MAX || rs == NULL || fe->cur == NULL || fe->cur->ctl != NULL || fe->cur->virt || fe->depth != 0 ||
        clarus_front_peek(fe, (int)n, &last) != 1)
        return CLARUS_E_ARG;
    old_end = fe->cur_c_end;
    new_end = old_end;
    for (unsigned k = 0; k < n; k++) {
        fr_tok t;
        fr_tok *slot;

        if (rs->q.head < rs->q.n) {
            t = rs->q.tok[rs->q.head++];
            rs->U -= t.u_len;
        } else if (rd_take(&rs->rd, &t)) {
            rs->res->taken++;
        } else {
            return CLARUS_E_INTERNAL;              /* peek found it a moment ago */
        }
        slot = FR_APPEND(fe, cons, ncons, cap_cons, fr_tok);
        if (slot == NULL)
            return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
        *slot = t;
        new_end = t.c_end;
    }
    /* what was made of the first token alone stood at its end; it is now the reading's */
    for (uint32_t i = fe->cur_brk0; i < fe->nbrk; i++)
        if (fe->brk[i].chars == (int32_t)old_end)
            fe->brk[i].chars = (int32_t)new_end;
    fe->cur_c_end = new_end;
    return 0;
}

/* ---- the stretch ---------------------------------------------------------------------------- */

static bool ending_kind(int kind) { return kind != CLARUS_BK_ANNOT && kind != CLARUS_BK_HEAD_SIZE && kind != CLARUS_BK_PREDICTED; }

/* The closing pause: the last break after the last word, if it can be one, else a new one. */
static int close_break(clarus_front *fe, fr_run *res)
{
    uint32_t last_word_ev = 0;
    bool any_word = false;
    int32_t wchars = CLARUS_NO_CHARS;
    fr_break *b;
    int kind;

    for (uint32_t i = 0; i < fe->nev; i++)
        if (fe->ev[i].type == FR_EV_WORD) {
            last_word_ev = i;
            any_word = true;
        }
    if (!any_word)
        return 0;
    wchars = fe->word[fe->ev[last_word_ev].idx].chars;
    if (res->close == CLARUS_CLOSE_SETTING && res->closing_text_route && res->last_text_c_end >= 0 && wchars != CLARUS_NO_CHARS &&
        res->closing_c_start > (uint32_t)res->last_text_c_end) {
        wchars = (int32_t)res->closing_c_start;       /* the white space before it goes to the word */
        fe->word[fe->ev[last_word_ev].idx].chars = wchars;
    }
    if (fe->nev > last_word_ev + 1) {
        /* The break that closed the sentence: whatever stands after it in the events is marks and
           other control items taken by take_tail (a mark right after the punctuation), which are
           not breaks and must not hide it (they would get a second sentence pause appended). */
        uint32_t be = fe->nev - 1;

        while (be > last_word_ev && fe->ev[be].type == FR_EV_CTL)
            be--;
        if (be > last_word_ev && fe->ev[be].type == FR_EV_BREAK &&
            (ending_kind(fe->brk[fe->ev[be].idx].kind) ||
             (res->close == CLARUS_CLOSE_COMMIT && fe->brk[fe->ev[be].idx].kind == CLARUS_BK_ANNOT))) {
            fr_break *lb = &fe->brk[fe->ev[be].idx];

            if (res->close == CLARUS_CLOSE_SENTENCE && lb->kind == CLARUS_BK_SEMICOLON)
                res->close = CLARUS_CLOSE_SEMICOLON;
            if (res->close == CLARUS_CLOSE_SETTING && wchars != CLARUS_NO_CHARS && lb->chars == CLARUS_NO_CHARS)
                lb->chars = wchars;
            return 0;
        }
    }
    switch (res->close) {
    case CLARUS_CLOSE_SETTING: kind = fe->ts_pause_mode >= 1 ? CLARUS_BK_MODE : CLARUS_BK_SETTING; break;
    case CLARUS_CLOSE_FORCED:  kind = CLARUS_BK_FORCED; break;
    case CLARUS_CLOSE_COMMIT:  kind = res->virt ? CLARUS_BK_MODE : CLARUS_BK_COMMIT; break;
    default:                kind = CLARUS_BK_SENTENCE; break;
    }
    b = FR_APPEND(fe, brk, nbrk, cap_brk, fr_break);
    if (b == NULL)
        return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
    memset(b, 0, sizeof *b);
    b->kind = (uint8_t)kind;
    b->ctl = -1;
    b->pause = kind == CLARUS_BK_MODE ? CLARUS_PAUSE_ANNOTATION : CLARUS_PAUSE_BOUNDARY;
    b->ms = kind == CLARUS_BK_MODE ? 1 : CLARUS_MS_MODEL;
    if (kind == CLARUS_BK_MODE)
        memcpy(b->text, "`p1", 4);
    if (kind == CLARUS_BK_FORCED && res->forced_space)
        memcpy(b->text, " ", 2);
    b->chars = res->virt ? (int32_t)res->virt_c_end
             : res->close == CLARUS_CLOSE_SETTING && !res->closing_text_route ? (int32_t)res->closing_c_end
             : kind == CLARUS_BK_FORCED && res->forced_space && wchars != CLARUS_NO_CHARS ? wchars + 1
             : wchars;
    fe->ev = fr_grow(fe->a, fe->ev, fe->nev, &fe->cap_ev, sizeof *fe->ev);
    if (fe->ev == NULL)
        return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
    fe->ev[fe->nev].type = FR_EV_BREAK;
    fe->ev[fe->nev].idx = fe->nbrk - 1;
    fe->nev++;
    return 0;
}

/* After a sentence end, the marks that stand next go with the unit that closes. */
static int take_tail(clarus_front *fe, fr_run *res)
{
    const clarus_unit_in *in = fe->in;
    uint32_t item = res->after_item, off = res->after_off;

    for (;;) {
        const clarus_item *it;

        if (item >= in->nitem)
            break;
        it = &in->item[item];
        if (!it->is_ctl) {
            const uint8_t *base = in->text + it->off;
            uint32_t k = off;

            while (k < it->len && fr_is_space(fe->L, base[k]))
                k++;
            if (k < it->len)
                break;
            item++;
            off = 0;
            continue;
        }
        if (it->ctl.kind == CLARUS_C_CHUNK_END) {
            item++;
            off = 0;
            continue;
        }
        if (!clarus_ctl_is_mark(it->ctl.kind))
            break;
        {
            uint32_t idx;
            clarus_ctl *d = FR_APPEND(fe, ctl, nctl, cap_ctl, clarus_ctl);
            fr_ev *e;

            if (d == NULL)
                return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
            *d = it->ctl;
            if (it->ctl.ptr != NULL && it->ctl.len != 0) {
                void *p = clarus_arena_alloc(fe->a, it->ctl.len, 1);

                if (p == NULL)
                    return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
                memcpy(p, it->ctl.ptr, it->ctl.len);
                d->ptr = p;
            }
            idx = fe->nctl - 1;
            e = FR_APPEND(fe, ev, nev, cap_ev, fr_ev);
            if (e == NULL)
                return clarus_arena_capped(fe->a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
            e->type = FR_EV_CTL;
            e->idx = idx;
        }
        item++;
        off = 0;
        res->after_item = item;
        res->after_off = 0;
    }
    return 0;
}

static int build_stretch(clarus_front *fe, const fr_run *res, clarus_stretch **out)
{
    clarus_stretch *s;
    int rc = clarus_stretch_new(fe->a, &s);
    uint32_t nph = 0;
    bool open = false;
    int32_t last_word = -1;
    uint32_t ctl_run = 0, ctl_n = 0, brk_run = 0, brk_n = 0;
    uint32_t unresolved[64], nun = 0;

    if (rc != 0)
        return rc;
    s->utt = fe->in->utt;
    s->index = fe->in->index;
    for (uint32_t i = 0; i < fe->nctl; i++)
        if ((rc = clarus_stretch_add_ctl(s, &fe->ctl[i])) < 0)
            return rc;
    for (uint32_t e = 0; e < fe->nev; e++) {
        const fr_ev *ev = &fe->ev[e];

        if (ev->type == FR_EV_CTL) {
            if (ctl_n == 0)
                ctl_run = ev->idx;
            ctl_n++;
        } else if (ev->type == FR_EV_BREAK) {
            const fr_break *fb = &fe->brk[ev->idx];
            int bi = clarus_stretch_add_break(s);
            clarus_break *b;

            if (bi < 0)
                return bi;
            b = &s->brk[bi];
            if (brk_n == 0)
                brk_run = (uint32_t)bi;
            brk_n++;
            b->kind = fb->kind;
            b->pause = fb->pause;
            b->in_phrase = fb->in_phrase;
            b->phrase = CLARUS_NONE;
            b->after_word = last_word < 0 ? CLARUS_NONE : (uint16_t)last_word;
            b->ctl = fb->ctl < 0 ? CLARUS_NONE : (uint16_t)fb->ctl;
            b->ms = fb->ms;
            b->chars = fb->chars;
            memcpy(b->text, fb->text, sizeof b->text);
            if (fb->in_phrase) {
                if (nun < CLARUS_COUNT(unresolved))
                    unresolved[nun++] = (uint32_t)bi;
            } else if (open) {
                for (uint32_t k = 0; k < nun; k++)
                    s->brk[unresolved[k]].phrase = (uint16_t)(nph - 1);
                nun = 0;
                open = false;
            }
        } else {
            const fr_word *fw = &fe->word[ev->idx];
            int wi = clarus_stretch_add_word(s);
            clarus_word *w;

            if (wi < 0)
                return wi;
            if (!open) {
                int pi = clarus_stretch_add_phrase(s);

                if (pi < 0)
                    return pi;
                s->phrase[pi].word0 = (uint16_t)wi;
                nph++;
                open = true;
            }
            for (uint32_t k = 0; k < nun; k++)
                s->brk[unresolved[k]].phrase = (uint16_t)(nph - 1);
            nun = 0;
            s->phrase[nph - 1].nword++;
            w = &s->word[wi];
            w->phrase = (uint16_t)(nph - 1);
            w->chars = fw->chars;
            w->flags = (uint8_t)((fw->has_pron ? CLARUS_W_PRON : 0) | ((fw->flags & CLARUS_EW_LETTER) ? CLARUS_W_LETTER : 0));
            w->shape = fw->shape;
            w->src_off = fw->src_off;
            w->src_len = fw->src_len;
            w->ctl0 = (uint16_t)ctl_run;
            w->nctl = (uint16_t)ctl_n;
            w->brk_before = (uint16_t)brk_run;
            w->nbrk_before = (uint8_t)brk_n;
            last_word = wi;
            ctl_n = brk_n = 0;
        }
    }
    for (uint32_t k = 0; k < nun; k++)
        s->brk[unresolved[k]].phrase = (uint16_t)(nph > 0 ? nph - 1 : 0);
    s->tail_ctl0 = (uint16_t)ctl_run;
    s->ntail_ctl = (uint16_t)ctl_n;
    s->brk_final = s->nbrk != 0 ? (uint16_t)(s->nbrk - 1) : 0;
    s->close = (uint8_t)res->close;
    if (res->close == CLARUS_CLOSE_SETTING && res->have_closing) {
        s->has_closing = 1;
        s->closing = res->closing;
    }
    /* the after-punctuation the report prints */
    {
        int32_t w = -1;

        for (uint32_t e = 0; e < fe->nev; e++) {
            const fr_ev *ev = &fe->ev[e];

            if (ev->type == FR_EV_WORD) {
                w = (int32_t)ev->idx;
            } else if (ev->type == FR_EV_BREAK && w >= 0 && fe->brk[ev->idx].mark[0] != 0 &&
                       s->word[w].after[0] == 0) {
                size_t keep = sizeof s->word[w].after - 1;      /* all the field holds */

                if (keep > FR_MARK_MAX)
                    keep = FR_MARK_MAX;
                memcpy(s->word[w].after, fe->brk[ev->idx].mark, keep);
                s->word[w].after[keep] = 0;
            }
        }
    }
    *out = s;
    return 0;
}

static bool pron_complete(const clarus_front *fe, const clarus_pron *p)
{
    bool tonal = fe->L->inv.facts != NULL && (fe->L->inv.facts->flags & CLARUS_LF_PITCH_ACCENT);

    for (uint16_t i = 0; i < p->nsyl; i++) {
        const clarus_pron_syl *sy = &p->syl[i];
        unsigned nuclei = 0;
        int role = CLARUS_NUC_NONE;

        /* the rule of the nucleus (pack/schema.h): a flagged second half directly after the
           syllable's nucleus is that nucleus's, not another */
        for (uint16_t k = 0; k < sy->nphone; k++) {
            role = clarus_nucleus_role(&fe->L->inv, p->phone[sy->phone0 + k], role);
            nuclei += role == CLARUS_NUC_HEAD;
        }
        if (sy->stress == CLARUS_PRON_UNMARKED || (!tonal && nuclei != 1))
            return false;
    }
    return p->nsyl != 0;
}

static int analyse(clarus_front *fe, clarus_stretch *s)
{
    const clarus_front_ops *h = fe->hooks;
    int rc;

    if (h != NULL && h->phrase != NULL) {
        rc = h->phrase(fe, s);
        if (!passed_over(rc) && rc < 0)
            return rc;
    }
    for (uint32_t w = 0; w < s->nword; w++) {
        const fr_word *fw = &fe->word[w];

        if (clarus_front_cancelled(fe))
            return CLARUS_E_CANCELLED;
        if (fw->has_pron && pron_complete(fe, &fw->pron)) {
            if ((rc = clarus_front_set_pron(fe, s, w, &fw->pron)) != 0)
                return rc;
        } else if (h != NULL && h->pronounce != NULL) {
            rc = h->pronounce(fe, s, w, fw->letters, fw->n, fw->has_pron ? &fw->pron : NULL);
            if (!passed_over(rc) && rc < 0)
                return rc;
            if (passed_over(rc) && fw->has_pron && (rc = clarus_front_set_pron(fe, s, w, &fw->pron)) != 0)
                return rc;
        } else if (fw->has_pron) {
            if ((rc = clarus_front_set_pron(fe, s, w, &fw->pron)) != 0)
                return rc;
        }
        /* A word given no syllables (a sign whose name is said by the words beside it, or a
           character the language does not read) sits where the next word's syllables will begin,
           as utt.h has it, not at the start of the stretch. */
        if (s->word[w].nsyl == 0)
            s->word[w].syl0 = (uint16_t)s->nsyl;
    }
    if (h != NULL && h->sandhi != NULL) {
        rc = h->sandhi(fe, s);
        if (!passed_over(rc) && rc < 0)
            return rc;
    }
    {
        const char *where = "";

        rc = clarus_stretch_check(&fe->L->inv, s, CLARUS_CHK_TEXT, &where);
        if (rc != 0)
            return CLARUS_E_INTERNAL;
    }
    return 0;
}

/* ---- the entry points ----------------------------------------------------------------------- */

static void begin(clarus_front *fe, const clarus_unit_in *in, clarus_arena *a)
{
    fe->a = a;
    fe->in = in;
    fe->ts = in->ts;
    fe->ts_pause_mode = in->ts.pause_mode;
    fe->skip = 0;
    fe->depth = 0;
    fe->nword = fe->nbrk = fe->nctl = fe->nev = 0;
    fe->word = NULL; fe->brk = NULL; fe->ctl = NULL; fe->ev = NULL;
    fe->cap_word = fe->cap_brk = fe->cap_ctl = fe->cap_ev = 0;
    fe->cur = NULL;
    fe->pending_shape = 0;
    fe->xclose = false;
    fe->in_fallback = false;
    fe->stop_used = false;
    fe->steps = 0;
    fe->rs = NULL;
    fe->has_prev = false;
    fe->cons = NULL;
    fe->ncons = fe->cap_cons = 0;
    fe->tok_src = NULL;
    fe->tok_word0 = fe->tok_pos = 0;
}

int fr_next_unit(clarus_lang_state *st, const clarus_unit_in *in, clarus_arena *a, clarus_unit_out *out)
{
    clarus_front *fe;
    fr_run res;
    int rc;

    if (st == NULL || in == NULL || a == NULL || out == NULL)
        return CLARUS_E_ARG;
    fe = (clarus_front *)st;                   /* the state's first member */
    memset(out, 0, sizeof *out);
    begin(fe, in, a);
    rc = run(fe, &res);
    if (rc != 1) {
        if (rc < 0) {                       /* say how much to skip: the first item, so that the stream moves */
            out->items = 1;
        }
        return rc;
    }
    if (res.close == CLARUS_CLOSE_SENTENCE && (rc = take_tail(fe, &res)) != 0) {
        out->items = 1;
        return rc;
    }
    out->items = res.after_item;
    out->bytes = res.after_off;
    if (res.close == CLARUS_CLOSE_SENTENCE || res.close == CLARUS_CLOSE_SEMICOLON)
        fe->head_n = fe->head_c = 0;
    else {
        fe->head_n = res.head_n;
        fe->head_c = res.head_c;
    }
    if ((rc = close_break(fe, &res)) != 0)
        return rc;
    out->ts = fe->ts;
    if (fe->nword == 0) {
        clarus_ctl *p = clarus_arena_alloc(a, ((size_t)fe->nctl + 1) * sizeof *p, 8);

        if (p == NULL)
            return clarus_arena_capped(a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
        if (fe->nctl != 0)
            memcpy(p, fe->ctl, (size_t)fe->nctl * sizeof *p);
        out->npending = fe->nctl;
        if (res.have_closing)
            p[out->npending++] = res.closing;
        out->pending_ctl = p;
        out->stretch = NULL;
        return 1;
    }
    {
        clarus_stretch *s;

        if ((rc = build_stretch(fe, &res, &s)) != 0)
            return rc;
        if ((rc = analyse(fe, s)) != 0)
            return rc;
        out->stretch = s;
    }
    return 1;
}

int clarus_front_words(clarus_lang_state *st, const clarus_unit_in *in, clarus_arena *a, clarus_buf *out)
{
    clarus_front *fe;
    fr_run res;
    int rc;
    char line[160];

    if (st == NULL || in == NULL || a == NULL || out == NULL)
        return CLARUS_E_ARG;
    fe = (clarus_front *)st;
    begin(fe, in, a);
    rc = run(fe, &res);
    if (rc != 1)
        return rc;
    if (res.close == CLARUS_CLOSE_SENTENCE && (rc = take_tail(fe, &res)) != 0)
        return rc;
    if (res.close == CLARUS_CLOSE_SENTENCE || res.close == CLARUS_CLOSE_SEMICOLON)
        fe->head_n = fe->head_c = 0;
    else {
        fe->head_n = res.head_n;
        fe->head_c = res.head_c;
    }
    if ((rc = close_break(fe, &res)) != 0)
        return rc;
#define PUT(s) do { if ((rc = clarus_buf_append(out, (s), strlen(s))) != 0) return rc; } while (0)
    for (uint32_t e = 0; e < fe->nev; e++) {
        const fr_ev *ev = &fe->ev[e];

        if (ev->type == FR_EV_WORD) {
            const fr_word *w = &fe->word[ev->idx];
            char ch[24];

            PUT("word\t");
            if (w->has_pron) {
                PUT("[pron]");
            } else if ((rc = clarus_buf_append(out, w->letters, w->n)) != 0) {
                return rc;
            }
            if (w->chars == CLARUS_NO_CHARS)
                strcpy(ch, "-");
            else
                snprintf(ch, sizeof ch, "%d", w->chars);
            snprintf(line, sizeof line, "\t%s\n", ch);
            PUT(line);
        } else if (ev->type == FR_EV_BREAK) {
            const fr_break *b = &fe->brk[ev->idx];
            char ms[16], ch[16], mk[32];

            if (b->ms == CLARUS_MS_MODEL || (b->ms == 0 && b->kind == CLARUS_BK_HEAD_SIZE))
                strcpy(ms, "-");
            else
                snprintf(ms, sizeof ms, "%d", b->ms);
            if (b->mark[0] != 0)
                snprintf(mk, sizeof mk, "%s", (const char *)b->mark);
            else if (b->text[0] != 0 && b->kind != CLARUS_BK_MODE)   /* the pause mode's own annotation is not text */
                snprintf(mk, sizeof mk, "%s", (const char *)b->text);
            else
                strcpy(mk, "-");
            if (b->chars == CLARUS_NO_CHARS)
                strcpy(ch, "-");
            else
                snprintf(ch, sizeof ch, "%d", b->chars);
            snprintf(line, sizeof line, "break\t%s\t%s\t%s\t%s\n", fr_break_name(b->kind), ms, mk, ch);
            PUT(line);
        }
    }
    {
        static const char *const cn[] = { "?", "sentence", "semicolon", "commit", "setting", "forced" };

        snprintf(line, sizeof line, "close\t%s\t%u\t%u\n", cn[res.close < 6 ? res.close : 0], res.taken, res.npu);
        PUT(line);
        snprintf(line, sizeof line, "used\t%u\t%u\n", res.after_item, res.after_off);
        PUT(line);
    }
#undef PUT
    return 1;
}
