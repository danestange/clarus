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

    public static func rewrite(_ original: String, rateScale: Double = 1.0) -> Result {
        let units = Array(original.utf16)
        let n = units.count
        var out: [UInt16] = []
        out.reserveCapacity(n + n / 8)
        var stack: [Bool] = []            // per open <prosody>: true if its tag was dropped
        var ratePercent: Double?
        var volumeRatio = 1.0
        var words: [NSRange] = []

        func emit(_ s: String) { out.append(contentsOf: s.utf16) }
        func emitUnits(_ range: Range<Int>) { out.append(contentsOf: units[range]) }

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
                    if let drop = stack.popLast(), drop {
                        // dropped together with its opening tag
                    } else {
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
                        if !selfClosing { stack.append(true) }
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

            // A text run, up to the next tag.
            var k = i
            while k < n && units[k] != 0x3C { k += 1 }
            var p = i
            while p < k {
                let u = units[p]
                if u == 0x26 {    // '&' -- an entity is copied whole and never split
                    var semi = p + 1
                    while semi < k && semi - p <= 12 && units[semi] != 0x3B && units[semi] != 0x26 { semi += 1 }
                    if semi < k && units[semi] == 0x3B {
                        emitUnits(p..<(semi + 1))
                        p = semi + 1
                        continue
                    }
                }
                if isWordUnit(u) {
                    let start = p
                    while p < k && isWordUnit(units[p]) { p += 1 }
                    words.append(NSRange(location: start, length: p - start))
                    emit("<mark name=\"w\(words.count - 1)\"/>")
                    emitUnits(start..<p)
                    continue
                }
                out.append(u)
                p += 1
            }
            i = k
        }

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

    static func isWordUnit(_ u: UInt16) -> Bool {
        if u < 0x80 {
            return (u >= 48 && u <= 57) || (u >= 65 && u <= 90) || (u >= 97 && u <= 122)
                || u == 0x27 || u == 0x5F          // ' and _
        }
        if u == 0x2019 { return true }             // right single quotation mark
        guard let scalar = Unicode.Scalar(u) else { return false }
        return CharacterSet.alphanumerics.contains(scalar)
            || CharacterSet.nonBaseCharacters.contains(scalar)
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
}
