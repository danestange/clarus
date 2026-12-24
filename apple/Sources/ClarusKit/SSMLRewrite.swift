/*
 * SSMLRewrite.swift -- VoiceOver's SSML, made into the SSML Clarus speaks, plus
 * the word ranges that Clarus's mark events are reported for.
 *
 * A VoiceOver utterance looks like:
 *
 *   <speak><prosody pitch="+0.0%" rate="400.0%" volume="+0.0dB">
 *     <lang xml:lang="en"><voice name="">Copy answer</voice>
 *       <voice name=""><break time="60.0ms"/>button</voice></lang></prosody></speak>
 *
 * Three things in what the system sends Clarus cannot take as they are:
 *
 *  - `rate="112.0%"`: Clarus's own SSML reads a plain number as words a minute,
 *    and an unsigned percentage as an increase. The percentage is VoiceOver's
 *    (see SpeechRate.swift) and is rewritten to words a minute, which Clarus
 *    applies inline and scoped to the element.
 *  - `volume="+0.0dB"`: Clarus's SSML volume takes 0..100, a percentage or a
 *    word, not dB; a document with it is refused (silence, not an error). It is
 *    dropped, and a nonzero dB becomes a linear volume ratio for the caller.
 *    `duration` and `contour` are refused the same way and are dropped too.
 *  - a <prosody> element with no attributes at all is refused; one that is
 *    left without attributes is unwrapped.
 *
 * Everything else VoiceOver sends (pitch="+0.0%", range, <lang xml:lang>,
 * <voice name="">, <break time="60.0ms"/>, <emphasis>) Clarus handles itself
 * and is passed through untouched.
 *
 * For word tracking (AVSpeechSynthesisMarker, for Braille and the VoiceOver
 * cursor) a <mark name="wN"/> is put before every word of the text, N counting
 * from 0. The marks give sample-exact offsets from Clarus, and `words[N]` is
 * that word's range in the ORIGINAL SSML string, which is what the system
 * expects a marker's text range to be.
 */
import Foundation

public enum SSMLRewrite {

    public struct Result {
        /// The document to give Clarus, with word marks inserted.
        public let ssml: String
        /// The first rate found, as VoiceOver's percentage (100 is normal), or nil.
        public let ratePercent: Double?
        /// Linear volume multiplier from a dB volume attribute: 1 when none.
        public let volumeRatio: Double
        /// Each word's UTF-16 range in the ORIGINAL document, indexed by its mark number.
        public let words: [NSRange]
    }

    /// Independent VoiceOver gap lengths in milliseconds. The original VoiceOver break values
    /// are scaled proportionally to these: a 60 ms name -> role break becomes `nameRoleMs`
    /// (and any break up to 100 ms scales with it), a 250 ms group break becomes `groupMs`
    /// (200 ms scales with it), and a `</s>` / `</p>` phrase end becomes `sentenceMs`.
    /// breakCompensation below cancels the engine's speed scaling of those pauses so the gap
    /// stays the same at every speaking rate.
    public struct GapSettings: Equatable {
        public var nameRoleMs: Double = 60
        public var groupMs: Double = 250
        public var sentenceMs: Double = 300
        public init(nameRoleMs: Double = 60, groupMs: Double = 250, sentenceMs: Double = 300) {
            self.nameRoleMs = nameRoleMs
            self.groupMs = groupMs
            self.sentenceMs = sentenceMs
        }
    }

