import Foundation
import Testing
@testable import RootKit
import CHost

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

@Test func disablesTheJobsAsThePythonScriptDoes() throws {
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("jobs-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    let json = dir + "/jobs.json"
    try Data("""
        {"jobs": [["gui/501", "com.example.a", "x"]], "bootout": [["system", "com.example.b", "y"]],
         "fixed": [["system", "com.example.c", "z"]]}
        """.utf8).write(to: URL(fileURLWithPath: json))
    let prefix = dir + "/prefix"
    let launchd = prefix + "/private/var/db/com.apple.xpc.launchd"
    try FileManager.default.createDirectory(atPath: launchd, withIntermediateDirectories: true)
    try PropertyListSerialization.data(fromPropertyList: ["com.example.c": true, "com.example.keep": true], format: .xml, options: 0)
        .write(to: URL(fileURLWithPath: launchd + "/disabled.plist"))
    try DisabledJobs(json: json).apply(to: prefix)
    let system = try PropertyListSerialization.propertyList(from: Data(contentsOf: URL(fileURLWithPath: launchd + "/disabled.plist")), format: nil) as? [String: Bool]
    #expect(system == ["com.example.b": true, "com.example.keep": true])
    let gui = try PropertyListSerialization.propertyList(from: Data(contentsOf: URL(fileURLWithPath: launchd + "/disabled.501.plist")), format: nil) as? [String: Bool]
    #expect(gui == ["com.example.a": true])
    #expect(try String(contentsOfFile: prefix + "/private/var/db/juicebox-bootout.sh", encoding: .utf8).contains("bootout system/com.example.b"))
    try DisabledJobs(json: json).apply(to: prefix, remove: true)
    #expect(!FileManager.default.fileExists(atPath: prefix + "/Library/LaunchDaemons/dev.juicebox.bootout.plist"))
}

@Test func writesNestedPropertyLists() throws {
    let plist: [String: Any] = ["Label": "x", "ProgramArguments": ["/bin/sh", "-c"], "RunAtLoad": true, "N": 3,
                                "Nested": ["a": [1, 2], "b": Data([1, 2])]]
    let data = try plistData(plist, format: .xml)
    let back = try #require(try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any])
    #expect(back["ProgramArguments"] as? [String] == ["/bin/sh", "-c"])
    #expect(back["RunAtLoad"] as? Bool == true)
    #expect(back["N"] as? Int == 3)
    // read back and written again: an integer stays an integer
    let again = try #require(try PropertyListSerialization.propertyList(from: plistData(back, format: .binary), format: nil) as? [String: Any])
    #expect(again["N"] as? Int == 3)
}

#if os(Linux)
@Test func downWithAStalePidFileKillsNothing() throws {
    let state = FileManager.default.temporaryDirectory.appendingPathComponent("boot-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: state) }
    try FileManager.default.createDirectory(atPath: state, withIntermediateDirectories: true)
    // an unrelated process, leader of a session of its own, as a reused pid could be
    let argv: [UnsafeMutablePointer<CChar>?] = [strdup("/bin/sleep"), strdup("30"), nil]
    let envp: [UnsafeMutablePointer<CChar>?] = [strdup("PATH=/bin"), nil]
    defer { for p in argv + envp { free(p) } }
    let pid = chost_spawn_session("/bin/sleep", argv, envp, state + "/sleep.log")
    // (stop here if it didn't start: the cleanup's kill must never be given -1, which is every process one may signal)
    try #require(pid > 0, "spawn failed: errno \(errno)")
    defer { if pid > 0 { kill(pid, SIGKILL); var status: Int32 = 0; waitpid(pid, &status, 0) } }
    try "\(pid)\n".write(toFile: state + "/boot.pid", atomically: true, encoding: .utf8)
    // and the pid file naming the test's own process: never its session either
    let boot = Boot(root: state + "/root", launcher: "/nonexistent/darling", state: state)
    try boot.down()
    #expect(kill(pid, 0) == 0, "the unrelated process was killed")
    try "\(getpid())\n".write(toFile: state + "/boot.pid", atomically: true, encoding: .utf8)
    try boot.down()
    #expect(kill(getpid(), 0) == 0)
}
#endif

@Test func listsTheSystemsOwnProgramsAlone() throws {
    func big(_ n: UInt32) -> [UInt8] { (0..<4).map { UInt8(truncatingIfNeeded: n >> (24 - 8 * $0)) } }
    func little(_ n: UInt32) -> [UInt8] { big(n).reversed() }
    // a thin Mach-O with one load command (its signature's), and the signature: one code directory, SHA-256
    func program(platform: UInt8, name: UInt8) -> [UInt8] {
        var directory = big(0xfade_0c02) + big(48) + big(0x20400) + big(0) + [UInt8](repeating: name, count: 32)
        directory[37] = 2
        directory[38] = platform
        let signature = big(0xfade_0cc0) + big(UInt32(20 + directory.count)) + big(1) + big(0) + big(20) + directory
        let header = [0xcf, 0xfa, 0xed, 0xfe] + [UInt8](repeating: 0, count: 12) + little(1) + little(16) + [UInt8](repeating: 0, count: 8)
        return header + little(0x1d) + little(16) + little(8192) + little(UInt32(signature.count))
            + [UInt8](repeating: 0, count: 8192 - 48) + signature
    }
    let root = FileManager.default.temporaryDirectory.appendingPathComponent("trust-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: root.appendingPathComponent("bin"), withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: root) }
    #expect(throws: (any Error).self) { try TrustList.write(into: root.path) }
    try Data(program(platform: 26, name: 1)).write(to: root.appendingPathComponent("bin/a"))
    try Data(program(platform: 26, name: 2)).write(to: root.appendingPathComponent("bin/b"))
    try Data(program(platform: 26, name: 2)).write(to: root.appendingPathComponent("bin/the same"))
    try Data(program(platform: 0, name: 3)).write(to: root.appendingPathComponent("bin/someone's"))
    #expect(try TrustList.write(into: root.path) == 2)
    let list = [UInt8](try Data(contentsOf: root.appendingPathComponent(String(TrustList.path.dropFirst()))))
    #expect(list.count == 40)
    #expect(list[0..<20].lexicographicallyPrecedes(list[20..<40]))
}
