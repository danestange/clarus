package com.clarus.tts;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;

import java.util.ArrayList;

/**
 * Answers the TTS-data intents the framework and settings send (a no-display activity):
 * CHECK_TTS_DATA reports every voice as already on board (nothing is downloaded),
 * GET_SAMPLE_TEXT and INSTALL_TTS_DATA finish successfully.
 */
public class VoiceDataActivity extends Activity {
    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        Intent in = getIntent();
        String action = in != null ? in.getAction() : null;
        if (TextToSpeech.Engine.ACTION_CHECK_TTS_DATA.equals(action)) {
            Intent res = new Intent();
            res.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_AVAILABLE_VOICES,
                    new ArrayList<>(Voices.tags()));
            res.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_UNAVAILABLE_VOICES,
                    new ArrayList<String>());
            res.putExtra(TextToSpeech.Engine.EXTRA_VOICE_DATA_ROOT_DIRECTORY,
                    getFilesDir().getAbsolutePath());
            setResult(RESULT_OK, res);
        } else {
            setResult(RESULT_OK);
        }
        finish();
    }
}
