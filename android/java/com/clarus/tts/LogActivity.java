package com.clarus.tts;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.Locale;

/** Read, share and clear the developer log written by the app and the TTS service. */
public class LogActivity extends Activity {
    private TextView logView;
    private TextView info;

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                getResources().getDisplayMetrics());
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("Developer log");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22);
        root.addView(title);

        info = new TextView(this);
        info.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        root.addView(info);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        Button refresh = new Button(this);
        refresh.setText("Refresh");
        refresh.setOnClickListener(v -> load());
        Button share = new Button(this);
        share.setText("Share");
        share.setOnClickListener(v -> shareLog());
        Button copy = new Button(this);
        copy.setText("Copy");
        copy.setOnClickListener(v -> copyLog());
        Button clear = new Button(this);
        clear.setText("Clear");
        clear.setOnClickListener(v -> {
            DevLog.clear(this);
            load();
        });
        Button close = new Button(this);
        close.setText("Close");
        close.setOnClickListener(v -> finish());
        row.addView(refresh);
        row.addView(share);
        row.addView(copy);
        row.addView(clear);
        row.addView(close);
        root.addView(row);

        ScrollView scroll = new ScrollView(this);
        logView = new TextView(this);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        logView.setTextIsSelectable(true);
        scroll.addView(logView, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        setContentView(root);
        load();
    }

    private void load() {
        String text = DevLog.read(this);
        logView.setText(text.isEmpty()
                ? "(No log entries yet. Turn on Developer logging in Clarus settings, use TalkBack or Speak, then Refresh.)"
                : text);
        info.setText(String.format(Locale.US, "%.1f KB -- %s",
                DevLog.byteCount(this) / 1024.0, DevLog.file(this).getAbsolutePath()));
    }

    private String currentText() {
        String t = DevLog.read(this);
        return t.isEmpty() ? "(No log entries yet.)" : t;
    }

    private void shareLog() {
        String text = currentText();
        if (text.length() > 200000) {
            text = "...(older part trimmed for sharing)...\n"
                    + text.substring(text.length() - 200000);
        }
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_SUBJECT, "Clarus developer log");
        send.putExtra(Intent.EXTRA_TEXT, text);
        startActivity(Intent.createChooser(send, "Share Clarus developer log"));
    }

    private void copyLog() {
        android.content.ClipboardManager cm = (android.content.ClipboardManager)
                getSystemService(CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(android.content.ClipData.newPlainText(
                    "Clarus developer log", currentText()));
            Toast.makeText(this, "Developer log copied", Toast.LENGTH_SHORT).show();
        }
    }
}
