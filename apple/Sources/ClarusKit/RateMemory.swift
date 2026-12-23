/*
 * RateMemory.swift -- VoiceOver omits the rate on some requests.
 *
 * At its exact default rate iOS sends no rate attribute at all, and it also
 * omits it on the announcement after a voice switch. So an absent rate has to
 * mean something remembered, not whatever was last set globally (the rule
 * ReLoq-Apple measured on iOS):
 *
 *   1. a rate in the request -> that, remembered for this voice and for any;
 *   2. none, but this voice was given one within the last few seconds -> that;
 *   3. none, but any voice was, within the same window -> that;
 *   4. otherwise -> 100% (normal speed).
 *
 * The window keeps a slow utterance from another app from sticking to every
 * later default-rate request. The system may make a new audio unit for each
 * utterance, so the memory is static.
 */
import Foundation

public final class RateMemory {

    public static let shared = RateMemory()

    public var window: TimeInterval = 3.0

    private let lock = NSLock()
    private var byVoice: [String: (percent: Double, at: Date)] = [:]
    private var any: (percent: Double, at: Date)?

    public init() {}

    /// The percentage to speak at, and where it came from: "ssml",
    /// "voiceMemory", "anyMemory" or "default".
    public func percent(explicit: Double?, voice: String,
                        now: Date = Date()) -> (percent: Double, source: String) {
        lock.lock()
        defer { lock.unlock() }
        if let p = explicit {
            byVoice[voice] = (p, now)
            any = (p, now)
            return (p, "ssml")
        }
        if let m = byVoice[voice], now.timeIntervalSince(m.at) <= window {
            return (m.percent, "voiceMemory")
        }
        if let m = any, now.timeIntervalSince(m.at) <= window {
            return (m.percent, "anyMemory")
        }
        return (100, "default")
    }

    public func reset() {
        lock.lock()
        byVoice.removeAll()
        any = nil
        lock.unlock()
    }
}