    /// `gaps` sets the VoiceOver break and phrase-end lengths; `rate` is the Clarus rate
    /// parameter the caller will speak at when the document carries no `<prosody rate>`;
    /// without it a document with no rate would keep the engine's speed shrinking of its breaks
    /// (the iOS VoiceOver case). A `<prosody rate>` in the document wins.
    public static func rewrite(_ original: String, rateScale: Double = 1.0,
                               gaps: GapSettings = GapSettings(), rate: Int32? = nil) -> Result {
        let units = Array(original.utf16)
        let n = units.count
        var out: [UInt16] = []
        out.reserveCapacity(n + n / 8)
        var stack: [Bool] = []            // per open <prosody>: true if its tag was dropped
        var sayAsStack: [Bool] = []       // per open <say-as>: true if its tag was dropped
        var ratePercent: Double?
        var volumeRatio = 1.0
        var words: [NSRange] = []
        // Multiplies break times to undo the engine's speed scaling of pauses, which otherwise
        // shrinks VoiceOver's 60/250 ms gaps to a few milliseconds at fast speaking rates.
        var breakCompensation = rate.map { 1.0 / SpeechRate.pauseFraction(forRate: $0) } ?? 1.0
        // A pending pause is emitted as a <break> before the next text or closing tag. Consecutive
        // boundaries with no text between them (VoiceOver sends `</s><s><break time="800ms"/></s>`)
        // fold into one gap, the longer pause winning, as TGSpeechBox does.
        var pendingPause: Double? = nil

        func emit(_ s: String) { out.append(contentsOf: s.utf16) }
        func emitUnits(_ range: Range<Int>) { out.append(contentsOf: units[range]) }
        func addPause(_ ms: Double) {
            if let old = pendingPause { pendingPause = max(old, ms) }
            else { pendingPause = ms }
        }
        func flushPause() {
            guard let ms = pendingPause else { return }
            pendingPause = nil
            emit(String(format: "<break time=\"%.1fms\"/>", ms * breakCompensation))
        }
        // Emits units with invisible formatting characters removed and NBSP as a space,
        // while keeping entities such as &apos; in their original spelling.
        func emitSanitizedUnits(_ range: Range<Int>) {
            var p = range.lowerBound
            while p < range.upperBound {
                if units[p] == 0x26 {   // '&': copy the entity or literal ampersand as written
                    let (_, len) = decodeChar(units, p, range.upperBound)
                    emitUnits(p..<(p + len))
                    p += len
                    continue
                }
                let (c, len) = decodeChar(units, p, range.upperBound)
                if let scalar = c, let replacement = Self.invisibleReplacement(scalar) {
                    emit(replacement)
                } else {
                    emitUnits(p..<(p + len))
                }
                p += len
            }
        }
        // When a tag is dropped, never join the words on either side of it.
        func ensureBoundary(nextAt index: Int) {
            let prev = String(decoding: out, as: UTF16.self).unicodeScalars.last
            let next = index < n ? decodeChar(units, index, n).0 : nil
            if isWordScalar(prev) && isWordScalar(next) { emit(" ") }
        }
        // A phrase closed with </s> or </p> gets the configured sentence gap.
        let sentencePauseMs = max(0.0, gaps.sentenceMs)
        func isSentenceTag(_ lower: String, closing: Bool) -> Bool {
            let prefix = closing ? "</" : "<"
            guard lower.hasPrefix(prefix) else { return false }
            let start = lower.index(lower.startIndex, offsetBy: prefix.count)
            let rest = lower[start...]
            for name in ["s", "p", "sentence", "paragraph"] {
                if rest.hasPrefix(name) {
                    let tail = rest.dropFirst(name.count)
                    if tail.isEmpty { return true }
                    let c = tail.first!
                    if c == ">" || c == "/" || c == " " || c == "\t" || c == "\n" || c == "\r" {
                        return true
                    }
                }
            }
            return false
        }

        var i = 0
        while i < n {
            if units[i] == 0x3C {     // '<'
                guard let gt = units[i...].firstIndex(of: 0x3E) else {
                    emitUnits(i..<n)
                    break
                }
                let tag = String(decoding: units[i...gt], as: UTF16.self)
                let lower = tag.lowercased()
                let end = gt + 1

                if lower.hasPrefix("</prosody") {
                    flushPause()
                    if let drop = stack.popLast(), drop {
                        // dropped together with its opening tag
                        ensureBoundary(nextAt: end)
                    } else {
                        emitUnits(i..<end)
                    }
                    i = end
                    continue
                }

                // VoiceOver's sentence tags: each phrase closes with a pause that Clarus's own
                // `</s>` annotation would shrink with the speaking rate. Drop the tags and add
                // the pause through the compensated <break> path instead.
                if isSentenceTag(lower, closing: false) {
                    i = end
                    continue
                }
                if isSentenceTag(lower, closing: true) {
                    addPause(sentencePauseMs)
                    i = end
                    continue
                }

                if lower.hasPrefix("</say-as") && isBoundary(after: 8, in: lower) {
                    let drop = sayAsStack.popLast() ?? false
                    flushPause()
                    if !drop {
                        emitUnits(i..<end)
                    } else {
                        ensureBoundary(nextAt: end)
                    }
                    i = end
                    continue
                }

                // Clarus refuses an unknown say-as kind outright (VoiceOver sends time and url,
                // which make the whole document invalid), and has no "characters" kind: map it to
                // "letters" so VoiceOver's spelling requests are spelled. Unwrap the rest, keeping
                // the text and surrounding SSML; pass the kinds Clarus understands.
                if lower.hasPrefix("<say-as") && isBoundary(after: 7, in: lower) {
                    let selfClosing = lower.hasSuffix("/>")
                    let dropLast = selfClosing ? 2 : 1
                    let innerStart = i + 7
                    let innerEnd = end - dropLast
                    let inner = innerEnd > innerStart
                        ? String(decoding: units[innerStart..<innerEnd], as: UTF16.self) : ""
                    let attrs = parseAttributes(inner)
                    let kind = attrs.first { $0.name.lowercased() == "interpret-as" }?
                        .value.lowercased() ?? ""
                    if kind == "characters" || kind == "character" || kind == "char" {
                        var mapped: [(name: String, value: String)] = []
                        for a in attrs {
                            if a.name.lowercased() == "interpret-as" {
                                mapped.append((a.name, "letters"))
                            } else {
                                mapped.append(a)
                            }
                        }
                        if !selfClosing { sayAsStack.append(false) }
                        emit("<say-as")
                        for a in mapped { emit(" \(a.name)=\"\(a.value)\"") }
                        emit(selfClosing ? "/>" : ">")
                        i = end
                        continue
                    }
                    let supported: Bool = {
                        switch kind {
                        case "letters", "digits", "vxml:digits", "cardinal", "vxml:number",
                             "ordinal", "number", "vxml:phone", "vxml:time", "date",
                             "vxml:boolean", "vxml:currency", "vxml:date":
                            return true
                        default:
                            return false
                        }
                    }()
                    if supported {
                        if !selfClosing { sayAsStack.append(false) }
                        emitUnits(i..<end)
                    } else if !selfClosing {
                        sayAsStack.append(true)
                        ensureBoundary(nextAt: end)
                    } else {
                        ensureBoundary(nextAt: end)
                    }
                    i = end
                    continue
                }

                // Any other closing tag closes its element: put a pending pause inside it.
                if lower.hasPrefix("</") {
                    flushPause()
                    emitUnits(i..<end)
                    i = end
                    continue
                }

                if lower.hasPrefix("<break") && isBoundary(after: 6, in: lower) {
                    let selfClosing = lower.hasSuffix("/>")
                    let dropLast = selfClosing ? 2 : 1
                    let innerStart = i + 6
                    let innerEnd = end - dropLast
                    let inner = innerEnd > innerStart
                        ? String(decoding: units[innerStart..<innerEnd], as: UTF16.self) : ""
                    var found = false
                    let attrs = parseAttributes(inner)
                    for a in attrs where a.name.lowercased() == "time" {
                        if let ms = milliseconds(a.value) {
                            // Short VoiceOver breaks (name -> role, 60 ms) scale to nameRoleMs;
                            // longer group breaks (250 ms, and the 200 ms ellipsis break) scale
                            // to groupMs. The original proportions are kept.
                            let target: Double
                            if ms <= 100.0 {
                                target = max(0.0, gaps.nameRoleMs) * (Double(ms) / 60.0)
                            } else {
                                target = max(0.0, gaps.groupMs) * (Double(ms) / 250.0)
                            }
                            addPause(target)
                            found = true
                        }
                    }
                    if !found {
                        // A break with no readable time= (strength= or nothing): keep as sent.
                        flushPause()
                        emitUnits(i..<end)
                    }
                    i = end
                    continue
                }

                if lower.hasPrefix("<prosody") && isBoundary(after: 8, in: lower) {
                    let selfClosing = lower.hasSuffix("/>")
                    let dropLast = selfClosing ? 2 : 1
                    let innerStart = i + 8
                    let innerEnd = end - dropLast
                    let inner = innerEnd > innerStart
                        ? String(decoding: units[innerStart..<innerEnd], as: UTF16.self) : ""
                    var attrs = parseAttributes(inner)
                    var kept: [(name: String, value: String)] = []
                    for a in attrs {
                        switch a.name.lowercased() {
                        case "rate":
                            if let p = ratePercentValue(a.value) {
                                if ratePercent == nil { ratePercent = p }
                                let wpm = SpeechRate.wpm(forPercent: p, scale: rateScale)
                                let r = SpeechRate.clarusRate(forWPM: Double(wpm))
                                breakCompensation = 1.0 / SpeechRate.pauseFraction(forRate: r)
                                kept.append(("rate", String(wpm)))
                            }
                            // an unreadable rate is dropped
                        case "volume" where a.value.lowercased().hasSuffix("db"):
                            if let db = decibels(a.value), db != 0 {
                                volumeRatio *= pow(10.0, db / 20.0)
                            }
                        case "duration", "contour":
                            break     // refused by Clarus
                        default:
                            kept.append(a)
                        }
                    }
                    attrs = kept
                    if attrs.isEmpty {
                        if !selfClosing {
                            stack.append(true)
                            ensureBoundary(nextAt: end)
                        }
                    } else {
                        if !selfClosing { stack.append(false) }
                        emit("<prosody")
                        for a in attrs { emit(" \(a.name)=\"\(a.value)\"") }
                        emit(selfClosing ? "/>" : ">")
                    }
                    i = end
                    continue
                }

                emitUnits(i..<end)
                i = end
                continue
            }

            // A text run, up to the next tag. Words are found on decoded characters, so an
            // entity inside a word ("don&apos;t", "&#39;tis", "don&#x2019;t") is part of the
            // word and no <mark> is put inside it; the entity itself stays in the text for
            // Clarus to decode.
            var k = i
            while k < n && units[k] != 0x3C { k += 1 }
            // White space between tags does not end a run of boundaries: VoiceOver's next
            // <break> or sentence tag folds into the pending pause.
            var onlySpace = true
            for q in i..<k {
                let u = units[q]
                if u != 0x20 && u != 0x09 && u != 0x0A && u != 0x0D { onlySpace = false; break }
            }
            if !onlySpace { flushPause() }
            var p = i
            while p < k {
                let (c, len) = decodeChar(units, p, k)
                if let scalar = c, let replacement = Self.invisibleReplacement(scalar) {
                    emit(replacement)
                    p += len
                    continue
                }
                if isWordScalar(c) {
                    let start = p
                    p += len
                    while p < k {
                        let (c2, l2) = decodeChar(units, p, k)
                        if let scalar = c2, Self.invisibleReplacement(scalar) == "" {
                            p += l2
                            continue
                        }
                        if isWordScalar(c2) { p += l2 } else { break }
                    }
                    words.append(NSRange(location: start, length: p - start))
                    emit("<mark name=\"w\(words.count - 1)\"/>")
                    emitSanitizedUnits(start..<p)
                    continue
                }
                emitUnits(p..<(p + len))
                p += len
            }
            i = k
        }

        flushPause()
        return Result(ssml: String(decoding: out, as: UTF16.self),
                      ratePercent: ratePercent,
                      volumeRatio: volumeRatio,
                      words: words)
    }

