/*
 * ClarusSynthesizer.swift -- a small Swift wrapper over the Clarus C API.
 *
 * Turns text (or SSML) into mono Float32 PCM, describes the voices the engine
 * has built in, and manages the user dictionary. Shared by the host app and
 * the speech-synthesis extension (AVSpeechSynthesisProviderAudioUnit).
 *
 * Not thread-safe: an engine is used by one thread at a time (the extension
 * runs all of its engine work on one serial queue).
 */
import Foundation

public enum ClarusError: Error, CustomStringConvertible {
    case status(clarus_status)

    public var description: String {
        switch self {
        case .status(let s): return String(cString: clarus_status_string(s))
        }
    }
}

/// One built-in voice of one language. `identifier` is the reverse-DNS voice
/// identifier the system voice list uses, so it must stay stable.
public struct ClarusVoiceInfo: Hashable, Sendable {
    public let languageTag: String          // "en-US"
    public let languageName: String         // "English (United States)"
    public let voiceId: String              // "adult-female-1"
    public let voiceName: String            // "Adult Female 1"
    public let index: Int
    // The voice's own values of the eight engine parameters; the extension and
    // the app apply them when the user's setting is "the voice's own".
    public let gender: Int32                // 0 male, 1 female
    public let headSize: Int32
    public let pitch: Int32
    public let pitchRange: Int32            // inflection
    public let roughness: Int32
    public let breathiness: Int32
    public let rate: Int32
    public let volume: Int32

    public var identifier: String {
        "com.clarus.voice.\(languageTag.lowercased()).\(voiceId)"
    }

    public var displayName: String { "Clarus \(voiceName)" }

    public var isChild: Bool { voiceId.hasPrefix("child") }
    public var isElderly: Bool { voiceId.contains("elderly") }
}

public final class ClarusSynthesizer {

    public private(set) var engine: OpaquePointer?

    /// The language the engine is set to, a BCP 47 tag.
    public private(set) var languageTag: String

    /// Creates an engine for one language.
    public init(language: String = "en-US") {
        self.languageTag = language
        var e: OpaquePointer?
        if clarus_engine_new(language, &e) == CLARUS_OK {
            engine = e
        }
    }

    deinit {
        if let e = engine { clarus_engine_free(e) }
    }

    /// The version of the Clarus library that is loaded, e.g. "1.0.0".
    public static var engineVersion: String {
        String(cString: clarus_version_string())
    }

    // MARK: - Languages and voices

    /// Every language this build has, in the library's order.
    public static func languages() -> [(tag: String, name: String, voiceCount: Int)] {
        var out: [(tag: String, name: String, voiceCount: Int)] = []
        let n = clarus_language_count()
        for i in 0..<n {
            guard let l = clarus_language_get(i), let tag = l.pointee.tag, let name = l.pointee.name else { continue }
            out.append((tag: String(cString: tag), name: String(cString: name), voiceCount: l.pointee.voice_count))
        }
        return out
    }

    /// Every built-in voice of every language, as system-voice entries.
    public static func voices() -> [ClarusVoiceInfo] {
        var out: [ClarusVoiceInfo] = []
        let ln = clarus_language_count()
        for i in 0..<ln {
            guard let l = clarus_language_get(i), let tag = l.pointee.tag, let name = l.pointee.name else { continue }
            let lnTag = String(cString: tag), lnName = String(cString: name)
            for j in 0..<l.pointee.voice_count {
                guard let v = clarus_language_voice(l, j) else { continue }
                guard let id = v.pointee.id, let vname = v.pointee.name else { continue }
                let vp = v.pointee
                out.append(ClarusVoiceInfo(languageTag: lnTag, languageName: lnName,
                                           voiceId: String(cString: id),
                                           voiceName: String(cString: vname),
                                           index: j, gender: vp.gender,
                                           headSize: vp.head_size, pitch: vp.pitch,
                                           pitchRange: vp.pitch_range,
                                           roughness: vp.roughness, breathiness: vp.breathiness,
                                           rate: vp.rate, volume: vp.volume))
            }
        }
        return out
    }

