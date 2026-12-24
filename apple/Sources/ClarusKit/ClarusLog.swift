/*
 * ClarusLog -- developer logging shared by the host app and the speech extension.
 *
 * When "Developer logging" is on, the extension writes every speech request (the raw
 * VoiceOver SSML, the rewritten SSML, settings, rate/pause decisions, timing and the
 * rendered audio summary) and the app writes settings, dictionary and preview actions.
 * The app views, copies or shares its file in the App Group. On a sideloaded free-Apple-ID
 * build the extension's sandbox may deny writing the App Group file; it then writes to
 * its own Library/Caches/clarus-developer.log, which apple/scripts/pull-phone-log.sh
 * pulls over USB with afcclient.
 *
 * Off by default because it contains the text Clarus speaks. While on it has no size
 * limit; Clear Log empties it, and off writes nothing.
 */
import Foundation
#if canImport(Darwin)
import Darwin
#endif

public enum ClarusLog {

    /// The shared log file: App Group container when there is one, else the process's caches.
    public static var fileURL: URL? {
        if let dir = ClarusSettings.containerURL {
            return dir.appendingPathComponent("clarus-developer.log")
        }
        return fallbackFileURL
    }

    /// Where the extension falls back when its App Group file is denied by the sandbox.
    public static var fallbackFileURL: URL? {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first?
            .appendingPathComponent("clarus-developer.log")
    }

    public static var path: String { resolvedFileURL?.path ?? "(no writable folder)" }

    private static let resolvedLock = NSLock()
    private static var cachedResolvedURL: URL?

    /// The location this process last wrote to successfully.
    public static var resolvedFileURL: URL? {
        resolvedLock.lock()
        defer { resolvedLock.unlock() }
        return cachedResolvedURL ?? fileURL ?? fallbackFileURL
    }

    public static var byteCount: Int {
        guard let url = resolvedFileURL,
              let attrs = try? FileManager.default.attributesOfItem(atPath: url.path),
              let size = attrs[.size] as? NSNumber else { return 0 }
        return size.intValue
    }

    public static var exists: Bool {
        guard let url = resolvedFileURL else { return false }
        return FileManager.default.fileExists(atPath: url.path)
    }

