/*
 * DeveloperLogView -- the Developer section on the Speak tab and the log viewer.
 *
 * The toggle lives in the shared ClarusSettings; the extension and the app append
 * to ClarusLog's file when it is on. The viewer can refresh, copy, share and clear
 * that file, so a bug report can include exactly what VoiceOver sent and what the
 * engine rendered.
 */
import SwiftUI
import AVFoundation
#if os(iOS)
import UIKit
#elseif os(macOS)
import AppKit
#endif

struct DeveloperLogSection: View {
    @Binding var loggingEnabled: Bool
    let onChange: () -> Void

    @State private var showViewer = false
    @State private var info = ""
    @State private var testSynth = AVSpeechSynthesizer()
    @State private var testDelegate = TestSpeechDelegate()

    private var exportURL: URL {
        if let url = ClarusLog.ensureFile() { return url }
        return URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("clarus-developer.log")
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Developer").font(.headline)
            Toggle("Developer logging", isOn: Binding(
                get: { loggingEnabled },
                set: { newValue in
                    loggingEnabled = newValue
                    onChange()
                    if newValue {
                        ClarusLog.log("developer logging enabled (\(Self.appInfo)) "
                                      + "shared=\(ClarusSettings.sharedChannelDescription) "
                                      + "log=\(ClarusLog.path)\n"
                                      + "extension status: \(ClarusLog.extensionStatus())",
                                      enabled: true, tag: "app")
                    }
                    refreshInfo()
                }))
            Text("Records every speech request, the raw and rewritten SSML, settings, timings and rendered audio diagnostics. It contains the text Clarus speaks, so it is off by default. While logging is on it has no size limit; turn it off to stop writing, or use Clear Log to empty it. After installing an updated app, reboot the iPhone once so VoiceOver loads the new speech extension.")
                .font(.caption).foregroundColor(.secondary)
                .fixedSize(horizontal: false, vertical: true)

            HStack(spacing: 12) {
                Button("View Log...") { showViewer = true }
                ShareLink(item: exportURL) {
                    Label("Share Log", systemImage: "square.and.arrow.up")
                }
                Button("Clear Log") {
                    ClarusLog.clear()
                    refreshInfo()
                    info = "Log cleared. \(ClarusLog.path)"
                }
            }
            Button("Test system voice") {
                let system = AVSpeechSynthesisVoice.speechVoices()
                let clarusVoices = system.filter {
                    $0.identifier.lowercased().contains("clarus")
                        || $0.name.lowercased().contains("clarus")
                }
                let id = clarusVoices.first?.identifier
                    ?? Self.allVoiceIDs.first ?? "com.clarus.voice.en-us.adult-female-1"
                let resolved = AVSpeechSynthesisVoice(identifier: id)
                let utterance = AVSpeechUtterance(string: "Clarus extension test.")
                if let v = resolved ?? clarusVoices.first { utterance.voice = v }
                testDelegate.onEvent = { event in
                    guard ClarusSettings.load().loggingEnabled else { return }
                    ClarusLog.log("test system voice \(event) voice=\(utterance.voice?.identifier ?? "nil") "
                                  + "name=\(utterance.voice?.name ?? "nil")", enabled: true, tag: "app")
                }
                testSynth.delegate = testDelegate
                testSynth.speak(utterance)
                let names = clarusVoices.prefix(3).map { "\($0.name) [\($0.identifier)]" }.joined(separator: "; ")
                let report = "System voices: \(system.count) total, \(clarusVoices.count) Clarus "
                    + "(id used: \(id), resolved: \(resolved != nil ? "yes" : "no"))"
                    + (names.isEmpty ? "" : " -- \(names)")
                if ClarusSettings.load().loggingEnabled {
                    ClarusLog.log("test system voice button: \(report)", enabled: true, tag: "app")
                }
                info = report + "\nAsked the voice to say a test phrase. Refresh in a moment."
                DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { refreshInfo() }
            }

            Text(info).font(.caption).foregroundColor(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .onAppear { refreshInfo() }
        .sheet(isPresented: $showViewer) {
            DeveloperLogViewer()
        }
    }

    static var allVoiceIDs: [String] {
        ClarusSynthesizer.voices().map { $0.identifier }
    }

    static var appInfo: String {
        let b = Bundle.main
        let short = b.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?"
        let build = b.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "?"
        return "Clarus \(short) (\(build)) os=\(ProcessInfo.processInfo.operatingSystemVersionString)"
    }

    private func refreshInfo() {
        ClarusLog.syncFromRelay()
        let bytes = ClarusLog.byteCount
        let kb = Double(bytes) / 1024.0
        let ext = ClarusLog.extensionStatus()
        info = String(format: "Log: %.1f KB at %@", kb, ClarusLog.path)
            + "\nExtension: " + ext
    }
}

struct DeveloperLogViewer: View {
    @Environment(\.dismiss) private var dismiss
    @State private var text = ""
    @State private var info = ""
    @State private var copied = false

    private var exportURL: URL {
        if let url = ClarusLog.ensureFile() { return url }
        return URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("clarus-developer.log")
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("Developer log").font(.title2).bold()
                Spacer()
                Button("Refresh") { load() }
                Button(copied ? "Copied" : "Copy") { copyLog() }
                ShareLink(item: exportURL) {
                    Label("Share", systemImage: "square.and.arrow.up")
                }
                Button("Close") { dismiss() }
            }
            Text(info).font(.caption).foregroundColor(.secondary)
                .fixedSize(horizontal: false, vertical: true)

            ScrollView {
                Text(text.isEmpty ? "(No log entries yet. Turn on Developer logging, use the voice, then Refresh.)" : text)
                    .font(.system(.caption, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(8)
            }
            .border(Color.secondary.opacity(0.3))
            .accessibilityLabel("Developer log text")
        }
        .padding()
        #if os(macOS)
        .frame(minWidth: 680, minHeight: 500)
        #else
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        #endif
        .onAppear { load() }
    }

    private func load() {
        ClarusLog.syncFromRelay()
        text = ClarusLog.read()
        copied = false
        let bytes = ClarusLog.byteCount
        info = String(format: "%.1f KB, %d lines -- %@",
                      Double(bytes) / 1024.0,
                      text.isEmpty ? 0 : text.components(separatedBy: "\n").count - 1,
                      ClarusLog.path)
    }

    private func copyLog() {
        if text.isEmpty { load() }
        #if os(iOS)
        UIPasteboard.general.string = text
        #elseif os(macOS)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #endif
        copied = true
    }
}


/// Logs the AVSpeechSynthesizer callbacks of the Developer test button.
final class TestSpeechDelegate: NSObject, AVSpeechSynthesizerDelegate {
    var onEvent: ((String) -> Void)?

    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didStart utterance: AVSpeechUtterance) {
        onEvent?("didStart")
    }
    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didFinish utterance: AVSpeechUtterance) {
        onEvent?("didFinish")
    }
    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didCancel utterance: AVSpeechUtterance) {
        onEvent?("didCancel")
    }
    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didPause utterance: AVSpeechUtterance) {
        onEvent?("didPause")
    }
    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didContinue utterance: AVSpeechUtterance) {
        onEvent?("didContinue")
    }
}
