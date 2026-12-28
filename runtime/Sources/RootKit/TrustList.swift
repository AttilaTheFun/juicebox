import Crypto
import Foundation

/// The hashes of the system's own programs, for the trust cache a Mac's kernel is given at boot: which programs are
/// Apple's system, asked by the Security framework for each signature it checks (applehost's `is_the_systems`). Made
/// from the root's files: every code directory of theirs that is marked as a platform's, as Apple marks those of the
/// system alone (no Mac runs a program that marks itself so and isn't in the cache).
public enum TrustList {
    /// Where applehost looks for it, in the root: 20 bytes for each hash, sorted.
    public static let path = "/private/var/db/applehost-trusted"

    /// Written into `root`; how many hashes it has.
    @discardableResult
    public static func write(into root: String) throws -> Int {
        var hashes = Set<[UInt8]>()
        guard let files = FileManager.default.enumerator(
            at: URL(fileURLWithPath: root), includingPropertiesForKeys: [.isRegularFileKey, .fileSizeKey], options: [])
        else { throw RootError.missing("no directory \(root)") }
        while let file = files.nextObject() as? URL {
            autoreleasing {
                guard let values = try? file.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
                      values.isRegularFile == true, (values.fileSize ?? 0) > 4096,
                      let handle = FileHandle(forReadingAtPath: file.path) else { return }
                defer { try? handle.close() }
                for directory in codeDirectories(of: handle) where platform(of: directory) != 0 {
                    if let hash = hash(of: directory) { hashes.insert(hash) }
                }
            }
        }
        guard !hashes.isEmpty else { throw RootError.missing("no program of the system's in \(root)") }
        let sorted = hashes.sorted { $0.lexicographicallyPrecedes($1) }
        try FileOps.writeData(Data(sorted.joined()), to: root + path, mode: 0o644)
        return sorted.count
    }

    /// The code directories (of each of its hash types) of each of a Mach-O file's parts.
    static func codeDirectories(of file: FileHandle) -> [Data] {
        let head = read(file, at: 0, 8)
        guard head.count == 8 else { return [] }
        var parts: [UInt64] = []
        switch big32(head, 0) {
        case 0xcffa_edfe: parts = [0]  // (a thin 64-bit one, little-endian)
        case 0xcafe_babe:
            // (a universal one; a Java class begins so too, its version where the count is)
            let count = Int(big32(head, 4))
            guard count <= 8 else { return [] }
            let table = read(file, at: 8, 20 * count)
            guard table.count == 20 * count else { return [] }
            parts = (0..<count).map { UInt64(big32(table, 20 * $0 + 8)) }
        default: return []
        }
        return parts.flatMap { codeDirectories(of: file, part: $0) }
    }

    private static func codeDirectories(of file: FileHandle, part: UInt64) -> [Data] {
        let header = read(file, at: part, 32)
        guard header.count == 32, big32(header, 0) == 0xcffa_edfe else { return [] }
        let commands = read(file, at: part + 32, Int(min(little32(header, 20), 1 << 24)))
        var at = 0
        for _ in 0..<little32(header, 16) {
            guard at + 16 <= commands.count else { return [] }
            let size = Int(little32(commands, at + 4))
            if little32(commands, at) == 0x1d {  // LC_CODE_SIGNATURE
                return codeDirectories(in: read(file, at: part + UInt64(little32(commands, at + 8)), Int(min(little32(commands, at + 12), 1 << 26))))
            }
            guard size >= 8 else { return [] }
            at += size
        }
        return []
    }

    /// ... of a signature: the first (slot 0) and its alternates (slots 0x1000 on), one for each hash type.
    static func codeDirectories(in signature: Data) -> [Data] {
        guard signature.count >= 12, big32(signature, 0) == 0xfade_0cc0 else { return [] }
        var found: [Data] = []
        for i in 0..<Int(min(big32(signature, 8), 64)) where 12 + 8 * (i + 1) <= signature.count {
            let slot = big32(signature, 12 + 8 * i), offset = Int(big32(signature, 12 + 8 * i + 4))
            guard slot == 0 || (0x1000..<0x1006).contains(slot), offset + 44 <= signature.count,
                  big32(signature, offset) == 0xfade_0c02 else { continue }
            let length = Int(big32(signature, offset + 4))
            guard length >= 44, offset + length <= signature.count else { continue }
            found.append(signature.subdata(in: offset..<offset + length))
        }
        return found
    }

    /// The platform a code directory says it is of: 0 for a program that is no system's.
    static func platform(of directory: Data) -> UInt8 { directory[directory.startIndex + 38] }

    /// What names a program to the system: the first 20 bytes of its code directory's hash, of the type it uses.
    static func hash(of directory: Data) -> [UInt8]? {
        switch directory[directory.startIndex + 37] {
        case 1: return Array(Insecure.SHA1.hash(data: directory))
        case 2, 3: return Array(SHA256.hash(data: directory).prefix(20))
        case 4: return Array(SHA384.hash(data: directory).prefix(20))
        default: return nil
        }
    }

    private static func read(_ file: FileHandle, at offset: UInt64, _ count: Int) -> Data {
        guard count > 0, (try? file.seek(toOffset: offset)) != nil else { return Data() }
        return (try? file.read(upToCount: count)) ?? Data()
    }
    private static func big32(_ d: Data, _ at: Int) -> UInt32 {
        (0..<4).reduce(0) { $0 << 8 | UInt32(d[d.startIndex + at + $1]) }
    }
    private static func little32(_ d: Data, _ at: Int) -> UInt32 { big32(d, at).byteSwapped }

    #if canImport(ObjectiveC)
    private static func autoreleasing(_ body: () -> Void) { autoreleasepool(invoking: body) }
    #else
    private static func autoreleasing(_ body: () -> Void) { body() }
    #endif
}
