import AVFoundation
import SwiftUI

/// Plays mono Float32 PCM through AVAudioEngine.
final class ClarusPlayer: ObservableObject {
    private let engine = AVAudioEngine()
    private let node = AVAudioPlayerNode()
    private var started = false

    init() {
        engine.attach(node)
        let format = AVAudioFormat(standardFormatWithSampleRate: 22050, channels: 1)!
        engine.connect(node, to: engine.mainMixerNode, format: format)
    }

    func play(_ samples: [Float32], sampleRate: Double = 22050) {
        guard !samples.isEmpty else { return }
        let format = AVAudioFormat(standardFormatWithSampleRate: sampleRate, channels: 1)!
        if started && node.outputFormat(forBus: 0).sampleRate != sampleRate {
            engine.stop()
            engine.disconnectNodeOutput(node)
            engine.connect(node, to: engine.mainMixerNode, format: format)
            started = false
        }
        if !started {
            try? engine.start()
            started = engine.isRunning
        }
        node.stop()
        guard let buffer = AVAudioPCMBuffer(pcmFormat: format,
                                            frameCapacity: AVAudioFrameCount(samples.count)) else { return }
        buffer.frameLength = AVAudioFrameCount(samples.count)
        samples.withUnsafeBufferPointer { src in
            buffer.floatChannelData![0].update(from: src.baseAddress!, count: samples.count)
        }
        node.scheduleBuffer(buffer, at: nil, options: [], completionHandler: nil)
        node.play()
    }

    func stop() { node.stop() }
}

/// One voice parameter: the voice's own value, or the user's slider.
struct VoiceParamRow: View {
    let title: String
    @Binding var useDefault: Bool
    @Binding var value: Double
    let onChange: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Toggle("Use the voice's own \(title.lowercased())", isOn: $useDefault)
                .onChange(of: useDefault) { _ in onChange() }
            if !useDefault {
                HStack {
                    Slider(value: $value, in: 0...100)
                        .onChange(of: value) { _ in onChange() }
                    Text("\(Int(value))").font(.caption).frame(width: 30, alignment: .trailing)
                }
            }
        }
    }
}

struct ContentView: View {
    static let allVoices = ClarusSynthesizer.voices()

    @StateObject private var player = ClarusPlayer()
    @State private var tab = 0
    @State private var voiceIndex: Int = 1
    @State private var text: String = "Hello! This is Clarus, speaking as a system voice."

    // Settings (kept in step with ClarusSettings).
    @State private var rateScale: Double = 1.0
    @State private var clarity: Double = 0
    @State private var pauseScale: Double = 100
    @State private var nameRoleGapMs: Double = 60
    @State private var groupGapMs: Double = 250
    @State private var sentenceGapMs: Double = 300
    @State private var tailGapMs: Double = 300
    @State private var pitchDefault = true
    @State private var pitch: Double = 50
    @State private var inflectionDefault = true
    @State private var inflection: Double = 50
    @State private var volumeDefault = true
    @State private var volume: Double = 80
    @State private var headDefault = true
    @State private var headSize: Double = 50
    @State private var roughDefault = true
    @State private var roughness: Double = 20
    @State private var breathDefault = true
    @State private var breathiness: Double = 20
    @State private var abbreviations = false
    @State private var readYears = true
    @State private var builtinDictionary = true
    @State private var sampleRate: Int = 22050
    @State private var wideband = true
    @State private var loggingEnabled = false
    @State private var status: String = ""

    var body: some View {
        TabView(selection: $tab) {
            speakTab.tabItem { Text("Speak") }.tag(0)
            DictionaryView(languageTag: Self.allVoices[voiceIndex].languageTag)
                .tabItem { Text("Dictionary") }.tag(1)
            AboutView()
                .tabItem { Text("About") }.tag(2)
        }
        .padding()
        .frame(minWidth: 560, minHeight: 640)
        .onAppear {
            loadSettings()
            let fresh = ClarusSettings.load()
            if fresh.loggingEnabled {
                ClarusLog.log("app launched: \(DeveloperLogSection.appInfo) "
                              + "shared=\(ClarusSettings.sharedChannelDescription) "
                              + "voices=\(Self.allVoices.count) log=\(ClarusLog.path)\n"
                              + "extension status: \(ClarusLog.extensionStatus())\n"
                              + "settings: \(ClarusLog.settingsSummary(fresh))",
                              enabled: true, tag: "app")
            }
        }
    }

