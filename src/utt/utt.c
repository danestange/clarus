/*
 * utt/utt.c -- the stretch: its builders and its invariants.
 * Contract: utt/utt.h.
 *
 * A stretch is ten arrays in one arena. An array grows by taking a block of twice the size from
 * the arena and copying: the arena gives nothing back before its reset, so a stretch costs at
 * most about twice its final size, and the arena's hard cap is what bounds it.
 */
#include <string.h>

#include "utt/utt.h"

/* An array reached through sixteen-bit indices: indices 0 .. CLARUS_NONE - 2, so that neither
   CLARUS_NONE nor CLARUS_OF_INSERTED is ever an index. */
#define CLARUS_UTT_MAX16 ((uint32_t)CLARUS_NONE - 1u)
/* The point log is reached through 32-bit spans; this only keeps the arithmetic far from overflow
   (the arena's cap is reached long before). */
#define CLARUS_UTT_MAXLOG (1u << 26)

static int clarus_alloc_err(const clarus_arena *a)
{
    return clarus_arena_capped(a) ? CLARUS_E_LIMIT : CLARUS_E_NOMEM;
}

/* Makes room for one more element of `size` bytes in the array at `base`, which holds *n of *cap.
   Returns the array, moved if it had to grow, with the new element zero-filled at index *index;
   or NULL with a negative error in *index and nothing changed. */
static void *clarus_grow(clarus_arena *a, void *base, uint32_t *n, uint32_t *cap, size_t size,
                      size_t align, uint32_t max, int *index)
{
    if (a == NULL) {
        *index = CLARUS_E_ARG;
        return NULL;
    }
    if (*n >= max) {
        *index = CLARUS_E_LIMIT;
        return NULL;
    }
    if (*n == *cap) {
        uint32_t ncap = *cap ? *cap * 2u : 8u;
        if (ncap > max)
            ncap = max;
        void *p = clarus_arena_alloc(a, (size_t)ncap * size, align);
        if (p == NULL) {
            *index = clarus_alloc_err(a);
            return NULL;
        }
        if (*n)
            memcpy(p, base, (size_t)*n * size);
        base = p;
        *cap = ncap;
    }
    /* The block came zero-filled and nothing has been written at or past *n. */
    *index = (int)(*n)++;
    return base;
}

/* i = the index of one more element of the stretch's array `arr` of `type`, or a negative error. */
#define CLARUS_GROW(i, s, type, arr, n, cap, max) do { \
        void *clarus_grown = clarus_grow((s)->arena, (s)->arr, &(s)->n, &(s)->cap, sizeof(type), \
                                   _Alignof(type), (max), &(i)); \
        if (clarus_grown != NULL) \
            (s)->arr = clarus_grown; \
    } while (0)

int clarus_stretch_new(clarus_arena *a, clarus_stretch **out)
{
    if (out == NULL)
        return CLARUS_E_ARG;
    *out = NULL;
    if (a == NULL)
        return CLARUS_E_ARG;
    clarus_stretch *s = clarus_arena_alloc(a, sizeof *s, _Alignof(clarus_stretch));
    if (s == NULL)
        return clarus_alloc_err(a);
    s->arena = a;
    s->brk_final = CLARUS_NONE;
    s->pause_scale = 100;
    *out = s;
    return CLARUS_E_OK;
}

int clarus_stretch_add_phrase(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_phrase, phrase, nphrase, cap_phrase, CLARUS_UTT_MAX16);
    return i;
}

int clarus_stretch_add_word(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_word, word, nword, cap_word, CLARUS_UTT_MAX16);
    if (i >= 0)
        s->word[i].chars_src = CLARUS_NO_CHARS;
    return i;
}

int clarus_stretch_add_syl(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_syl, syl, nsyl, cap_syl, CLARUS_UTT_MAX16);
    return i;
}

int clarus_stretch_add_phone(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_phone, phone, nphone, cap_phone, CLARUS_UTT_MAX16);
    return i;
}

int clarus_stretch_add_break(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_break, brk, nbrk, cap_brk, CLARUS_UTT_MAX16);
    if (i >= 0)
        s->brk[i].chars_src = CLARUS_NO_CHARS;
    return i;
}