    /// Finds a voice by its system identifier (with or without the extension's
    /// bundle identifier in front, as different hosts report it).
    public static func voice(forIdentifier identifier: String) -> ClarusVoiceInfo? {
        let all = voices()
        if let v = all.first(where: { $0.identifier == identifier }) { return v }
        if let v = all.first(where: { identifier.hasSuffix("." + $0.identifier) }) { return v }
        let parts = identifier.split(separator: ".")
        guard parts.count >= 2 else { return nil }
        let short = parts.suffix(2).joined(separator: ".")
        return all.first(where: { $0.identifier.hasSuffix(short) })
    }

    // MARK: - Engine configuration

    @discardableResult
    public func setLanguage(_ tag: String) -> Bool {
        guard let e = engine else { return false }
        let st = clarus_engine_set_language(e, tag)
        if st == CLARUS_OK { languageTag = tag }
        return st == CLARUS_OK
    }

    /// Switches to a voice: its language and its eight voice parameters.
    @discardableResult
    public func setVoice(tag: String, voiceId: String) -> Bool {
        guard let e = engine else { return false }
        guard let l = clarus_language_find(tag), let v = clarus_language_find_voice(l, voiceId) else {
            return false
        }
        let st = clarus_engine_set_voice(e, v)
        if st == CLARUS_OK { languageTag = tag }
        return st == CLARUS_OK
    }

    /// Finds the current language's built-in voice by id and loads it.
    @discardableResult
    public func setVoice(voiceId: String) -> Bool {
        guard let e = engine, let l = clarus_engine_language(e),
              let v = clarus_language_find_voice(l, voiceId) else { return false }
        return clarus_engine_set_voice(e, v) == CLARUS_OK
    }

    public func set(_ param: clarus_param, _ value: Int32) {
        guard let e = engine else { return }
        _ = clarus_engine_set_param(e, param, value)
    }

    public func value(of param: clarus_param) -> Int32 {
        guard let e = engine else { return 0 }
        var v: Int32 = 0
        _ = clarus_engine_get_param(e, param, &v)
        return v
    }

    // MARK: - Dictionaries

    /// Makes the engine read the current language's words through a dictionary
    /// (word -> pronunciation or other words). An empty dictionary drops it.
    public func useDictionary(_ entries: [String: String]) {
        guard let e = engine else { return }
        if entries.isEmpty {
            _ = clarus_engine_drop_dict(e, languageTag)
            return
        }
        var d: OpaquePointer?
        guard clarus_dict_new(languageTag, &d) == CLARUS_OK, let dict = d else { return }
        for (word, says) in entries where !word.isEmpty && !says.isEmpty {
            _ = clarus_dict_set(dict, CLARUS_DICT_WORDS, word, says)
        }
        _ = clarus_engine_use_dict(e, dict)
        clarus_dict_free(dict)        // the engine keeps its own reference
    }

    /// Stops the engine using any dictionary.
    public func dropDictionaries() {
        guard let e = engine else { return }
        _ = clarus_engine_drop_dict(e, nil)
    }

    // MARK: - Synthesis

    /// Trims the trailing silence of a rendered utterance and leaves exactly `keepSeconds` of zero
    /// tail after the last sound. The timing rules end a sentence with a 380 ms pause of exact
    /// zeros, which made every item (and the hint delay after it) feel late; a short tail still
    /// separates one VoiceOver item from the next, and the extension scales it with the pause
    /// length setting (30 ms at 50%, 60 ms at 100%, 150 ms at 250%).
    public static func trimTrailingSilence(_ samples: [Float32], sampleRate: Double,
                                           keepSeconds: Double = 0.060) -> [Float32] {
        var last = samples.count
        while last > 0 && samples[last - 1] == 0 { last -= 1 }
        if last == 0 { return samples }             /* all silence: leave it as it is */
        var out = Array(samples[0..<last])
        out.append(contentsOf: [Float32](repeating: 0, count: max(0, Int(sampleRate * keepSeconds))))
        return out
    }