    private static let lock = NSLock()
    private static let stampFormatter: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return f
    }()

    public static func timestamp() -> String {
        lock.lock()
        defer { lock.unlock() }
        return stampFormatter.string(from: Date())
    }

    /// Writes one block when logging is enabled. Never throws: logging must never break speech.
    public static func log(_ message: String, enabled: Bool, tag: String = "app") {
        guard enabled else { return }
        write("===== \(timestamp()) [\(tag)] pid=\(getpid()) =====\n\(message)\n")
        NSLog("Clarus[\(tag)] %@", message)
    }

    /// A concise one-line description of the shared settings, used in app and extension log entries.
    public static func settingsSummary(_ s: ClarusSettings.Values) -> String {
        return String(format: "rateScale=%.2f clarity=%d pause=%d roleGap=%d groupGap=%d "
                      + "sentenceGap=%d tailGap=%d pitch=%d inflection=%d volume=%d headSize=%d "
                      + "roughness=%d breathiness=%d abbreviations=%d readYears=%d "
                      + "builtinDictionary=%d sampleRate=%d wideband=%d logging=%d",
                      s.rateScale, s.clarity, s.pauseScale, s.nameRoleGapMs, s.groupGapMs,
                      s.sentenceGapMs, s.tailGapMs, s.pitch, s.inflection, s.volume, s.headSize,
                      s.roughness, s.breathiness, s.abbreviations ? 1 : 0,
                      s.readYears ? 1 : 0, s.builtinDictionary ? 1 : 0, s.sampleRate,
                      s.wideband ? 1 : 0, s.loggingEnabled ? 1 : 0)
    }

    public static func read() -> String {
        guard let url = resolvedFileURL, let data = try? Data(contentsOf: url) else { return "" }
        return String(decoding: data, as: UTF8.self)
    }

    public static func clear() {
        lock.lock()
        defer { lock.unlock() }
        guard let url = resolvedFileURL else { return }
        try? FileManager.default.removeItem(at: url)
    }

    public static var statusFileURL: URL? {
        ClarusSettings.containerURL?.appendingPathComponent("clarus-extension-status.txt")
    }

    private static var fallbackStatusFileURL: URL? {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first?
            .appendingPathComponent("clarus-extension-status.txt")
    }

    /// A small status record the extension leaves at startup (version, paths, settings it sees),
    /// even with logging off. It contains no spoken text.
    public static func publishExtensionStatus(_ text: String) {
        let line = text.replacingOccurrences(of: "\n", with: " | ")
        NSLog("Clarus[voice-status] %@", line)
        if let url = statusFileURL {
            do {
                try FileManager.default.createDirectory(at: url.deletingLastPathComponent(),
                                                        withIntermediateDirectories: true)
                try Data(text.utf8).write(to: url, options: .atomic)
            } catch {
                NSLog("Clarus[voice-status] status file write failed at %@: %@", url.path,
                      String(describing: error))
            }
        }
        if let url = fallbackStatusFileURL {
            try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(),
                                                     withIntermediateDirectories: true)
            try? Data(text.utf8).write(to: url, options: .atomic)
        }
    }

    public static func extensionStatus() -> String {
        for url in [statusFileURL, fallbackStatusFileURL].compactMap({ $0 }) {
            if let data = try? Data(contentsOf: url),
               let text = String(data: data, encoding: .utf8), !text.isEmpty {
                return text
            }
        }
        return "(no extension status yet)"
    }

    /// Makes sure the file exists (with a short placeholder) so Share always has a URL.
    @discardableResult
    public static func ensureFile() -> URL? {
        lock.lock()
        defer { lock.unlock() }
        guard let url = resolvedFileURL else { return nil }
        try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(),
                                                 withIntermediateDirectories: true)
        if !FileManager.default.fileExists(atPath: url.path) {
            try? Data("(Clarus developer log: no entries yet)\n".utf8).write(to: url)
        }
        return url
    }

    /// A short summary of rendered PCM for the log: duration, peak, leading/trailing
    /// silence and the first few internal silence runs (where the pauses actually are).
    public static func audioSummary(_ samples: [Float32], sampleRate: Double,
                                    label: String = "audio") -> String {
        guard !samples.isEmpty, sampleRate > 0 else { return "\(label): empty" }
        let ms = 1000.0 / sampleRate
        var first = -1
        var last = -1
        var peak: Float = 0
        for i in 0..<samples.count {
            let v = abs(samples[i])
            if v > peak { peak = v }
            if v > 0.0005 {
                if first < 0 { first = i }
                last = i
            }
        }
        if first < 0 {
            return String(format: "%@: %d samples (%.0f ms), silent", label, samples.count,
                          Double(samples.count) * ms)
        }
        var gaps: [(Int, Int)] = []
        var i = 0
        while i < samples.count {
            if abs(samples[i]) <= 0.0005 {
                var j = i
                while j < samples.count && abs(samples[j]) <= 0.0005 { j += 1 }
                let len = j - i
                if len >= Int(0.020 * sampleRate) && i > first && j <= last {
                    gaps.append((i, len))
                }
                i = j
            } else {
                i += 1
            }
        }
        gaps.sort { $0.1 > $1.1 }
        let shown = gaps.prefix(8).map {
            String(format: "%.0f+%.0f", Double($0.0) * ms, Double($0.1) * ms)
        }.joined(separator: ",")
        return String(format: "%@: %d samples (%.0f ms), peak=%.4f, lead=%.0f ms, tail=%.0f ms, gaps_ms=[%@]",
                      label, samples.count, Double(samples.count) * ms, peak,
                      Double(first) * ms, Double(samples.count - 1 - last) * ms, shown)
    }

    // MARK: - File writing

    private static func append(_ block: String, to url: URL) -> Bool {
        let fm = FileManager.default
        try? fm.createDirectory(at: url.deletingLastPathComponent(),
                                withIntermediateDirectories: true)
        #if canImport(Darwin)
        let fd = open(url.path, O_WRONLY | O_CREAT | O_APPEND, 0o644)
        if fd < 0 {
            NSLog("Clarus[log] open failed at %@ errno=%d", url.path, errno)
            return false
        }
        let data = Data(block.utf8)
        let wrote: Int = data.withUnsafeBytes { raw in
            guard let base = raw.baseAddress else { return 0 }
            return Darwin.write(fd, base, raw.count)
        }
        close(fd)
        if wrote != data.count {
            NSLog("Clarus[log] short write at %@ wrote=%d of %d errno=%d", url.path, wrote,
                  data.count, errno)
            return false
        }
        return true
        #else
        do {
            if fm.fileExists(atPath: url.path) {
                let h = try FileHandle(forWritingTo: url)
                h.seekToEndOfFile()
                h.write(Data(block.utf8))
                try h.close()
            } else {
                try Data(block.utf8).write(to: url, options: .atomic)
            }
            return true
        } catch {
            NSLog("Clarus[log] write failed at %@: %@", url.path, String(describing: error))
            return false
        }
        #endif
    }

    private static func write(_ block: String) {
        lock.lock()
        defer { lock.unlock() }
        var candidates: [URL] = []
        resolvedLock.lock()
        if let current = cachedResolvedURL { candidates.append(current) }
        resolvedLock.unlock()
        for url in [fileURL, fallbackFileURL].compactMap({ $0 }) where !candidates.contains(url) {
            candidates.append(url)
        }
        for url in candidates where append(block, to: url) {
            resolvedLock.lock()
            cachedResolvedURL = url
            resolvedLock.unlock()
            return
        }
    }
}
