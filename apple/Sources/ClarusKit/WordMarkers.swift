/*
 * WordMarkers.swift -- Clarus's sample-exact mark events to the system's
 * AVSpeechSynthesisMarker, for Braille and the VoiceOver cursor.
 *
 * SSMLRewrite puts a <mark name="wN"/> before every word of the document;
 * Clarus reports each mark with the number of samples that came before it, and
 * `words[N]` is that word's range in the original SSML. A marker's byte sample
 * offset is a byte offset into the audio the unit outputs (4 bytes per Float32
 * sample at the 22050 Hz the unit renders).
 */
import AVFoundation
import Foundation

public enum WordMarkers {

    public static func build(marks: [(name: String, offset: UInt64)],
                             words: [NSRange],
                             bytesPerSample: Int = 4) -> [AVSpeechSynthesisMarker] {
        var out: [AVSpeechSynthesisMarker] = []
        out.reserveCapacity(marks.count)
        for m in marks {
            let byteOffset = Int(m.offset &* UInt64(bytesPerSample))
            if m.name.hasPrefix("w"), let idx = Int(m.name.dropFirst()),
               idx >= 0, idx < words.count {
                let marker = AVSpeechSynthesisMarker(
                    markerType: .word,
                    forTextRange: words[idx],
                    atByteSampleOffset: byteOffset)
                out.append(marker)
            } else if !m.name.isEmpty {
                // A document's own <mark name="..."/> becomes a bookmark marker at the same
                // sample offset, so hosts can act on the document's bookmarks.
                if #available(macOS 14.0, iOS 17.0, *) {
                    out.append(AVSpeechSynthesisMarker(bookmarkName: m.name,
                                                       atByteSampleOffset: byteOffset))
                }
            }
        }
        return out
    }
}
