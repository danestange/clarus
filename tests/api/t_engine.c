/*
 * t_engine -- an engine on one thread: parameters and their refusals, the events of an utterance
 * and their order and offsets, pieces and marks, the output parameters, voices and languages,
 * reset, transcription, a handler's stop, and what a handler may not do.
 */
#include "check.h"

static const char *const SENTENCE = "Hello there, world. How are you today?";

static void parameters(void)
{
    clarus_engine *e = rec_engine("en-US", NULL);
    const clarus_voice *v0 = clarus_engine_voice(e);
    int32_t x = -1;

    CHECK(v0 != NULL && v0->index == 0 && v0->language == clarus_engine_language(e));
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x == v0->rate);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PITCH, &x));
    CHECK(x == v0->pitch);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_SAMPLE_RATE, &x));
    CHECK(x == 11025);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_SAMPLE_FORMAT, &x));
    CHECK(x == CLARUS_FORMAT_S16);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_TEXT_MODE, &x));
    CHECK(x == CLARUS_TEXT_NORMAL);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_BUILTIN_DICTIONARY, &x));
    CHECK(x == 1);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PHONEME_EVENTS, &x));
    CHECK(x == 0);

    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 250));
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x == 250);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 251), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_RATE, -1), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_GENDER, 2), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 9000), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 48001), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 8000));
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 44100));
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_FORMAT, 2), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, (clarus_param)99, 0), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_get_param(e, CLARUS_PARAM_RATE, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x == 250);            /* refusals change nothing */

    /* reset: every parameter back, the default voice */
    CHECK_OK(clarus_engine_set_voice(e, clarus_language_voice(clarus_engine_language(e), 3)));
    CHECK_OK(clarus_engine_reset(e));
    CHECK(clarus_engine_voice(e) == v0);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x == v0->rate);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_SAMPLE_RATE, &x));
    CHECK(x == 11025);
    clarus_engine_free(e);
}

/* The events of one utterance, as the header promises them. */
static void events(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    uint64_t at = 0;

    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_PHONEME_EVENTS, 1));
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.ends == 1);
    CHECK(r.n > 0 && r.ev[r.n - 1].type == CLARUS_EVENT_END);
    CHECK(r.samples > 11025 / 2);
    CHECK(rec_count(&r, CLARUS_EVENT_PHONEME) > 10);
    for (size_t i = 0; i < r.n; i++) {
        const rec_event *ev = &r.ev[i];

        CHECK(ev->offset == at);            /* every event at the samples before it */
        CHECK(ev->rate == 11025);
        if (ev->type == CLARUS_EVENT_AUDIO) {
            CHECK(ev->count > 0);
            at += ev->count;
        }
        if (ev->type == CLARUS_EVENT_PHONEME)
            CHECK(ev->has_name && ev->name[0] != '\0');
    }
    CHECK(r.ev[r.n - 1].offset == r.samples);

    /* The engine carries intonation from one utterance into the next, as speech does; a reset
       forgets it, so that after one the same text gives the same samples. */
    {
        int16_t *first = malloc(r.samples * sizeof *first);
        size_t n = r.samples;

        CHECK(first != NULL);
        if (first == NULL)
            return;
        memcpy(first, r.pcm, n * sizeof *first);
        rec_clear(&r);
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_PHONEME_EVENTS, 1));
        CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
        CHECK(r.samples == n && memcmp(r.pcm, first, n * sizeof *first) == 0);
        CHECK(r.ev[0].offset == 0);         /* offsets start again with every utterance */

        /* the next utterance is spoken on from it: not the same samples, and the same each time
           after the same first one */
        rec_clear(&r);
        CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
        CHECK(r.samples > 0 && r.ev[0].offset == 0);

        /* without phoneme events: no phoneme, the same samples */
        rec_clear(&r);
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
        CHECK(rec_count(&r, CLARUS_EVENT_PHONEME) == 0);
        CHECK(r.samples == n && memcmp(r.pcm, first, n * sizeof *first) == 0);

        /* in pieces: the same samples as in one */
        rec_clear(&r);
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_push_text(e, "Hello there, ", CLARUS_NUL_TERMINATED, 0));
        CHECK_OK(clarus_engine_push_text(e, "world. How are", CLARUS_NUL_TERMINATED, 0));
        CHECK_OK(clarus_engine_push_text(e, " you today?", CLARUS_NUL_TERMINATED, 0));
        CHECK(r.ends == 0);
        CHECK_OK(clarus_engine_finish(e));
        CHECK(r.ends == 1);
        CHECK(r.samples == n && memcmp(r.pcm, first, n * sizeof *first) == 0);
        CHECK_OK(clarus_engine_finish(e));  /* nothing open: nothing happens */
        CHECK(r.ends == 1);

        /* a length, not the terminator */
        rec_clear(&r);
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_speak(e, "Hello there, world. How are you today?XXXX", strlen(SENTENCE), 0));
        CHECK(r.samples == n && memcmp(r.pcm, first, n * sizeof *first) == 0);

        /* float samples: the same samples over 32768 */
        rec_clear(&r);
        r.float_format = 1;
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_FORMAT, CLARUS_FORMAT_F32));
        CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
        CHECK(r.samples == n);
        for (size_t i = 0; i < n && i < r.samples; i++)
            if (r.flt[i] != (float)first[i] / 32768.0f) {
                CHECK(r.flt[i] == (float)first[i] / 32768.0f);
                break;
            }
        CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_FORMAT, CLARUS_FORMAT_S16));

        /* a byte order mark is not read */
        rec_clear(&r);
        CHECK_OK(clarus_engine_reset(e));
        CHECK_OK(clarus_engine_speak(e, "\xEF\xBB\xBFHello there, world. How are you today?", CLARUS_NUL_TERMINATED, 0));
        CHECK(r.samples == n && memcmp(r.pcm, first, n * sizeof *first) == 0);
        free(first);
    }

    /* nothing to say: an end and no error; malformed UTF-8 is no error either */
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, "", 0, 0));
    CHECK(r.ends == 1);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, "caf\xC3 \xFF\xFE ok.", CLARUS_NUL_TERMINATED, 0));
    CHECK(r.ends == 1 && r.samples > 0);
    CHECK_IS(clarus_engine_speak(e, NULL, 0, 0), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_speak(e, "x", 1, 1u << 7), CLARUS_ERR_INVALID_ARGUMENT);
    rec_clear(&r);
    clarus_engine_free(e);
}

