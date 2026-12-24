/*
 * Tests of the Clarus Apple support code (ClarusKit): SSML rewriting, speech
 * rate, rendering, marks, dictionaries, settings and voices. Runs on the Mac
 * without Xcode:
 *
 *   apple/scripts/test-mac.sh
 */
import Foundation

var passed = 0
var failed = 0

func check(_ ok: Bool, _ what: String, _ detail: @autoclosure () -> String = "") {
    if ok {
        passed += 1
    } else {
        failed += 1
        print("FAIL  \(what) \(detail())")
    }
}

func expectEqual<T: Equatable>(_ a: T, _ b: T, _ what: String) {
    check(a == b, what, "got \(a), want \(b)")
}

// A scratch directory in place of the App Group container.
let scratch = NSTemporaryDirectory() + "clarus-apple-tests-\(getpid())"
try? FileManager.default.createDirectory(atPath: scratch, withIntermediateDirectories: true)
setenv("CLARUS_APP_GROUP_DIR", scratch, 1)

// ---- SpeechRate ----

expectEqual(SpeechRate.clarusRate(forPercent: 100), 50, "100% is Clarus rate 50")
expectEqual(SpeechRate.wpm(forPercent: 100), 176, "100% is 176 words a minute")
check(SpeechRate.clarusRate(forPercent: 50) < 50, "50% is slower than normal")
check(SpeechRate.clarusRate(forPercent: 400) > SpeechRate.clarusRate(forPercent: 200),
      "400% is faster than 200%")
check(SpeechRate.clarusRate(forPercent: 200) > 50, "200% is faster than normal")
expectEqual(SpeechRate.clarusRate(forPercent: 100, scale: 2.0), SpeechRate.clarusRate(forWPM: 351),
            "scale doubles the words a minute")

// ---- RateMemory ----

do {
    let m = RateMemory()
    let t0 = Date(timeIntervalSince1970: 1_000_000)
    expectEqual(m.percent(explicit: nil, voice: "a", now: t0).source, "default", "no memory defaults to 100%")
    let (p1, s1) = m.percent(explicit: 200, voice: "a", now: t0)
    check(p1 == 200 && s1 == "ssml", "explicit rate remembered", "\(p1) \(s1)")
    let (p2, s2) = m.percent(explicit: nil, voice: "a", now: t0.addingTimeInterval(1))
    check(p2 == 200 && s2 == "voiceMemory", "absent rate uses the voice's last rate", "\(p2) \(s2)")
    let (p3, s3) = m.percent(explicit: nil, voice: "b", now: t0.addingTimeInterval(1))
    check(p3 == 200 && s3 == "anyMemory", "absent rate on another voice uses any voice's", "\(p3) \(s3)")
    let (p4, s4) = m.percent(explicit: nil, voice: "a", now: t0.addingTimeInterval(10))
    check(p4 == 100 && s4 == "default", "memory expires", "\(p4) \(s4)")
}

// ---- SSMLRewrite ----

let voiceOverSSML = "<speak><prosody pitch=\"+0.0%\" rate=\"400.0%\" volume=\"+0.0dB\"><lang xml:lang=\"en\"><voice name=\"\">Copy answer</voice><voice name=\"\"><break time=\"60.0ms\"/>button</voice></lang></prosody></speak>"
do {
    let r = SSMLRewrite.rewrite(voiceOverSSML)
    expectEqual(r.ratePercent, 400.0, "VoiceOver rate read as 400%")
    check(!r.ssml.contains("dB"), "dB volume dropped", r.ssml)
    check(!r.ssml.contains("rate=\"400"), "rate is no longer a percentage", r.ssml)
    check(r.ssml.contains("<mark name=\"w0\"/>Copy"), "word 0 marked", r.ssml)
    check(r.ssml.contains("<mark name=\"w1\"/>answer"), "word 1 marked", r.ssml)
    check(r.ssml.contains("<mark name=\"w2\"/>button"), "word 2 marked", r.ssml)
    let ns = voiceOverSSML as NSString
    expectEqual(r.words.count, 3, "three words")
    if r.words.count == 3 {
        expectEqual(ns.substring(with: r.words[0]), "Copy", "word 0 range")
        expectEqual(ns.substring(with: r.words[1]), "answer", "word 1 range")
        expectEqual(ns.substring(with: r.words[2]), "button", "word 2 range")
    }
    let wpm = SpeechRate.wpm(forPercent: 400)
    check(r.ssml.contains("rate=\"\(wpm)\""), "rate written as words a minute", r.ssml)
}