    private var speakTab: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                Text("Clarus system voices").font(.title2).bold()
                Text("Open this app once, then pick a voice whose name starts with Clarus in VoiceOver Utility (Speech) or System Settings, Accessibility, Spoken Content, System voice.")
                    .font(.callout)
                    .fixedSize(horizontal: false, vertical: true)

                Picker("Voice", selection: $voiceIndex) {
                    ForEach(Array(Self.allVoices.enumerated()), id: \.offset) { i, v in
                        Text("\(v.displayName) - \(v.languageTag)").tag(i)
                    }
                }
                .pickerStyle(.menu)

                TextEditor(text: $text)
                    .frame(minHeight: 70)
                    .border(Color.secondary.opacity(0.3))

                HStack {
                    Button("Speak") { speak() }
                    Button("Stop") { player.stop() }
                }

                Divider()
                Text("Speaking").font(.headline)
                Slider(value: $rateScale, in: 0.5...2.5) { Text("Rate scale") }
                    .onChange(of: rateScale) { _ in saveSettings() }
                Text("Rate scale: \(rateScale, specifier: "%.2f") times VoiceOver's rate").font(.caption)
                Slider(value: $pauseScale, in: 50...250, step: 5) { Text("Punctuation pauses") }
                    .onChange(of: pauseScale) { _ in saveSettings() }
                Text("Punctuation pauses: \(Int(pauseScale))% of Clarus's own comma and phrase pauses")
                    .font(.caption)

                Divider()
                Text("VoiceOver gaps (milliseconds)").font(.headline)
                Slider(value: $nameRoleGapMs, in: 0...300, step: 5) { Text("Name to role gap") }
                    .onChange(of: nameRoleGapMs) { _ in saveSettings() }
                Text("Name to role gap: \(Int(nameRoleGapMs)) ms (for example Settings then button)")
                    .font(.caption)
                Slider(value: $groupGapMs, in: 0...800, step: 10) { Text("Group gap") }
                    .onChange(of: groupGapMs) { _ in saveSettings() }
                Text("Between groups gap: \(Int(groupGapMs)) ms (VoiceOver's 250 ms breaks)")
                    .font(.caption)
                Slider(value: $sentenceGapMs, in: 0...800, step: 10) { Text("Sentence gap") }
                    .onChange(of: sentenceGapMs) { _ in saveSettings() }
                Text("Sentence / phrase gap: \(Int(sentenceGapMs)) ms (between <s> phrases)")
                    .font(.caption)
                Slider(value: $tailGapMs, in: 0...800, step: 10) { Text("After-item gap") }
                    .onChange(of: tailGapMs) { _ in saveSettings() }
                Text("After each item gap: \(Int(tailGapMs)) ms")
                    .font(.caption)
                Text("VoiceOver's own hint delay is a VoiceOver setting and is respected after this gap.")
                    .font(.caption).foregroundColor(.secondary)

                Picker("Clarity", selection: $clarity) {
                    Text("Natural").tag(0.0)
                    Text("Crisp consonants").tag(1.0)
                    Text("Full clarity").tag(2.0)
                }
                .pickerStyle(.segmented)
                .onChange(of: clarity) { _ in saveSettings() }

