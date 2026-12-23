/*
 * t_library -- the library as a whole: version, status strings, languages and how a tag finds
 * one, built-in voices, parameter ranges, and refusal of NULL arguments everywhere.
 */
#include "check.h"

static void version(void)
{
    char want[32];

    CHECK(clarus_version() == CLARUS_VERSION);
    snprintf(want, sizeof want, "%d.%d.%d", CLARUS_VERSION_MAJOR, CLARUS_VERSION_MINOR, CLARUS_VERSION_PATCH);
    CHECK(strcmp(clarus_version_string(), want) == 0);
    CHECK(CLARUS_MAKE_VERSION(1, 2, 3) > CLARUS_MAKE_VERSION(1, 1, 9));
}

static void statuses(void)
{
    static const clarus_status all[] = {
        CLARUS_OK, CLARUS_ERR_INVALID_ARGUMENT, CLARUS_ERR_OUT_OF_MEMORY, CLARUS_ERR_UNSUPPORTED,
        CLARUS_ERR_BUSY, CLARUS_ERR_CANCELLED, CLARUS_ERR_NOT_FOUND, CLARUS_ERR_IO,
        CLARUS_ERR_SYNTHESIS, CLARUS_ERR_INTERNAL
    };

    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        const char *s = clarus_status_string(all[i]);

        CHECK(s != NULL && *s != '\0');
        for (size_t j = 0; j < i; j++)
            CHECK(strcmp(s, clarus_status_string(all[j])) != 0);
    }
    CHECK(strcmp(clarus_status_string(CLARUS_OK), "success") == 0);
    CHECK(clarus_status_string((clarus_status)-1000) != NULL);
}

static int is_tag(const char *t)
{
    return strlen(t) == 5 && t[0] >= 'a' && t[0] <= 'z' && t[1] >= 'a' && t[1] <= 'z' && t[2] == '-' &&
           t[3] >= 'A' && t[3] <= 'Z' && t[4] >= 'A' && t[4] <= 'Z';
}

static void languages(void)
{
    size_t n = clarus_language_count();

    CHECK(n >= 1);
    CHECK(clarus_language_get(n) == NULL);
    for (size_t i = 0; i < n; i++) {
        const clarus_language *l = clarus_language_get(i);

        CHECK(l != NULL);
        if (l == NULL)
            continue;
        CHECK(is_tag(l->tag));
        CHECK(l->name != NULL && *l->name != '\0');
        CHECK(l->native_name != NULL && *l->native_name != '\0');
        CHECK(l->voice_count == 8);
        CHECK(clarus_language_find(l->tag) == l);
        CHECK(clarus_language_voice(l, l->voice_count) == NULL);
        for (size_t j = 0; j < i; j++)
            CHECK(strcmp(clarus_language_get(j)->tag, l->tag) != 0);
        for (size_t v = 0; v < l->voice_count; v++) {
            const clarus_voice *vo = clarus_language_voice(l, v);

            CHECK(vo != NULL && vo->language == l && vo->index == v);
            if (vo == NULL)
                continue;
            CHECK(clarus_language_find_voice(l, vo->id) == vo);
            CHECK(clarus_language_find_voice(l, vo->name) == vo);
            CHECK(vo->gender == 0 || vo->gender == 1);
            CHECK(vo->rate >= 0 && vo->rate <= 250);
            CHECK(vo->volume >= 0 && vo->volume <= 100);
        }
    }
    CHECK(clarus_language_find(NULL) == clarus_language_get(0));
    CHECK(clarus_language_find("") == clarus_language_get(0));
    CHECK(clarus_language_find("xx-YY") == NULL);
    CHECK(clarus_language_find("klingon") == NULL);
    CHECK(clarus_language_voice(NULL, 0) == NULL);
    CHECK(clarus_language_find_voice(NULL, "adult-male-1") == NULL);
    CHECK(clarus_language_find_voice(clarus_language_get(0), NULL) == NULL);
    CHECK(clarus_language_find_voice(clarus_language_get(0), "nobody") == NULL);
}

/* What a tag finds, when the build has the language it should find. */
static void finds(const char *tag, const char *want)
{
    const clarus_language *w = NULL, *got = clarus_language_find(tag);

    for (size_t i = 0; i < clarus_language_count(); i++)
        if (strcmp(clarus_language_get(i)->tag, want) == 0)
            w = clarus_language_get(i);
    if (w == NULL)
        return;                 /* a partial build */
    if (got != w) {
        fprintf(stderr, "clarus_language_find(\"%s\") is %s, not %s\n", tag, got != NULL ? got->tag : "NULL", want);
        check_failures++;
    }
}