int clarus_stretch_add_ctl(clarus_stretch *s, const clarus_ctl *c)
{
    int i;
    if (s == NULL || c == NULL || (c->len != 0 && c->ptr == NULL))
        return CLARUS_E_ARG;
    if (s->nctl >= CLARUS_UTT_MAX16)
        return CLARUS_E_LIMIT;
    void *payload = NULL;
    if (c->len != 0) {
        /* The payload first: if the item cannot be appended after it, nothing refers to it. */
        payload = clarus_arena_alloc(s->arena, c->len, 1);
        if (payload == NULL)
            return clarus_alloc_err(s->arena);
        memcpy(payload, c->ptr, c->len);
    }
    CLARUS_GROW(i, s, clarus_ctl, ctl, nctl, cap_ctl, CLARUS_UTT_MAX16);
    if (i < 0)
        return i;
    s->ctl[i] = *c;
    s->ctl[i].ptr = payload;
    return i;
}

int clarus_stretch_add_seg(clarus_stretch *s)
{
    int i;
    if (s == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_seg, seg, nseg, cap_seg, CLARUS_UTT_MAX16);
    return i;
}

int clarus_stretch_add_voice(clarus_stretch *s, const clarus_voice_state *v)
{
    int i;
    if (s == NULL || v == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_voice_state, voice, nvoice, cap_voice, CLARUS_UTT_MAX16);
    if (i >= 0)
        s->voice[i] = *v;
    return i;
}

int clarus_stretch_add_setup(clarus_stretch *s, const clarus_setup *su)
{
    int i;
    if (s == NULL || su == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_setup, setup, nsetup, cap_setup, CLARUS_UTT_MAX16);
    if (i >= 0)
        s->setup[i] = *su;
    return i;
}

int clarus_stretch_log_point(clarus_stretch *s, const clarus_point *p)
{
    int i;
    if (s == NULL || p == NULL)
        return CLARUS_E_ARG;
    CLARUS_GROW(i, s, clarus_point, log, nlog, cap_log, CLARUS_UTT_MAXLOG);
    if (i >= 0)
        s->log[i] = *p;
    return i;
}

/* ---- the invariants ---------------------------------------------------------------------------- */

#define FAIL(text) do { if (where) *where = (text); return CLARUS_E_INTERNAL; } while (0)

/* only / first / mid / last from "the one before is of the same unit" and "the one after is". */
static uint8_t clarus_pos_of(bool before, bool after)
{
    if (before)
        return after ? CLARUS_POS_MID : CLARUS_POS_LAST;
    return after ? CLARUS_POS_FIRST : CLARUS_POS_ONLY;
}