                Divider()
                Text("Voice").font(.headline)
                VoiceParamRow(title: "Pitch", useDefault: $pitchDefault, value: $pitch, onChange: saveSettings)
                VoiceParamRow(title: "Inflection", useDefault: $inflectionDefault, value: $inflection,
                              onChange: saveSettings)
                VoiceParamRow(title: "Volume", useDefault: $volumeDefault, value: $volume, onChange: saveSettings)
                VoiceParamRow(title: "Head size", useDefault: $headDefault, value: $headSize,
                              onChange: saveSettings)
                VoiceParamRow(title: "Roughness", useDefault: $roughDefault, value: $roughness,
                              onChange: saveSettings)
                VoiceParamRow(title: "Breathiness", useDefault: $breathDefault, value: $breathiness,
                              onChange: saveSettings)

                Divider()
                Text("Reading").font(.headline)
                Toggle("Expand abbreviations", isOn: $abbreviations)
                    .onChange(of: abbreviations) { _ in saveSettings() }
                Toggle("Read 4-digit numbers as years (1984)", isOn: $readYears)
                    .onChange(of: readYears) { _ in saveSettings() }
                Toggle("Use Clarus's built-in pronunciation dictionary", isOn: $builtinDictionary)
                    .onChange(of: builtinDictionary) { _ in saveSettings() }
                Text("User dictionary: see the Dictionary tab.")
                    .font(.caption).foregroundColor(.secondary)

                Divider()
                Text("Output").font(.headline)
                Picker("Sample rate", selection: $sampleRate) {
                    ForEach(ClarusSettings.sampleRates, id: \.self) { hz in
                        Text("\(hz) Hz").tag(hz)
                    }
                }
                .onChange(of: sampleRate) { _ in saveSettings() }
                Toggle("Wideband (adds the band above 5.5 kHz at rates above 11025 Hz)", isOn: $wideband)
                    .onChange(of: wideband) { _ in saveSettings() }
                Text("VoiceOver picks up a new sample rate when it next starts.")
                    .font(.caption).foregroundColor(.secondary)
                #if os(iOS)
                Text("Shared settings: \(ClarusSettings.sharedChannelDescription)")
                    .font(.caption).foregroundColor(.secondary)
                #endif

                Divider()
                DeveloperLogSection(loggingEnabled: $loggingEnabled, onChange: saveSettings)

