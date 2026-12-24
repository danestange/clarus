/*
 * ClarusSettings -- the settings the host app writes and the speech extension
 * reads, as one JSON file in a shared App Group container.
 *
 * A file, not UserDefaults(suiteName:), because cfprefsd is not reliable about
 * flushing group defaults across processes (the lesson from DECTalkApple).
 *
 * Voice parameters are -1 when the chosen voice's own value is used (every
 * Clarus voice has its own pitch, range, roughness, breathiness, head size,
 * volume and rate); everything else is the engine's documented default.
 */
import Foundation

public enum ClarusSettings {

    // On macOS a Team-ID-prefixed group is granted to any app signed by the
    // team; iOS requires the "group." form. Change both to your own group.
    #if os(macOS)
    public static let appGroup = "88Z55GZ4J2.group.com.clarus.app"
    #else
    /// The App Group the signed build actually grants. Xcode-signed builds use group.com.clarus.app;
    /// iLoader appends the team id to the bundle id when signing, so its group is
    /// group.com.clarus.app.<team id>, listed in the embedded provisioning profile.
    public static let appGroup: String = {
        var candidates = ClarusSharedKeychain.profileAppGroups
        if let team = ClarusSharedKeychain.teamPrefix {
            candidates.append("group.com.clarus.app." + team)
        }
        candidates.append("group.com.clarus.app")
        for g in candidates where !g.isEmpty {
            if FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: g) != nil {
                return g
            }
        }
        return "group.com.clarus.app"
    }()
    #endif

    /// Output sample rates Clarus makes (hertz); 22050 is the default here.
    public static let sampleRates = [8000, 11025, 16000, 22050, 32000, 44100, 48000]

    public struct Values: Codable, Equatable {
        // Speaking
        public var rateScale: Double = 1.0      // multiplies the system's own rate
        public var clarity: Int32 = 0           // 0 natural, 1 crisp consonants, 2 full clarity
        public var pauseScale: Int32 = 100      // 50..250 % of Clarus's own punctuation and phrase pauses

        // The eight voice parameters; -1 means the voice's own value.
        public var pitch: Int32 = -1
        public var inflection: Int32 = -1       // CLARUS_PARAM_PITCH_RANGE
        public var volume: Int32 = -1
        public var headSize: Int32 = -1
        public var roughness: Int32 = -1
        public var breathiness: Int32 = -1

        // Reading
        public var abbreviations: Bool = false  // expand the abbreviation table
        public var readYears: Bool = true       // "1984" as nineteen eighty-four
        public var builtinDictionary: Bool = true

        // Output
        public var sampleRate: Int = 22050
        public var wideband: Bool = true        // above 11025 Hz: add the top band

        public init() {}

        // Missing keys take their defaults, so an older settings file still loads.
        public init(from decoder: Decoder) throws {
            let d = try decoder.container(keyedBy: CodingKeys.self)
            let def = Values()
            rateScale = try d.decodeIfPresent(Double.self, forKey: .rateScale) ?? def.rateScale
            clarity = try d.decodeIfPresent(Int32.self, forKey: .clarity) ?? def.clarity
            pauseScale = try d.decodeIfPresent(Int32.self, forKey: .pauseScale) ?? def.pauseScale
            pitch = try d.decodeIfPresent(Int32.self, forKey: .pitch) ?? def.pitch
            inflection = try d.decodeIfPresent(Int32.self, forKey: .inflection) ?? def.inflection
            volume = try d.decodeIfPresent(Int32.self, forKey: .volume) ?? def.volume
            headSize = try d.decodeIfPresent(Int32.self, forKey: .headSize) ?? def.headSize
            roughness = try d.decodeIfPresent(Int32.self, forKey: .roughness) ?? def.roughness
            breathiness = try d.decodeIfPresent(Int32.self, forKey: .breathiness) ?? def.breathiness
            abbreviations = try d.decodeIfPresent(Bool.self, forKey: .abbreviations) ?? def.abbreviations
            readYears = try d.decodeIfPresent(Bool.self, forKey: .readYears) ?? def.readYears
            builtinDictionary = try d.decodeIfPresent(Bool.self, forKey: .builtinDictionary) ?? def.builtinDictionary
            sampleRate = try d.decodeIfPresent(Int.self, forKey: .sampleRate) ?? def.sampleRate
            wideband = try d.decodeIfPresent(Bool.self, forKey: .wideband) ?? def.wideband
        }

        /// The sample rate to use, falling back to 22050 for a value the engine
        /// does not make.
        public var effectiveSampleRate: Int {
            ClarusSettings.sampleRates.contains(sampleRate) ? sampleRate : 22050
        }
    }

    /// The App Group container, or the directory in $CLARUS_APP_GROUP_DIR
    /// (for tests and command-line tools, which carry no entitlement).
    public static var containerURL: URL? {
        if let dir = ProcessInfo.processInfo.environment["CLARUS_APP_GROUP_DIR"], !dir.isEmpty {
            return URL(fileURLWithPath: dir)
        }
        return FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: appGroup)
    }

    public static var fileURL: URL? {
        containerURL?.appendingPathComponent("clarus-settings.json")
    }

    /// Whether the App Group container is there and writable. False on an iPhone sideloaded
    /// with a free Apple ID, which gets no App Group.
    public static let appGroupWritable: Bool = {
        guard let dir = containerURL else { return false }
        let probe = dir.appendingPathComponent(".clarus-write-probe-\(UUID().uuidString)")
        do {
            try Data().write(to: probe)
            try? FileManager.default.removeItem(at: probe)
            return true
        } catch {
            return false
        }
    }()

    /// Whether settings can reach the voice extension: the App Group folder, or a shared
    /// keychain item on a free-Apple-ID build. False means the extension offers pause presets
    /// as voices instead of reading the app's slider.
    public static var sharedAvailable: Bool { appGroupWritable || ClarusSharedKeychain.available }

    /// Short description of how the app shares settings with the voice extension (for the app's
    /// settings screen on iOS, where a free Apple ID has no App Group).
    public static var sharedChannelDescription: String {
        if appGroupWritable { return "App Group" }
        if ClarusSharedKeychain.available { return "Keychain" }
        if ClarusSharedKeychain.teamPrefix != nil {
            return "not shared: keychain group \(ClarusSharedKeychain.accessGroup ?? "-") refused"
        }
        return "not shared: no team prefix (pause presets only)"
    }

    public static func load() -> Values {
        if let url = fileURL, let data = try? Data(contentsOf: url),
           let v = try? JSONDecoder().decode(Values.self, from: data) {
            return v
        }
        if let data = ClarusSharedKeychain.read("settings"),
           let v = try? JSONDecoder().decode(Values.self, from: data) {
            return v
        }
        return Values()
    }

    /// Writes the settings; true if they reached storage. False means the app has neither the
    /// App Group container nor the shared keychain item (an ad-hoc macOS build or a free Apple ID).
    @discardableResult
    public static func save(_ v: Values) -> Bool {
        guard let data = try? JSONEncoder().encode(v) else { return false }
        if appGroupWritable, let url = fileURL {
            do {
                try FileManager.default.createDirectory(at: url.deletingLastPathComponent(),
                                                        withIntermediateDirectories: true)
                try data.write(to: url, options: .atomic)
                return true
            } catch {
                NSLog("ClarusSettings: save to %@ failed: %@", url.path, String(describing: error))
            }
        }
        return ClarusSharedKeychain.write("settings", data)
    }
}
