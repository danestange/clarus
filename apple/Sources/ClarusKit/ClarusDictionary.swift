/*
 * ClarusDictionary.swift -- the user's pronunciation dictionary, shared by the
 * host app (which edits it) and the speech extension (which speaks with it).
 *
 * One JSON file in the App Group container:
 *   { "en-US": { "Clarus": "`[.1klE.0r@s]", "GNU": "guh new" },
 *     "de-DE": { ... } }
 * Values are what Clarus reads in place of the word: other words, or a
 * pronunciation in its phonetic notation.
 */
import Foundation

public enum ClarusDictionaryStore {

    public static var fileURL: URL? {
        ClarusSettings.containerURL?.appendingPathComponent("clarus-dictionary.json")
    }

    /// The whole dictionary: language tag -> word -> what to say.
    public static func load() -> [String: [String: String]] {
        if let url = fileURL, let data = try? Data(contentsOf: url),
           let d = try? JSONDecoder().decode([String: [String: String]].self, from: data) {
            return d
        }
        if let data = ClarusSharedKeychain.read("dictionary"),
           let d = try? JSONDecoder().decode([String: [String: String]].self, from: data) {
            return d
        }
        return [:]
    }

    public static func save(_ dictionary: [String: [String: String]]) {
        guard let data = try? JSONEncoder().encode(dictionary) else { return }
        if ClarusSettings.appGroupWritable, let url = fileURL {
            try? data.write(to: url, options: .atomic)
            return
        }
        ClarusSharedKeychain.write("dictionary", data)
    }

    public static func entries(for language: String) -> [String: String] {
        load()[language] ?? [:]
    }

    public static func setEntries(_ entries: [String: String], for language: String) {
        var all = load()
        if entries.isEmpty { all.removeValue(forKey: language) } else { all[language] = entries }
        save(all)
    }
}
