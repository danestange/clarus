/*
 * ClarusSharedKeychain.swift -- App Group discovery and the small shared keychain
 * store used to relay the speech extension's log to the app when the extension's
 * App Group write is denied.
 *
 * The App Group is found from the signed app's embedded provisioning profile and
 * this process's entitlements: iLoader appends the team id to the bundle id and
 * grants group.com.clarus.app.<team>. The keychain access group is that same App
 * Group identifier, which securityd lists among the entitled keychain groups on
 * the iPhone (88Z55GZ4J2.*, 88Z55GZ4J2.com.clarus.app.88Z55GZ4J2,
 * group.com.clarus.app.88Z55GZ4J2).
 */
import Darwin
import Foundation
import CoreFoundation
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

    /// The App Groups the provisioning profile grants.
    static let profileAppGroups: [String] = {
        guard let e = embeddedProfile?["Entitlements"] as? [String: Any] else { return [] }
        return (e["com.apple.security.application-groups"] as? [String])
            ?? (e["application-groups"] as? [String]) ?? []
    }()

    /// The team prefix from this process's application-identifier entitlement, or from the
    /// embedded provisioning profile, or nil where there is neither (ad-hoc macOS, simulator).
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

    static let accessGroup: String? = {
        let group = ClarusSettings.appGroup
        return group.isEmpty ? nil : group
    }()

    private static func baseQuery(_ account: String? = nil) -> [String: Any] {
        var q: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
        ]
        if let account = account { q[kSecAttrAccount as String] = account }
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
        let attrs: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlock,
        ]
        let st = SecItemUpdate(base as CFDictionary, attrs as CFDictionary)
        if st == errSecItemNotFound {
            var add = base
            add.merge(attrs) { _, new in new }
            return SecItemAdd(add as CFDictionary, nil) == errSecSuccess
        }
        return st == errSecSuccess
    }

    @discardableResult
    public static func remove(_ account: String) -> Bool {
        let st = SecItemDelete(baseQuery(account) as CFDictionary)
        return st == errSecSuccess || st == errSecItemNotFound
    }

    /// All shared items whose account starts with `prefix`, sorted by account name.
    public static func items(prefix: String) -> [(account: String, data: Data)] {
        var q = baseQuery()
        q[kSecReturnAttributes as String] = true
        q[kSecReturnData as String] = true
        q[kSecMatchLimit as String] = kSecMatchLimitAll
        var out: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess else { return [] }
        let rows: [[String: Any]]
        if let arr = out as? [[String: Any]] { rows = arr }
        else if let one = out as? [String: Any] { rows = [one] }
        else { return [] }
        var result: [(String, Data)] = []
        for row in rows {
            guard let account = row[kSecAttrAccount as String] as? String,
                  account.hasPrefix(prefix),
                  let data = row[kSecValueData as String] as? Data else { continue }
            result.append((account, data))
        }
        return result.sorted { $0.0 < $1.0 }
    }

    /// True when the shared keychain item can be written and read back.
    public static let available: Bool = {
        guard accessGroup != nil else { return false }
        let probe = ".clarus-probe-\(UUID().uuidString)"
        guard write(probe, Data([1])) else { return false }
        let ok = read(probe) != nil
        remove(probe)
        return ok
    }()
}
