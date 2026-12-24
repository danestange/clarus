/*
 * ClarusAudioUnit -- an AVSpeechSynthesisProviderAudioUnit that registers
 * Clarus's built-in voices as system voices, for VoiceOver and Spoken Content
 * on macOS and iOS.
 *
 * Each request is synthesized on a serial queue into a bounded stream
 * (RenderStream); the real-time render block drains it, so audio starts within
 * milliseconds and a paused or cancelled utterance never holds more than a few
 * seconds of audio. Word marks come from Clarus's own sample-exact mark events
 * and are reported as AVSpeechSynthesisMarker (Braille and the VoiceOver
 * cursor follow them).
 *
 * The shape follows tgeczy/TGSpeechBox, Quinton1110/DECTalkApple and
 * Quinton1110/ReLoq-Apple; the rate memory and the render-block rules are
 * ReLoq-Apple's, learned on iOS.
 */
import AVFoundation
import CoreMedia
import Foundation

public final class ClarusAudioUnit: AVSpeechSynthesisProviderAudioUnit {

    private let synth = ClarusSynthesizer(language: "en-US")
    private let stream = RenderStream()
    private let queue = DispatchQueue(label: "com.clarus.app.voice.engine")

    // Engine-side state, touched only on `queue`.
    private var currentVoice = ""
    private var currentLanguage = ""
    private var appliedDictionary: [String: String] = [:]
    private var appliedDictLanguage = ""

    // The rate the audio unit renders at, from the sample-rate setting (22050
    // by default: it avoids DAC aliasing on Apple hardware), made by Clarus's
    // own fixed-point resampler. VoiceOver takes a new rate only when it
    // restarts; a new process (say, AVSpeechSynthesizer) sees it at once.
    private let asbdRate: Double

    private let outputBus: AUAudioUnitBus
    private var _outputBusses: AUAudioUnitBusArray!
    private let outputFormat: AVAudioFormat

    /// One voice the system sees: a Clarus voice, or one of its pause presets. On an iPhone
    /// signed with a free Apple ID there is no App Group for the app's slider to write to, so
    /// pause length is chosen as a voice preset instead ("Fast pauses", "Long pauses").
    private struct ProviderVoice {
        let info: ClarusVoiceInfo
        let pauseScale: Int32            // used when suffix != nil
        let suffix: String?
        let label: String?

        var identifier: String { info.identifier + (suffix.map { "." + $0 } ?? "") }
        var displayName: String { info.displayName + (label.map { " (\($0))" } ?? "") }
    }

    private static let pausePresets: [(suffix: String, label: String, scale: Int32)] = [
        ("fast-pauses", "Fast pauses", 50),
        ("long-pauses", "Long pauses", 200),
    ]

    private static let allVoices: [ProviderVoice] = {
        let base = ClarusSynthesizer.voices().map {
            ProviderVoice(info: $0, pauseScale: 100, suffix: nil, label: nil)
        }
        #if os(iOS)
        if !ClarusSettings.sharedAvailable {
            var out: [ProviderVoice] = []
            for v in base {
                out.append(v)
                for p in pausePresets {
                    out.append(ProviderVoice(info: v.info, pauseScale: p.scale,
                                             suffix: p.suffix, label: p.label))
                }
            }
            return out
        }
        #endif
        return base
    }()

    // The system may make a new audio unit for every utterance, so what has to
    // outlive one unit is static: the rate memory (RateMemory) and this flag.
    private static let previewLock = NSLock()
    private static var previewSpoken = false

    // MARK: - Init

    @objc public override init(componentDescription: AudioComponentDescription,
                               options: AudioComponentInstantiationOptions = []) throws {
        asbdRate = Double(ClarusSettings.load().effectiveSampleRate)
        let asbd = AudioStreamBasicDescription(
            mSampleRate: asbdRate,
            mFormatID: kAudioFormatLinearPCM,
            mFormatFlags: kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved,
            mBytesPerPacket: 4, mFramesPerPacket: 1, mBytesPerFrame: 4,
            mChannelsPerFrame: 1, mBitsPerChannel: 32, mReserved: 0)

        outputFormat = AVAudioFormat(
            cmAudioFormatDescription: try CMAudioFormatDescription(audioStreamBasicDescription: asbd))
        outputBus = try AUAudioUnitBus(format: outputFormat)

        try super.init(componentDescription: componentDescription, options: options)

        _outputBusses = AUAudioUnitBusArray(audioUnit: self, busType: .output, busses: [outputBus])
    }