static int clarus_check_text(const clarus_inventory *inv, const clarus_stretch *s, bool file, const char **where)
{
    if ((s->nphrase && !s->phrase) || (s->nword && !s->word) || (s->nsyl && !s->syl) ||
        (s->nphone && !s->phone) || (s->nbrk && !s->brk) || (s->nctl && !s->ctl) ||
        (s->nseg && !s->seg) || (s->nlog && !s->log) || (s->nvoice && !s->voice) ||
        (s->nsetup && !s->setup))
        FAIL("a count without its array");

    /* phrases over words */
    uint32_t at = 0;
    for (uint32_t p = 0; p < s->nphrase; p++) {
        const clarus_phrase *ph = &s->phrase[p];
        if (ph->word0 != at || ph->nword == 0 || ph->nword > s->nword - at)
            FAIL("phrases do not cover the words");
        for (uint32_t w = at; w < at + ph->nword; w++)
            if (s->word[w].phrase != p)
                FAIL("a word is not in its phrase");
        at += ph->nword;
    }
    if (at != s->nword)
        FAIL("phrases do not cover the words");

    /* words over syllables */
    at = 0;
    for (uint32_t w = 0; w < s->nword; w++) {
        const clarus_word *wd = &s->word[w];
        /* A word may have no syllable of its own (utt.h: every sound of it carried over). */
        if (wd->syl0 != at || wd->nsyl > s->nsyl - at)
            FAIL("words do not cover the syllables");
        for (uint32_t y = at; y < at + wd->nsyl; y++)
            if (s->syl[y].word != w)
                FAIL("a syllable is not in its word");
        at += wd->nsyl;
    }
    if (at != s->nsyl)
        FAIL("words do not cover the syllables");

    /* syllables over phones: what a segment file cannot show */
    if (!file) {
        bool have_ph = inv != NULL && inv->phoneme != NULL && inv->nphoneme != 0;
        bool nucleus = have_ph &&
                       !(inv->facts != NULL && (inv->facts->flags & CLARUS_LF_PITCH_ACCENT));
        at = 0;
        for (uint32_t y = 0; y < s->nsyl; y++) {
            const clarus_syl *sy = &s->syl[y];
            if (sy->phone0 != at || sy->nphone > s->nphone - at)
                FAIL("syllables do not cover the phones");
            if (sy->nphone == 0)
                FAIL("a syllable has no phone");
            uint32_t nuclei = 0;
            int role = CLARUS_NUC_NONE;        /* of the phone before: pack/schema.h, THE RULE OF THE NUCLEUS */
            for (uint32_t k = at; k < at + sy->nphone; k++) {
                if (s->phone[k].syl != y)
                    FAIL("a phone is not in its syllable");
                if (have_ph) {
                    if (s->phone[k].ph >= inv->nphoneme)
                        FAIL("a phoneme is not in the inventory");
                    role = clarus_nucleus_role(inv, s->phone[k].ph, role);
                    if (role == CLARUS_NUC_HEAD)
                        nuclei++;
                }
            }
            if (nucleus && nuclei != 1)
                FAIL("a syllable has not one nucleus");
            at += sy->nphone;
        }
        if (at != s->nphone)
            FAIL("syllables do not cover the phones");
    }

    for (uint32_t y = 0; y < s->nsyl; y++)
        if (s->syl[y].stress > 3)
            FAIL("a stress is not 0 to 3");
    for (uint32_t w = 0; w < s->nword; w++)
        if (s->word[w].level < -1 || s->word[w].level > 4)
            FAIL("a level is not -1 to 4");

    /* control items: in range, then in order */
    for (uint32_t w = 0; w < s->nword; w++)
        if (s->word[w].ctl0 > s->nctl || s->word[w].nctl > s->nctl - s->word[w].ctl0)
            FAIL("a control item is out of range");
    if (s->tail_ctl0 > s->nctl || s->ntail_ctl > s->nctl - s->tail_ctl0)
        FAIL("a control item is out of range");
    for (uint32_t b = 0; b < s->nbrk; b++)
        if (s->brk[b].ctl != CLARUS_NONE && s->brk[b].ctl >= s->nctl)
            FAIL("a control item is out of range");
    at = 0;
    for (uint32_t w = 0; w < s->nword; w++) {
        if (s->word[w].nctl == 0)
            continue;
        if (s->word[w].ctl0 < at)
            FAIL("control items are not in input order");
        at = (uint32_t)s->word[w].ctl0 + s->word[w].nctl;
    }
    if (s->ntail_ctl != 0 && s->tail_ctl0 < at)
        FAIL("control items are not in input order");

    /* breaks: the pauses before each word are a run, the runs follow each other from break 0 in
       the order of the words, and what is left stands after the last word */
    for (uint32_t b = 0; b < s->nbrk; b++)
        if (s->brk[b].after_word != CLARUS_NONE && s->brk[b].after_word >= s->nword)
            FAIL("a break index is out of range");
    at = 0;
    for (uint32_t w = 0; w <= s->nword; w++) {
        /* w == nword: the pauses after the last word, which are the rest */
        uint32_t n = w < s->nword ? s->word[w].nbrk_before : s->nbrk - at;
        uint32_t c0 = w < s->nword ? s->word[w].ctl0 : s->tail_ctl0;
        uint32_t cn = w < s->nword ? s->word[w].nctl : s->ntail_ctl;
        uint32_t item = c0;
        if (n == 0)
            continue;
        if (w < s->nword && (s->word[w].brk_before != at || n > s->nbrk - at))
            FAIL("a word's pauses are not a run of breaks");
        for (uint32_t b = at; b < at + n; b++) {
            const clarus_break *bk = &s->brk[b];
            if (bk->after_word != (w == 0 ? CLARUS_NONE : w - 1))
                FAIL("a pause does not follow the word before it");
            if (bk->ctl == CLARUS_NONE)
                continue;
            if (bk->ctl < item || bk->ctl >= c0 + cn)
                FAIL("a pause's item is not among its word's");
            item = bk->ctl;
        }
        at += n;
    }
    for (uint32_t b = 0; b < s->nbrk; b++) {
        const clarus_break *bk = &s->brk[b];
        if (bk->in_phrase ? bk->phrase >= s->nphrase : bk->phrase != CLARUS_NONE)
            FAIL("a break and its phrase disagree");
        if (bk->pause > CLARUS_PAUSE_VOICE || (bk->pause == 0 && !file))
            FAIL("a break has no pause kind");
        if (bk->kind == CLARUS_BK_HEAD_SIZE &&
            (bk->ctl == CLARUS_NONE || s->ctl[bk->ctl].kind != CLARUS_C_HEAD))
            FAIL("a head-size break names no setting");
    }
    if (s->nbrk == 0 || s->brk_final != s->nbrk - 1)
        FAIL("no closing break");

    if (!file) {
        if (s->close < CLARUS_CLOSE_SENTENCE || s->close > CLARUS_CLOSE_FORCED)
            FAIL("no reason for the close");
        if ((s->has_closing != 0) != (s->close == CLARUS_CLOSE_SETTING))
            FAIL("a closing setting and the close disagree");
    }
    return CLARUS_E_OK;
}

