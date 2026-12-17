import CZlib
import Foundation

/// A flat installer package (a component .pkg: what Xcode's Contents/Resources/Packages holds): its PackageInfo, its
/// Bom, and its Payload (a cpio archive, gzip-compressed or pbzx) written out under a directory.
public struct FlatPackage {
    public let path: String
    public let info: String
    public let bom: Data

    public init(path: String) throws {
        self.path = path
        let file = try InputFile(path: path)
        info = String(decoding: try Self.read(named: "PackageInfo", in: file), as: UTF8.self)
        bom = try Self.read(named: "Bom", in: file)
    }

    /// PackageInfo's `<pkg-info>` attribute `name`.
    public func attribute(_ name: String) -> String? {
        guard let tag = info.range(of: "<pkg-info"), let end = info.range(of: ">", range: tag.upperBound..<info.endIndex),
              let start = info.range(of: " \(name)=\"", range: tag.upperBound..<end.lowerBound) else { return nil }
        let value = info[start.upperBound...]
        return value.firstIndex(of: "\"").map { String(value[..<$0]) }
    }

    /// The payload's files written out under `directory`.
    public func extractPayload(into directory: String) throws -> CpioExtractor.Counts {
        let file = try InputFile(path: path)
        let payload = try xarEntry(named: "Payload", in: file)
        guard payload.encoding == "application/octet-stream" else { throw XipError.toc("Payload is encoded \(payload.encoding)") }
        let cpio = try CpioExtractor(root: directory)
        let magic = try file.read(at: payload.offset, count: 4)
        if magic.starts(with: [0x1f, 0x8b]) {
            try inflateGzip(file, from: payload.offset, length: payload.length) { try cpio.push($0) }
        } else if magic == Data("pbzx".utf8) {
            try decodePbzx(file, from: payload.offset, length: payload.length) { try cpio.push($0) }
        } else {
            throw XipError.toc("a Payload that is neither gzip nor pbzx")
        }
        try cpio.finish()
        return cpio.counts
    }

    static func read(named name: String, in file: InputFile) throws -> Data {
        let entry = try xarEntry(named: name, in: file)
        guard entry.encoding == "application/octet-stream", entry.length < 64 << 20 else {
            throw XipError.toc("\(name): \(entry.encoding), \(entry.length) bytes")
        }
        return try file.read(at: entry.offset, count: Int(entry.length))
    }
}

/// A gzip stream at `start` in `file` inflated, its output handed to `sink` in pieces.
func inflateGzip(_ file: InputFile, from start: UInt64, length: UInt64, sink: (UnsafeRawBufferPointer) throws -> Void) throws {
    var stream = z_stream()
    guard inflateInit2_(&stream, 16 + MAX_WBITS, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size)) == Z_OK else {
        throw XipError.toc("zlib: inflateInit2")
    }
    defer { inflateEnd(&stream) }
    var output = [UInt8](repeating: 0, count: 1 << 20)
    var position = start
    let end = start + length
    var status = Z_OK
    while status != Z_STREAM_END {
        guard position < end else { throw XipError.truncated("a gzip payload") }
        var input = [UInt8](try file.read(at: position, count: Int(min(1 << 20, end - position))))
        position += UInt64(input.count)
        try input.withUnsafeMutableBytes { inBytes in
            stream.next_in = inBytes.bindMemory(to: Bytef.self).baseAddress
            stream.avail_in = uInt(inBytes.count)
            repeat {
                try output.withUnsafeMutableBytes { outBytes in
                    stream.next_out = outBytes.bindMemory(to: Bytef.self).baseAddress
                    stream.avail_out = uInt(outBytes.count)
                    status = inflate(&stream, Z_NO_FLUSH)
                    guard status == Z_OK || status == Z_STREAM_END || status == Z_BUF_ERROR else { throw XipError.toc("zlib: inflate \(status)") }
                    let produced = outBytes.count - Int(stream.avail_out)
                    if produced > 0 { try sink(UnsafeRawBufferPointer(rebasing: outBytes.prefix(produced))) }
                }
            } while stream.avail_out == 0 && status != Z_STREAM_END
        }
    }
}