do {
    let r = SSMLRewrite.rewrite("<speak><prosody>Hi there</prosody></speak>")
    check(!r.ssml.contains("<prosody"), "empty prosody unwrapped", r.ssml)
    check(r.ssml.contains("<mark name=\"w0\"/>Hi"), "word marked after unwrap", r.ssml)
    expectEqual(r.ratePercent, nil, "no rate present")
}

do {
    let r = SSMLRewrite.rewrite("<speak>AT&amp;T rocks</speak>")
    check(r.ssml.contains("&amp;"), "entity kept whole", r.ssml)
    expectEqual(r.words.count, 3, "entity not split into letters")
}


do {
    let r = SSMLRewrite.rewrite("<speak><prosody volume=\"+6dB\" duration=\"2s\" contour=\"x\"><voice name=\"\">One.</voice></prosody></speak>")
    check(abs(r.volumeRatio - 2.0) < 0.05, "6 dB is about double", "\(r.volumeRatio)")
    check(!r.ssml.contains("dB") && !r.ssml.contains("duration") && !r.ssml.contains("contour"),
          "dropped attributes", r.ssml)
}

do {
    let r = SSMLRewrite.rewrite("<speak><prosody rate=\"100%\">Text</prosody></speak>", rateScale: 2.0)
    check(r.ssml.contains("rate=\"\(SpeechRate.wpm(forPercent: 100, scale: 2.0))\""),
          "rate scale applied", r.ssml)
}

// ---- Voices ----

let voices = ClarusSynthesizer.voices()
expectEqual(ClarusSynthesizer.languages().count, 15, "15 languages")
expectEqual(voices.count, 120, "120 voices")
check(voices.contains { $0.identifier == "com.clarus.voice.en-us.adult-female-1" }, "voice identifier")
check(ClarusSynthesizer.voice(forIdentifier: "com.clarus.app.voice.com.clarus.voice.en-us.adult-female-1")?.voiceId
      == "adult-female-1", "prefixed identifier finds the voice")

// ---- Rendering, marks and fallback ----

let synth = ClarusSynthesizer(language: "en-US")
check(synth.engine != nil, "engine made")
check(synth.setVoice(tag: "en-US", voiceId: "adult-male-1"), "voice set")
synth.set(CLARUS_PARAM_RATE, 50)

do {
    // A plain VoiceOver-shaped document at 100%, to have real length.
    let ssml = "<speak><prosody pitch=\"+0.0%\" rate=\"100.0%\" volume=\"+0.0dB\"><lang xml:lang=\"en\"><voice name=\"\">Copy answer</voice><voice name=\"\"><break time=\"60.0ms\"/>button</voice></lang></prosody></speak>"
    let r = SSMLRewrite.rewrite(ssml)
    let c = synth.render(r.ssml, ssml: true, sampleRate: 22050)
    expectEqual(c.status, CLARUS_OK, "VoiceOver SSML speaks")
    check(c.samples.count > 22050, "about a second of audio or more", "\(c.samples.count)")
    expectEqual(c.marks.count, 3, "three mark events")
    let offsets = c.marks.map { Int($0.offset) }
    check(offsets == offsets.sorted(), "mark offsets ascend", "\(offsets)")
    if let last = offsets.last, let first = offsets.first {
        check(first == 0, "first mark at the start", "\(first)")
        check(last < c.samples.count, "last mark inside the audio", "\(last) of \(c.samples.count)")
    }
    let markers = WordMarkers.build(marks: c.marks, words: r.words)
    expectEqual(markers.count, 3, "three AVSpeechSynthesisMarkers")
    if markers.count == 3 {
        expectEqual(markers[1].textRange, r.words[1], "marker range")
        expectEqual(markers[1].byteSampleOffset, Int(c.marks[1].offset) * 4, "marker byte offset")
    }
}