    // MARK: - Helpers

    static func isBoundary(after length: Int, in lower: String) -> Bool {
        let cs = Array(lower.utf16)
        if cs.count == length { return true }
        let c = cs[length]
        return c == 0x20 || c == 0x09 || c == 0x0A || c == 0x0D || c == 0x2F || c == 0x3E
    }

    /// One character at `p` of units[..<k]: an XML entity (named, decimal or hex) decoded to
    /// its scalar, or the unit (a surrogate pair as one scalar). Returns the scalar (nil when
    /// the value is not a valid scalar) and how many UTF-16 units it spans.
    static func decodeChar(_ units: [UInt16], _ p: Int, _ k: Int) -> (Unicode.Scalar?, Int) {
        let u = units[p]
        if u == 0x26 {                                  // '&'
            if p + 2 < k && units[p + 1] == 0x23 {      // numeric: &#NN; or &#xHH;
                var q = p + 2
                var hex = false
                if q < k && (units[q] == 0x78 || units[q] == 0x58) { hex = true; q += 1 }
                var value: UInt32 = 0
                var digits = 0
                while q < k && units[q] != 0x3B {
                    let c = units[q]
                    let d: UInt32
                    if c >= 0x30 && c <= 0x39 { d = UInt32(c - 0x30) }
                    else if hex && c >= 0x41 && c <= 0x46 { d = UInt32(c - 0x41 + 10) }
                    else if hex && c >= 0x61 && c <= 0x66 { d = UInt32(c - 0x61 + 10) }
                    else { return (Unicode.Scalar(0x26), 1) }
                    value = value * (hex ? 16 : 10) + d
                    if value > 0x10FFFF { return (Unicode.Scalar(0x26), 1) }
                    digits += 1
                    q += 1
                }
                if q < k && units[q] == 0x3B && digits > 0, let s = Unicode.Scalar(value) {
                    return (s, q - p + 1)
                }
                return (Unicode.Scalar(0x26), 1)
            }
            // named: &apos; &amp; &quot; ... (short, alphanumeric, ends with ';')
            var semi = p + 1
            while semi < k && semi - p <= 12 && units[semi] != 0x3B && units[semi] != 0x26 { semi += 1 }
            if semi < k && units[semi] == 0x3B {
                let name = String(decoding: units[(p + 1)..<semi], as: UTF16.self)
                let named: [String: Unicode.Scalar] = [
                    "apos": "'", "quot": "\"", "amp": "&", "lt": "<", "gt": ">",
                    "nbsp": "\u{00A0}", "rsquo": "\u{2019}", "lsquo": "\u{2018}",
                    "rdquo": "\u{201D}", "ldquo": "\u{201C}", "hellip": "\u{2026}",
                    "mdash": "\u{2014}", "ndash": "\u{2013}"
                ]
                if let s = named[name] { return (s, semi - p + 1) }
            }
            return (Unicode.Scalar(0x26), 1)
        }
        if u >= 0xD800 && u <= 0xDBFF && p + 1 < k {
            let lo = units[p + 1]
            if lo >= 0xDC00 && lo <= 0xDFFF {
                let cp = 0x10000 + ((UInt32(u - 0xD800) << 10) | UInt32(lo - 0xDC00))
                return (Unicode.Scalar(cp), 2)
            }
        }
        return (Unicode.Scalar(u), 1)
    }