static void tags(void)
{
    finds("en-US", "en-US");
    finds("EN-us", "en-US");
    finds("en_US", "en-US");
    finds("en_US.UTF-8", "en-US");
    finds("en_GB@euro", "en-GB");
    finds("enus", "en-US");
    finds("en", "en-US");
    finds("en-AU", "en-GB");
    finds("en-NZ", "en-GB");
    finds("en-CA", "en-US");
    finds("de", "de-DE");
    finds("de-AT", "de-DE");
    finds("es", "es-ES");
    finds("es-AR", "es-MX");
    finds("es-419", "es-MX");
    finds("fr-BE", "fr-FR");
    finds("fr-CA", "fr-CA");
    finds("pt", "pt-BR");
    finds("pt-PT", "pt-BR");
    finds("zh", "zh-CN");
    finds("zh-Hans", "zh-CN");
    finds("zh-HK", "zh-TW");
    finds("zh-Hant-TW", "zh-TW");
    finds("ja", "ja-JP");
    finds("ko", "ko-KR");
    finds("fi", "fi-FI");
    finds("pl", "pl-PL");
    finds("it", "it-IT");
}

static void voices(void)
{
    const clarus_language *l = clarus_language_get(0);
    const clarus_voice *v;

    if (l == NULL)
        return;
    v = clarus_language_find_voice(l, "adult-female-1");
    CHECK(v != NULL && v->gender == 1);
    CHECK(clarus_language_find_voice(l, "ADULT FEMALE 1") == v);
    v = clarus_language_voice(l, 0);
    CHECK(v != NULL && strcmp(v->id, "adult-male-1") == 0 && v->gender == 0);
}

static void ranges(void)
{
    int32_t lo = -1, hi = -1;

    CHECK_OK(clarus_param_range(CLARUS_PARAM_RATE, &lo, &hi));
    CHECK(lo == 0 && hi == 250);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_GENDER, &lo, &hi));
    CHECK(lo == 0 && hi == 1);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_PITCH, &lo, &hi));
    CHECK(lo == 0 && hi == 100);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_TEXT_MODE, &lo, &hi));
    CHECK(lo == 0 && hi == 3);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_CLARITY, &lo, &hi));
    CHECK(lo == 0 && hi == 2);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_PAUSE_SCALE, &lo, &hi));
    CHECK(lo == 50 && hi == 250);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_SAMPLE_RATE, &lo, &hi));
    CHECK(lo == 8000 && hi == 48000);
    CHECK_OK(clarus_param_range(CLARUS_PARAM_SAMPLE_FORMAT, NULL, &hi));
    CHECK(hi == 1);
    CHECK_IS(clarus_param_range((clarus_param)99, &lo, &hi), CLARUS_ERR_INVALID_ARGUMENT);
}

/* Every function given NULL where it needs something: an error or NULL, never a crash. */
static void nulls(void)
{
    clarus_engine *e = (clarus_engine *)1;
    clarus_dict *d = (clarus_dict *)1;
    int32_t v;
    char *s = (char *)1;

    CHECK_IS(clarus_engine_new("en-US", NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_new("xx-YY", &e), CLARUS_ERR_UNSUPPORTED);
    CHECK(e == NULL);
    clarus_engine_free(NULL);
    CHECK_IS(clarus_engine_set_handler(NULL, NULL, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_reset(NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK(clarus_engine_language(NULL) == NULL);
    CHECK(clarus_engine_voice(NULL) == NULL);
    CHECK_IS(clarus_engine_set_language(NULL, "en-US"), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_voice(NULL, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_set_param(NULL, CLARUS_PARAM_RATE, 50), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_get_param(NULL, CLARUS_PARAM_RATE, &v), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_speak(NULL, "x", CLARUS_NUL_TERMINATED, 0), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_push_text(NULL, "x", 1, 0), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_push_mark(NULL, 1), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_finish(NULL), CLARUS_ERR_INVALID_ARGUMENT);
    clarus_engine_cancel(NULL);
    CHECK_IS(clarus_engine_phonemize(NULL, "x", 1, 0, &s), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK(s == NULL);
    CHECK_IS(clarus_engine_use_dict(NULL, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_engine_drop_dict(NULL, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_new("en-US", NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_new("xx-YY", &d), CLARUS_ERR_UNSUPPORTED);
    CHECK(d == NULL);
    clarus_dict_free(NULL);
    CHECK(clarus_dict_language(NULL) == NULL);
    CHECK(!clarus_dict_has_table(NULL, CLARUS_DICT_WORDS));
    CHECK_IS(clarus_dict_set(NULL, CLARUS_DICT_WORDS, "a", "b"), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_remove(NULL, CLARUS_DICT_WORDS, "a"), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_lookup(NULL, CLARUS_DICT_WORDS, "a", &s), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK(clarus_dict_count(NULL, CLARUS_DICT_WORDS) == 0);
    CHECK_IS(clarus_dict_foreach(NULL, CLARUS_DICT_WORDS, NULL, NULL), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_load(NULL, CLARUS_DICT_WORDS, "x"), CLARUS_ERR_INVALID_ARGUMENT);
    CHECK_IS(clarus_dict_save(NULL, CLARUS_DICT_WORDS, "x"), CLARUS_ERR_INVALID_ARGUMENT);
    clarus_free(NULL);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    version();
    statuses();
    languages();
    tags();
    voices();
    ranges();
    nulls();
    return check_end("t_library");
}
