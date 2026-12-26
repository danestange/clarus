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
    private static let relayPrefix = "logq."
    private static var relayCounter = 0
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
        return String(format: "rateScale=%.2f clarity=%d pause=%d sentenceGap=%d "
                      + "inlineBreak=%d pitch=%d inflection=%d volume=%d headSize=%d "
                      + "roughness=%d breathiness=%d abbreviations=%d readYears=%d "
                      + "builtinDictionary=%d sampleRate=%d wideband=%d logging=%d",
                      s.rateScale, s.clarity, s.pauseScale, s.sentenceGapMs,
                      s.inlineBreakScale, s.pitch, s.inflection, s.volume,
                      s.headSize, s.roughness, s.breathiness, s.abbreviations ? 1 : 0,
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
        if let url = resolvedFileURL {
            try? FileManager.default.removeItem(at: url)
        }
        // Drop any extension chunks not yet merged, so they do not reappear after Clear.
        for item in ClarusSharedKeychain.items(prefix: relayPrefix) {
            ClarusSharedKeychain.remove(item.account)
        }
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
        if ClarusSharedKeychain.available {
            _ = ClarusSharedKeychain.write("extension-status", Data(text.utf8))
        }
        NSLog("Clarus[voice-status] keychain=%d accessGroup=%@", ClarusSharedKeychain.available ? 1 : 0,
              ClarusSharedKeychain.accessGroup ?? "nil")
    }

    public static func extensionStatus() -> String {
        for url in [statusFileURL, fallbackStatusFileURL].compactMap({ $0 }) {
            if let data = try? Data(contentsOf: url),
               let text = String(data: data, encoding: .utf8), !text.isEmpty {
                return text
            }
        }
        if let data = ClarusSharedKeychain.read("extension-status"),
           let text = String(data: data, encoding: .utf8), !text.isEmpty {
            return text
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
        // Let the other process append even if the sandbox uses POSIX file ownership.
        chmod(url.path, 0o666)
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
        if wrote == data.count {
            chmod(url.path, 0o666)
        }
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

    /// Publisher used by the extension when its App Group write is denied: split the block into
    /// small keychain chunks the app can pull and append to its own App Group log.
    private static func publishRelay(_ block: String) {
        guard ClarusSharedKeychain.available else {
            NSLog("Clarus[log] relay unavailable: keychain accessGroup=%@",
                  ClarusSharedKeychain.accessGroup ?? "nil")
            return
        }
        let data = Data(block.utf8)
        let stamp = String(format: "%020.6f", Date().timeIntervalSince1970)
        lock.lock()
        relayCounter += 1
        let seq = relayCounter
        lock.unlock()
        var offset = 0
        var chunkIndex = 0
        var written: [String] = []
        while offset < data.count {
            let end = min(offset + 2048, data.count)
            let account = String(format: "%@%@.%08d.%08d.%06d", relayPrefix, stamp, getpid(), seq, chunkIndex)
            if !ClarusSharedKeychain.write(account, Data(data[offset..<end])) {
                NSLog("Clarus[log] relay write failed at chunk %d of %d bytes", chunkIndex, data.count)
                for a in written { ClarusSharedKeychain.remove(a) }
                return
            }
            written.append(account)
            offset = end
            chunkIndex += 1
        }
    }

    /// Called by the app (Developer screen, viewer refresh, launch) to pull any extension
    /// log chunks left in the shared keychain and append them to the app's log file.
    public static func syncFromRelay() {
        guard ClarusSharedKeychain.available else { return }
        let items = ClarusSharedKeychain.items(prefix: relayPrefix)
        guard !items.isEmpty else { return }
        var combined = Data()
        for item in items { combined.append(item.data) }
        let text = String(decoding: combined, as: UTF8.self)
        lock.lock()
        defer { lock.unlock() }
        guard let url = fileURL ?? fallbackFileURL else { return }
        resolvedLock.lock()
        cachedResolvedURL = url
        resolvedLock.unlock()
        guard append(text, to: url) else { return }
        for item in items { ClarusSharedKeychain.remove(item.account) }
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
            // The fallback file is in this process's own container, which the app cannot read.
            // Relay the block through the shared keychain so the app can show it while offline.
            if let fallback = fallbackFileURL, url.path == fallback.path {
                publishRelay(block)
            }
            return
        }
    }
}
