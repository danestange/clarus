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

    private struct ProviderVoice {
        let info: ClarusVoiceInfo

        var identifier: String { info.identifier }
        var displayName: String { info.displayName }
    }

    private static let allVoices: [ProviderVoice] =
        ClarusSynthesizer.voices().map { ProviderVoice(info: $0) }

    // The system may make a new audio unit for every utterance, so what has to
    // outlive one unit is static: the rate memory (RateMemory) and this flag.
    private static let previewLock = NSLock()
    private static var previewSpoken = false
    private static let startupLock = NSLock()
    private static var startupLogged = false

    // MARK: - Init

    @objc public override init(componentDescription: AudioComponentDescription,
                               options: AudioComponentInstantiationOptions = []) throws {
        let startupSettings = ClarusSettings.load()
        asbdRate = Double(startupSettings.effectiveSampleRate)
        Self.publishStartup(startupSettings)
        if startupSettings.loggingEnabled { Self.logStartup(startupSettings) }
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
        if settings.loggingEnabled {
            ClarusLog.log("request #\(gen) QUEUED voice=\(voiceIdentifier) "
                          + "settings: \(ClarusLog.settingsSummary(settings))\n"
                          + "RAW SSML:\n\(ssml)", enabled: true, tag: "voice")
        }
        queue.async { [weak self] in
            self?.synthesize(gen: gen, voiceIdentifier: voiceIdentifier, ssml: ssml,
                             settings: settings, request: request)
        }
    }

    private func synthesize(gen: UInt64, voiceIdentifier: String, ssml: String,
                            settings: ClarusSettings.Values,
                            request: AVSpeechSynthesisProviderRequest) {
        let logging = settings.loggingEnabled
        guard stream.isLive(gen) else {
            ClarusLog.log("request #\(gen) DROPPED before synthesis (cancelled or replaced)", enabled: logging, tag: "voice")
            return
        }
        guard let entry = Self.findVoice(voiceIdentifier) else {
            ClarusLog.log("request #\(gen) ERROR unknown voice \(voiceIdentifier)", enabled: logging, tag: "voice")
            stream.finish(gen)
            return
        }
        let info = entry.info
        let pauseValue: Int32 = max(50, min(250, settings.pauseScale))
        let gaps = SSMLRewrite.GapSettings(
            nameRoleMs: Double(max(0, min(1000, settings.nameRoleGapMs))),
            groupMs: Double(max(0, min(2000, settings.groupGapMs))),
            sentenceMs: Double(max(0, min(2000, settings.sentenceGapMs))))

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
        // The gap before VoiceOver's next request (VoiceOver cancels it when the user moves on).
        let tailSeconds = Double(max(0, min(2000, settings.tailGapMs))) / 1000.0
        var rewrite = SSMLRewrite.rewrite(ssml, rateScale: settings.rateScale, gaps: gaps)
        let (percent, source) = RateMemory.shared.percent(explicit: rewrite.ratePercent,
                                                          voice: voiceIdentifier)
        let rate = SpeechRate.clarusRate(forPercent: percent, scale: settings.rateScale)
        if rewrite.ratePercent == nil {
            // The document gave no rate, so the engine rate comes from RateMemory; compensate its
            // break shrinking for that rate too (iOS VoiceOver sends requests with no prosody):
            rewrite = SSMLRewrite.rewrite(ssml, rateScale: settings.rateScale,
                                          gaps: gaps, rate: rate)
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
        var finalStatus: clarus_status = CLARUS_OK
        var rawAudioSummary = "raw: not rendered"
        var plainAudioSummary = "plain: not rendered"

        if plain.isEmpty {
            // VoiceOver sends empty or break-only requests as spacers between
            // elements. The first empty request of the process gets a spoken
            // preview (that is how a voice is auditioned); the rest get 10 ms
            // of silence, so the render block hands over a frame and completes.
            if Self.claimPreview() {
                let c = AudioCollector()
                _ = synth.render("This is Clarus.", ssml: false, sampleRate: Int(asbdRate),
                                 wideband: settings.wideband, collection: c)
                finalStatus = c.status
                rawAudioSummary = ClarusLog.audioSummary(c.samples, sampleRate: asbdRate, label: "preview")
                samples = ClarusSynthesizer.trimTrailingSilence(c.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
            } else {
                samples = [Float32](repeating: 0, count: 220)
                rawAudioSummary = "spacer: 220 zero samples"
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
            finalStatus = c.status
            rawAudioSummary = ClarusLog.audioSummary(c.samples, sampleRate: asbdRate, label: "rewritten")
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
                plainAudioSummary = ClarusLog.audioSummary(p.samples, sampleRate: asbdRate, label: "plain fallback")
                samples = ClarusSynthesizer.trimTrailingSilence(p.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
            } else {
                samples = ClarusSynthesizer.trimTrailingSilence(c.samples, sampleRate: asbdRate,
                                                                keepSeconds: tailSeconds)
                collected = c.marks
                markers = WordMarkers.build(marks: collected, words: rewrite.words)
            }
        }
        var handed = true
        if !samples.isEmpty, stream.isLive(gen) {
            handed = samples.withUnsafeBufferPointer { buf in
                stream.append(gen, buf.baseAddress!, buf.count)
            }
        } else if !samples.isEmpty {
            handed = false
        }
        stream.finish(gen)

        if !markers.isEmpty, let deliver = speechSynthesisOutputMetadataBlock {
            deliver(markers, request)
        }
        let ms = Double(DispatchTime.now().uptimeNanoseconds - started) / 1e6
        if logging {
            var details = "request #\(gen) COMPLETE \(Self.extensionVersion)\n"
            details += "voice=\(info.identifier) display=\(info.displayName) lang=\(info.languageTag) "
            details += "pauseValue=\(pauseValue) gapsMs=role:\(settings.nameRoleGapMs) "
                + "group:\(settings.groupGapMs) sentence:\(settings.sentenceGapMs) "
                + "tail:\(settings.tailGapMs)\n"
            details += "settings: \(ClarusLog.settingsSummary(settings))\n"
            details += "ratePercent=\(String(format: "%.1f", percent)) source=\(source) "
            details += "clarusRate=\(rate) wpm=\(SpeechRate.wpm(forPercent: percent, scale: settings.rateScale)) "
            details += "pauseFraction=\(String(format: "%.3f", SpeechRate.pauseFraction(forRate: rate)))\n"
            details += "outputRate=\(Int(asbdRate)) volumetricRatio=\(String(format: "%.3f", rewrite.volumeRatio)) "
            details += "volume=\(volume) wideband=\(settings.wideband) dictionaryEntries=\(appliedDictionary.count) "
            details += "pauseHeadSize=\(settings.headSize) pitch=\(settings.pitch) inflection=\(settings.inflection)\n"
            details += "tailSeconds=\(String(format: "%.3f", tailSeconds)) words=\(rewrite.words.count) "
            details += "markers=\(markers.count) marks=\(collected.count) status=\(cString(finalStatus)) "
            details += "usedPlain=\(usedPlain) refused=\(cString(refusedStatus)) synthMs=\(String(format: "%.1f", ms)) "
            details += "samples=\(samples.count) outMs=\(String(format: "%.1f", Double(samples.count) / asbdRate * 1000.0)) "
            details += "handedToRender=\(handed)\n"
            details += "\(rawAudioSummary)\n"
            if usedPlain { details += "\(plainAudioSummary)\nplain text: \(plain)\n" }
            details += "REWRITTEN SSML:\n\(rewrite.ssml)\n"
            ClarusLog.log(details, enabled: true, tag: "voice")
        }
    }

    private func cString(_ status: clarus_status) -> String {
        return String(cString: clarus_status_string(status))
    }

    private static var extensionVersion: String {
        let b = Bundle(for: ClarusAudioUnit.self)
        let short = b.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?"
        let build = b.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?"
        return "ClarusVoice \(short) (\(build)) os=\(ProcessInfo.processInfo.operatingSystemVersionString)"
    }

    private static func startupReport(_ settings: ClarusSettings.Values) -> String {
        return "EXTENSION READY \(extensionVersion)\n"
            + "logPath=\(ClarusLog.path)\n"
            + "appGroup=\(ClarusSettings.appGroup) "
            + "container=\(ClarusSettings.containerURL?.path ?? "nil") "
            + "channel=\(ClarusSettings.sharedChannelDescription) "
            + "fallbackLog=\(ClarusLog.fallbackFileURL?.path ?? "nil") "
            + "profileGroups=\(ClarusSharedKeychain.profileAppGroups) "
            + "team=\(ClarusSharedKeychain.teamPrefix ?? "nil")\n"
            + "settings: \(ClarusLog.settingsSummary(settings))"
    }

    private static func publishStartup(_ settings: ClarusSettings.Values) {
        startupLock.lock()
        if startupLogged { startupLock.unlock(); return }
        startupLogged = true
        startupLock.unlock()
        let report = startupReport(settings)
        ClarusLog.publishExtensionStatus(report)
    }

    private static func logStartup(_ settings: ClarusSettings.Values) {
        ClarusLog.log(startupReport(settings), enabled: true, tag: "voice")
    }

    public override func cancelSpeechRequest() {
        stream.cancel()
        if let e = synth.engine { clarus_engine_cancel(e) }
        if ClarusSettings.load().loggingEnabled {
            ClarusLog.log("CANCEL requested by system (render stream cleared, engine cancelled)", enabled: true, tag: "voice")
        }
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
