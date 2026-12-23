package com.clarus.tts;

import android.app.Activity;
import android.os.Bundle;
import android.util.TypedValue;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;

/** What this is, the engine version, and the licence and third-party notices Clarus ships with. */
public class AboutActivity extends Activity {

    private String asset(String name) {
        try (InputStream in = getAssets().open(name)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toString("UTF-8");
        } catch (Exception e) {
            return "(" + name + " is not in this APK)";
        }
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 16,
                getResources().getDisplayMetrics());
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        setContentView(scroll);

        String version = "?";
        try {
            version = NativeEngine.nativeVersion();
        } catch (Throwable ignored) {
        }

        add(root, "Clarus", 22, false);
        add(root, "Version 1.0.0, engine " + version, 14, false);
        add(root, "A self-contained formant text-to-speech engine: 15 languages, 120 voices, fixed "
                + "point, no floating point and no data files at run time. This app makes Clarus an "
                + "Android text-to-speech engine for TalkBack and any app using TextToSpeech.", 14, false);

        add(root, "Licence (MIT)", 18, true);
        add(root, asset("LICENSE"), 12, false);
        add(root, "Third-party notices", 18, true);
        add(root, asset("NOTICE"), 12, false);
    }

    private void add(LinearLayout root, String text, int sp, boolean heading) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextIsSelectable(heading);   // long notice text as plain; headings selectable harmless
        t.setPadding(0, 0, 0, (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 8,
                getResources().getDisplayMetrics()));
        root.addView(t);
    }
}
