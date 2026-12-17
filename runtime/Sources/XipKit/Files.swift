import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A file read at offsets, with pread.
public final class InputFile {
    let fd: Int32

    public init(path: String) throws {
        fd = open(path, O_RDONLY)
        guard fd >= 0 else { throw XipError.system("open \(path)", errno) }
    }

    deinit { close(fd) }

    /// Up to `count` bytes at `offset` (fewer only at the end of the file).
    public func read(at offset: UInt64, count: Int) throws -> Data {
        var data = Data(count: count)
        var done = 0
        while done < count {
            let n = data.withUnsafeMutableBytes { pread(fd, $0.baseAddress! + done, count - done, off_t(offset) + off_t(done)) }
            if n < 0 {
                if errno == EINTR { continue }
                throw XipError.system("pread", errno)
            }
            if n == 0 { break }
            done += n
        }
        data.count = done
        return data
    }
}

/// `write` until all of it is written.
func writeAll(_ fd: Int32, _ bytes: UnsafeRawBufferPointer) throws {
    var done = 0
    while done < bytes.count {
        let n = write(fd, bytes.baseAddress! + done, bytes.count - done)
        if n < 0 {
            if errno == EINTR { continue }
            throw XipError.system("write", errno)
        }
        done += n
    }
}

/// `mkdir -p`, every missing directory 0755 until its own entry sets its mode.
func makeDirectories(_ path: String) throws {
    var current = ""
    for component in path.split(separator: "/", omittingEmptySubsequences: true) {
        current += (current.isEmpty && !path.hasPrefix("/") ? "" : "/") + component
        if mkdir(current, 0o755) != 0 && errno != EEXIST { throw XipError.system("mkdir \(current)", errno) }
    }
}
