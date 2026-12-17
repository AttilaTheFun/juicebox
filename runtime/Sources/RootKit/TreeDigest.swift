import Crypto
import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A tree's digest: every entry's path, type, permission bits, and contents (a file's SHA-256, a link's target), in
/// sorted order. Two roots made from the same inputs have the same digest (rules_applejuice tests that its repository
/// rule is deterministic with it). Times and owners are left out: directories' times change as entries are made, and
/// owners are whoever unpacked the tree.
public enum TreeDigest {
    public static func of(_ root: String) throws -> (digest: String, entries: Int) {
        var lines: [String] = []
        try walk(root, relative: "", into: &lines)
        lines.sort()
        var hasher = SHA256()
        for line in lines { hasher.update(data: Data((line + "\n").utf8)) }
        return (hasher.finalize().map { String(format: "%02x", $0) }.joined(), lines.count)
    }

    private static func walk(_ root: String, relative: String, into lines: inout [String]) throws {
        let directory = relative.isEmpty ? root : root + "/" + relative
        for name in try FileManager.default.contentsOfDirectory(atPath: directory) {
            let path = relative.isEmpty ? name : relative + "/" + name
            let full = root + "/" + path
            var st = stat()
            guard lstat(full, &st) == 0 else { throw RootError.system("lstat \(full)", errno) }
            let mode = String(st.st_mode & 0o7777, radix: 8)
            switch st.st_mode & S_IFMT {
            case S_IFDIR:
                lines.append("d \(mode) \(path)")
                try walk(root, relative: path, into: &lines)
            case S_IFLNK:
                lines.append("l \(path) -> \(try FileManager.default.destinationOfSymbolicLink(atPath: full))")
            case S_IFREG:
                lines.append("f \(mode) \(try fileDigest(full)) \(path)")
            default:
                lines.append("o \(mode) \(path)")
            }
        }
    }

    static func fileDigest(_ path: String) throws -> String {
        let fd = open(path, O_RDONLY | O_CLOEXEC)
        guard fd >= 0 else { throw RootError.system("open \(path)", errno) }
        defer { close(fd) }
        var hasher = SHA256()
        var buffer = [UInt8](repeating: 0, count: 1 << 20)
        while true {
            let n = read(fd, &buffer, buffer.count)
            if n < 0 { if errno == EINTR { continue }; throw RootError.system("read \(path)", errno) }
            if n == 0 { break }
            buffer.withUnsafeBytes { hasher.update(bufferPointer: UnsafeRawBufferPointer(rebasing: $0.prefix(n))) }
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }
}
