package com.clarus.tts;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** The engine's voices (15 languages x 8) and language-tag matching for Android's ISO codes. */
final class Voices {

    static final class Info {
        final String tag;      // "en-US"
        final String id;       // "adult-female-1"
        final String name;     // "Adult Female 1"
        final int gender;      // 0 male, 1 female
        final int age;         // 0 adult, 8 child, 75 elderly
        final int ownPitch;    // the voice's own pitch parameter (0..100)

        Info(String tag, String id, String name, int gender, int age, int ownPitch) {
            this.tag = tag;
            this.id = id;
            this.name = name;
            this.gender = gender;
            this.age = age;
            this.ownPitch = ownPitch;
        }

        /** The Android voice name: "en-US:adult-female-1". */
        String voiceName() {
            return tag + ":" + id;
        }

        String displayName() {
            return "Clarus " + name;
        }

        Locale locale() {
            String[] p = tag.split("-");
            if (p.length >= 2) return new Locale(p[0], p[1]);
            return new Locale(p[0]);
        }
    }

    private static List<Info> cache;

    static synchronized List<Info> all() {
        if (cache != null) return cache;
        List<Info> list = new ArrayList<>();
        String[] raw = NativeEngine.nativeVoices();
        if (raw != null) {
            for (String line : raw) {
                String[] f = line.split("\t");
                if (f.length < 6) continue;
                try {
                    list.add(new Info(f[0], f[1], f[2], Integer.parseInt(f[3]), Integer.parseInt(f[4]),
                            Integer.parseInt(f[5])));
                } catch (NumberFormatException ignored) {
                }
            }
        }
        cache = list;
        return list;
    }

    /** Finds the info for an Android voice name ("en-US:adult-female-1"), or null. */
    static Info find(String voiceName) {
        if (voiceName == null) return null;
        int c = voiceName.indexOf(':');
        if (c < 0) return null;
        String tag = voiceName.substring(0, c), id = voiceName.substring(c + 1);
        for (Info v : all()) {
            if (v.tag.equalsIgnoreCase(tag) && v.id.equalsIgnoreCase(id)) return v;
        }
        return null;
    }

    /** The languages present, each as its tag in our list order (first voice's tag). */
    static List<String> tags() {
        List<String> out = new ArrayList<>();
        for (Info v : all()) {
            if (!out.contains(v.tag)) out.add(v.tag);
        }
        return out;
    }

    static String voiceForTag(String tag) {
        for (Info v : all()) {
            if (v.tag.equalsIgnoreCase(tag)) return v.voiceName();
        }
        return all().isEmpty() ? null : all().get(0).voiceName();
    }

    /** "eng" (ISO 639-2 as Android passes it) or "en" -> "en". */
    static String primary2(String lang) {
        if (lang == null) return "";
        String l = lang.toLowerCase(Locale.ROOT);
        if (l.length() <= 2) return l;
        switch (l) {
            case "eng": return "en";
            case "deu": case "ger": return "de";
            case "spa": return "es";
            case "fra": case "fre": return "fr";
            case "ita": return "it";
            case "pol": return "pl";
            case "jpn": return "ja";
            case "fin": return "fi";
            case "por": return "pt";
            case "kor": return "ko";
            case "zho": case "chi": return "zh";
            default: return l.substring(0, 2);
        }
    }

    /** "USA" (ISO 3166-1 alpha-3 as Android passes it) or "US" -> "US". */
    static String country2(String country) {
        if (country == null) return "";
        String c = country.toUpperCase(Locale.ROOT);
        if (c.length() <= 2) return c;
        switch (c) {
            case "USA": return "US";
            case "GBR": return "GB";
            case "DEU": return "DE";
            case "ESP": return "ES";
            case "MEX": return "MX";
            case "FRA": return "FR";
            case "CAN": return "CA";
            case "ITA": return "IT";
            case "POL": return "PL";
            case "JPN": return "JP";
            case "FIN": return "FI";
            case "BRA": return "BR";
            case "KOR": return "KR";
            case "CHN": return "CN";
            case "TWN": return "TW";
            default: return c.substring(0, 2);
        }
    }

    /** The voice name for an Android (language, country, variant) triple, exact tag first. */
    static String forLocale(String lang, String country, String variant) {
        String l2 = primary2(lang), c2 = country2(country);
        List<String> tags = tags();
        if (!l2.isEmpty() && !c2.isEmpty()) {
            String want = l2 + "-" + c2;
            for (String t : tags) {
                if (t.equalsIgnoreCase(want)) return voiceForTag(t);
            }
        }
        if (!l2.isEmpty()) {
            for (String t : tags) {
                if (t.equalsIgnoreCase(l2) || t.toLowerCase(Locale.ROOT).startsWith(l2 + "-")) {
                    return voiceForTag(t);
                }
            }
        }
        return voiceForTag("en-US");
    }
}