static int clarus_check_plan(const clarus_inventory *inv, const clarus_stretch *s, bool file, const char **where)
{
    bool have_snd = inv != NULL && inv->sound != NULL && inv->nsound != 0;
    bool have_ph  = inv != NULL && inv->phoneme != NULL && inv->nphoneme != 0;

    /* every syllable's segments are one run, the runs in order, pauses and nothing else between */
    uint32_t at = 0;
    for (uint32_t y = 0; y < s->nsyl; y++) {
        const clarus_syl *sy = &s->syl[y];
        if (sy->nseg == 0)
            continue;
        if (sy->seg0 < at || sy->seg0 > s->nseg || sy->nseg > s->nseg - sy->seg0)
            FAIL("a syllable's segments are not a run");
        for (; at < sy->seg0; at++)
            if (s->seg[at].kind == CLARUS_SEG_PHONE)
                FAIL("a syllable's segments are not a run");
        for (; at < (uint32_t)sy->seg0 + sy->nseg; at++)
            if (s->seg[at].kind != CLARUS_SEG_PHONE || s->seg[at].syl != y)
                FAIL("a syllable's segments are not a run");
    }
    for (; at < s->nseg; at++)
        if (s->seg[at].kind == CLARUS_SEG_PHONE)
            FAIL("a syllable's segments are not a run");

    for (uint32_t i = 0; i < s->nseg; i++) {
        const clarus_seg *g = &s->seg[i];
        bool pause = g->kind != CLARUS_SEG_PHONE;
        if (g->kind > CLARUS_SEG_CLOSING_PAUSE || pause != (g->sound == CLARUS_SOUND_PAUSE))
            FAIL("a pause and its sound disagree");
        if (have_snd && g->sound >= inv->nsound)
            FAIL("a sound is not in the inventory");
        if (have_ph && g->of != CLARUS_NONE && g->of != CLARUS_OF_INSERTED && g->of >= inv->nphoneme)
            FAIL("a segment's phoneme is not in the inventory");
        if (!pause) {
            /* g->syl is in range and names this segment: the run check above saw to it. A sound
               carried over into a later word's syllable is still its own word's. */
            uint16_t sw = s->syl[g->syl].word;
            if (g->word >= s->nword || (g->link ? g->word >= sw : g->word != sw) ||
                g->phrase != s->word[g->word].phrase)
                FAIL("a segment is not in its word or phrase");
            if (g->brk != CLARUS_NONE)
                FAIL("a pause and its break disagree");
        } else {
            if (g->syl != CLARUS_NONE || g->word != CLARUS_NONE)
                FAIL("a pause has a syllable or a word");
            if (g->brk >= s->nbrk || g->phrase != s->brk[g->brk].phrase)
                FAIL("a pause and its break disagree");
            if (s->brk[g->brk].voided)
                FAIL("a segment was made of a voided break");
        }
    }

    /* positions, from the neighbours */
    for (uint32_t i = 0; i < s->nseg; i++) {
        const clarus_seg *g = &s->seg[i];
        const clarus_seg *b = i > 0 ? &s->seg[i - 1] : NULL;
        const clarus_seg *a = i + 1 < s->nseg ? &s->seg[i + 1] : NULL;
        if (g->kind == CLARUS_SEG_PHONE) {
            if (g->syl_pos != clarus_pos_of(b && b->syl == g->syl, a && a->syl == g->syl) ||
                g->word_pos != clarus_pos_of(b && b->word == g->word, a && a->word == g->word))
                FAIL("a position does not agree with the indices");
        }
        if (g->phrase != CLARUS_NONE &&
            g->phrase_pos != clarus_pos_of(b && b->phrase == g->phrase, a && a->phrase == g->phrase))
            FAIL("a position does not agree with the indices");
    }

    /* exactly the last segment is the closing pause */
    if (s->nseg == 0)
        FAIL("the last segment is not the one closing pause");
    for (uint32_t i = 0; i < s->nseg; i++)
        if ((s->seg[i].kind == CLARUS_SEG_CLOSING_PAUSE) != (i == s->nseg - 1))
            FAIL("the last segment is not the one closing pause");
    if (s->seg[s->nseg - 1].brk != s->brk_final)
        FAIL("the last segment is not the one closing pause");

    if (!(file && s->nvoice == 0)) {
        for (uint32_t w = 0; w < s->nword; w++)
            if (s->word[w].voice >= s->nvoice)
                FAIL("a voice index is out of range");
        for (uint32_t i = 0; i < s->nseg; i++)
            if (s->seg[i].voice >= s->nvoice)
                FAIL("a voice index is out of range");
    }
    return CLARUS_E_OK;
}

