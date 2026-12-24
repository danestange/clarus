package com.clarus.tts;

import android.content.SharedPreferences;
import android.media.AudioFormat;
import android.os.Bundle;
import android.text.Spanned;
import android.text.style.TtsSpan;
import android.speech.tts.SynthesisCallback;
import android.speech.tts.SynthesisRequest;
import android.speech.tts.TextToSpeech;
import android.speech.tts.TextToSpeechService;
import android.speech.tts.Voice;
import android.util.Log;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/**
 * The Clarus Android TTS engine: a TextToSpeechService that renders speech with
 * the Clarus C library (libclarus.so) and hands 16-bit mono PCM to the system,
 * for TalkBack and any app using android.speech.TextToSpeech.
 */
public class ClarusService extends TextToSpeechService {
    private static final String TAG = "ClarusService";

    private volatile long currentHandle = 0;
    private volatile boolean stopped = false;
    // One engine for the life of the service: its resampler weight tables for the chosen
    // sample rate are built once (see nativeWarm), not on every utterance.
    private long engineHandle = 0;
    private static final java.util.concurrent.atomic.AtomicLong requestSeq =
            new java.util.concurrent.atomic.AtomicLong();

    // What onLoadLanguage last accepted, returned by onGetLanguage.
    private volatile String curLang = "eng", curCountry = "USA", curVariant = "";
    private String loadedVoice = null;

    // ---- lifecycle ----

    @Override
    public void onCreate() {
        super.onCreate();
        Log.i(TAG, "engine created, voices=" + Voices.all().size());
        engineHandle = NativeEngine.nativeCreate();
        if (engineHandle != 0) {
            // Build the resampler tables for the configured rate now, in the bind, rather than
            // in the first utterance (hundreds of ms at 16k/32k/48k on slow hardware).
            int rate = Settings.sampleRate(Settings.prefs(this));
            int wide = Settings.wideband(Settings.prefs(this)) ? 1 : 0;
            NativeEngine.nativeWarm(engineHandle, rate, wide);
        }
    }

    @Override
    public void onDestroy() {
        onStop();
        long h = engineHandle;
        engineHandle = 0;
        if (h != 0) NativeEngine.nativeDestroy(h);
        super.onDestroy();
    }

    // ---- languages and voices ----

    @Override
    protected int onIsLanguageAvailable(String lang, String country, String variant) {
        String l2 = Voices.primary2(lang);
        boolean any = false, exact = false;
        String c2 = Voices.country2(country);
        for (String t : Voices.tags()) {
            if (t.equalsIgnoreCase(l2) || t.toLowerCase(Locale.ROOT).startsWith(l2 + "-")) {
                any = true;
                if (!c2.isEmpty() && t.equalsIgnoreCase(l2 + "-" + c2)) exact = true;
            }
        }
        if (!any) return TextToSpeech.LANG_NOT_SUPPORTED;
        return exact ? TextToSpeech.LANG_COUNTRY_AVAILABLE : TextToSpeech.LANG_AVAILABLE;
    }

    @Override
    protected String[] onGetLanguage() {
        return new String[] { curLang, curCountry, curVariant };
    }

    @Override
    protected int onLoadLanguage(String lang, String country, String variant) {
        int avail = onIsLanguageAvailable(lang, country, variant);
        if (avail >= TextToSpeech.LANG_AVAILABLE) {
            curLang = lang;
            curCountry = country;
            curVariant = variant;
        }
        return avail;
    }

    @Override
    public List<Voice> onGetVoices() {
        List<Voice> out = new ArrayList<>();
        for (Voices.Info info : Voices.all()) {
            out.add(new Voice(info.voiceName(), info.locale(), Voice.QUALITY_HIGH, Voice.LATENCY_NORMAL,
                    false, Collections.<String>emptySet()));
        }
        return out;
    }

    @Override
    public String onGetDefaultVoiceNameFor(String lang, String country, String variant) {
        return Voices.forLocale(lang, country, variant);
    }

