import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

public enum ApfsError: Error, CustomStringConvertible {
    case system(String, Int32)
    case format(String)
    case unsupported(String)

    public var description: String {
        switch self {
        case .system(let call, let code): "\(call): \(String(cString: strerror(code)))"
        case .format(let what): "not a readable APFS image: \(what)"
        case .unsupported(let what): "unsupported: \(what)"
        }
    }
}

/// Little-endian fields of a block or record.
extension UnsafeRawBufferPointer {
    @inline(__always) func u16(_ at: Int) -> UInt16 { UInt16(littleEndian: loadUnaligned(fromByteOffset: at, as: UInt16.self)) }
    @inline(__always) func u32(_ at: Int) -> UInt32 { UInt32(littleEndian: loadUnaligned(fromByteOffset: at, as: UInt32.self)) }
    @inline(__always) func u64(_ at: Int) -> UInt64 { UInt64(littleEndian: loadUnaligned(fromByteOffset: at, as: UInt64.self)) }
}

extension Array where Element == UInt8 {
    @inline(__always) func u16(_ at: Int) -> UInt16 { withUnsafeBytes { $0.u16(at) } }
    @inline(__always) func u32(_ at: Int) -> UInt32 { withUnsafeBytes { $0.u32(at) } }
    @inline(__always) func u64(_ at: Int) -> UInt64 { withUnsafeBytes { $0.u64(at) } }
    func u32BE(_ at: Int) -> UInt32 { (0..<4).reduce(0) { $0 << 8 | UInt32(self[at + $1]) } }
}

/// An image read in blocks, with pread.
public final class BlockDevice: @unchecked Sendable {
    let fd: Int32
    public private(set) var blockSize: Int = 4096

    public init(path: String) throws {
        fd = open(path, O_RDONLY)
        guard fd >= 0 else { throw ApfsError.system("open \(path)", errno) }
    }

    deinit { close(fd) }

    func setBlockSize(_ size: Int) { blockSize = size }

    /// `count` bytes at byte `offset`; short only past the end of the image (an error).
    func read(at offset: UInt64, count: Int) throws -> [UInt8] {
        var bytes = [UInt8](repeating: 0, count: count)
        var done = 0
        try bytes.withUnsafeMutableBytes { buffer in
            while done < count {
                let n = pread(fd, buffer.baseAddress! + done, count - done, off_t(offset) + off_t(done))
                if n < 0 {
                    if errno == EINTR { continue }
                    throw ApfsError.system("pread", errno)
                }
                if n == 0 { throw ApfsError.format("a read past the image's end at \(offset + UInt64(done))") }
                done += n
            }
        }
        return bytes
    }

    func block(_ address: UInt64) throws -> [UInt8] {
        try read(at: address * UInt64(blockSize), count: blockSize)
    }

    /// Read straight into `buffer` (file data, in extents).
    func read(at offset: UInt64, into buffer: UnsafeMutableRawBufferPointer) throws {
        var done = 0
        while done < buffer.count {
            let n = pread(fd, buffer.baseAddress! + done, buffer.count - done, off_t(offset) + off_t(done))
            if n < 0 {
                if errno == EINTR { continue }
                throw ApfsError.system("pread", errno)
            }
            if n == 0 { throw ApfsError.format("a read past the image's end at \(offset + UInt64(done))") }
            done += n
        }
    }
}

/// APFS's Fletcher-64 over a block after its first 8 bytes, compared with those 8 bytes.
func checksumValid(_ block: [UInt8]) -> Bool {
    block.withUnsafeBytes { b in
        var sum1: UInt64 = 0, sum2: UInt64 = 0
        let modulus: UInt64 = 0xFFFF_FFFF
        var i = 8
        while i < b.count {
            sum1 = (sum1 + UInt64(b.u32(i))) % modulus
            sum2 = (sum2 + sum1) % modulus
            i += 4
        }
        let c1 = modulus - ((sum1 + sum2) % modulus)
        let c2 = modulus - ((sum1 + c1) % modulus)
        return b.u64(0) == (c2 << 32 | c1)
    }
}
