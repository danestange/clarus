/*
 * clarus_jni.c -- JNI bridge between the Android TTS service (Java) and the
 * Clarus C engine (libclarus.so, the same sources as every other platform).
 *
 * One native handle per synthesis request. The utterance is synthesized on a
 * worker thread into a bounded ring buffer (10 seconds of audio): the Java
 * service starts it, then pulls PCM in chunks as it becomes available, so
 * audio reaches the system within milliseconds and a long utterance never
 * waits for its whole render or holds more than the capped buffer in memory.
 * The Java side keeps the handle in a volatile field so onStop() can cancel a
 * synthesis that is still running.
 */
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <android/log.h>

#include "clarus.h"

#define LOG_TAG "ClarusJNI"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

typedef struct {
    clarus_engine *engine;

    /* Ring buffer: unread samples are pcm[head .. tail). */
    int16_t       *pcm;
    size_t         cap;
    size_t         head;
    size_t         tail;
    size_t         high;        /* run-ahead cap (samples) */
    int            sample_rate;
    int            peak;

    int            finished;    /* producer done */
    int            cancelled;
    int            error;       /* clarus_status when the producer failed */
    int            threaded;
    pthread_t      thread;
    pthread_mutex_t lock;
    pthread_cond_t  cond;
} jni_engine;

typedef struct {
    jni_engine *e;
    char       *text;
    unsigned    flags;
} jni_work;

/* Producer: Clarus calls this on the worker thread with audio chunks. Blocks while the
   reader is more than `high` samples behind (bounded memory), stops when cancelled. */
static int on_event(void *user, const clarus_event *ev)
{
    jni_engine *e = (jni_engine *)user;
    if (ev->type != CLARUS_EVENT_AUDIO || ev->sample_count == 0) return CLARUS_CONTINUE;
    const int16_t *s = (const int16_t *)ev->samples;
    size_t n = ev->sample_count;

    pthread_mutex_lock(&e->lock);
    size_t off = 0;
    while (off < n) {
        if (e->cancelled) {
            pthread_mutex_unlock(&e->lock);
            return CLARUS_STOP;
        }
        size_t unread = e->tail - e->head;
        size_t room = e->high > unread ? e->high - unread : 0;
        if (room == 0) {
            pthread_cond_wait(&e->cond, &e->lock);
            continue;
        }
        size_t take = n - off < room ? n - off : room;
        if (e->tail + take > e->cap) {
            if (e->head > 0 && unread + take <= e->cap) {
                memmove(e->pcm, e->pcm + e->head, unread * sizeof(int16_t));
                e->head = 0;
                e->tail = unread;
            } else {
                size_t cap = e->cap ? e->cap : 32768;
                while (cap < unread + take) cap *= 2;
                int16_t *p = (int16_t *)realloc(e->pcm, cap * sizeof(int16_t));
                if (p == NULL) {
                    pthread_mutex_unlock(&e->lock);
                    return CLARUS_STOP;
                }
                memmove(p, p + e->head, unread * sizeof(int16_t));
                e->pcm = p;
                e->cap = cap;
                e->head = 0;
                e->tail = unread;
            }
        }
        memcpy(e->pcm + e->tail, s + off, take * sizeof(int16_t));
        for (size_t i = 0; i < take; i++) {
            int v = s[off + i] < 0 ? -s[off + i] : s[off + i];
            if (v > e->peak) e->peak = v;
        }
        e->tail += take;
        off += take;
        pthread_cond_broadcast(&e->cond);
    }
    pthread_mutex_unlock(&e->lock);
    return CLARUS_CONTINUE;
}

static void *worker(void *arg)
{
    jni_work *w = (jni_work *)arg;
    jni_engine *e = w->e;
    clarus_status st = clarus_engine_speak(e->engine, w->text, CLARUS_NUL_TERMINATED, w->flags);
    free(w->text);
    free(w);
    pthread_mutex_lock(&e->lock);
    e->finished = 1;
    if (st != CLARUS_OK && st != CLARUS_ERR_CANCELLED && !e->cancelled) e->error = (int)st;
    pthread_mutex_unlock(&e->lock);
    pthread_cond_broadcast(&e->cond);
    LOGI("producer done status=%d peak=%d hz=%d", (int)st, e->peak, e->sample_rate);
    return NULL;
}

