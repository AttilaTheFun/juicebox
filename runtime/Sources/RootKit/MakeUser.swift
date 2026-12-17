import Crypto
import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A local user in a root, without the system running, as make-user.py makes one: the user's record in the local
/// directory node (a property list, as opendirectoryd keeps it), a home, and optionally admin, a sudo that asks
/// nothing, and what loginwindow reads to log the user in at boot.
public struct MakeUser {
    public var name: String
    public var password: String
    public var uid = 501
    public var admin = false
    public var autologin = false
    public var sudoWithoutPassword = false

    public init(name: String, password: String) {
        self.name = name
        self.password = password
    }

    public func make(in root: String) throws {
        let node = root + "/private/var/db/dslocal/nodes/Default"
        try FileOps.makeDirectories(node + "/users")
        // the password as macOS keeps one: a PBKDF2 (HMAC-SHA512) of it with a salt, in ShadowHashData
        // (the salt and the user's UUID derived from the user, not random: the same user always gives the same root.
        // The build user's password is a fixed one anyway, and the root is the user's own.)
        let salt = Data(SHA256.hash(data: Data("applejuice salt \(name) \(uid)".utf8)))
        let iterations = 45000
        let entropy = pbkdf2SHA512(password: Data(password.utf8), salt: salt, iterations: iterations, length: 128)
        let shadow = try plistData(
            ["SALTED-SHA512-PBKDF2": ["entropy": entropy, "iterations": iterations, "salt": salt]] as [String: Any],
            format: .binary)
        let generated = stableUUID("applejuice user \(name) \(uid)")
        let user: [String: Any] = [
            "name": [name], "realname": [name.prefix(1).uppercased() + name.dropFirst()], "uid": [String(uid)],
            "gid": ["20"], "home": ["/Users/" + name], "shell": ["/bin/zsh"], "generateduid": [generated],
            "passwd": ["********"], "authentication_authority": [";ShadowHash;HASHLIST:<SALTED-SHA512-PBKDF2>"],
            "ShadowHashData": [shadow],
        ]
        try writePlist(user, to: "\(node)/users/\(name).plist", mode: 0o600)

        if admin {
            // the admin group's record gains the user, by name and by UUID
            let groupPath = node + "/groups/admin.plist"
            if var group = try readPlist(groupPath) {
                var users = group["users"] as? [String] ?? []
                if !users.contains(name) { users.append(name) }
                var members = group["groupmembers"] as? [String] ?? []
                if !members.contains(generated) { members.append(generated) }
                group["users"] = users
                group["groupmembers"] = members
                try writePlist(group, to: groupPath, mode: nil)
            }
        }

        if sudoWithoutPassword {
            // sudo reads /etc/sudoers.d (the root's sudoers end with #includedir); a file there must be root's and not
            // writable by others, or sudo ignores it
            let path = root + "/private/etc/sudoers.d/" + name
            try FileOps.writeText("\(name) ALL=(ALL) NOPASSWD: ALL\n", to: path, mode: 0o440)
            if geteuid() == 0 { chown(path, 0, 0) }
        }

        let home = root + "/Users/" + name
        for directory in ["", "/Library", "/Library/Preferences", "/Desktop", "/Documents", "/Downloads"] {
            try FileOps.makeDirectories(home + directory)
            if geteuid() == 0 { chown(home + directory, uid_t(uid), 20) }
        }
        chmod(home, 0o755)

        if autologin {
            // loginwindow logs in the user named in its preferences with the password in /etc/kcpassword: the
            // password XORed with a fixed key, padded to a multiple of 12 bytes
            let key: [UInt8] = [0x7d, 0x89, 0x52, 0x23, 0xd2, 0xbc, 0xdd, 0xea, 0xa3, 0xb9, 0x1f]
            var bytes = Array(password.utf8) + [0]
            while bytes.count % 12 != 0 { bytes.append(0) }
            let kc = Data(bytes.enumerated().map { $0.element ^ key[$0.offset % key.count] })
            let kcPath = root + "/private/etc/kcpassword"
            try FileOps.makeDirectories(root + "/private/etc")
            FileManager.default.createFile(atPath: kcPath, contents: kc)
            chmod(kcPath, 0o600)
            let prefsPath = root + "/Library/Preferences/com.apple.loginwindow.plist"
            var prefs = try readPlist(prefsPath) ?? [:]
            prefs["autoLoginUser"] = name
            prefs["autoLoginUserUID"] = uid
            prefs["lastUserName"] = name
            prefs["GuestEnabled"] = false
            try writePlist(prefs, to: prefsPath, mode: nil)
        }
    }

    private func readPlist(_ path: String) throws -> [String: Any]? {
        guard let data = FileManager.default.contents(atPath: path) else { return nil }
        return try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
    }

    private func writePlist(_ plist: [String: Any], to path: String, mode: mode_t?) throws {
        let data = try plistData(plist, format: .binary)
        try FileOps.makeDirectories((path as NSString).deletingLastPathComponent)
        guard FileManager.default.createFile(atPath: path, contents: data) else { throw RootError.failed("cannot write \(path)") }
        if let mode { chmod(path, mode) }
    }
}

/// A UUID made from `seed` (its SHA-256's first 16 bytes, as a version 5-style UUID): the same seed, the same UUID.
func stableUUID(_ seed: String) -> String {
    var bytes = Array(SHA256.hash(data: Data(seed.utf8)).prefix(16))
    bytes[6] = (bytes[6] & 0x0f) | 0x50
    bytes[8] = (bytes[8] & 0x3f) | 0x80
    let hex = bytes.map { String(format: "%02X", $0) }.joined()
    let p = Array(hex)
    return [String(p[0..<8]), String(p[8..<12]), String(p[12..<16]), String(p[16..<20]), String(p[20..<32])].joined(separator: "-")
}

/// PBKDF2 with HMAC-SHA512 (RFC 8018), as macOS keeps a password.
func pbkdf2SHA512(password: Data, salt: Data, iterations: Int, length: Int) -> Data {
    let key = SymmetricKey(data: password)
    var output = Data()
    var block: UInt32 = 1
    while output.count < length {
        var u = Data(HMAC<SHA512>.authenticationCode(for: salt + withUnsafeBytes(of: block.bigEndian) { Data($0) }, using: key))
        var t = u
        for _ in 1..<iterations {
            u = Data(HMAC<SHA512>.authenticationCode(for: u, using: key))
            for i in 0..<t.count { t[t.startIndex + i] ^= u[u.startIndex + i] }
        }
        output += t
        block += 1
    }
    return output.prefix(length)
}
