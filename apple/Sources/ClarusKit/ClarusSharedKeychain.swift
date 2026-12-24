/*
 * ClarusSharedKeychain.swift -- App Group discovery from the signed app's
 * embedded provisioning profile and this process's entitlements.
 *
 * iLoader appends the team id to the bundle id when signing, and assigns the
 * App Group group.com.clarus.app.<team>. The app and extension both need to
 * find that group to share settings and the dictionary. The file name is kept
 * from an earlier keychain-based fallback; there is no keychain storage here.
 */
import Darwin
import Foundation
import CoreFoundation

public enum ClarusSharedKeychain {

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
    /// SecTask is declared on macOS but not in the iOS SDK, so call it through dlsym where it
    /// exists; the entitlement is the only way the extension can learn its team.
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
}