    // MARK: - Voices

    public override var speechVoices: [AVSpeechSynthesisProviderVoice] {
        get {
            Self.allVoices.map { entry in
                let info = entry.info
                let voice = AVSpeechSynthesisProviderVoice(
                    name: entry.displayName,
                    identifier: entry.identifier,
                    primaryLanguages: [info.languageTag],
                    supportedLanguages: [info.languageTag])
                voice.gender = info.gender == 1 ? .female : .male
                if info.isChild { voice.age = 8 }
                else if info.isElderly { voice.age = 75 }
                return voice
            }
        }
        set { }
    }

    public override var outputBusses: AUAudioUnitBusArray { _outputBusses }

    // MARK: - Requests

    public override func synthesizeSpeechRequest(_ request: AVSpeechSynthesisProviderRequest) {
        let ssml = request.ssmlRepresentation
        let voiceIdentifier = request.voice.identifier
        let gen = stream.begin()
        let settings = ClarusSettings.load()
        queue.async { [weak self] in
            self?.synthesize(gen: gen, voiceIdentifier: voiceIdentifier, ssml: ssml,
                             settings: settings, request: request)
        }
    }

    private func synthesize(gen: UInt64, voiceIdentifier: String, ssml: String,
                            settings: ClarusSettings.Values,
                            request: AVSpeechSynthesisProviderRequest) {
        guard stream.isLive(gen) else { return }
        guard let entry = Self.findVoice(voiceIdentifier) else {
            VoiceLog.log("request: unknown voice \(voiceIdentifier)")
            stream.finish(gen)
            return
        }
        let info = entry.info
        let pauseValue: Int32 = entry.suffix == nil ? max(50, min(250, settings.pauseScale))
                                                    : entry.pauseScale

        // Voice and language. Kept across requests: the engine carries
        // intonation from one piece VoiceOver sends to the next.
        if entry.identifier != currentVoice {
            if currentLanguage != info.languageTag {
                synth.setLanguage(info.languageTag)
                currentLanguage = info.languageTag
            }
            synth.setVoice(voiceId: info.voiceId)
            currentVoice = entry.identifier
        }
        applyDictionaryIfNeeded(for: currentLanguage)

        // VoiceOver's SSML: rate percentages become Clarus words a minute,
        // dB volumes are dropped, a word mark is put before every word.
        let pauseFactor = Double(pauseValue) / 100.0
        // The gap before VoiceOver's next request, as TGSpeechBox and ssi263-speech add it:
        // 300 ms at 100 %, scaled by the pause setting. VoiceOver cancels it the moment the
        // user moves on, so a natural stop still separates one item from the next.
        let tailSeconds = 0.300 * pauseFactor
        var rewrite = SSMLRewrite.rewrite(ssml, rateScale: settings.rateScale, pauseScale: pauseFactor)
        let (percent, source) = RateMemory.shared.percent(explicit: rewrite.ratePercent,
                                                          voice: voiceIdentifier)
        let rate = SpeechRate.clarusRate(forPercent: percent, scale: settings.rateScale)
        if rewrite.ratePercent == nil {
            // The document gave no rate, so the engine rate comes from RateMemory; compensate its
            // break shrinking for that rate too (iOS VoiceOver sends requests with no prosody):
            rewrite = SSMLRewrite.rewrite(ssml, rateScale: settings.rateScale,
                                          pauseScale: pauseFactor, rate: rate)
        }

        // The eight voice parameters: the user's value, or the voice's own.
        let ownVolume = settings.volume >= 0 ? settings.volume : info.volume
        let volume = Int32(max(0, min(100, (Double(ownVolume) * rewrite.volumeRatio).rounded())))
        synth.set(CLARUS_PARAM_GENDER, info.gender)
        synth.set(CLARUS_PARAM_HEAD_SIZE, settings.headSize >= 0 ? settings.headSize : info.headSize)
        synth.set(CLARUS_PARAM_PITCH, settings.pitch >= 0 ? settings.pitch : info.pitch)
        synth.set(CLARUS_PARAM_PITCH_RANGE,
                  settings.inflection >= 0 ? settings.inflection : info.pitchRange)
        synth.set(CLARUS_PARAM_ROUGHNESS,
                  settings.roughness >= 0 ? settings.roughness : info.roughness)
        synth.set(CLARUS_PARAM_BREATHINESS,
                  settings.breathiness >= 0 ? settings.breathiness : info.breathiness)
        synth.set(CLARUS_PARAM_RATE, rate)
        synth.set(CLARUS_PARAM_VOLUME, volume)
        // Reading and output.
        synth.set(CLARUS_PARAM_CLARITY, settings.clarity)
        synth.set(CLARUS_PARAM_PAUSE_SCALE, pauseValue)
        synth.set(CLARUS_PARAM_ABBREVIATIONS, settings.abbreviations ? 1 : 0)
        synth.set(CLARUS_PARAM_READ_YEARS, settings.readYears ? 1 : 0)
        synth.set(CLARUS_PARAM_BUILTIN_DICTIONARY, settings.builtinDictionary ? 1 : 0)

        let started = DispatchTime.now().uptimeNanoseconds
        let plain = Self.plainText(from: ssml)
        var samples: [Float32] = []
        var collected: [(name: String, offset: UInt64)] = []
        var markers: [AVSpeechSynthesisMarker] = []
        var usedPlain = false
        var refusedStatus: clarus_status = CLARUS_OK

        if plain.isEmpty {
            // VoiceOver sends empty or break-only requests as spacers between
            // elements. The first empty request of the process gets a spoken
            // preview (that is how a voice is auditioned); the rest get 10 ms
            // of silence, so the render block hands over a frame and completes.
            if Self.claimPreview() {
                let c = AudioCollector()
                _ = synth.render("This is Clarus.", ssml: false, sampleRate: Int(asbdRate),
                                 wideband: settings.wideband, collection: c)
                samples = ClarusSynthesizer.trimTrailingSilence(c.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
            } else {
                samples = [Float32](repeating: 0, count: 220)
            }
        } else {
            // Clarus synthesizes about 200 times faster than real time, so the
            // whole request is made here (milliseconds), the trailing sentence
            // silence is trimmed, and the finished audio is handed to the
            // render block at once. Streaming chunk by chunk only delayed the
            // first render and kept the 380 ms tail of a sentence-end pause.
            let c = AudioCollector()
            _ = synth.render(rewrite.ssml, ssml: true, sampleRate: Int(asbdRate),
                             wideband: settings.wideband, collection: c)
            // A document Clarus refuses is not an error there: it returns
            // success, makes a few hundred samples of silence (the tail of an
            // utterance with nothing in it) and delivers no marks. So a
            // document with words that delivers no marks was refused.
            let refused = c.status != CLARUS_OK || c.samples.isEmpty
                || (!rewrite.words.isEmpty && c.marks.isEmpty)
            if refused {
                refusedStatus = c.status
                usedPlain = true
                let p = AudioCollector()
                _ = synth.render(plain, ssml: false, sampleRate: Int(asbdRate),
                                 wideband: settings.wideband, collection: p)
                samples = ClarusSynthesizer.trimTrailingSilence(p.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
            } else {
                samples = ClarusSynthesizer.trimTrailingSilence(c.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
                collected = c.marks
                markers = WordMarkers.build(marks: collected, words: rewrite.words)
            }
        }
        if !samples.isEmpty, stream.isLive(gen) {
            samples.withUnsafeBufferPointer { buf in
                _ = stream.append(gen, buf.baseAddress!, buf.count)
            }
        }
        stream.finish(gen)

        if !markers.isEmpty, let deliver = speechSynthesisOutputMetadataBlock {
            deliver(markers, request)
        }
        let ms = Double(DispatchTime.now().uptimeNanoseconds - started) / 1_000_000.0
        if usedPlain {
            VoiceLog.log("request: SSML refused (\(String(cString: clarus_status_string(refusedStatus)))), plain text used")
        }
        VoiceLog.log(String(format: "request voice=%@ rate=%d (%.0f%% %@) samples=%d (%.0f ms) "
                            + "synth=%.1fms markers=%d dict=%d hz=%d pause=%d",
                            info.identifier, rate, percent, source, samples.count,
                            Double(samples.count) / asbdRate * 1000.0, ms,
                            markers.count, appliedDictionary.count, Int(asbdRate),
                            pauseValue) + "\n\(ssml)")
    }

    public override func cancelSpeechRequest() {
        stream.cancel()
        if let e = synth.engine { clarus_engine_cancel(e) }
    }

    // MARK: - Render

    public override var internalRenderBlock: AUInternalRenderBlock {
        return { actionFlags, _, frameCount, _, outputAudioBufferList, _, _ in
            let abl = UnsafeMutableAudioBufferListPointer(outputAudioBufferList)
            guard let raw = abl[0].mData else { return noErr }
            let out = raw.assumingMemoryBound(to: Float32.self)
            let frames = Int(frameCount)
            out.update(repeating: 0, count: frames)

            let (_, done) = self.stream.read(into: out, frames: frames, wait: 0.2)
            // A host plays a short buffer as if it were full, zeros and all, so
            // always report the full size.
            abl[0].mDataByteSize = UInt32(frames * MemoryLayout<Float32>.size)
            if done {
                actionFlags.pointee.insert(.offlineUnitRenderAction_Complete)
            }
            return noErr
        }
    }

    // MARK: - Dictionary

    private func applyDictionaryIfNeeded(for language: String) {
        let entries = ClarusDictionaryStore.entries(for: language)
        if language != appliedDictLanguage || entries != appliedDictionary {
            synth.dropDictionaries()
            synth.useDictionary(entries)
            appliedDictionary = entries
            appliedDictLanguage = language
        }
    }

    // MARK: - Voices, rate and markers

    /// Finds a voice by the identifier the system reports. The system gives
    /// the identifier back as it was registered; some hosts prefix it with the
    /// extension's bundle identifier.
    private static func findVoice(_ identifier: String) -> ProviderVoice? {
        if let v = allVoices.first(where: { $0.identifier == identifier }) { return v }
        if let v = allVoices.first(where: { identifier.hasSuffix("." + $0.identifier) }) { return v }
        let parts = identifier.split(separator: ".")
        guard parts.count >= 2 else { return nil }
        let short = parts.suffix(2).joined(separator: ".")
        return allVoices.first(where: { $0.identifier.hasSuffix(short) })
    }

    /// True exactly once per process: the first empty request speaks a preview.
    private static func claimPreview() -> Bool {
        previewLock.lock()
        defer { previewLock.unlock() }
        if previewSpoken { return false }
        previewSpoken = true
        return true
    }

    // MARK: - SSML helpers

    /// The text without markup: tags dropped, entities decoded, spaces collapsed.
    static func plainText(from ssml: String) -> String {
        var t = ssml.replacingOccurrences(of: "<[^>]+>", with: " ", options: .regularExpression)
        let entities = ["&apos;": "'", "&quot;": "\"", "&amp;": "&", "&lt;": "<", "&gt;": ">",
                        "&#39;": "'", "&#34;": "\"", "&#xD;": " ", "&#10;": " "]
        for (k, v) in entities { t = t.replacingOccurrences(of: k, with: v) }
        t = t.replacingOccurrences(of: "\\s+", with: " ", options: .regularExpression)
        return t.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}

/// A small debug log in the extension's own container (tmp/clarus-voice.log),
/// capped per process, so it never grows without bound. Read it to see exactly
/// what the system sent and what the engine was told.
enum VoiceLog {
    private static let lock = NSLock()
    private static var lines = 0

    static func log(_ message: String) {
        lock.lock()
        defer { lock.unlock() }
        guard lines < 200 else { return }
        lines += 1
        let url = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("clarus-voice.log")
        let data = Data((message + "\n---\n").utf8)
        if let h = try? FileHandle(forWritingTo: url) {
            h.seekToEndOfFile()
            h.write(data)
            try? h.close()
        } else {
            try? data.write(to: url)
        }
    }
}