    @Override
    public int onIsValidVoiceName(String voiceName) {
        return Voices.find(voiceName) != null ? TextToSpeech.SUCCESS : TextToSpeech.ERROR;
    }

    @Override
    public int onLoadVoice(String voiceName) {
        if (Voices.find(voiceName) == null) return TextToSpeech.ERROR;
        loadedVoice = voiceName;
        Voices.Info info = Voices.find(voiceName);
        curLang = info.tag;
        curCountry = "";
        curVariant = "";
        return TextToSpeech.SUCCESS;
    }

    // ---- synthesis ----

    @Override
    protected void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback) {
        stopped = false;
        String text = request.getCharSequenceText() != null
                ? spokenText(request.getCharSequenceText())
                : request.getText();
        if (text == null) text = "";

        SharedPreferences p = Settings.prefs(this);
        int sampleRate = Settings.sampleRate(p);
        long reqId = requestSeq.incrementAndGet();
        Log.i(TAG, "request voice=" + request.getVoiceName() + " lang=" + request.getLanguage()
                + "-" + request.getCountry() + " rate%=" + request.getSpeechRate()
                + " pitch=" + request.getPitch() + " chars=" + text.length());
        if (DevLog.enabled(this)) {
            DevLog.log(this, "service", "request #" + reqId + " START voice=" + request.getVoiceName()
                    + " lang=" + request.getLanguage() + "-" + request.getCountry()
                    + " variant=" + request.getVariant() + " rate%=" + request.getSpeechRate()
                    + " pitchHz=" + request.getPitch() + " chars=" + text.length()
                    + "\nsettings: " + DevLog.settingsSummary(p) + "\ntext: " + text);
        }

        if (text.trim().isEmpty()) {
            if (DevLog.enabled(this)) DevLog.log(this, "service", "request #" + reqId + " EMPTY text");
            if (callback.start(sampleRate, AudioFormat.ENCODING_PCM_16BIT, 1) == TextToSpeech.SUCCESS) {
                callback.done();
            }
            return;
        }

        // Which voice: the request's voice name, else what was loaded, else by language.
        String voiceName = request.getVoiceName();
        if (voiceName == null || Voices.find(voiceName) == null) {
            voiceName = loadedVoice;
        }
        Voices.Info info = Voices.find(voiceName);
        if (info == null) {
            voiceName = Voices.forLocale(request.getLanguage(), request.getCountry(), request.getVariant());
            info = Voices.find(voiceName);
        }
        if (info == null) {
            callback.error();
            return;
        }

        long h = engineHandle;
        boolean temporary = false;
        if (h == 0) {
            h = NativeEngine.nativeCreate();
            temporary = true;
        }
        if (h == 0) {
            callback.error();
            return;
        }
        currentHandle = h;
        boolean completed = false;
        try {
            if (!NativeEngine.nativeSetVoice(h, info.tag, info.id)) {
                callback.error();
                return;
            }
            // The user dictionary of this language (empty string drops any left from before).
            NativeEngine.nativeSetDictionary(h, info.tag, DictionaryStore.entriesFor(this, info.tag));
            // Speaking rate: Android's percent (100 = normal) times the rate scale setting.
            int ratePercent = request.getSpeechRate();
            if (ratePercent <= 0) ratePercent = 100;
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_RATE,
                    Settings.clarusRate(ratePercent, Settings.rateScale(p)));
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_CLARITY, Settings.clarity(p));
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_PAUSE_SCALE, Settings.pauseScale(p));
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_ABBREVIATIONS,
                    Settings.abbreviations(p) ? 1 : 0);
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_READ_YEARS,
                    Settings.readYears(p) ? 1 : 0);
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_BUILTIN_DICTIONARY,
                    Settings.builtinDictionary(p) ? 1 : 0);

            String profileVoice = info.voiceName();
            int pitch = Settings.voiceParamFor(p, profileVoice, "pitch");
            if (pitch < 0) {
                int hz = request.getPitch();
                if (hz <= 0) hz = 100;
                pitch = Settings.pitchParam(info.ownPitch, hz);
            }
            NativeEngine.nativeSetParam(h, NativeEngine.PARAM_PITCH, pitch);
            setOptional(h, p, profileVoice, "inflection", NativeEngine.PARAM_PITCH_RANGE);
            setOptional(h, p, profileVoice, "volume", NativeEngine.PARAM_VOLUME);
            setOptional(h, p, profileVoice, "headSize", NativeEngine.PARAM_HEAD_SIZE);
            setOptional(h, p, profileVoice, "roughness", NativeEngine.PARAM_ROUGHNESS);
            setOptional(h, p, profileVoice, "breathiness", NativeEngine.PARAM_BREATHINESS);

            if (callback.start(sampleRate, AudioFormat.ENCODING_PCM_16BIT, 1) != TextToSpeech.SUCCESS) {
                return;
            }
            long t0 = System.nanoTime();
            // Streaming: the native worker synthesizes into a bounded buffer while we pull
            // chunks; the first audio reaches the system in milliseconds, not after the whole
            // utterance is rendered.
            if (NativeEngine.nativeStart(h, text, sampleRate, Settings.wideband(p) ? 1 : 0) != 0) {
                Log.w(TAG, "start failed for " + text.length() + " chars");
                callback.error();
                return;
            }
            int max = callback.getMaxBufferSize();
            if (max <= 0) max = 4096;
            int chunk = Math.min(8192, max) & ~1;
            if (chunk < 2) chunk = 2;
            byte[] buf = new byte[chunk];
            long sent = 0;
            long firstMs = -1;
            boolean ok = true;
            boolean finished = false;
            while (!stopped) {
                int got = NativeEngine.nativeRead(h, buf, buf.length, 100);
                if (got > 0) {
                    if (firstMs < 0) firstMs = (System.nanoTime() - t0) / 1_000_000L;
                    sent += got;
                    int rc = callback.audioAvailable(buf, 0, got);
                    if (rc != TextToSpeech.SUCCESS) {
                        Log.i(TAG, "audioAvailable returned " + rc + " at " + sent + " bytes");
                        ok = false;
                        break;
                    }
                } else if (got == 0) {
                    finished = true;
                    break;
                } else if (got == -2) {
                    ok = false;
                    break;
                }
                // got == -1: no audio yet (worker still rendering), keep waiting
            }
            if (finished) {
                callback.done();
                completed = true;
            } else if (ok) {
                // Stopped mid-utterance: tell the framework the synthesis did not finish.
                callback.error();
            }
            long totalMs = (System.nanoTime() - t0) / 1_000_000L;
            Log.i(TAG, "synthesized voice=" + info.tag + ":" + info.id + " chars=" + text.length()
                    + " bytes=" + sent + " hz=" + sampleRate + " rate%=" + ratePercent
                    + " firstChunkMs=" + firstMs + " totalMs=" + totalMs
                    + " completed=" + completed);
            if (DevLog.enabled(this)) {
                DevLog.log(this, "service", "request #" + reqId + " DONE voice=" + info.tag + ":" + info.id
                        + " chars=" + text.length() + " bytes=" + sent + " hz=" + sampleRate
                        + " ratePercent=" + ratePercent + " clarusRate="
                        + Settings.clarusRate(ratePercent, Settings.rateScale(p))
                        + " clarity=" + Settings.clarity(p) + " pause=" + Settings.pauseScale(p)
                        + " firstChunkMs=" + firstMs + " totalMs=" + totalMs
                        + " completed=" + completed + " stopped=" + stopped + " ok=" + ok);
            }
        } catch (Throwable t) {
            Log.e(TAG, "synthesis error", t);
            if (!completed) callback.error();
        } finally {
            currentHandle = 0;
            if (temporary) NativeEngine.nativeDestroy(h);
        }
    }

    private static void setOptional(long h, SharedPreferences p, String voiceName, String key,
                                    int param) {
        int v = Settings.voiceParamFor(p, voiceName, key);
        if (v >= 0) NativeEngine.nativeSetParam(h, param, v);
    }

    // ---- TtsSpan handling (TalkBack marks up numbers, digits, passwords, ...) ----

    private static String spaced(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (Character.isWhitespace(c)) continue;
            if (b.length() > 0) b.append(' ');
            b.append(c);
        }
        return b.toString();
    }

    private static String spanText(TtsSpan span, CharSequence original) {
        android.os.BaseBundle a = span.getArgs();
        String t = a.getString(TtsSpan.ARG_TEXT);
        if (t != null) return t;
        String v = a.getString(TtsSpan.ARG_VERBATIM);
        if (v != null) return v;
        String type = span.getType();
        if (TtsSpan.TYPE_DIGITS.equals(type) || TtsSpan.TYPE_TELEPHONE.equals(type)
                || TtsSpan.TYPE_ELECTRONIC.equals(type) || "android.type.password".equals(type)) {
            String d = a.getString(TtsSpan.ARG_DIGITS);
            if (d == null) d = a.getString("android.arg.password");
            if (d != null) return spaced(d);
            String[] parts = a.getStringArray(TtsSpan.ARG_NUMBER_PARTS);
            if (parts != null) {
                StringBuilder sb = new StringBuilder();
                for (String p : parts) sb.append(p);
                return spaced(sb.toString());
            }
            if (a.containsKey(TtsSpan.ARG_NUMBER)) return spaced(a.getString(TtsSpan.ARG_NUMBER));
            String code = a.getString(TtsSpan.ARG_COUNTRY_CODE);
            if (code != null) return spaced(code);
            return original.toString();
        }
        if (TtsSpan.TYPE_CARDINAL.equals(type) || "android.type.ordinal".equals(type)) {
            String n = a.getString(TtsSpan.ARG_NUMBER);
            return n != null ? n : original.toString();
        }
        if (TtsSpan.TYPE_DECIMAL.equals(type)) {
            String i = a.getString(TtsSpan.ARG_INTEGER_PART);
            String f = a.getString(TtsSpan.ARG_FRACTIONAL_PART);
            if (i != null && f != null) return i + "." + f;
            return original.toString();
        }
        if (TtsSpan.TYPE_FRACTION.equals(type)) {
            String n = a.getString(TtsSpan.ARG_NUMERATOR);
            String d = a.getString(TtsSpan.ARG_DENOMINATOR);
            if (n != null && d != null) return n + "/" + d;
            return original.toString();
        }
        return original.toString();
    }

    /** The utterance text with TtsSpans resolved to something Clarus reads well. */
    static String spokenText(CharSequence cs) {
        if (cs == null) return "";
        if (!(cs instanceof Spanned)) return cs.toString();
        Spanned sp = (Spanned) cs;
        TtsSpan[] spans = sp.getSpans(0, sp.length(), TtsSpan.class);
        if (spans.length == 0) return cs.toString();
        Arrays.sort(spans, Comparator.comparingInt(sp::getSpanStart));
        StringBuilder out = new StringBuilder();
        int pos = 0;
        for (TtsSpan span : spans) {
            int s = sp.getSpanStart(span), e = sp.getSpanEnd(span);
            if (s < pos || e <= s) continue;
            out.append(sp, pos, s);
            out.append(spanText(span, sp.subSequence(s, e)));
            pos = e;
        }
        out.append(sp, pos, sp.length());
        return out.toString();
    }

    @Override
    protected void onStop() {
        Log.i(TAG, "onStop");
        stopped = true;
        long h = currentHandle;
        if (h != 0) NativeEngine.nativeCancel(h);
        if (DevLog.enabled(this)) {
            DevLog.log(this, "service", "onStop requested (currentHandle=" + h + ")");
        }
    }
}