/* UTF-16 (JNI) to standard UTF-8 (unlike GetStringUTFChars, correct for supplementary characters). */
static char *jstr_to_utf8(JNIEnv *env, jstring js)
{
    if (js == NULL) return NULL;
    jsize len = (*env)->GetStringLength(env, js);
    const jchar *chars = (*env)->GetStringChars(env, js, NULL);
    if (chars == NULL) return NULL;
    char *out = (char *)malloc((size_t)len * 3 + 1);
    if (out == NULL) {
        (*env)->ReleaseStringChars(env, js, chars);
        return NULL;
    }
    size_t o = 0;
    for (jsize i = 0; i < len; i++) {
        uint32_t c = chars[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
            uint32_t lo = chars[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                c = 0x10000u + ((c - 0xD800u) << 10) + (lo - 0xDC00u);
                i++;
            }
        }
        if (c < 0x80) {
            out[o++] = (char)c;
        } else if (c < 0x800) {
            out[o++] = (char)(0xC0 | (c >> 6));
            out[o++] = (char)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out[o++] = (char)(0xE0 | (c >> 12));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (c & 0x3F));
        } else {
            out[o++] = (char)(0xF0 | (c >> 18));
            out[o++] = (char)(0x80 | ((c >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[o] = 0;
    (*env)->ReleaseStringChars(env, js, chars);
    return out;
}

/* Every voice of the build: "tag\tid\tname\tgender\tage\tpitch". */
JNIEXPORT jobjectArray JNICALL
Java_com_clarus_tts_NativeEngine_nativeVoices(JNIEnv *env, jclass cls)
{
    (void)cls;
    size_t total = 0;
    size_t ln = clarus_language_count();
    for (size_t i = 0; i < ln; i++) {
        const clarus_language *l = clarus_language_get(i);
        if (l != NULL) total += l->voice_count;
    }
    jclass sc = (*env)->FindClass(env, "java/lang/String");
    if (sc == NULL) return NULL;
    jobjectArray arr = (*env)->NewObjectArray(env, (jsize)total, sc, NULL);
    if (arr == NULL) return NULL;

    jsize k = 0;
    for (size_t i = 0; i < ln; i++) {
        const clarus_language *l = clarus_language_get(i);
        if (l == NULL) continue;
        for (size_t j = 0; j < l->voice_count && k < (jsize)total; j++) {
            const clarus_voice *v = clarus_language_voice(l, j);
            if (v == NULL || v->id == NULL || v->name == NULL) continue;
            int age = 0;
            if (strncmp(v->id, "child", 5) == 0) age = 8;
            else if (strstr(v->id, "elderly") != NULL) age = 75;
            char line[256];
            snprintf(line, sizeof line, "%s\t%s\t%s\t%d\t%d\t%d",
                     l->tag, v->id, v->name, (int)v->gender, age, (int)v->pitch);
            jstring js = (*env)->NewStringUTF(env, line);
            if (js != NULL) (*env)->SetObjectArrayElement(env, arr, k++, js);
        }
    }
    return arr;
}

JNIEXPORT jlong JNICALL
Java_com_clarus_tts_NativeEngine_nativeCreate(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    jni_engine *e = (jni_engine *)calloc(1, sizeof *e);
    if (e == NULL) return 0;
    if (clarus_engine_new(NULL, &e->engine) != CLARUS_OK || e->engine == NULL) {
        free(e);
        return 0;
    }
    pthread_mutex_init(&e->lock, NULL);
    pthread_cond_init(&e->cond, NULL);
    clarus_engine_set_handler(e->engine, on_event, e);
    return (jlong)(intptr_t)e;
}

JNIEXPORT void JNICALL
Java_com_clarus_tts_NativeEngine_nativeDestroy(JNIEnv *env, jclass cls, jlong h)
{
    (void)env;
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL) return;
    pthread_mutex_lock(&e->lock);
    e->cancelled = 1;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
    if (e->engine != NULL) clarus_engine_cancel(e->engine);
    if (e->threaded) pthread_join(e->thread, NULL);
    if (e->engine != NULL) clarus_engine_free(e->engine);
    pthread_cond_destroy(&e->cond);
    pthread_mutex_destroy(&e->lock);
    free(e->pcm);
    free(e);
}

JNIEXPORT jboolean JNICALL
Java_com_clarus_tts_NativeEngine_nativeSetVoice(JNIEnv *env, jclass cls, jlong h,
                                                jstring jtag, jstring jid)
{
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL) return JNI_FALSE;
    char *tag = jstr_to_utf8(env, jtag);
    char *id = jstr_to_utf8(env, jid);
    jboolean ok = JNI_FALSE;
    if (tag != NULL && id != NULL) {
        const clarus_language *l = clarus_language_find(tag);
        const clarus_voice *v = l != NULL ? clarus_language_find_voice(l, id) : NULL;
        ok = (v != NULL && clarus_engine_set_voice(e->engine, v) == CLARUS_OK) ? JNI_TRUE : JNI_FALSE;
    }
    free(tag);
    free(id);
    return ok;
}

JNIEXPORT jboolean JNICALL
Java_com_clarus_tts_NativeEngine_nativeSetParam(JNIEnv *env, jclass cls, jlong h,
                                                jint param, jint value)
{
    (void)env;
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL) return JNI_FALSE;
    return clarus_engine_set_param(e->engine, (clarus_param)param, value) == CLARUS_OK
               ? JNI_TRUE : JNI_FALSE;
}

/* Attaches a user dictionary for one language: entries is "word<TAB>value" lines (UTF-8),
   the value being other words or a pronunciation in Clarus's notation. Empty drops it. */
JNIEXPORT jboolean JNICALL
Java_com_clarus_tts_NativeEngine_nativeSetDictionary(JNIEnv *env, jclass cls, jlong h,
                                                     jstring jtag, jstring jentries)
{
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL || e->engine == NULL) return JNI_FALSE;
    char *tag = jstr_to_utf8(env, jtag);
    char *entries = jstr_to_utf8(env, jentries);
    if (tag == NULL) { free(entries); return JNI_FALSE; }
    if (entries == NULL || entries[0] == 0) {
        clarus_engine_drop_dict(e->engine, tag);
        free(tag);
        free(entries);
        return JNI_TRUE;
    }
    clarus_dict *d = NULL;
    if (clarus_dict_new(tag, &d) != CLARUS_OK || d == NULL) {
        free(tag);
        free(entries);
        return JNI_FALSE;
    }
    char *line = entries;
    int n = 0;
    while (line != NULL && *line != 0) {
        char *nl = strchr(line, '\n');
        if (nl != NULL) *nl = 0;
        char *tab = strchr(line, '\t');
        if (tab != NULL) {
            *tab = 0;
            const char *word = line, *value = tab + 1;
            if (*word != 0 && *value != 0) {
                clarus_dict_set(d, CLARUS_DICT_WORDS, word, value);
                n++;
            }
        }
        line = nl != NULL ? nl + 1 : NULL;
    }
    clarus_engine_use_dict(e->engine, d);
    clarus_dict_free(d);
    LOGI("dictionary tag=%s entries=%d", tag, n);
    free(tag);
    free(entries);
    return JNI_TRUE;
}

