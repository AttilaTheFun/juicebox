import CLzfse
import CZbitmap
import CZlib
import Testing
@testable import ApfsKit

private func header(type: UInt32, size: Int, inline: [UInt8] = []) -> [UInt8] {
    var h: [UInt8] = Array("fpmc".utf8)
    withUnsafeBytes(of: type.littleEndian) { h += $0 }
    withUnsafeBytes(of: UInt64(size).littleEndian) { h += $0 }
    return h + inline
}

private func le32(_ v: Int) -> [UInt8] { withUnsafeBytes(of: UInt32(v).littleEndian) { Array($0) } }

private func zlib(_ data: [UInt8]) -> [UInt8] {
    var out = [UInt8](repeating: 0, count: data.count + 1024)
    var length = uLongf(out.count)
    _ = compress2(&out, &length, data, uLong(data.count), 9)
    return Array(out[..<Int(length)])
}

private func lzfse(_ data: [UInt8]) -> [UInt8] {
    var out = [UInt8](repeating: 0, count: data.count + 4096)
    let n = lzfse_encode_buffer(&out, out.count, data, data.count, nil)
    return Array(out[..<n])
}

private func run(_ header: [UInt8], fork: [UInt8] = []) throws -> [UInt8] {
    var result: [UInt8] = []
    var counts: [UInt32: Int] = [:]
    try decompress(header: header, resourceFork: { fork }, counts: &counts) { result += $0 }
    return result
}

private let text = Array(String(repeating: "macOS's own files, decompressed on Linux. ", count: 4000).utf8)  // > 64 KiB

@Test func zlibInline() throws {
    let small = Array(text.prefix(3000))
    #expect(try run(header(type: 3, size: small.count, inline: zlib(small))) == small)
    #expect(try run(header(type: 3, size: 5, inline: [0xFF] + Array("hello".utf8))) == Array("hello".utf8))
}

@Test func lzfseInlineAndInTheResourceFork() throws {
    let small = Array(text.prefix(3000))
    #expect(try run(header(type: 11, size: small.count, inline: lzfse(small))) == small)
    // chunk table: offsets (count + 1 of them, the first = the table's size), 64 KiB a chunk, one stored
    let chunks = stride(from: 0, to: text.count, by: 0x10000).map { Array(text[$0..<min($0 + 0x10000, text.count)]) }
    let bodies = chunks.enumerated().map { $0.offset == 1 ? [0x06] + $0.element : lzfse($0.element) }
    var offset = 4 * (bodies.count + 1)
    var fork: [UInt8] = []
    for b in bodies { fork += le32(offset); offset += b.count }
    fork += le32(offset)
    for b in bodies { fork += b }
    #expect(try run(header(type: 12, size: text.count), fork: fork) == text)
}

@Test func zlibInTheResourceFork() throws {
    let chunks = stride(from: 0, to: text.count, by: 0x10000).map { Array(text[$0..<min($0 + 0x10000, text.count)]) }
    let bodies = chunks.map(zlib)
    var fork = [UInt8](repeating: 0, count: 0x100)
    fork[2] = 0x01  // resource header: data offset 0x100 (big-endian)
    var table = le32(bodies.count)
    var offset = 4 + 8 * bodies.count
    for b in bodies { table += le32(offset) + le32(b.count); offset += b.count }
    fork += [0, 0, 0, 0] + table
    for b in bodies { fork += b }
    #expect(try run(header(type: 4, size: text.count), fork: fork) == text)
}

@Test func refusesAnUnknownType() throws {
    #expect(throws: ApfsError.self) { try run(header(type: 99, size: 1)) }
}

@Test func lzbitmapInTheResourceFork() throws {
    let chunks = stride(from: 0, to: text.count, by: 0x10000).map { Array(text[$0..<min($0 + 0x10000, text.count)]) }
    let bodies = try chunks.enumerated().map { i, chunk -> [UInt8] in
        if i == 1 { return [0xFF] + chunk }  // (stored)
        var out = [UInt8](repeating: 0, count: chunk.count * 2 + 1024)
        var n = 0
        #expect(zbm_compress(&out, out.count, chunk, chunk.count, &n) == 0)
        return Array(out[..<n])
    }
    var offset = 4 * (bodies.count + 1)
    var fork: [UInt8] = []
    for b in bodies { fork += le32(offset); offset += b.count }
    fork += le32(offset)
    for b in bodies { fork += b }
    #expect(try run(header(type: 14, size: text.count), fork: fork) == text)
}