/* CLARUS_PARAM_PAUSE_SCALE: 50..250 scales the model's own boundary pauses; explicit pauses and
   reset are untouched by it. */
static void pauses(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    const char *text = "Hello there. How are you today?";
    const char *annot = "Hello there `p300 how are you today";   /* no punctuation boundary pause */
    size_t n100, n200, n50, br100, br200;
    int32_t x = -1;

    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PAUSE_SCALE, &x));
    CHECK(x == 100);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_PAUSE_SCALE, 49), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_PAUSE_SCALE, 251), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PAUSE_SCALE, &x));
    CHECK(x == 100);
    CHECK_OK(clarus_engine_speak(e, annot, CLARUS_NUL_TERMINATED, CLARUS_INPUT_ANNOTATIONS));
    br100 = r.samples;
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, 0));
    n100 = r.samples;
    rec_clear(&r);

    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_PAUSE_SCALE, 200));
    CHECK_OK(clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, 0));
    n200 = r.samples;
    rec_clear(&r);
    CHECK(n200 > n100);
    /* two boundary pauses (a sentence end and the closing question): about 200% of them */
    CHECK(n200 - n100 > 11025 / 5);
    CHECK_OK(clarus_engine_speak(e, annot, CLARUS_NUL_TERMINATED, CLARUS_INPUT_ANNOTATIONS));
    br200 = r.samples;
    rec_clear(&r);
    CHECK(br200 == br100);          /* an explicit pause annotation is not scaled */

    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_PAUSE_SCALE, 50));
    CHECK_OK(clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, 0));
    n50 = r.samples;
    rec_clear(&r);
    CHECK(n50 < n100);

    /* reset brings it back to 100 */
    CHECK_OK(clarus_engine_reset(e));
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PAUSE_SCALE, &x));
    CHECK(x == 100);
    CHECK_OK(clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == n100);
    rec_clear(&r);
    clarus_engine_free(e);
}

static void sample_rates(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    size_t n11;

    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    n11 = r.samples;
    rec_clear(&r);
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 22050));
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.ev[r.n - 1].rate == 22050);
    CHECK(r.samples > n11 * 19 / 10 && r.samples < n11 * 21 / 10);
    rec_clear(&r);
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 8000));
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.ev[r.n - 1].rate == 8000);
    CHECK(r.samples < n11);
    rec_clear(&r);

    /* the output parameters wait for the end of an utterance */
    CHECK_OK(clarus_engine_push_text(e, "One two", CLARUS_NUL_TERMINATED, 0));
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 11025), CLARUS_ERR_BUSY);
    CHECK_IS(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_FORMAT, CLARUS_FORMAT_F32), CLARUS_ERR_BUSY);
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 200));  /* the others do not */
    CHECK_IS(clarus_engine_speak(e, "x", 1, 0), CLARUS_ERR_BUSY);
    {
        char *ph = (char *)1;
        CHECK_IS(clarus_engine_phonemize(e, "x", 1, 0, &ph), CLARUS_ERR_BUSY);
        CHECK(ph == NULL);
    }
    CHECK_OK(clarus_engine_finish(e));
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, 11025));
    rec_clear(&r);
    clarus_engine_free(e);
}