/* Starts streaming synthesis of text on a worker thread; the handle's ring buffer holds at
   most 10 seconds of audio ahead of the reader. Returns 0 on success, -1 on failure. */
JNIEXPORT jint JNICALL
Java_com_clarus_tts_NativeEngine_nativeStart(JNIEnv *env, jclass cls, jlong h, jstring jtext,
                                             jint sample_rate, jint wideband)
{
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL || e->engine == NULL) return -1;
    if (e->threaded) {
        pthread_join(e->thread, NULL);
        e->threaded = 0;
    }
    pthread_mutex_lock(&e->lock);
    e->head = e->tail = 0;
    e->cancelled = 0;
    e->finished = 0;
    e->error = 0;
    e->peak = 0;
    e->sample_rate = sample_rate;
    e->high = (size_t)sample_rate * 10;      /* 10 seconds run-ahead cap */
    pthread_mutex_unlock(&e->lock);

    if (clarus_engine_set_param(e->engine, CLARUS_PARAM_SAMPLE_RATE, sample_rate) != CLARUS_OK)
        return -1;
    clarus_engine_set_param(e->engine, CLARUS_PARAM_SAMPLE_FORMAT, CLARUS_FORMAT_S16);
    clarus_engine_set_param(e->engine, CLARUS_PARAM_WIDEBAND, wideband ? 1 : 0);

    jni_work *w = (jni_work *)calloc(1, sizeof *w);
    if (w == NULL) return -1;
    w->e = e;
    w->text = jstr_to_utf8(env, jtext);
    if (w->text == NULL) {
        free(w);
        return -1;
    }
    const char *p = w->text;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (strncmp(p, "<speak", 6) == 0) w->flags = CLARUS_INPUT_SSML;
    if (pthread_create(&e->thread, NULL, worker, w) != 0) {
        free(w->text);
        free(w);
        return -1;
    }
    e->threaded = 1;
    return 0;
}

/* Pulls up to maxBytes of PCM, waiting up to timeout_ms for audio.
   Returns: >0 bytes copied; 0 finished (nothing more); -1 timeout (no audio yet);
   -2 synthesis failed. */
