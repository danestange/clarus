package com.clarus.tts;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** Settings screen and test speaker for the Clarus TTS engine. */
public class SettingsActivity extends Activity {

    private SharedPreferences prefs;
    private TextToSpeech tts;
    private boolean ready = false;
    private EditText testText;
    private TextView status;
    private LinearLayout root;
    private LinearLayout voiceBox;
    private String voicePrefix = "";
    private List<Voices.Info> voiceList;
    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                getResources().getDisplayMetrics());
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = Settings.prefs(this);
        ScrollView scroll = new ScrollView(this);
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        setContentView(scroll);

        addTitle("Clarus text-to-speech engine");
        addText("Choose Clarus in Android's text-to-speech settings (Settings > Accessibility > "
                + "Text-to-speech output > Preferred engine). Then TalkBack and any app using "
                + "Android's TextToSpeech speak with Clarus. Runs offline.");
        Button open = new Button(this);
        open.setText("Open text-to-speech settings");
        open.setOnClickListener(v -> {
            try {
                startActivity(new Intent("com.android.settings.TTS_SETTINGS"));
            } catch (Exception e) {
                Toast.makeText(this, "Open Settings > Accessibility > Text-to-speech output",
                        Toast.LENGTH_LONG).show();
            }
        });
        root.addView(open);

        // ---- test ----
        addHeader("Test");
        testText = new EditText(this);
        testText.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        testText.setText("Hello! This is Clarus, speaking as an Android text-to-speech engine.");
        root.addView(testText);
        LinearLayout testRow = new LinearLayout(this);
        testRow.setOrientation(LinearLayout.HORIZONTAL);
        Button speak = new Button(this);
        speak.setText("Speak");
        speak.setOnClickListener(v -> speakTest());
        Button stop = new Button(this);
        stop.setText("Stop");
        stop.setOnClickListener(v -> { if (tts != null) tts.stop(); });
        testRow.addView(speak);
        testRow.addView(stop);
        root.addView(testRow);
        status = new TextView(this);
        root.addView(status);

        tts = new TextToSpeech(this, st -> {
            ready = st == TextToSpeech.SUCCESS;
            if (ready) {
                tts.setLanguage(Locale.US);
                status.setText("Engine ready.");
            } else {
                status.setText("TextToSpeech did not start.");
            }
        }, "com.clarus.tts");

        // ---- speaking ----
        addHeader("Speaking");
        addSeek("Rate scale (% of Android's rate)", "rateScale", 100, 50, 250, null);
        addSeek("Consonant clarity (0 natural, 1 crisp, 2 full)", "clarity", 0, 0, 2, null);
        addSeek("Pause length (% of Clarus's own pauses)", "pauseScale", 100, 50, 250, null);

        // ---- voice ----
        addHeader("Voice (unset = the voice's own value)");
        voiceList = Voices.all();
        Spinner profile = new Spinner(this);
        List<String> profileLabels = new ArrayList<>();
        profileLabels.add("All voices");
        for (Voices.Info v : voiceList) profileLabels.add("Just " + v.tag + ": " + v.name);
        ArrayAdapter<String> profileAdapter =
                new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, profileLabels);
        profileAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        profile.setAdapter(profileAdapter);
        profile.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            public void onItemSelected(AdapterView<?> parent, android.view.View view, int pos, long id) {
                voicePrefix = pos <= 0 || pos - 1 >= voiceList.size()
                        ? "" : "v:" + voiceList.get(pos - 1).voiceName() + ":";
                rebuildVoiceRows();
            }
            public void onNothingSelected(AdapterView<?> parent) {}
        });
        root.addView(profile);
        voiceBox = new LinearLayout(this);
        voiceBox.setOrientation(LinearLayout.VERTICAL);
        root.addView(voiceBox);

        // ---- reading ----
        addHeader("Reading");
        addCheck("Expand abbreviations", "abbreviations", false);
        addCheck("Read 4-digit numbers as years (1984)", "readYears", true);
        addCheck("Use Clarus's built-in pronunciation dictionary", "builtinDictionary", true);
        Button dict = new Button(this);
        dict.setText("Pronunciation dictionary...");
        dict.setOnClickListener(v -> startActivity(new Intent(this, DictionaryActivity.class)));
        root.addView(dict);

        // ---- output ----
        addHeader("Output");
        addSampleRate();
        addCheck("Wideband (adds the band above 5.5 kHz at rates above 11025 Hz)", "wideband", true);

        Button about = new Button(this);
        about.setText("About Clarus...");
        about.setOnClickListener(v -> startActivity(new Intent(this, AboutActivity.class)));
        root.addView(about);

        // ---- developer ----
        addHeader("Developer");
        addText("Developer logging records every speech request, setting, timing and rendered audio summary. "
                + "It contains the text Clarus speaks, so it is off by default. While logging is on it has no size limit; "
                + "turn it off to stop writing, or use Clear in the log screen to empty it.");
        CheckBox devLog = new CheckBox(this);
        devLog.setText("Developer logging");
        devLog.setChecked(Settings.developerLogging(prefs));
        devLog.setOnCheckedChangeListener((b, checked) -> {
            prefs.edit().putBoolean(DevLog.KEY, checked).apply();
            if (checked) {
                String info;
                try {
                    android.content.pm.PackageInfo pi = getPackageManager()
                            .getPackageInfo(getPackageName(), 0);
                    info = "Clarus " + pi.versionName + " (" + pi.versionCode + ")";
                } catch (Exception e) {
                    info = "Clarus";
                }
                DevLog.log(this, "app", "developer logging enabled: " + info + "\nsettings: "
                        + DevLog.settingsSummary(prefs));
            }
        });
        root.addView(devLog);
        Button openLog = new Button(this);
        openLog.setText("Developer log...");
        openLog.setOnClickListener(v -> startActivity(new Intent(this, LogActivity.class)));
        root.addView(openLog);
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (DevLog.enabled(this)) {
            DevLog.log(this, "app", "settings screen: " + DevLog.settingsSummary(prefs));
        }
    }

    @Override
    protected void onDestroy() {
        if (tts != null) tts.shutdown();
        super.onDestroy();
    }

    private void speakTest() {
        if (tts == null || !ready) {
            status.setText("Engine not ready yet.");
            return;
        }
        String text = testText.getText().toString();
        if (text.trim().isEmpty()) return;
        tts.setLanguage(Locale.US);
        int r = tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "clarus-test");
        status.setText(r == TextToSpeech.SUCCESS ? "Speaking..." : "Speak failed.");
        if (DevLog.enabled(this)) {
            DevLog.log(this, "app", "speak test result=" + r + " text: " + text);
        }
    }

    // ---- UI helpers ----

    private void addTitle(String s) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        t.setPadding(0, 0, 0, dp(8));
        root.addView(t);
    }

    private void addHeader(String s) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        t.setPadding(0, dp(16), 0, dp(4));
        root.addView(t);
    }

    private void addText(String s) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setPadding(0, 0, 0, dp(8));
        root.addView(t);
    }

    private TextView addLabel(String s) {
        TextView t = new TextView(this);
        t.setText(s);
        root.addView(t);
        return t;
    }

    private void addSeek(String label, String key, int def, int min, int max, Runnable extra) {
        final TextView lab = addLabel(label + ": " + prefs.getInt(key, def));
        SeekBar bar = new SeekBar(this);
        bar.setMax(max - min);
        bar.setProgress(prefs.getInt(key, def) - min);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar b, int progress, boolean fromUser) {
                int value = progress + min;
                lab.setText(label + ": " + value);
                if (fromUser) {
                    prefs.edit().putInt(key, value).apply();
                    if (extra != null) extra.run();
                }
            }
            public void onStartTrackingTouch(SeekBar b) {}
            public void onStopTrackingTouch(SeekBar b) {}
        });
        root.addView(bar);
    }

    private void rebuildVoiceRows() {
        voiceBox.removeAllViews();
        addParamRow("Pitch", "pitch");
        addParamRow("Inflection", "inflection");
        addParamRow("Volume", "volume");
        addParamRow("Head size", "headSize");
        addParamRow("Roughness", "roughness");
        addParamRow("Breathiness", "breathiness");
        if (!voicePrefix.isEmpty()) {
            Button clear = new Button(this);
            clear.setText("Use the shared settings for this voice again");
            clear.setOnClickListener(v -> {
                SharedPreferences.Editor ed = prefs.edit();
                for (String k : prefs.getAll().keySet()) {
                    if (k.startsWith(voicePrefix)) ed.remove(k);
                }
                ed.apply();
                rebuildVoiceRows();
            });
            voiceBox.addView(clear);
        }
    }

    private void addParamRow(String name, String key) {
        final String fullKey = voicePrefix + key;
        // A per-voice row shows the voice's override if it has one, else the shared value.
        int stored = Settings.voiceParam(prefs, fullKey);
        if (voicePrefix.isEmpty() || !prefs.contains(fullKey)) stored = Settings.voiceParam(prefs, key);
        CheckBox own = new CheckBox(this);
        own.setText("Use the voice's own " + name.toLowerCase(Locale.ROOT));
        own.setChecked(stored < 0);
        final SeekBar bar = new SeekBar(this);
        bar.setMax(100);
        final int start = stored < 0 ? 50 : stored;
        bar.setProgress(start);
        bar.setEnabled(stored >= 0);
        final TextView val = new TextView(this);
        val.setText(stored < 0 ? "" : String.valueOf(start));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar b, int progress, boolean fromUser) {
                val.setText(String.valueOf(progress));
                if (fromUser) prefs.edit().putInt(fullKey, progress).apply();
            }
            public void onStartTrackingTouch(SeekBar b) {}
            public void onStopTrackingTouch(SeekBar b) {}
        });
        own.setOnCheckedChangeListener((b, checked) -> {
            bar.setEnabled(!checked);
            if (checked) {
                prefs.edit().putInt(fullKey, -1).apply();
                val.setText("");
            } else {
                prefs.edit().putInt(fullKey, bar.getProgress()).apply();
                val.setText(String.valueOf(bar.getProgress()));
            }
        });
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.addView(bar, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(val);
        voiceBox.addView(own);
        voiceBox.addView(row);
    }

    private void addCheck(String label, String key, boolean def) {
        CheckBox cb = new CheckBox(this);
        cb.setText(label);
        cb.setChecked(prefs.getBoolean(key, def));
        cb.setOnCheckedChangeListener((b, checked) -> prefs.edit().putBoolean(key, checked).apply());
        root.addView(cb);
    }

    private void addSampleRate() {
        addLabel("Sample rate");
        Spinner sp = new Spinner(this);
        List<String> labels = new ArrayList<>();
        int selected = 0;
        int current = Settings.sampleRate(prefs);
        for (int i = 0; i < Settings.SAMPLE_RATES.length; i++) {
            int hz = Settings.SAMPLE_RATES[i];
            labels.add(hz + " Hz");
            if (hz == current) selected = i;
        }
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, labels);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        sp.setAdapter(ad);
        sp.setSelection(selected);
        sp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            public void onItemSelected(AdapterView<?> parent, android.view.View view, int pos, long id) {
                prefs.edit().putInt("sampleRate", Settings.SAMPLE_RATES[pos]).apply();
            }
            public void onNothingSelected(AdapterView<?> parent) {}
        });
        root.addView(sp);
    }
}
