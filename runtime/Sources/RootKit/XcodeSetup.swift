import Foundation
import XipKit

/// What Xcode does to a Mac at its first launch (`xcodebuild -runFirstLaunch`), done to a root: its packages
/// (Contents/Resources/Packages: CoreTypes, MobileDevice, MobileDeviceDevelopment, XcodeSystemResources, which bring
/// CoreSimulator and CoreDevice among others) installed, with the receipts Xcode checks to know it was done. The
/// packages' scripts are not run: they load and unload daemons, which launchd loads at boot from the plists installed.
public struct XcodeFirstLaunch {
    public var root: String
    public var xcode: String  // the Xcode.app, as a path on this machine
    public var log: (String) -> Void = { print($0) }

    public init(root: String, xcode: String) {
        self.root = root
        self.xcode = xcode
    }

    public func run() throws {
        let packages = xcode + "/Contents/Resources/Packages"
        let receipts = root + "/Library/Apple/System/Library/Receipts"
        try FileOps.makeDirectories(receipts)
        for name in try FileManager.default.contentsOfDirectory(atPath: packages).sorted() where name.hasSuffix(".pkg") {
            let package = try FlatPackage(path: packages + "/" + name)
            guard let identifier = package.attribute("identifier"), let version = package.attribute("version") else {
                throw RootError.failed("\(name): no identifier or version in its PackageInfo")
            }
            // where: a package for the system volume group under /Library/Apple, the others at the root (measured: the
            // receipts a Mac's first launch wrote, InstallPrefixPath "Library/Apple/" or "")
            let prefix = package.attribute("system-volume-group-install-location")
                .map { String($0.drop { $0 == "/" }) } ?? ""
            let counts = try package.extractPayload(into: prefix.isEmpty ? root : root + "/" + prefix)
            let receipt: [String: Any] = [
                "InstallPrefixPath": prefix, "PackageFileName": name, "PackageIdentifier": identifier,
                "PackageVersion": version, "InstallProcessName": "xcodebuild",
                // (fixed, so that the same Xcode always gives the same receipts: a deterministic root)
                "InstallDate": Date(timeIntervalSinceReferenceDate: 0),
                "PackageGroups": ["com.apple.findsystemfiles"], "InstallToken": stableUUID("receipt " + identifier + " " + version),
            ]
            try FileOps.writeData(try plistData(receipt), to: "\(receipts)/\(identifier).plist", mode: 0o644)
            try FileOps.writeData(package.bom, to: "\(receipts)/\(identifier).bom", mode: 0o644)
            log("\(name) (\(identifier) \(version)): \(counts.files) files under /\(prefix)")
        }
    }
}

/// Xcode's license, accepted in a root as `xcodebuild -license accept` accepts it: the license Xcode carries
/// (Contents/Resources/LicenseInfo.plist) and Xcode's version recorded in /Library/Preferences/com.apple.dt.Xcode.plist.
/// Only ever run because the user asked: accepting Apple's license is theirs to do (rules_applejuice:
/// `accept_xcode_license = True` in their MODULE.bazel), never a default.
public struct XcodeLicense {
    public static func accept(in root: String, xcode: String) throws {
        guard let licenseData = FileManager.default.contents(atPath: xcode + "/Contents/Resources/LicenseInfo.plist"),
              let license = try PropertyListSerialization.propertyList(from: licenseData, format: nil) as? [String: Any],
              let id = license["licenseID"] as? String,
              let infoData = FileManager.default.contents(atPath: xcode + "/Contents/Info.plist"),
              let info = try PropertyListSerialization.propertyList(from: infoData, format: nil) as? [String: Any],
              let version = info["CFBundleShortVersionString"] as? String
        else { throw RootError.missing("no license ID or version in \(xcode)") }
        let kind = (license["licenseType"] as? String) == "GM" ? "GM" : "Beta"
        let path = root + "/Library/Preferences/com.apple.dt.Xcode.plist"
        var prefs: [String: Any] = [:]
        if let data = FileManager.default.contents(atPath: path),
           let existing = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any] {
            prefs = existing
        }
        // (as measured on a Mac VM's: the GM keys, and the PTR keys with the same values)
        prefs["IDELast\(kind)LicenseAgreedTo"] = id
        prefs["IDEXcodeVersionForAgreedTo\(kind)License"] = version
        if kind == "GM" {
            prefs["IDELastPTRLicenseAgreedTo"] = id
            prefs["IDEXcodeVersionForAgreedToPTRLicense"] = version
        }
        try FileOps.writeData(try plistData(prefs), to: path, mode: 0o644)
    }
}
