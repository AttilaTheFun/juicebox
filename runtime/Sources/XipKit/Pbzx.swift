import CLzma
import Foundation

/// A pbzx stream decoded, its output handed to `sink` in pieces as it comes: "pbzx", a u64 (the chunk size), then
/// chunks of a u64 (bytes it decodes to) and a u64 (bytes that follow), each an xz stream or, when it doesn't start
/// with xz's magic, the bytes themselves.
public func decodePbzx(
    _ file: InputFile, from start: UInt64, length: UInt64,
    sink: (UnsafeRawBufferPointer) throws -> Void
) throws {
    let header = try file.read(at: start, count: 12)
    guard header.count == 12, header.prefix(4) == Data("pbzx".utf8) else { throw XipError.notPbzx }
    var position = start + 12
    let end = start + length
    var output = [UInt8](repeating: 0, count: 1 << 20)
    while position < end {
        let chunkHeader = try file.read(at: position, count: 16)
        guard chunkHeader.count == 16 else { throw XipError.truncated("a pbzx chunk's header") }
        let decodedSize = chunkHeader.bigEndian(UInt64.self, at: 0)
        let size = chunkHeader.bigEndian(UInt64.self, at: 8)
        position += 16
        guard size <= 64 << 20, decodedSize <= 64 << 20, position + size <= end else {
            throw XipError.truncated("a pbzx chunk of \(size) bytes at \(position - 16)")
        }
        let chunk = try file.read(at: position, count: Int(size))
        guard chunk.count == Int(size) else { throw XipError.truncated("a pbzx chunk") }
        position += size
        let xzMagic: [UInt8] = [0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00]
        if chunk.count >= 6 && chunk.prefix(6).elementsEqual(xzMagic) {
            try decodeXz(chunk, output: &output, sink: sink)
        } else {
            try chunk.withUnsafeBytes { try sink($0) }
        }
    }
}

private func decodeXz(_ chunk: Data, output: inout [UInt8], sink: (UnsafeRawBufferPointer) throws -> Void) throws {
    var stream = lzma_stream()
    var status = lzma_stream_decoder(&stream, UInt64.max, 0)
    guard status == LZMA_OK else { throw XipError.xz(Int32(status.rawValue)) }
    defer { lzma_end(&stream) }
    try chunk.withUnsafeBytes { input in
        stream.next_in = input.bindMemory(to: UInt8.self).baseAddress
        stream.avail_in = input.count
        try output.withUnsafeMutableBytes { out in
            let base = out.bindMemory(to: UInt8.self).baseAddress!
            repeat {
                stream.next_out = base
                stream.avail_out = out.count
                status = lzma_code(&stream, LZMA_FINISH)
                guard status == LZMA_OK || status == LZMA_STREAM_END else { throw XipError.xz(Int32(status.rawValue)) }
                let produced = out.count - stream.avail_out
                if produced > 0 { try sink(UnsafeRawBufferPointer(start: base, count: produced)) }
            } while status != LZMA_STREAM_END
        }
    }
}
