import CLzfse
import CZbitmap
import CZlib

/// A compressed file's bytes (its com.apple.decmpfs header, and for the resource-fork kinds its resource fork),
/// decompressed and handed to `write` in pieces of at most 64 KiB, in order.
func decompress(
    header: [UInt8], resourceFork: () throws -> [UInt8], counts: inout [UInt32: Int],
    write: (UnsafeRawBufferPointer) throws -> Void
) throws {
    guard header.count >= 16, header.u32(0) == 0x636D_7066 else { throw ApfsError.format("a decmpfs header without fpmc") }
    let type = header.u32(4)
    let size = Int(header.u64(8))
    counts[type, default: 0] += 1
    let inline = Array(header[16...])
    var out = [UInt8](repeating: 0, count: 0x10000)

    /// One piece (an inline payload or a resource-fork chunk) decoded to `want` bytes.
    func piece(_ data: ArraySlice<UInt8>, want: Int, raw: (UInt8) -> Bool, decode: (ArraySlice<UInt8>, Int) throws -> Void) throws {
        guard let first = data.first else { throw ApfsError.format("an empty compressed chunk") }
        if raw(first) {
            let payload = data.dropFirst()
            guard payload.count >= want else { throw ApfsError.format("a stored chunk shorter than its size") }
            try payload.prefix(want).withUnsafeBytes { try write($0) }
        } else {
            try decode(data, want)
            try out.withUnsafeBytes { try write(UnsafeRawBufferPointer(rebasing: $0.prefix(want))) }
        }
    }

    func zlib(_ data: ArraySlice<UInt8>, _ want: Int) throws {
        var length = uLongf(want)
        let status = data.withUnsafeBytes { input in
            out.withUnsafeMutableBytes { output in
                uncompress(output.bindMemory(to: Bytef.self).baseAddress, &length,
                           input.bindMemory(to: Bytef.self).baseAddress, uLong(data.count))
            }
        }
        guard status == Z_OK, Int(length) == want else { throw ApfsError.format("a zlib chunk (status \(status))") }
    }

    func lzfse(_ data: ArraySlice<UInt8>, _ want: Int) throws {
        let n = data.withUnsafeBytes { input in
            out.withUnsafeMutableBytes { output in
                lzfse_decode_buffer(output.bindMemory(to: UInt8.self).baseAddress, want,
                                    input.bindMemory(to: UInt8.self).baseAddress, data.count, nil)
            }
        }
        guard n == want else { throw ApfsError.format("an LZFSE chunk decoded to \(n) bytes, not \(want)") }
    }

    /// LZVN as decmpfs stores it, raw (no LZFSE block header).
    func lzvn(_ data: ArraySlice<UInt8>, _ want: Int) throws {
        let n = data.withUnsafeBytes { input in
            out.withUnsafeMutableBytes { output in
                lzvn_raw_decode(output.baseAddress, want, input.baseAddress, data.count)
            }
        }
        guard n == want else { throw ApfsError.format("an LZVN chunk decoded to \(n) bytes, not \(want)") }
    }

    func lzbitmap(_ data: ArraySlice<UInt8>, _ want: Int) throws {
        var n = 0
        let status = data.withUnsafeBytes { input in
            out.withUnsafeMutableBytes { output in
                zbm_decompress(output.baseAddress, want, input.baseAddress, data.count, &n)
            }
        }
        guard status == 0, n == want else { throw ApfsError.format("an LZBITMAP chunk (status \(status), \(n) of \(want) bytes)") }
    }

    switch type {
    case 1, 9:  // uncompressed, in the xattr (after a byte)
        try inline.dropFirst().prefix(size).withUnsafeBytes { try write($0) }
    case 3:  // zlib, in the xattr (0x?F first: stored)
        try piece(inline[...], want: size, raw: { $0 & 0x0F == 0x0F }, decode: zlib)
    case 7:  // LZVN, in the xattr (0x06 first: stored)
        try piece(inline[...], want: size, raw: { $0 == 0x06 }, decode: lzvn)
    case 11:  // LZFSE, in the xattr
        try piece(inline[...], want: size, raw: { $0 == 0x06 }, decode: lzfse)
    case 13:  // LZBITMAP, in the xattr (0x06 or 0xFF first: stored)
        try piece(inline[...], want: size, raw: { $0 == 0x06 || $0 == 0xFF }, decode: lzbitmap)
    case 4:  // zlib in the resource fork: a resource header, then a block table at its data offset + 4
        let fork = try resourceFork()
        let dataOffset = Int(fork.u32BE(0))
        let table = dataOffset + 4
        let blocks = Int(fork.u32(table))
        var done = 0
        for i in 0..<blocks where done < size {
            let offset = table + Int(fork.u32(table + 4 + 8 * i)), length = Int(fork.u32(table + 8 + 8 * i))
            let want = min(0x10000, size - done)
            try piece(fork[offset..<offset + length], want: want, raw: { $0 & 0x0F == 0x0F }, decode: zlib)
            done += want
        }
        guard done == size else { throw ApfsError.format("a zlib resource fork short of its size") }
    case 8, 10, 12, 14:  // LZVN, stored, LZFSE, LZBITMAP in the resource fork: a table of chunk offsets, 64 KiB a chunk
        let fork = try resourceFork()
        if type == 10 {
            try fork.prefix(size).withUnsafeBytes { try write($0) }
            return
        }
        let first = Int(fork.u32(0))
        guard first >= 8, first % 4 == 0, first <= fork.count else { throw ApfsError.format("a resource fork's chunk table") }
        let offsets = (0..<first / 4).map { Int(fork.u32(4 * $0)) }
        var done = 0
        for i in 0..<offsets.count - 1 where done < size {
            guard offsets[i] < offsets[i + 1], offsets[i + 1] <= fork.count else { throw ApfsError.format("a resource fork chunk") }
            let want = min(0x10000, size - done)
            let decode = type == 8 ? lzvn : type == 12 ? lzfse : lzbitmap
            try piece(fork[offsets[i]..<offsets[i + 1]], want: want, raw: { $0 == 0x06 || (type == 14 && $0 == 0xFF) }, decode: decode)
            done += want
        }
        guard done == size else { throw ApfsError.format("a resource fork short of its size") }
    default:
        throw ApfsError.unsupported("decmpfs compression type \(type)")
    }
}