    /// Characters that carry no sound but can corrupt the reading (bidi marks and isolates
    /// VoiceOver wraps values in, zero-width characters, soft hyphen, BOM): removed, except
    /// a non-breaking space, which becomes an ordinary space.
    static func invisibleReplacement(_ s: Unicode.Scalar) -> String? {
        switch s.value {
        case 0x00A0: return " "
        case 0x00AD, 0x200B, 0x200C, 0x200D, 0x200E, 0x200F,
             0x202A, 0x202B, 0x202C, 0x202D, 0x202E,
             0x2060, 0x2061, 0x2062, 0x2063, 0x2064,
             0x2066, 0x2067, 0x2068, 0x2069, 0xFEFF,
             0xFE0E, 0xFE0F:
            return ""
        default:
            return nil
        }
    }

    static func isWordScalar(_ s: Unicode.Scalar?) -> Bool {
        guard let s = s else { return false }
        let v = s.value
        if v < 0x80 {
            return (v >= 48 && v <= 57) || (v >= 65 && v <= 90) || (v >= 97 && v <= 122)
                || v == 0x27 || v == 0x5F          // ' and _
        }
        if v == 0x2019 || v == 0x2018 { return true }  // right/left single quotation mark
        return CharacterSet.alphanumerics.contains(s)
            || CharacterSet.nonBaseCharacters.contains(s)
    }