    /// The phonetic transcription of a text as the engine would speak it.
    public func phonemize(_ text: String, ssml: Bool = false) -> String? {
        guard let e = engine else { return nil }
        var out: UnsafeMutablePointer<CChar>?
        let flags: UInt32 = ssml ? UInt32(CLARUS_INPUT_SSML) : 0
        guard clarus_engine_phonemize(e, text, CLARUS_NUL_TERMINATED, flags, &out) == CLARUS_OK,
              let p = out else { return nil }
        defer { clarus_free(p) }
        return String(cString: p)
    }

    /// Renders one utterance and returns it in `collection`.
    ///
    /// `ssml` selects `CLARUS_INPUT_SSML`; otherwise the text is plain. The
    /// output parameters (sample rate, format, wideband) can change only
    /// between utterances, so they are set here, before speaking. When
    /// `collection.sink` is set, the audio goes to the sink instead of being
    /// collected, and the sink may return false to stop the utterance.
    @discardableResult
    public func render(_ text: String, ssml: Bool = true,
                       sampleRate: Int = 22050, format: clarus_sample_format = CLARUS_FORMAT_F32,
                       wideband: Bool = true,
                       collection: AudioCollector = AudioCollector()) -> AudioCollector {
        guard let e = engine else { return collection }
        _ = clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_RATE, Int32(sampleRate))
        _ = clarus_engine_set_param(e, CLARUS_PARAM_SAMPLE_FORMAT, Int32(format.rawValue))
        _ = clarus_engine_set_param(e, CLARUS_PARAM_WIDEBAND, wideband ? 1 : 0)
        collection.reset(floatFormat: format == CLARUS_FORMAT_F32)
        clarus_engine_set_handler(e, clarusEventTrampoline,
                                  Unmanaged.passUnretained(collection).toOpaque())
        let flags: UInt32 = ssml ? UInt32(CLARUS_INPUT_SSML) : 0
        collection.status = clarus_engine_speak(e, text, CLARUS_NUL_TERMINATED, flags)
        clarus_engine_set_handler(e, nil, nil)
        return collection
    }
}

/// Where the event handler sends the audio and marks of one utterance.
public final class AudioCollector {
    /// Audio, when no sink is set.
    public var samples: [Float32] = []
    /// Audio as 16-bit, when no sink is set and the format is S16.
    public var int16: [Int16] = []
    /// When set, audio goes here instead of `samples`; return false to stop.
    public var sink: ((UnsafePointer<Float32>, Int) -> Bool)?
    /// Named marks (`<mark name>`), in order, with their sample offsets.
    public var marks: [(name: String, offset: UInt64)] = []
    /// What `clarus_engine_speak` returned for the last render.
    public var status: clarus_status = CLARUS_OK
    var floatFormat = true

    public init() {}

    func reset(floatFormat: Bool) {
        self.floatFormat = floatFormat
        samples.removeAll(keepingCapacity: true)
        int16.removeAll(keepingCapacity: true)
        marks.removeAll(keepingCapacity: true)
        status = CLARUS_OK
    }
}

private let clarusEventTrampoline: clarus_event_fn = { user, ev in
    guard let user = user, let ev = ev else { return Int32(CLARUS_CONTINUE) }
    let box = Unmanaged<AudioCollector>.fromOpaque(user).takeUnretainedValue()
    let e = ev.pointee
    switch e.type {
    case CLARUS_EVENT_AUDIO:
        guard let raw = e.samples else { break }
        let n = e.sample_count
        if box.floatFormat {
            let p = raw.assumingMemoryBound(to: Float32.self)
            if let sink = box.sink {
                if !sink(p, n) { return Int32(CLARUS_STOP) }
            } else {
                box.samples.append(contentsOf: UnsafeBufferPointer(start: p, count: n))
            }
        } else if box.sink == nil {
            let p = raw.assumingMemoryBound(to: Int16.self)
            box.int16.append(contentsOf: UnsafeBufferPointer(start: p, count: n))
        }
    case CLARUS_EVENT_MARK:
        if let name = e.name {
            box.marks.append((String(cString: name), e.offset))
        }
    default:
        break
    }
    return Int32(CLARUS_CONTINUE)
}
