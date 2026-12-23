package com.clarus.tts;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The user pronunciation dictionary: lines "language<TAB>word<TAB>what to say" in a file in the
 * device-protected files directory. The value is other words or a pronunciation in Clarus's
 * notation (e.g. `[.1klE.0r@s]) — what Clarus reads in place of the word.
 */
final class DictionaryStore {

    private DictionaryStore() {}

    private static File file(Context c) {
        return new File(c.createDeviceProtectedStorageContext().getFilesDir(), "dictionary.txt");
    }

    /** language tag -> (word -> value), in insertion order. */
    static Map<String, LinkedHashMap<String, String>> load(Context c) {
        Map<String, LinkedHashMap<String, String>> out = new LinkedHashMap<>();
        File f = file(c);
        if (!f.isFile()) return out;
        try (BufferedReader r = new BufferedReader(
                new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                String[] p = line.split("\t", 3);
                if (p.length != 3 || p[0].isEmpty() || p[1].isEmpty() || p[2].isEmpty()) continue;
                LinkedHashMap<String, String> m = out.get(p[0]);
                if (m == null) {
                    m = new LinkedHashMap<>();
                    out.put(p[0], m);
                }
                m.put(p[1], p[2]);
            }
        } catch (Exception ignored) {
        }
        return out;
    }

    static void save(Context c, Map<String, LinkedHashMap<String, String>> all) {
        try (OutputStreamWriter w = new OutputStreamWriter(new FileOutputStream(file(c)),
                StandardCharsets.UTF_8)) {
            for (Map.Entry<String, LinkedHashMap<String, String>> e : all.entrySet()) {
                for (Map.Entry<String, String> kv : e.getValue().entrySet()) {
                    w.write(e.getKey());
                    w.write('\t');
                    w.write(kv.getKey());
                    w.write('\t');
                    w.write(kv.getValue());
                    w.write('\n');
                }
            }
        } catch (Exception ignored) {
        }
    }

    /** The entries of one language as "word<TAB>value" lines, or "" when none. */
    static String entriesFor(Context c, String tag) {
        LinkedHashMap<String, String> m = load(c).get(tag);
        if (m == null || m.isEmpty()) return "";
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> kv : m.entrySet()) {
            sb.append(kv.getKey()).append('\t').append(kv.getValue()).append('\n');
        }
        return sb.toString();
    }

    static LinkedHashMap<String, String> forLanguage(Context c, String tag) {
        LinkedHashMap<String, String> m = load(c).get(tag);
        return m != null ? m : new LinkedHashMap<>();
    }

    static void put(Context c, String tag, String word, String value) {
        Map<String, LinkedHashMap<String, String>> all = load(c);
        LinkedHashMap<String, String> m = all.get(tag);
        if (m == null) {
            m = new LinkedHashMap<>();
            all.put(tag, m);
        }
        m.put(word, value);
        save(c, all);
    }

    static void remove(Context c, String tag, String word) {
        Map<String, LinkedHashMap<String, String>> all = load(c);
        LinkedHashMap<String, String> m = all.get(tag);
        if (m != null) {
            m.remove(word);
            if (m.isEmpty()) all.remove(tag);
            save(c, all);
        }
    }
}
