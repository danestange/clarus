package com.clarus.tts;

import android.content.Context;
import android.content.SharedPreferences;

/** The engine's settings (SharedPreferences "clarus"), shared by the service and the settings screen. */
final class Settings {
    static final String FILE = "clarus";
    static final int[] SAMPLE_RATES = {8000, 11025, 16000, 22050, 32000, 44100, 48000};

    private Settings() {}

    /** Device-protected storage, so the engine works before the first unlock too. */
    static SharedPreferences prefs(Context c) {
        return c.createDeviceProtectedStorageContext().getSharedPreferences(FILE, Context.MODE_PRIVATE);
    }

    // Voice parameters: -1 means the voice's own value; else 0..100.
    static int voiceParam(SharedPreferences p, String key) {
        int v = p.getInt(key, -1);
        return v < 0 ? -1 : Math.min(100, v);
    }

    /** A voice parameter for one voice: a per-voice override ("v:<voiceName>:<key>") wins over
     *  the global value. */
    static int voiceParamFor(SharedPreferences p, String voiceName, String key) {
        String per = "v:" + voiceName + ":" + key;
        int v = p.contains(per) ? p.getInt(per, -1) : p.getInt(key, -1);
        return v < 0 ? -1 : Math.min(100, v);
    }

    static int clarity(SharedPreferences p) {
        return Math.max(0, Math.min(2, p.getInt("clarity", 0)));
    }

    /** Pause length: percent (50..250) of Clarus's own punctuation and phrase pauses. */
    static int pauseScale(SharedPreferences p) {
        return Math.max(50, Math.min(250, p.getInt("pauseScale", 100)));
    }

    /** Percent of the system's rate, 50..250, stored as int. */
    static double rateScale(SharedPreferences p) {
        return Math.max(50, Math.min(250, p.getInt("rateScale", 100))) / 100.0;
    }

    static int sampleRate(SharedPreferences p) {
        int hz = p.getInt("sampleRate", 22050);
        for (int r : SAMPLE_RATES) if (r == hz) return hz;
        return 22050;
    }

    static boolean wideband(SharedPreferences p) {
        return p.getBoolean("wideband", true);
    }

    static boolean abbreviations(SharedPreferences p) {
        return p.getBoolean("abbreviations", false);
    }

    static boolean readYears(SharedPreferences p) {
        return p.getBoolean("readYears", true);
    }

    static boolean builtinDictionary(SharedPreferences p) {
        return p.getBoolean("builtinDictionary", true);
    }

    static boolean developerLogging(SharedPreferences p) {
        return p.getBoolean(DevLog.KEY, false);
    }

    // ---- Rate: Android's speed percent (100 = normal) to Clarus's rate parameter ----
    // The same curve as the Apple side (SpeechRate.swift), itself from ReLoq-Apple:
    // VoiceOver's slider maps 0..100% to the lower half and 100..400% to the upper half,
    // the slider becomes a speed factor 3^(r/10) (r in -10..18), and the factor scales
    // Clarus's natural 176 words a minute, inverted through Clarus's own wpm curve.

    static double speedFactor(double percent) {
        double x = Math.max(0.0, Math.min(600.0, percent));
        double f = x <= 100.0 ? (x / 100.0) * 0.5 : 0.5 + ((x - 100.0) / 300.0) * 0.5;
        f = Math.min(1.0, Math.max(0.0, f));
        double r = f <= 0.5 ? -10.0 * (1.0 - f / 0.5) : 18.0 * ((f - 0.5) / 0.5);
        return Math.pow(3.0, r / 10.0);
    }

    static int clarusRate(double percent, double scale) {
        double wpm = 175.55 * speedFactor(percent) * scale;
        if (wpm < 70.0) wpm = 70.0;
        if (wpm > 1297.0) wpm = 1297.0;
        int best = 50;
        double bestDiff = Double.MAX_VALUE;
        for (int v = 0; v <= 250; v++) {
            double w = (14.0 * v * v + 1406.0 * v + 70250.0) / 1000.0;
            double d = Math.abs(w - wpm);
            if (d < bestDiff) { bestDiff = d; best = v; }
        }
        return best;
    }

    /** Android pitch (in Hz, 100 = normal) relative to the voice's own pitch parameter. */
    static int pitchParam(int voicePitch, int pitchHz) {
        double ratio = pitchHz / 100.0;
        if (ratio < 0.25) ratio = 0.25;
        if (ratio > 4.0) ratio = 4.0;
        // Clarus pitch 0..100 spans about 40..422 Hz (a ratio of 10.55).
        int off = (int) Math.round(100.0 * Math.log(ratio) / Math.log(422.0 / 40.0));
        int p = voicePitch + off;
        return Math.max(0, Math.min(100, p));
    }
}
