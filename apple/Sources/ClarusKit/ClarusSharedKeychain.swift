/*
 * ClarusSharedKeychain.swift -- settings and dictionary storage when the App
 * Group container is not available. A free Apple ID on iOS gets no App Group;
 * its development provisioning profile's keychain-access-groups wildcard lets
 * the app and its extension share a keychain item instead. All methods return
 * false / nil when neither the profile nor the keychain group allows it.
 */
import Darwin
import Foundation
import Security

public enum ClarusSharedKeychain {
    private static let service = "com.clarus.shared"

    /// The app's embedded provisioning profile (iLoader and Xcode both put one in the bundle).
    static let embeddedProfile: [String: Any]? = {
        var urls: [URL] = []
        if let u = Bundle.main.url(forResource: "embedded", withExtension: "mobileprovision") {
            urls.append(u)
        }
        let bundleURL = Bundle.main.bundleURL
        if bundleURL.pathExtension == "appex" {
            let app = bundleURL.deletingLastPathComponent().deletingLastPathComponent()
            urls.append(app.appendingPathComponent("embedded.mobileprovision"))
        }
        for url in urls {
            guard let data = try? Data(contentsOf: url),
                  let text = String(data: data, encoding: .isoLatin1),
                  let start = text.range(of: "<plist"),
                  let end = text.range(of: "</plist>") else { continue }
            let plistData = Data(text[start.lowerBound..<end.upperBound].utf8)
            if let plist = (try? PropertyListSerialization.propertyList(from: plistData,
                                                                        format: nil)) as? [String: Any] {
                return plist
            }
        }
        return nil
    }()

    /// The App Groups the provisioning profile grants (iLoader names it group.<bundle id>.<team id>:
    /// it appends the team id to the bundle id when signing, so the hardcoded group would not match).
    static let profileAppGroups: [String] = {
        guard let e = embeddedProfile?["Entitlements"] as? [String: Any] else { return [] }
        return (e["com.apple.security.application-groups"] as? [String])
            ?? (e["application-groups"] as? [String]) ?? []
    }()

    /// The team prefix from this process's application-identifier entitlement, or from the
    /// embedded provisioning profile, or nil where there is neither (ad-hoc macOS, simulator).
    /// SecTask is declared on macOS but not in the iOS SDK, so call it through dlsym where it
    /// exists; the entitlement is the only way the free-Apple-ID extension can learn its team.
    static let teamPrefix: String? = {
        typealias CreateFn = @convention(c) (CFAllocator?) -> OpaquePointer?
        typealias ValueFn = @convention(c) (OpaquePointer, CFString, UnsafeMutablePointer<Unmanaged<CFError>?>?) -> Unmanaged<CFTypeRef>?
        let rtldDefault = UnsafeMutableRawPointer(bitPattern: -2)
        if let s1 = dlsym(rtldDefault, "SecTaskCreateFromSelf"),
           let s2 = dlsym(rtldDefault, "SecTaskCopyValueForEntitlement") {
            let create = unsafeBitCast(s1, to: CreateFn.self)
            let value = unsafeBitCast(s2, to: ValueFn.self)
            if let task = create(nil) {
                defer { Unmanaged<AnyObject>.fromOpaque(UnsafeRawPointer(task)).release() }
                if let id = value(task, "application-identifier" as CFString, nil)?.takeRetainedValue() as? String,
                   let team = id.split(separator: ".").first {
                    return String(team)
                }
            }
        }
        if let a = embeddedProfile?["ApplicationIdentifierPrefix"] as? [String], let p = a.first { return p }
        if let t = embeddedProfile?["TeamIdentifier"] as? [String], let p = t.first { return p }
        return nil
    }()

    /// The app's own keychain group; an extension may use it when the development profile's
    /// keychain-access-groups wildcard covers the team.
    static let accessGroup: String? = {
        guard let t = teamPrefix else { return nil }
        return t + ".com.clarus.app"
    }()

    private static func baseQuery(_ account: String) -> [String: Any] {
        var q: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        if let g = accessGroup { q[kSecAttrAccessGroup as String] = g }
        return q
    }

    public static func read(_ account: String) -> Data? {
        var q = baseQuery(account)
        q[kSecReturnData as String] = true
        q[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        return SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess ? out as? Data : nil
    }

    @discardableResult
    public static func write(_ account: String, _ data: Data) -> Bool {
        let base = baseQuery(account)
        let attrs: [String: Any] = [kSecValueData as String: data]
        let st = SecItemUpdate(base as CFDictionary, attrs as CFDictionary)
        if st == errSecItemNotFound {
            var add = base
            add[kSecValueData as String] = data
            return SecItemAdd(add as CFDictionary, nil) == errSecSuccess
        }
        return st == errSecSuccess
    }

    @discardableResult
    public static func remove(_ account: String) -> Bool {
        let st = SecItemDelete(baseQuery(account) as CFDictionary)
        return st == errSecSuccess || st == errSecItemNotFound
    }

    /// True when a keychain item in the shared access group can be written and read back.
    public static let available: Bool = {
        guard accessGroup != nil else { return false }
        let probe = ".clarus-probe-\(UUID().uuidString)"
        guard write(probe, Data([1])) else { return false }
        let ok = read(probe) != nil
        remove(probe)
        return ok
    }()
}
