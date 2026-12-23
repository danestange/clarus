/*
 * RenderStream.swift -- hand-off between the synthesis thread (producer, the
 * Clarus event handler) and the audio unit's render block (consumer), so
 * audio starts playing while the rest of the utterance is still being made.
 *
 * Every utterance gets a generation number. A new request or a cancel bumps
 * it, so the old producer's next append fails (Clarus's handler then returns
 * CLARUS_STOP and the engine call returns at once) and the render block
 * reports completion.
 *
 * The buffer is bounded: the producer blocks in append() while the host is not
 * pulling, so a paused utterance holds at most `highWater` samples (10 s at
 * 22050 Hz, 880 KB) instead of the whole read. The render block waits up to
 * `readWait` for the first samples of an utterance and then returns zeros
 * (underrun) rather than stalling the audio thread.
 */
import Foundation

final class RenderStream {

    /// Samples the producer may run ahead of the host.
    static let highWater = 22050 * 10

    private let cond = NSCondition()
    private var buffer: [Float32] = []
    private var head = 0
    private var gen: UInt64 = 0
    private var finished = true
    private var cancelled = false

    /// Starts a new utterance, discarding what is left of the previous one.
    func begin() -> UInt64 {
        cond.lock()
        defer { cond.broadcast(); cond.unlock() }
        gen &+= 1
        buffer.removeAll(keepingCapacity: true)
        head = 0
        finished = false
        cancelled = false
        return gen
    }

    /// True while utterance `g` is the current one and not cancelled.
    func isLive(_ g: UInt64) -> Bool {
        cond.lock()
        defer { cond.unlock() }
        return g == gen && !cancelled
    }

    /// Appends audio from the producer. Blocks while the host is behind the
    /// high-water mark. Returns false when the utterance was replaced or
    /// cancelled; the caller then stops the engine.
    func append(_ g: UInt64, _ samples: UnsafePointer<Float32>, _ count: Int) -> Bool {
        cond.lock()
        defer { cond.unlock() }
        var offset = 0
        while offset < count {
            if g != gen || cancelled { return false }
            let queued = buffer.count - head
            if queued >= Self.highWater {
                cond.wait(until: Date(timeIntervalSinceNow: 0.05))
                continue
            }
            let n = min(Self.highWater - queued, count - offset)
            buffer.append(contentsOf: UnsafeBufferPointer(start: samples + offset, count: n))
            offset += n
            cond.broadcast()
        }
        return true
    }

    /// The producer is done with utterance `g`.
    func finish(_ g: UInt64) {
        cond.lock()
        if g == gen { finished = true }
        cond.broadcast()
        cond.unlock()
    }

    /// Cancels the current utterance: the render block completes once it has
    /// drained what was already handed over (nothing, after this).
    func cancel() {
        cond.lock()
        cancelled = true
        finished = true
        buffer.removeAll(keepingCapacity: true)
        head = 0
        cond.broadcast()
        cond.unlock()
    }

    /// The render block: fills `out` (already zeroed by the caller) with up to `frames`
    /// samples. It waits for a FULL buffer while the producer is still making audio: a short
    /// buffer would be zero-padded by the host and heard as a click (the crackle this had
    /// when Clarus's chunk was smaller than the host's frame count). Only when the utterance
    /// is finished or cancelled is the last, shorter piece handed back (zero-padded once).
    func read(into out: UnsafeMutablePointer<Float32>, frames: Int, wait: TimeInterval) -> (count: Int, done: Bool) {
        cond.lock()
        defer { cond.unlock() }
        let giveUp = Date(timeIntervalSinceNow: 2.0)
        while buffer.count - head < frames && !finished && !cancelled {
            if Date() >= giveUp { break }        // the producer is stuck: hand back what there is
            _ = cond.wait(until: Date(timeIntervalSinceNow: wait))
        }
        let available = buffer.count - head
        let n = min(available, frames)
        if n > 0 {
            buffer.withUnsafeBufferPointer { src in
                out.update(from: src.baseAddress! + head, count: n)
            }
            head += n
        }
        if head > 16384 && head * 2 >= buffer.count {
            buffer.removeFirst(head)
            head = 0
        }
        let done = (finished || cancelled) && head >= buffer.count
        if done {
            buffer.removeAll(keepingCapacity: true)
            head = 0
        }
        cond.broadcast()          // room for a producer waiting on the high-water mark
        return (n, done)
    }

}
