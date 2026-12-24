/*
 * DictionaryView -- the user pronunciation dictionary editor.
 *
 * Entries are shared with the speech extension through the App Group file
 * (ClarusDictionaryStore): the extension reads them on its next request.
 * "Says" is what Clarus reads in place of the word: other words, or a
 * pronunciation in Clarus's phonetic notation.
 */
import SwiftUI

struct DictionaryView: View {
    let languageTag: String

    @State private var entries: [String: String] = [:]
    @State private var newWord: String = ""
    @State private var newSays: String = ""
    @State private var message: String = ""
    @StateObject private var player = ClarusPlayer()

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Dictionary - \(languageTag)").font(.title2).bold()
            Text("Changes apply the next time the voice speaks. Leave the voice menu and speak again if VoiceOver is running.")
                .font(.callout)
                .fixedSize(horizontal: false, vertical: true)

            List {
                ForEach(entries.keys.sorted(), id: \.self) { word in
                    HStack {
                        Text(word).bold()
                        Text("->").foregroundColor(.secondary)
                        Text(entries[word] ?? "")
                        Spacer()
                        Button("Listen") { listen(word: word) }
                        Button("Remove") { remove(word) }
                    }
                }
            }
            .frame(minHeight: 180)
            .border(Color.secondary.opacity(0.3))

            HStack {
                TextField("Word", text: $newWord)
                    .frame(width: 150)
                TextField("Says (words or `[.1klE.0r@s])", text: $newSays)
                Button("Add") { add() }
            }

            if !message.isEmpty {
                Text(message).font(.caption).foregroundColor(.secondary)
            }
        }
        .padding()
        .onAppear { entries = ClarusDictionaryStore.entries(for: languageTag) }
    }

    private func add() {
        let word = newWord.trimmingCharacters(in: .whitespacesAndNewlines)
        let says = newSays.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !word.isEmpty, !says.isEmpty else { return }
        entries[word] = says
        ClarusDictionaryStore.setEntries(entries, for: languageTag)
        newWord = ""
        newSays = ""
        message = "Added \"\(word)\"."
        ClarusLog.log("app dictionary[\(languageTag)] add \"\(word)\" -> \"\(says)\" (entries=\(entries.count))",
                      enabled: ClarusSettings.load().loggingEnabled, tag: "app")
    }

    private func remove(_ word: String) {
        entries.removeValue(forKey: word)
        ClarusDictionaryStore.setEntries(entries, for: languageTag)
        message = "Removed \"\(word)\"."
        ClarusLog.log("app dictionary[\(languageTag)] remove \"\(word)\" (entries=\(entries.count))",
                      enabled: ClarusSettings.load().loggingEnabled, tag: "app")
    }

    /// Speaks the word with the dictionary, and shows how Clarus reads it.
    private func listen(word: String) {
        let synth = ClarusSynthesizer(language: languageTag)
        synth.useDictionary(entries)
        let phonemes = synth.phonemize(word) ?? ""
        message = "\"\(word)\" reads: \(phonemes)"
        let samples = synth.render(word, ssml: false, sampleRate: 22050).samples
        player.play(samples)
        ClarusLog.log("app dictionary[\(languageTag)] listen \"\(word)\" phonemes=\(phonemes) "
                      + ClarusLog.audioSummary(samples, sampleRate: 22050, label: "audio"),
                      enabled: ClarusSettings.load().loggingEnabled, tag: "app")
    }
}