JNIEXPORT jint JNICALL
Java_com_clarus_tts_NativeEngine_nativeRead(JNIEnv *env, jclass cls, jlong h,
                                            jbyteArray dst, jint maxBytes, jint timeout_ms)
{
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL || dst == NULL || maxBytes <= 0) return 0;

    pthread_mutex_lock(&e->lock);
    if (e->tail == e->head && !e->finished && !e->cancelled && timeout_ms > 0) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += timeout_ms / 1000;
        until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec += 1; until.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&e->cond, &e->lock, &until);
    }
    size_t avail = e->tail - e->head;
    size_t want = (size_t)maxBytes / 2;
    jint ret;
    if (avail > 0) {
        if (want > avail) want = avail;
        if (want > 0x3FFFFFFF) want = 0x3FFFFFFF;
        (*env)->SetByteArrayRegion(env, dst, 0, (jsize)(want * 2),
                                   (const jbyte *)(e->pcm + e->head));
        e->head += want;
        if (e->head == e->tail) { e->head = e->tail = 0; }
        pthread_cond_broadcast(&e->cond);       /* room for the producer */
        ret = (jint)(want * 2);
    } else if (e->finished || e->cancelled) {
        ret = e->error != 0 ? -2 : 0;
    } else {
        ret = -1;
    }
    pthread_mutex_unlock(&e->lock);
    return ret;
}

JNIEXPORT void JNICALL
Java_com_clarus_tts_NativeEngine_nativeCancel(JNIEnv *env, jclass cls, jlong h)
{
    (void)env;
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL) return;
    pthread_mutex_lock(&e->lock);
    e->cancelled = 1;
    pthread_cond_broadcast(&e->cond);
    pthread_mutex_unlock(&e->lock);
    if (e->engine != NULL) clarus_engine_cancel(e->engine);
}

JNIEXPORT jstring JNICALL
Java_com_clarus_tts_NativeEngine_nativePhonemize(JNIEnv *env, jclass cls, jlong h, jstring jtext)
{
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL || e->engine == NULL) return NULL;
    char *text = jstr_to_utf8(env, jtext);
    if (text == NULL) return NULL;
    char *out = NULL;
    jstring result = NULL;
    if (clarus_engine_phonemize(e->engine, text, CLARUS_NUL_TERMINATED, 0, &out) == CLARUS_OK && out != NULL) {
        result = (*env)->NewStringUTF(env, out);
        clarus_free(out);
    }
    free(text);
    return result;
}

/* Warms the engine for a sample rate without producing audible output: speaks a single space
   (silence) so Clarus builds its resampler weight tables for that rate now (640-1280 phases at
   16k/32k/48k Hz; hundreds of ms on slow hardware) rather than in the first real utterance,
   then clears the ring buffer. */
JNIEXPORT void JNICALL
Java_com_clarus_tts_NativeEngine_nativeWarm(JNIEnv *env, jclass cls, jlong h,
                                            jint sample_rate, jint wideband)
{
    (void)env;
    (void)cls;
    jni_engine *e = (jni_engine *)(intptr_t)h;
    if (e == NULL || e->engine == NULL) return;
    if (e->threaded) {
        pthread_join(e->thread, NULL);
        e->threaded = 0;
    }
    clarus_engine_set_param(e->engine, CLARUS_PARAM_SAMPLE_RATE, sample_rate);
    clarus_engine_set_param(e->engine, CLARUS_PARAM_SAMPLE_FORMAT, CLARUS_FORMAT_S16);
    clarus_engine_set_param(e->engine, CLARUS_PARAM_WIDEBAND, wideband ? 1 : 0);
    /* No handler: the silence is synthesized and dropped, not queued. */
    clarus_engine_set_handler(e->engine, NULL, NULL);
    clarus_engine_speak(e->engine, " ", CLARUS_NUL_TERMINATED, 0);
    clarus_engine_set_handler(e->engine, on_event, e);
    pthread_mutex_lock(&e->lock);
    e->head = e->tail = 0;
    e->finished = 1;
    e->cancelled = 0;
    e->peak = 0;
    pthread_mutex_unlock(&e->lock);
    LOGI("warm hz=%d wideband=%d done", sample_rate, wideband);
}

JNIEXPORT jstring JNICALL
Java_com_clarus_tts_NativeEngine_nativeVersion(JNIEnv *env, jclass cls)
{
    (void)cls;
    return (*env)->NewStringUTF(env, clarus_version_string());
}