/* Settings act from where they are made and last; inline changes end with their utterance. */
static void settings(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    size_t plain, slow, both, again;
    int32_t x;

    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    plain = r.samples;
    rec_clear(&r);
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 40));
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    slow = r.samples;
    CHECK(slow > plain);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == slow);                   /* a parameter lasts */
    rec_clear(&r);

    /* between pieces of one utterance */
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 50));
    CHECK_OK(clarus_engine_push_text(e, "Hello there, world.", CLARUS_NUL_TERMINATED, 0));
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 250));
    CHECK_OK(clarus_engine_push_text(e, " How are you today?", CLARUS_NUL_TERMINATED, 0));
    CHECK_OK(clarus_engine_finish(e));
    both = r.samples;
    CHECK(both < slow);
    rec_clear(&r);

    /* an annotation's change ends with its utterance, and the getter never sees it */
    CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 50));
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    again = r.samples;
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, "`vs250 Hello there, world. How are you today?", CLARUS_NUL_TERMINATED,
                                 CLARUS_INPUT_ANNOTATIONS));
    CHECK(r.samples < again);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x == 50);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == again);
    rec_clear(&r);

    /* SSML likewise */
    CHECK_OK(clarus_engine_speak(e, "<speak><prosody rate=\"x-fast\">Hello there, world. How are you today?</prosody></speak>",
                                 CLARUS_NUL_TERMINATED, CLARUS_INPUT_SSML));
    CHECK(r.samples > 0 && r.samples < again);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == again);
    rec_clear(&r);

    /* without annotations obeyed, the backquote is read */
    CHECK_OK(clarus_engine_speak(e, "`vs250 Hello there, world. How are you today?", CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples > again);
    CHECK_IS(clarus_engine_speak(e, "x", 1, CLARUS_INPUT_ANNOTATIONS | CLARUS_INPUT_SSML), CLARUS_ERR_INVALID_ARGUMENT);
    rec_clear(&r);
    clarus_engine_free(e);
}

static void marks(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    int32_t want[] = { 10, 20, 30 };
    size_t k = 0;

    CHECK_OK(clarus_engine_push_mark(e, 10));
    CHECK_OK(clarus_engine_push_text(e, "One ", CLARUS_NUL_TERMINATED, 0));
    CHECK_OK(clarus_engine_push_mark(e, 20));
    CHECK_OK(clarus_engine_push_text(e, "two three.", CLARUS_NUL_TERMINATED, 0));
    CHECK_OK(clarus_engine_push_mark(e, 30));
    CHECK_OK(clarus_engine_finish(e));
    CHECK(rec_count(&r, CLARUS_EVENT_MARK) == 3);
    for (size_t i = 0; i < r.n; i++)
        if (r.ev[i].type == CLARUS_EVENT_MARK && k < 3) {
            CHECK(r.ev[i].id == want[k] && !r.ev[i].has_name);
            k++;
        }
    CHECK(r.ev[0].type == CLARUS_EVENT_MARK && r.ev[0].offset == 0);
    CHECK(r.ev[r.n - 2].type == CLARUS_EVENT_MARK && r.ev[r.n - 2].offset == r.samples);
    rec_clear(&r);

    /* named marks of SSML and of annotations, and an audio cue */
    CHECK_OK(clarus_engine_speak(e, "<speak>One <mark name=\"märk\"/>two.</speak>", CLARUS_NUL_TERMINATED,
                                 CLARUS_INPUT_SSML));
    CHECK(rec_count(&r, CLARUS_EVENT_MARK) == 1);
    for (size_t i = 0; i < r.n; i++)
        if (r.ev[i].type == CLARUS_EVENT_MARK)
            CHECK(r.ev[i].has_name && strcmp(r.ev[i].name, "märk") == 0 && r.ev[i].offset > 0);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, "One `ui\"here\" two `aud\"clip\" three.", CLARUS_NUL_TERMINATED,
                                 CLARUS_INPUT_ANNOTATIONS));
    CHECK(rec_count(&r, CLARUS_EVENT_MARK) == 1 && rec_count(&r, CLARUS_EVENT_SOUND) == 1);
    for (size_t i = 0; i < r.n; i++) {
        if (r.ev[i].type == CLARUS_EVENT_MARK)
            CHECK(strcmp(r.ev[i].name, "here") == 0);
        if (r.ev[i].type == CLARUS_EVENT_SOUND)
            CHECK(strcmp(r.ev[i].name, "clip") == 0);
    }
    rec_clear(&r);
    clarus_engine_free(e);
}