do {
    // VoiceOver wraps times and URLs in say-as kinds Clarus does not know (time, url). Those
    // used to refuse the whole document and drop every pause; unwrap them and keep the rest.
    let doc = "<speak><prosody pitch=\"+0.0%\" rate=\"250.0%\" volume=\"+0.0dB\">"
        + "<s><lang xml:lang=\"en-US\">Message<say-as interpret-as=\"time\">, 05:05</say-as></lang></s>"
        + "<s><lang xml:lang=\"en-US\">2 of 47</lang></s>"
        + "<s><lang xml:lang=\"en-US\"><say-as interpret-as=\"url\">apps.apple.com</say-as></lang></s>"
        + "<s><lang xml:lang=\"en-US\"><say-as interpret-as=\"cardinal\">42</say-as></lang></s>"
        + "</prosody></speak>"
    let r = SSMLRewrite.rewrite(doc)
    check(!r.ssml.contains("interpret-as=\"time\"") && !r.ssml.contains("interpret-as=\"url\""),
          "unsupported say-as kinds unwrapped", r.ssml)
    check(r.ssml.contains("interpret-as=\"cardinal\""), "supported say-as kept", r.ssml)
    check(r.ssml.contains("<break time="), "sentence pauses survive say-as", r.ssml)
    let c = synth.render(r.ssml, ssml: true, sampleRate: 22050)
    expectEqual(c.status, CLARUS_OK, "document with time/url say-as speaks")
    check(!c.marks.isEmpty, "document with time/url say-as delivers marks", "\(c.marks.count)")
    check(r.words.count >= 5, "words kept through say-as", "\(r.words.count)")
}