    /// Attributes of a tag's inner text: name="value" or name='value'.
    static func parseAttributes(_ text: String) -> [(name: String, value: String)] {
        var out: [(String, String)] = []
        let pattern = #"([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*(?:"([^"]*)"|'([^']*)')"#
        guard let re = try? NSRegularExpression(pattern: pattern) else { return out }
        let ns = text as NSString
        for m in re.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            guard let nameRange = Range(m.range(at: 1), in: text) else { continue }
            let name = String(text[nameRange])
            let value: String
            if let r = Range(m.range(at: 2), in: text) {
                value = String(text[r])
            } else if let r = Range(m.range(at: 3), in: text) {
                value = String(text[r])
            } else {
                value = ""
            }
            out.append((name, value))
        }
        return out
    }

    /// VoiceOver's rate attribute as its percentage: "112.0%" -> 112, "slow" -> 75,
    /// "1.5" (a plain multiplier) -> 150.
    public static func ratePercentValue(_ raw: String) -> Double? {
        let val = raw.trimmingCharacters(in: .whitespaces).lowercased()
        switch val {
        case "x-slow": return 50
        case "slow": return 75
        case "medium", "default": return 100
        case "fast": return 150
        case "x-fast": return 200
        default: break
        }
        if val.hasSuffix("%") {
            if let p = Double(val.dropLast()), p > 0 { return min(400.0, max(1.0, p)) }
            return nil
        }
        if let n = Double(val), n > 0 {
            return n <= 10 ? min(400.0, n * 100.0) : min(400.0, max(1.0, n))
        }
        return nil
    }

    /// "+0.0dB", "-6dB" -> 0, -6.
    static func decibels(_ raw: String) -> Double? {
        var v = raw.trimmingCharacters(in: .whitespaces).lowercased()
        if v.hasSuffix("db") { v = String(v.dropLast(2)) }
        v = v.trimmingCharacters(in: .whitespaces)
        return Double(v)
    }

    /// A break time ("60.0ms", "250ms", "0.25s") in milliseconds.
    static func milliseconds(_ value: String) -> Double? {
        let t = value.trimmingCharacters(in: .whitespaces).lowercased()
        if t.hasSuffix("ms") {
            return Double(t.dropLast(2).trimmingCharacters(in: .whitespaces))
        }
        if t.hasSuffix("s") {
            guard let s = Double(t.dropLast(1).trimmingCharacters(in: .whitespaces)) else { return nil }
            return s * 1000.0
        }
        return nil
    }

}
