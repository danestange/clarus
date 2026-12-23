/*
 * AboutView -- what this is, which engine it runs, and the licence and
 * third-party notices Clarus ships with (the MIT licence and NOTICE).
 */
import SwiftUI

struct AboutView: View {
    private var licenseText: String { Self.load("LICENSE") }
    private var noticeText: String { Self.load("NOTICE") }

    private static func load(_ name: String) -> String {
        guard let url = Bundle.main.url(forResource: name, withExtension: nil),
              let text = try? String(contentsOf: url, encoding: .utf8) else {
            return "(\(name) is not in this bundle)"
        }
        return text
    }

    private var version: String {
        let short = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "0"
        return "\(short) (\(build))"
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                Text("Clarus").font(.title).bold()
                Text("Version \(version), engine \(ClarusSynthesizer.engineVersion)")
                    .font(.callout)
                Text("A self-contained formant text-to-speech engine: 15 languages, 120 voices, fixed point, no floating point and no data files at run time. This app and its speech extension make Clarus a system voice for VoiceOver, Spoken Content and AVSpeechSynthesizer.")
                    .font(.callout)
                    .fixedSize(horizontal: false, vertical: true)
                Divider()
                Text("Licence (MIT)").font(.headline)
                Text(licenseText)
                    .font(.system(.caption, design: .monospaced))
                    .textSelection(.enabled)
                Divider()
                Text("Third-party notices").font(.headline)
                Text(noticeText)
                    .font(.system(.caption, design: .monospaced))
                    .textSelection(.enabled)
            }
            .padding()
        }
    }
}