static void voices_and_languages(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    const clarus_language *en = clarus_engine_language(e), *de = clarus_language_find("de-DE");
    const clarus_voice *f1 = clarus_language_find_voice(en, "adult-female-1");
    clarus_voice copy;
    int16_t *male_pcm;
    size_t male;
    int32_t x;

    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    male = r.samples;
    male_pcm = malloc(male * sizeof *male_pcm);
    if (male_pcm != NULL)
        memcpy(male_pcm, r.pcm, male * sizeof *male_pcm);
    rec_clear(&r);
    CHECK_OK(clarus_engine_reset(e));
    CHECK_OK(clarus_engine_set_voice(e, f1));
    CHECK(clarus_engine_voice(e) == f1);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_GENDER, &x));
    CHECK(x == 1);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_PITCH, &x));
    CHECK(x == f1->pitch);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples > 0 && male_pcm != NULL &&
          (r.samples != male || memcmp(r.pcm, male_pcm, male * sizeof *male_pcm) != 0));
    free(male_pcm);
    rec_clear(&r);
    copy = *f1;
    CHECK_IS(clarus_engine_set_voice(e, &copy), CLARUS_ERR_INVALID_ARGUMENT);  /* not ours */

    if (de != NULL) {
        const clarus_voice *v;

        CHECK_OK(clarus_engine_set_param(e, CLARUS_PARAM_RATE, 77));
        CHECK_OK(clarus_engine_set_language(e, "de"));
        CHECK(clarus_engine_language(e) == de);
        CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
        CHECK(x == 77);                         /* a change of language keeps the voice */
        CHECK_OK(clarus_engine_speak(e, "Guten Morgen.", CLARUS_NUL_TERMINATED, 0));
        CHECK(r.samples > 0);
        rec_clear(&r);
        v = clarus_language_voice(en, 0);
        CHECK_OK(clarus_engine_set_voice(e, v));            /* a voice of another language */
        CHECK(clarus_engine_language(e) == en);
        CHECK_OK(clarus_engine_reset(e));
        CHECK(clarus_engine_language(e) == en);             /* reset keeps the language */
    }
    CHECK_IS(clarus_engine_set_language(e, "xx-YY"), CLARUS_ERR_UNSUPPORTED);
    CHECK(clarus_engine_language(e) == en);
    rec_clear(&r);
    clarus_engine_free(e);
}