static int clarus_check_timed(const clarus_stretch *s, const char **where)
{
    clarus_ms at = 0;
    for (uint32_t i = 0; i < s->nseg; i++) {
        const clarus_seg *g = &s->seg[i];
        if (g->start != at)
            FAIL("segments do not follow each other from 0");
        if (g->fold < 0 || g->fold > g->lead || g->tail < 0 || g->dur < 0 ||
            (int64_t)g->lead + g->tail > g->dur)
            FAIL("a segment's pieces do not fit");
        const uint8_t all = CLARUS_SEG_LEAD_SET | CLARUS_SEG_LEAD_FINAL | CLARUS_SEG_DUR_SET;
        if ((g->timed & all) != all)
            FAIL("a segment is not timed");
        if (g->final && i != s->nseg - 1)
            FAIL("a segment before the last is final");
        if (g->kind != CLARUS_SEG_PHONE && s->brk[g->brk].ms < 0)
            FAIL("a pause was timed without its length");
        if ((int64_t)at + g->dur > INT32_MAX)
            FAIL("segments do not follow each other from 0");
        at += g->dur;
    }
    return CLARUS_E_OK;
}

int clarus_stretch_check(const clarus_inventory *inv, const clarus_stretch *s, int level, const char **where)
{
    bool file = (level & CLARUS_CHK_FROM_FILE) != 0;
    level &= ~CLARUS_CHK_FROM_FILE;
    if (where)
        *where = "";
    if (s == NULL || level < CLARUS_CHK_TEXT || level > CLARUS_CHK_TIMED) {
        if (where)
            *where = "not a level";
        return CLARUS_E_ARG;
    }
    int rc = clarus_check_text(inv, s, file, where);
    if (rc == CLARUS_E_OK && level >= CLARUS_CHK_PLAN)
        rc = clarus_check_plan(inv, s, file, where);
    if (rc == CLARUS_E_OK && level >= CLARUS_CHK_TIMED)
        rc = clarus_check_timed(s, where);
    return rc;
}
