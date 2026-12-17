import AJDRequest
import Testing

/// A request body: each string with its NUL.
private func body(_ strings: [String]) -> [CChar] {
    strings.flatMap { Array($0.utf8CString) }
}

private func counts(_ b: [CChar], length: UInt32? = nil) -> (UInt32, UInt32)? {
    var argc: UInt32 = 0, envc: UInt32 = 0
    let ok = b.withUnsafeBufferPointer { aj_counts($0.baseAddress, length ?? UInt32($0.count), &argc, &envc) }
    return ok == 0 ? (argc, envc) : nil
}

@Test func parsesAWellFormedRequest() throws {
    let b = body(["/tmp", "2", "/usr/bin/xcrun", "--show-sdk-path", "1", "PATH=/usr/bin"])
    let (argc, envc) = try #require(counts(b))
    #expect(argc == 2 && envc == 1)
    var argv = [UnsafePointer<CChar>?](repeating: nil, count: Int(argc) + 1)
    var envp = [UnsafePointer<CChar>?](repeating: nil, count: Int(envc) + 1)
    let ok = b.withUnsafeBufferPointer { bp in
        argv.withUnsafeMutableBufferPointer { a in
            envp.withUnsafeMutableBufferPointer { e in
                var r = aj_request(directory: nil, argc: argc, argv: a.baseAddress, envc: envc, envp: e.baseAddress)
                let rc = aj_parse(bp.baseAddress, UInt32(bp.count), &r)
                return rc == 0 && String(cString: r.directory) == "/tmp"
            }
        }
    }
    #expect(ok)
    #expect(String(cString: argv[0]!) == "/usr/bin/xcrun" && String(cString: argv[1]!) == "--show-sdk-path" && argv[2] == nil)
    #expect(String(cString: envp[0]!) == "PATH=/usr/bin" && envp[1] == nil)
}

@Test func refusesMalformedRequests() {
    let refused: [(String, [CChar])] = [
        ("empty", []),
        ("no NUL at the end", Array(body(["/tmp", "1", "/bin/true", "0"]).dropLast())),
        ("argc not decimal", body(["/tmp", "1x", "/bin/true", "0"])),
        ("argc negative", body(["/tmp", "-1", "/bin/true", "0"])),
        ("argc zero", body(["/tmp", "0", "0"])),
        ("argc too large", body(["/tmp", "65537", "/bin/true", "0"])),
        ("argc too many digits", body(["/tmp", "00000001", "/bin/true", "0"])),
        ("argc more than the strings", body(["/tmp", "3", "/bin/true", "0"])),
        ("envc missing", body(["/tmp", "1", "/bin/true"])),
        ("envc more than the strings", body(["/tmp", "1", "/bin/true", "2", "A=1"])),
        ("bytes after the last string", body(["/tmp", "1", "/bin/true", "0"]) + [65]),
        ("strings after the last string", body(["/tmp", "1", "/bin/true", "0", "extra"])),
    ]
    for (what, b) in refused {
        #expect(counts(b) == nil, "accepted: \(what)")
    }
}

@Test func refusesAnOversizedRequest() {
    let b = body(["/tmp", "1", "/bin/true", "0"])
    #expect(counts(b, length: AJ_MAX_REQUEST + 1) == nil)
    #expect(counts(b, length: 0) == nil)
}