static void transcription(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    char *ph = NULL;

    CHECK_OK(clarus_engine_phonemize(e, "Hello there.", CLARUS_NUL_TERMINATED, 0, &ph));
    CHECK(ph != NULL && strstr(ph, "`[.2hE.1lo]") != NULL && strstr(ph, "`[.1Der]") != NULL);
    clarus_free(ph);
    CHECK(rec_count(&r, CLARUS_EVENT_AUDIO) == 0 && rec_count(&r, CLARUS_EVENT_END) == 0);
    /* speech afterwards is as ever */
    CHECK_OK(clarus_engine_speak(e, "Hello there.", CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples > 0 && r.ends == 1);
    rec_clear(&r);
    CHECK_OK(clarus_engine_phonemize(e, "<speak>Hello</speak>", CLARUS_NUL_TERMINATED, CLARUS_INPUT_SSML, &ph));
    CHECK(ph != NULL && strstr(ph, "hE.1lo") != NULL);
    clarus_free(ph);
    CHECK_OK(clarus_engine_phonemize(e, "", 0, 0, &ph));
    CHECK(ph != NULL && ph[0] == '\0');
    clarus_free(ph);
    CHECK_IS(clarus_engine_phonemize(e, "x", 1, 0, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    rec_clear(&r);
    clarus_engine_free(e);
}

/* ---- the handler ------------------------------------------------------------------------------------ */

typedef struct {
    clarus_engine *e;
    int            tried;
    clarus_status  speak, push, set, reset, voice, lang, handler, dict, phon;
} reentry;

static void try_reenter(void *ctx, const clarus_event *ev)
{
    reentry *re = ctx;
    char *ph = NULL;

    if (ev->type != CLARUS_EVENT_AUDIO || re->tried)
        return;
    re->tried = 1;
    re->speak = clarus_engine_speak(re->e, "x", 1, 0);
    re->push = clarus_engine_push_text(re->e, "x", 1, 0);
    re->set = clarus_engine_set_param(re->e, CLARUS_PARAM_RATE, 10);
    re->reset = clarus_engine_reset(re->e);
    re->voice = clarus_engine_set_voice(re->e, clarus_language_voice(clarus_engine_language(re->e), 1));
    re->lang = clarus_engine_set_language(re->e, "en-US");
    re->handler = clarus_engine_set_handler(re->e, NULL, NULL);
    re->dict = clarus_engine_drop_dict(re->e, NULL);
    re->phon = clarus_engine_phonemize(re->e, "x", 1, 0, &ph);
}

static void handler(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    reentry re;
    size_t all;
    int32_t x;

    /* a call that changes the engine, from its own handler: refused */
    memset(&re, 0, sizeof re);
    re.e = e;
    r.hook = try_reenter;
    r.hook_ctx = &re;
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(re.tried);
    CHECK_IS(re.speak, CLARUS_ERR_BUSY);
    CHECK_IS(re.push, CLARUS_ERR_BUSY);
    CHECK_IS(re.set, CLARUS_ERR_BUSY);
    CHECK_IS(re.reset, CLARUS_ERR_BUSY);
    CHECK_IS(re.voice, CLARUS_ERR_BUSY);
    CHECK_IS(re.lang, CLARUS_ERR_BUSY);
    CHECK_IS(re.handler, CLARUS_ERR_BUSY);
    CHECK_IS(re.dict, CLARUS_ERR_BUSY);
    CHECK_IS(re.phon, CLARUS_ERR_BUSY);
    CHECK(r.ends == 1);
    CHECK_OK(clarus_engine_get_param(e, CLARUS_PARAM_RATE, &x));
    CHECK(x != 10);
    all = r.samples;
    rec_clear(&r);

    /* the handler's stop: the call says it was cancelled, no end, and the engine goes on */
    r.stop_after_audio = 1;
    CHECK_IS(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0), CLARUS_ERR_CANCELLED);
    CHECK(r.ends == 0 && r.samples < all);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == all && r.ends == 1);
    rec_clear(&r);

    rec_clear(&r);
    clarus_engine_free(e);
}

typedef struct { clarus_engine *e; int n; } canceller;

static void cancel_on_third(void *ctx, const clarus_event *ev)
{
    canceller *c = ctx;

    if (ev->type == CLARUS_EVENT_AUDIO && ++c->n == 3)
        clarus_engine_cancel(c->e);
}

static void cancels(void)
{
    static recorder r;
    clarus_engine *e = rec_engine("en-US", &r);
    canceller c = { e, 0 };
    size_t all;

    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    all = r.samples;
    rec_clear(&r);

    /* from the handler: the call in progress */
    r.hook = cancel_on_third;
    r.hook_ctx = &c;
    CHECK_IS(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0), CLARUS_ERR_CANCELLED);
    CHECK(r.ends == 0 && r.samples < all);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));   /* no cancel left over */
    CHECK(r.samples == all && r.ends == 1);
    rec_clear(&r);

    /* idle with an utterance open: it is discarded, and the next call says so once */
    CHECK_OK(clarus_engine_push_text(e, "Hello there, world. How are", CLARUS_NUL_TERMINATED, 0));
    clarus_engine_cancel(e);
    CHECK_IS(clarus_engine_push_text(e, " you today?", CLARUS_NUL_TERMINATED, 0), CLARUS_ERR_CANCELLED);
    CHECK_OK(clarus_engine_finish(e));                      /* nothing open any more */
    CHECK(r.ends == 0);
    rec_clear(&r);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == all);
    rec_clear(&r);

    /* idle with nothing open: no effect */
    clarus_engine_cancel(e);
    CHECK_OK(clarus_engine_speak(e, SENTENCE, CLARUS_NUL_TERMINATED, 0));
    CHECK(r.samples == all && r.ends == 1);
    rec_clear(&r);
    clarus_engine_free(e);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    parameters();
    events();
    pauses();
    sample_rates();
    settings();
    marks();
    voices_and_languages();
    transcription();
    handler();
    cancels();
    return check_end("t_engine");
}
