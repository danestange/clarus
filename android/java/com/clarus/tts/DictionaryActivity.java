package com.clarus.tts;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import android.util.TypedValue;
import android.view.View;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;

/** The user pronunciation dictionary editor: per language, word -> what Clarus should say. */
public class DictionaryActivity extends Activity {

    private Spinner langSpinner;
    private EditText wordField, saysField;
    private LinearLayout listBox;
    private TextView emptyLabel, phonemesLabel;
    private TextToSpeech tts;
    private boolean ready = false;
    private String lang = "en-US";

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                getResources().getDisplayMetrics());
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        setContentView(scroll);

        TextView title = new TextView(this);
        title.setText("Pronunciation dictionary");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        root.addView(title);

        TextView help = new TextView(this);
        help.setText("Words Clarus says differently: 'what to say' is other words, or a "
                + "pronunciation in Clarus's phonetic notation (for example `[.1klE.0r@s]). "
                + "Applies the next time the voice speaks.");
        root.addView(help);

        langSpinner = new Spinner(this);
        List<String> tags = Voices.tags();
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, tags);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        langSpinner.setAdapter(ad);
        langSpinner.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            public void onItemSelected(android.widget.AdapterView<?> parent, android.view.View v,
                                       int pos, long id) {
                if (pos >= 0 && pos < tags.size()) {
                    lang = tags.get(pos);
                    refreshList();
                }
            }
            public void onNothingSelected(android.widget.AdapterView<?> parent) {}
        });
        root.addView(langSpinner);

        LinearLayout addRow = new LinearLayout(this);
        addRow.setOrientation(LinearLayout.VERTICAL);
        wordField = new EditText(this);
        wordField.setHint("Word");
        saysField = new EditText(this);
        saysField.setHint("Says (words, or `[.1klE.0r@s])");
        Button add = new Button(this);
        add.setText("Add");
        add.setOnClickListener(v -> addEntry());
        addRow.addView(wordField);
        addRow.addView(saysField);
        addRow.addView(add);
        root.addView(addRow);

        emptyLabel = new TextView(this);
        root.addView(emptyLabel);

        listBox = new LinearLayout(this);
        listBox.setOrientation(LinearLayout.VERTICAL);
        root.addView(listBox);

        phonemesLabel = new TextView(this);
        root.addView(phonemesLabel);

        SharedPreferences p = Settings.prefs(this);
        String saved = p.getString("dictLang", null);
        if (saved != null) {
            int idx = tags.indexOf(saved);
            if (idx >= 0) langSpinner.setSelection(idx);
        }

        tts = new TextToSpeech(this, st -> ready = st == TextToSpeech.SUCCESS, "com.clarus.tts");
        refreshList();
    }

    @Override
    protected void onPause() {
        super.onPause();
        Settings.prefs(this).edit().putString("dictLang", lang).apply();
    }

    @Override
    protected void onDestroy() {
        if (tts != null) tts.shutdown();
        super.onDestroy();
    }

    private void addEntry() {
        String w = wordField.getText().toString().trim();
        String v = saysField.getText().toString().trim();
        if (w.isEmpty() || v.isEmpty()) return;
        if (w.contains("\t") || w.contains("\n") || v.contains("\t") || v.contains("\n")) {
            Toast.makeText(this, "No tabs or newlines", Toast.LENGTH_SHORT).show();
            return;
        }
        DictionaryStore.put(this, lang, w, v);
        wordField.setText("");
        saysField.setText("");
        refreshList();
    }

    private void listen(String word) {
        if (tts == null || !ready) {
            Toast.makeText(this, "Engine not ready", Toast.LENGTH_SHORT).show();
            return;
        }
        tts.setLanguage(Locale.forLanguageTag(lang));
        tts.speak(word, TextToSpeech.QUEUE_FLUSH, null, "dict");
    }

    private void refreshList() {
        listBox.removeAllViews();
        LinkedHashMap<String, String> entries = DictionaryStore.forLanguage(this, lang);
        emptyLabel.setText(entries.isEmpty() ? "No entries for " + lang + " yet." : "Entries for " + lang + ":");
        for (final String word : new ArrayList<>(entries.keySet())) {
            final String value = entries.get(word);
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setPadding(0, dp(4), 0, dp(4));
            TextView label = new TextView(this);
            label.setText(word + "  ->  " + value);
            label.setLayoutParams(new LinearLayout.LayoutParams(0,
                    LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
            Button hear = new Button(this);
            hear.setText("Listen");
            hear.setOnClickListener(v -> listen(word));
            Button del = new Button(this);
            del.setText("Remove");
            del.setOnClickListener(v -> confirmRemove(word));
            row.addView(label);
            row.addView(hear);
            row.addView(del);
            listBox.addView(row);
        }
        if (!entries.isEmpty()) {
            Button clear = new Button(this);
            clear.setText("Remove all for " + lang);
            clear.setOnClickListener(v -> new AlertDialog.Builder(this)
                    .setMessage("Remove all " + entries.size() + " entries for " + lang + "?")
                    .setPositiveButton("Remove", (d, w) -> {
                        for (String w1 : new ArrayList<>(entries.keySet())) {
                            DictionaryStore.remove(this, lang, w1);
                        }
                        refreshList();
                    })
                    .setNegativeButton("Cancel", null)
                    .show());
            listBox.addView(clear);
        }
    }

    private void confirmRemove(final String word) {
        new AlertDialog.Builder(this)
                .setMessage("Remove \"" + word + "\"?")
                .setPositiveButton("Remove", (d, w) -> {
                    DictionaryStore.remove(this, lang, word);
                    refreshList();
                })
                .setNegativeButton("Cancel", null)
                .show();
    }
}
