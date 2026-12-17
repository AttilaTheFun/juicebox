import Foundation
import Testing
@testable import RootKit

@Test func pbkdf2MatchesItsTestVector() {
    // PBKDF2-HMAC-SHA512, "password", "salt", 1 iteration, 64 bytes (the widely published vector)
    let key = pbkdf2SHA512(password: Data("password".utf8), salt: Data("salt".utf8), iterations: 1, length: 64)
    #expect(key.map { String(format: "%02x", $0) }.joined() ==
        "867f70cf1ade02cff3752599a3a53dc4af34c7a669815ae5d513554e1c8cf252c02d470a285a0501bad999bfe943c08f050235d7d68b1da55e63f73b60a57fce")
}

@Test func makesAUser() throws {
    let root = FileManager.default.temporaryDirectory.appendingPathComponent("root-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: root) }
    var user = MakeUser(name: "tester", password: "tester")
    user.autologin = true
    user.sudoWithoutPassword = true
    try user.make(in: root)
    let data = try #require(FileManager.default.contents(atPath: root + "/private/var/db/dslocal/nodes/Default/users/tester.plist"))
    let record = try #require(try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any])
    #expect(record["uid"] as? [String] == ["501"])
    #expect(record["home"] as? [String] == ["/Users/tester"])
    #expect(FileManager.default.fileExists(atPath: root + "/Users/tester/Library/Preferences"))
    let kc = try #require(FileManager.default.contents(atPath: root + "/private/etc/kcpassword"))
    #expect(kc.count == 12 && kc.first == UInt8(ascii: "t") ^ 0x7d)
    #expect(try String(contentsOfFile: root + "/private/etc/sudoers.d/tester", encoding: .utf8) == "tester ALL=(ALL) NOPASSWD: ALL\n")
}