                if !status.isEmpty {
                    Text(status).font(.caption).foregroundColor(.secondary)
                }
            }
        }
    }

    private func loadSettings() {
        let s = ClarusSettings.load()
        rateScale = s.rateScale
        clarity = Double(s.clarity)
        pauseScale = Double(max(50, min(250, s.pauseScale)))
        nameRoleGapMs = Double(max(0, min(300, s.nameRoleGapMs)))
        groupGapMs = Double(max(0, min(800, s.groupGapMs)))
        sentenceGapMs = Double(max(0, min(800, s.sentenceGapMs)))
        tailGapMs = Double(max(0, min(800, s.tailGapMs)))
        pitchDefault = s.pitch < 0
        if s.pitch >= 0 { pitch = Double(s.pitch) }
        inflectionDefault = s.inflection < 0
        if s.inflection >= 0 { inflection = Double(s.inflection) }
        volumeDefault = s.volume < 0
        if s.volume >= 0 { volume = Double(s.volume) }
        headDefault = s.headSize < 0
        if s.headSize >= 0 { headSize = Double(s.headSize) }
        roughDefault = s.roughness < 0
        if s.roughness >= 0 { roughness = Double(s.roughness) }
        breathDefault = s.breathiness < 0
        if s.breathiness >= 0 { breathiness = Double(s.breathiness) }
        abbreviations = s.abbreviations
        readYears = s.readYears
        builtinDictionary = s.builtinDictionary
        sampleRate = s.effectiveSampleRate
        wideband = s.wideband
        loggingEnabled = s.loggingEnabled
    }

    /// The current controls as a settings record.
    private func currentSettings() -> ClarusSettings.Values {
        var s = ClarusSettings.Values()
        s.rateScale = rateScale
        s.clarity = Int32(clarity)
        s.pauseScale = Int32(pauseScale)
        s.nameRoleGapMs = Int32(nameRoleGapMs)
        s.groupGapMs = Int32(groupGapMs)
        s.sentenceGapMs = Int32(sentenceGapMs)
        s.tailGapMs = Int32(tailGapMs)
        s.pitch = pitchDefault ? -1 : Int32(pitch)
        s.inflection = inflectionDefault ? -1 : Int32(inflection)
        s.volume = volumeDefault ? -1 : Int32(volume)
        s.headSize = headDefault ? -1 : Int32(headSize)
        s.roughness = roughDefault ? -1 : Int32(roughness)
        s.breathiness = breathDefault ? -1 : Int32(breathiness)
        s.abbreviations = abbreviations
        s.readYears = readYears
        s.builtinDictionary = builtinDictionary
        s.sampleRate = sampleRate
        s.wideband = wideband
        s.loggingEnabled = loggingEnabled
        return s
    }

    private func saveSettings() {
        let s = currentSettings()
        if ClarusSettings.save(s) {
            status = "Settings saved. They apply the next time the voice speaks."
            if s.loggingEnabled {
                ClarusLog.log("app settings saved: \(ClarusLog.settingsSummary(s))", enabled: true, tag: "app")
            }
        } else {
            status = "Settings could not be saved: this build has no writable shared settings folder (a free Apple ID gives no App Groups). In VoiceOver, pick a voice ending in Fast pauses or Long pauses to change the pauses."
        }
    }

    private func speak() {
        let info = Self.allVoices[voiceIndex]
        let s = currentSettings()
        let synth = ClarusSynthesizer(language: info.languageTag)
        _ = synth.setVoice(voiceId: info.voiceId)
        synth.useDictionary(ClarusDictionaryStore.entries(for: info.languageTag))
        synth.set(CLARUS_PARAM_GENDER, info.gender)
        synth.set(CLARUS_PARAM_HEAD_SIZE, s.headSize >= 0 ? s.headSize : info.headSize)
        synth.set(CLARUS_PARAM_PITCH, s.pitch >= 0 ? s.pitch : info.pitch)
        synth.set(CLARUS_PARAM_PITCH_RANGE, s.inflection >= 0 ? s.inflection : info.pitchRange)
        synth.set(CLARUS_PARAM_ROUGHNESS, s.roughness >= 0 ? s.roughness : info.roughness)
        synth.set(CLARUS_PARAM_BREATHINESS, s.breathiness >= 0 ? s.breathiness : info.breathiness)
        synth.set(CLARUS_PARAM_RATE, SpeechRate.clarusRate(forPercent: 100, scale: s.rateScale))
        synth.set(CLARUS_PARAM_VOLUME, s.volume >= 0 ? s.volume : info.volume)
        synth.set(CLARUS_PARAM_CLARITY, s.clarity)
        synth.set(CLARUS_PARAM_PAUSE_SCALE, max(50, min(250, s.pauseScale)))
        synth.set(CLARUS_PARAM_ABBREVIATIONS, s.abbreviations ? 1 : 0)
        synth.set(CLARUS_PARAM_READ_YEARS, s.readYears ? 1 : 0)
        synth.set(CLARUS_PARAM_BUILTIN_DICTIONARY, s.builtinDictionary ? 1 : 0)
        let hz = s.effectiveSampleRate
        let collected = synth.render(text, ssml: false, sampleRate: hz, wideband: s.wideband)
        player.play(collected.samples, sampleRate: Double(hz))
        status = "Speaking with \(info.displayName) (\(info.languageTag)) at \(hz) Hz"
        if s.loggingEnabled {
            ClarusLog.log("app preview speak voice=\(info.identifier) tag=\(info.languageTag) hz=\(hz)\n"
                          + "settings: \(ClarusLog.settingsSummary(s))\n"
                          + "text: \(text)\n"
                          + ClarusLog.audioSummary(collected.samples, sampleRate: Double(hz), label: "preview"),
                          enabled: true, tag: "app")
        }
    }
}
