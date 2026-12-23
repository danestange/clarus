/*
 * SpeechRate.swift -- VoiceOver's speaking rate, in Clarus's rate parameter.
 *
 * VoiceOver sends the rate as an SSML prosody percentage. Its slider is not
 * linear in that percentage: 100% is normal speed, the lower half of the
 * slider sends 0...100% and the upper half 100...400% (the curve ReLoq-Apple
 * and ClassicVoices measured on iOS). A slider position becomes a speed factor
 * on a log scale, 3^(r/10) for r in -10...18 (SAPI 5's scale): 100% is 1x,
 * 50% is 0.58x, 400% is 7.2x.
 *
 * Clarus's own rate parameter (0..250) maps to words a minute by the curve in
 * src/ssml/ssml_value.c, ssml_wpm_to_speed: (14v^2 + 1406v + 70250) / 1000,
 * where 50 is about 176 words a minute. The speed factor scales that natural
 * speed, and the words a minute are inverted through Clarus's own curve.
 */
import Foundation

public enum SpeechRate {

    /// Clarus's natural speed: rate parameter 50 in its words-a-minute curve.
    public static let naturalWPM: Double = 175.55

    /// VoiceOver's SSML percentage ("100%" is normal) to its slider fraction 0...1.
    public static func sliderFraction(forPercent p: Double) -> Double {
        let x = max(0.0, min(600.0, p))
        let f = x <= 100.0 ? (x / 100.0) * 0.5 : 0.5 + ((x - 100.0) / 300.0) * 0.5
        return min(1.0, max(0.0, f))
    }

    /// Slider fraction to a speed factor: 3^(r/10), r in -10...18. 1.0 at 100%.
    public static func speedFactor(forPercent p: Double) -> Double {
        let f = sliderFraction(forPercent: p)
        let r = f <= 0.5 ? -10.0 * (1.0 - f / 0.5) : 18.0 * ((f - 0.5) / 0.5)
        return pow(3.0, r / 10.0)
    }

    /// Words a minute for a VoiceOver percentage; `scale` is the user's rate scale.
    public static func wpm(forPercent p: Double, scale: Double = 1.0) -> Int {
        let w = naturalWPM * speedFactor(forPercent: p) * scale
        return Int(min(1297.0, max(70.0, w.rounded())))
    }

    /// Clarus's rate parameter (0..250) whose words-a-minute curve is nearest `target`.
    public static func clarusRate(forWPM target: Double) -> Int32 {
        var best: Int32 = 50
        var bestDiff = Double.greatestFiniteMagnitude
        for v in 0...250 {
            let d = Double(v)
            let w = (14.0 * d * d + 1406.0 * d + 70250.0) / 1000.0
            let diff = abs(w - target)
            if diff < bestDiff { bestDiff = diff; best = Int32(v) }
        }
        return best
    }

    /// Clarus's rate parameter for a VoiceOver percentage.
    public static func clarusRate(forPercent p: Double, scale: Double = 1.0) -> Int32 {
        clarusRate(forWPM: Double(wpm(forPercent: p, scale: scale)))
    }

    /// The fraction of a pause's written length that the engine keeps at Clarus rate parameter `r`
    /// (src/model/vstate.c speed_percent with clarus_units_pct_tab: k = 50 + (rate*100 - 5000)/200,
    /// P = round(100 e^((50-k)/25)) percent). At rate 50 it is 1; at rate 146 (about 575 wpm,
    /// VoiceOver 280%) it is only 0.15, which crushed VoiceOver's own 60/250 ms breaks.
    public static func pauseFraction(forRate r: Int32) -> Double {
        let s_h = Int(r) * 100
        let k = max(0, min(150, 50 + (s_h - 5000) / 200))
        let pct = (100.0 * exp(Double(50 - k) / 25.0)).rounded()
        return max(0.01, pct / 100.0)
    }
}