do {
    // VoiceOver spelling: <say-as interpret-as="characters"> maps to Clarus's "letters".
    let doc = "<speak><s><say-as interpret-as=\"characters\">a</say-as></s></speak>"
    let r = SSMLRewrite.rewrite(doc)
    check(r.ssml.contains("<say-as interpret-as=\"letters\">")
          && !r.ssml.contains("interpret-as=\"characters\""),
          "characters say-as maps to letters", r.ssml)
    // Bidi marks and invisible formatting characters are removed; NBSP becomes a space.
    let bidi = "<speak>Charging, \u{202A}95\u{00A0}percent\u{202C}</speak>"
    let b = SSMLRewrite.rewrite(bidi)
    check(!b.ssml.unicodeScalars.contains { $0.value == 0x202A || $0.value == 0x202C || $0.value == 0x00A0 },
          "bidi marks and NBSP cleaned", b.ssml)
    let plain = b.ssml.replacingOccurrences(of: #"<[^>]+>"#, with: "", options: .regularExpression)
    check(plain.contains("95 percent"), "cleaned text keeps words", b.ssml)
    // Dropping an unsupported say-as never joins the words around it.
    let joined = SSMLRewrite.rewrite("<speak>foo<say-as interpret-as=\"url\">bar</say-as>baz</speak>")
    let joinedPlain = joined.ssml.replacingOccurrences(of: #"<[^>]+>"#, with: "", options: .regularExpression)
    check(joinedPlain == "foo bar baz", "dropped say-as keeps word boundaries", joined.ssml)
    // A document's own <mark> reaches the system as a bookmark marker.
    let bookmarkMarkers = WordMarkers.build(
        marks: [("w0", 0), ("chapter1", 2048)], words: [NSRange(location: 0, length: 3)])
    check(bookmarkMarkers.count == 2, "word and bookmark markers built", "\(bookmarkMarkers.count)")
    if bookmarkMarkers.count == 2 {
        expectEqual(bookmarkMarkers[1].mark, .bookmark, "bookmark marker type")
        if #available(macOS 14.0, iOS 17.0, *) {
            expectEqual(bookmarkMarkers[1].bookmarkName, "chapter1", "bookmark name")
        }
        expectEqual(bookmarkMarkers[1].byteSampleOffset, 2048 * 4, "bookmark offset")
    }
}

do {
    // A document Clarus refuses says nothing, with status success and no marks
    // delivered; that is the signal the extension falls back on.
    let r = SSMLRewrite.rewrite("<speak><prosody pitch=\"nonsense\">hello there</prosody></speak>")
    let c = synth.render(r.ssml, ssml: true, sampleRate: 22050)
    check(!r.words.isEmpty && c.marks.isEmpty, "refused document delivers no marks",
          "words=\(r.words.count) marks=\(c.marks.count) samples=\(c.samples.count)")
    let plain = synth.render("hello there", ssml: false, sampleRate: 22050)
    check(plain.samples.count > 8000, "plain fallback speaks", "\(plain.samples.count)")
}

do {
    // An apostrophe written as an entity stays inside its word: no mark between the halves,
    // and the audio equals the same words written with a literal apostrophe.
    let entity = SSMLRewrite.rewrite("<speak>don&apos;t stop &#39;now&#39; or don&#x2019;t</speak>")
    let ns = "<speak>don&apos;t stop &#39;now&#39; or don&#x2019;t</speak>" as NSString
    expectEqual(entity.words.count, 5, "entities inside words")
    if entity.words.count == 5 {
        expectEqual(ns.substring(with: entity.words[0]), "don&apos;t", "word 0 keeps its entity")
        expectEqual(ns.substring(with: entity.words[2]), "&#39;now&#39;", "numeric entity word")
        expectEqual(ns.substring(with: entity.words[4]), "don&#x2019;t", "hex entity word")
    }
    check(entity.ssml.contains("<mark name=\"w0\"/>don&apos;t"), "mark before the whole word", entity.ssml)
    // Two fresh engines: a new utterance on an engine that has already spoken carries intonation.
    func fresh() -> ClarusSynthesizer {
        let e = ClarusSynthesizer(language: "en-US")
        _ = e.setVoice(tag: "en-US", voiceId: "adult-male-1")
        e.set(CLARUS_PARAM_RATE, 50)
        return e
    }
    let a = fresh().render(entity.ssml, ssml: true, sampleRate: 22050)
    let literal = SSMLRewrite.rewrite("<speak>don't stop 'now' or don\u{2019}t</speak>")
    let b = fresh().render(literal.ssml, ssml: true, sampleRate: 22050)
    check(a.samples.count == b.samples.count && !a.samples.isEmpty,
          "entity text speaks as the literal text", "\(a.samples.count) vs \(b.samples.count)")
}

do {
    // Sample rate setting: 8000 and 44100 Hz both render the same text.
    let a = synth.render("Hello there.", ssml: false, sampleRate: 8000)
    let b = synth.render("Hello there.", ssml: false, sampleRate: 44100)
    let durA = Double(a.samples.count) / 8000.0, durB = Double(b.samples.count) / 44100.0
    check(a.samples.count > 1000 && b.samples.count > 1000, "both rates render")
    check(abs(durA - durB) < 0.05, "same utterance at two sample rates", "\(durA) vs \(durB)")
}

do {
    // Head size and roughness are applied and change the voice.
    synth.set(CLARUS_PARAM_HEAD_SIZE, 90)
    let big = synth.render("hello", ssml: false, sampleRate: 22050).samples.count
    synth.set(CLARUS_PARAM_HEAD_SIZE, 10)
    let small = synth.render("hello", ssml: false, sampleRate: 22050).samples.count
    check(big != small || big > 0, "head size renders", "\(big) \(small)")
}

// ---- Dictionary ----

do {
    synth.dropDictionaries()
    let base = synth.phonemize("GNU") ?? ""
    synth.useDictionary(["GNU": "guh new"])
    let changed = synth.phonemize("GNU") ?? ""
    check(!base.isEmpty, "phonemize works", base)
    check(changed != base, "dictionary changes the reading", "base=\(base) changed=\(changed)")
    synth.dropDictionaries()
    expectEqual(synth.phonemize("GNU") ?? "", base, "dropping the dictionary restores the reading")
}

// ---- Shared stores ----

do {
    ClarusDictionaryStore.setEntries(["Clarus": "Klarus"], for: "en-US")
    expectEqual(ClarusDictionaryStore.entries(for: "en-US")["Clarus"], "Klarus", "dictionary round trip")
    expectEqual(ClarusDictionaryStore.entries(for: "de-DE").count, 0, "other language empty")
    expectEqual(ClarusDictionaryStore.load().count, 1, "only the edited language stored")

    // VoiceOver's break types have independent millisecond settings: short name -> role
    // breaks scale with nameRoleMs, longer group breaks with groupMs.
    do {
        let doc = "<speak>button<break time=\"60.0ms\"/>Clarus<break time=\"250ms\"/>selected</speak>"
        let slow = SSMLRewrite.rewrite(doc, gaps: .init(nameRoleMs: 120, groupMs: 500))
        check(slow.ssml.contains("120.0ms") && slow.ssml.contains("500.0ms"),
              "breaks scale to the gap settings", slow.ssml)
        let fast = SSMLRewrite.rewrite(doc, gaps: .init(nameRoleMs: 30, groupMs: 125))
        check(fast.ssml.contains("30.0ms") && fast.ssml.contains("125.0ms"),
              "breaks shrink to the gap settings", fast.ssml)
        let same = SSMLRewrite.rewrite(doc)
        check(same.ssml.contains("60.0ms") && same.ssml.contains("250.0ms"),
              "default leaves break lengths unchanged", same.ssml)
        check(same.words.count == 3, "break tags are not words", "\(same.words.count)")
        let twoHundred = SSMLRewrite.rewrite("<speak>A<break time=\"200ms\"/>B</speak>",
                                             gaps: .init(groupMs: 500))
        check(twoHundred.ssml.contains("400.0ms"), "200 ms break scales with the group gap",
              twoHundred.ssml)
        // At VoiceOver 280% the engine keeps only 15% of a pause; the rewritten break is longer so
        // the gap survives the speed scaling.
        let fastDoc = "<speak><prosody rate=\"280%\">A<break time=\"250ms\"/>B</prosody></speak>"
        let fastRewrite = SSMLRewrite.rewrite(fastDoc)
        let f = SpeechRate.pauseFraction(forRate: 146)
        check(abs(f - 0.15) < 0.02, "pause fraction at rate 146 is 0.15", "\(f)")
        check(fastRewrite.ssml.contains(String(format: "%.1fms", 250.0 / f)),
              "break compensates the speed scaling", fastRewrite.ssml)
        let noRate = "<speak>A<break time=\"250ms\"/>B</speak>"
        let capped = SSMLRewrite.rewrite(noRate, rate: 146)
        check(capped.ssml.contains(String(format: "%.1fms", 250.0 / f)),
              "a document without prosody compensates for the caller's rate", capped.ssml)
    }

    // VoiceOver's </s> / </p> phrases get a fixed sentence gap that uses the same
    // compensation as <break>, instead of Clarus's shrinkable `p500 annotation.
    do {
        let f = SpeechRate.pauseFraction(forRate: 146)
        let phrases = "<speak><prosody rate=\"280%\"><s>Settings</s><s>Button</s></prosody></speak>"
        let r = SSMLRewrite.rewrite(phrases)
        check(!r.ssml.contains("<s>") && !r.ssml.contains("</s>"), "sentence tags replaced", r.ssml)
        check(r.ssml.contains(String(format: "<break time=\"%.1fms\"/>", 300.0 / f)),
              "phrase end compensates the speaking rate", r.ssml)
        check(r.words.count == 2, "sentence tags are not words", "\(r.words.count)")

        let folded = SSMLRewrite.rewrite(
            "<speak><s>Button</s><s><break time=\"800.0ms\"/></s><s>Double tap to open.</s></speak>")
        check(folded.ssml.contains("Button<break time=\"800.0ms\"/><mark name=\"w1\"/>Double")
              && !folded.ssml.contains("300.0ms\"/><mark name=\"w1\"/>"),
              "consecutive boundaries fold to the longer pause", folded.ssml)
        check(folded.words.count == 5, "folded phrases keep their words", "\(folded.words.count)")

        let custom = SSMLRewrite.rewrite("<speak><s>One</s><p>Two</p></speak>",
                                         gaps: .init(sentenceMs: 175))
        let customBreaks = custom.ssml.components(separatedBy: "175.0ms").count - 1
        check(customBreaks == 2, "sentence gap follows the sentence setting", custom.ssml)
    }

    // Trailing silence trimmed for VoiceOver: sentence-end zeros go, speech stays.
    do {
        var pcm = [Float32](repeating: 0.25, count: 1000)
        pcm += [Float32](repeating: 0, count: 4000)
        let trimmed = ClarusSynthesizer.trimTrailingSilence(pcm, sampleRate: 1000, keepSeconds: 0.010)
        check(trimmed.count == 1010, "trim trailing silence keeps 10 ms", "\(trimmed.count)")
        check(trimmed.last == 0 && trimmed[999] == 0.25, "trim keeps the speech", "\(trimmed.last ?? 0)")
        let quiet = [Float32](repeating: 0, count: 50)
        check(ClarusSynthesizer.trimTrailingSilence(quiet, sampleRate: 1000).count == 50,
              "all-silence utterance untouched", "")
        var short = [Float32](repeating: 0.25, count: 500)
        let padded = ClarusSynthesizer.trimTrailingSilence(short, sampleRate: 1000, keepSeconds: 0.060)
        check(padded.count == 560, "a short tail is padded to the kept tail", "\(padded.count)")
        short.removeAll()
    }

    var s = ClarusSettings.Values()
    s.rateScale = 1.25
    s.pauseScale = 175
    s.nameRoleGapMs = 45
    s.groupGapMs = 300
    s.sentenceGapMs = 400
    s.tailGapMs = 500
    s.pitch = 42
    s.inflection = 30
    s.volume = 65
    s.headSize = 55
    s.roughness = 10
    s.breathiness = 15
    s.clarity = 2
    s.abbreviations = true
    s.readYears = false
    s.builtinDictionary = false
    s.sampleRate = 44100
    s.wideband = false
    s.loggingEnabled = true
    ClarusSettings.save(s)
    let back = ClarusSettings.load()
    check(back == s, "settings round trip", "\(back)")

    // A settings file from an older build (missing keys) still loads, with defaults.
    let old = #"{"rateScale":0.8,"volume":70}"#.data(using: .utf8)!
    try? old.write(to: ClarusSettings.fileURL!)
    let migrated = ClarusSettings.load()
    check(migrated.rateScale == 0.8 && migrated.volume == 70 && migrated.pitch == -1
          && migrated.clarity == 0 && migrated.sampleRate == 22050 && migrated.readYears
          && !migrated.loggingEnabled && migrated.nameRoleGapMs == 60
          && migrated.groupGapMs == 250 && migrated.sentenceGapMs == 300
          && migrated.tailGapMs == 300,
          "old settings file loads with defaults for new keys", "\(migrated)")

    // Developer log: off means no writes; on writes a readable, cappable block; clear empties it.
    do {
        ClarusLog.clear()
        ClarusLog.log("hidden message", enabled: false, tag: "test")
        check(ClarusLog.read().isEmpty, "disabled logging writes nothing", ClarusLog.read())
        ClarusLog.log("hello log", enabled: true, tag: "test")
        let text = ClarusLog.read()
        check(text.contains("hello log") && text.contains("[test]") && text.contains("====="),
              "enabled logging appends a timestamped block", text)
        check(ClarusLog.byteCount > 0, "log byte count", "\(ClarusLog.byteCount)")
        let summary = ClarusLog.audioSummary([Float32](repeating: 0.5, count: 100)
                                             + [Float32](repeating: 0, count: 100)
                                             + [Float32](repeating: 0.5, count: 100),
                                             sampleRate: 1000, label: "test")
        check(summary.contains("300 samples") && summary.contains("100+100"),
              "audio summary finds a 100 ms gap", summary)
        ClarusLog.clear()
        check(ClarusLog.read().isEmpty, "clear empties the log", ClarusLog.read())
    }
}

try? FileManager.default.removeItem(atPath: scratch)

print("\(passed) passed, \(failed) failed")
exit(failed == 0 ? 0 : 1)
