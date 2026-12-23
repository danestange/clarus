package com.clarus.tts;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.TtsSpan;
import android.util.Log;

import java.util.Locale;

/** Speaks the "text" extra through this engine, for checking the engine from adb:
 *  adb shell am start -n com.clarus.tts/.SpeakActivity --es text "Hello world". */
public class SpeakActivity extends Activity {
    private static final String TAG = "ClarusSpeak";

    private TextToSpeech[] ttsHolder;

    @Override
    protected void onDestroy() {
        try {
            if (ttsHolder != null && ttsHolder[0] != null) {
                ttsHolder[0].stop();
                ttsHolder[0].shutdown();
            }
        } catch (Exception ignored) {
        }
        super.onDestroy();
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        final String text = getIntent() != null ? getIntent().getStringExtra("text") : null;
        final String lang = getIntent() != null ? getIntent().getStringExtra("lang") : null;
        final float rate = getIntent() != null ? getIntent().getFloatExtra("rate", -1f) : -1f;
        final int delay = getIntent() != null ? getIntent().getIntExtra("delay", 0) : 0;
        final boolean asDigitsSpan = getIntent() != null && getIntent().getBooleanExtra("digits", false);
        final TextToSpeech[] holder = new TextToSpeech[1];
        ttsHolder = holder;
        holder[0] = new TextToSpeech(this, st -> {
            Log.i(TAG, "init status=" + st);
            if (st != TextToSpeech.SUCCESS) return;
            TextToSpeech engine = holder[0];
            if (lang != null) engine.setLanguage(Locale.forLanguageTag(lang));
            else engine.setLanguage(Locale.US);
            if (rate > 0f) engine.setSpeechRate(rate);
            final CharSequence speakText;
            if (asDigitsSpan && text != null) {
                // Test of TtsSpan handling: the digits text is tagged TYPE_DIGITS.
                SpannableStringBuilder sb = new SpannableStringBuilder(text);
                sb.setSpan(new TtsSpan.DigitsBuilder(text).build(),
                        0, text.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                speakText = sb;
            } else {
                speakText = text != null ? text : "Hello from Clarus.";
            }
            Runnable go = () -> {
                engine.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                    @Override public void onStart(String id) {}
                    @Override public void onDone(String id) { done(); }
                    @Override public void onStop(String id, boolean interrupted) { done(); }
                    @Override public void onError(String id) { done(); }
                    private void done() {
                        Log.i(TAG, "utterance complete");
                        finish();
                    }
                });
                int r = engine.speak(speakText, TextToSpeech.QUEUE_FLUSH, null, "probe");
                Log.i(TAG, "speak returned " + r);
            };
            if (delay > 0) new Handler(Looper.getMainLooper()).postDelayed(go, delay);
            else go.run();
        }, "com.clarus.tts");
        // Safety net: never linger forever if the utterance never reports completion.
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            Log.i(TAG, "timeout, finishing");
            finish();
        }, 60000);
    }
}
