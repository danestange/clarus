package com.clarus.tts;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;
import java.util.TreeMap;

/**
 * Developer logging shared by the settings app, LogActivity and the TTS service.
 * Writes to device-protected storage so the service can log before the first unlock.
 * Off by default; while enabled it grows without a size limit until Clear is used.
 */
final class DevLog {
    static final String KEY = "developerLogging";
    static final String FILE_NAME = "clarus-developer.log";

    private static final Object LOCK = new Object();
    private static final SimpleDateFormat STAMP = new SimpleDateFormat(
            "yyyy-MM-dd'T'HH:mm:ss.SSS'Z'", Locale.US);

    static {
        STAMP.setTimeZone(TimeZone.getTimeZone("UTC"));
    }

    private DevLog() {}

    static boolean enabled(Context c) {
        return Settings.developerLogging(Settings.prefs(c));
    }

    static File file(Context c) {
        Context dc = c.createDeviceProtectedStorageContext();
        File dir = dc.getFilesDir();
        if (dir == null) dir = c.getFilesDir();
        return new File(dir, FILE_NAME);
    }

    /** Every setting that affects speech, flattened, for one log line. */
    static String settingsSummary(SharedPreferences p) {
        StringBuilder b = new StringBuilder();
        Map<String, ?> all = new TreeMap<>(p.getAll());
        for (Map.Entry<String, ?> e : all.entrySet()) {
            if (b.length() > 0) b.append(' ');
            b.append(e.getKey()).append('=').append(e.getValue());
        }
        return b.toString();
    }

    static synchronized void log(Context c, String tag, String message) {
        if (!enabled(c)) return;
        try {
            File f = file(c);
            File parent = f.getParentFile();
            if (parent != null) parent.mkdirs();
            String stamp;
            synchronized (LOCK) {
                stamp = STAMP.format(new Date());
            }
            String block = "===== " + stamp + " [" + tag + "] pid="
                    + android.os.Process.myPid() + " =====\n" + message + "\n";
            try (FileOutputStream out = new FileOutputStream(f, true)) {
                out.write(block.getBytes(StandardCharsets.UTF_8));
            }
        } catch (Exception ignored) {
            // Logging must never break speech or the UI.
        }
    }

    static String read(Context c) {
        File f = file(c);
        if (!f.isFile()) return "";
        try (FileInputStream in = new FileInputStream(f);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    static int byteCount(Context c) {
        File f = file(c);
        long len = f.isFile() ? f.length() : 0;
        return (int) Math.min(Integer.MAX_VALUE, len);
    }

    static synchronized void clear(Context c) {
        File f = file(c);
        if (f.exists()) f.delete();
    }
}
