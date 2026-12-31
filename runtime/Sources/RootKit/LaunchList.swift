import Foundation

/// The system's own list of its programs, as a Mac's kernel is given it at boot (Apple's trust cache, one of the small files beside the
/// system volume in the restore image). For each program it says which rule its launch has to keep: one that is tied to the
/// system volume isn't started from anywhere else (applehost's `is_tied_to_the_system`). It is Apple's, like the root it goes into.
public enum LaunchList {
    /// Where applehost looks for it, in the root: as Apple has it, without its IMG4 wrapping.
    public static let path = "/usr/standalone/firmware/system.trustcache"

    /// The one of the system volume among a restore image's `*.trustcache` files, written into `root`; how many programs it has.
    @discardableResult
    public static func write(from files: [String], into root: String) throws -> Int {
        for file in files {
            guard let data = FileManager.default.contents(atPath: file), let list = payload(of: [UInt8](data)) else { continue }
            let count = try check(list, file: file)
            try FileOps.makeDirectories((root + path as NSString).deletingLastPathComponent)
            try FileOps.writeData(Data(list), to: root + path, mode: 0o644)
            return count
        }
        throw RootError.missing("no list of the system volume's programs (IM4P, trst) among \(files.count) files")
    }

    /// An IM4P's payload, if it is of the kind "trst": SEQUENCE { "IM4P", "trst", a version, the payload, … }
    static func payload(of file: [UInt8]) -> [UInt8]? {
        var at = 0
        guard let whole = element(file, &at), whole.tag == 0x30 else { return nil }
        at = whole.body.lowerBound
        var strings: [[UInt8]] = []
        while at < whole.body.upperBound, let next = element(file, &at) {
            if next.tag == 0x16 { strings.append(Array(file[next.body])) }
            if next.tag == 0x04 { return strings.prefix(2) == [Array("IM4P".utf8), Array("trst".utf8)] ? Array(file[next.body]) : nil }
        }
        return nil
    }

    /// Version 2: 24 bytes (the version, a UUID, the count), then 24 for each program, sorted by the hash each begins with.
    static func check(_ list: [UInt8], file: String) throws -> Int {
        func little32(_ at: Int) -> Int { (0..<4).reduce(0) { $0 | Int(list[at + $1]) << (8 * $1) } }
        guard list.count > 24, little32(0) == 2, list.count == 24 + 24 * little32(20) else {
            throw RootError.missing("\(file) isn't a list this can read (version 2)")
        }
        let count = little32(20)
        for i in 1..<max(count, 1) where !list[24 * i..<24 * i + 20].lexicographicallyPrecedes(list[24 * (i + 1)..<24 * (i + 1) + 20]) {
            throw RootError.missing("\(file) isn't sorted")
        }
        return count
    }

    private static func element(_ bytes: [UInt8], _ at: inout Int) -> (tag: UInt8, body: Range<Int>)? {
        guard at + 2 <= bytes.count else { return nil }
        let tag = bytes[at]
        var length = Int(bytes[at + 1])
        at += 2
        if length & 0x80 != 0 {
            let count = length & 0x7f
            guard (1...4).contains(count), at + count <= bytes.count else { return nil }
            length = bytes[at..<at + count].reduce(0) { $0 << 8 | Int($1) }
            at += count
        }
        guard length <= bytes.count - at else { return nil }
        defer { at += length }
        return (tag, at..<at + length)
    }
}
