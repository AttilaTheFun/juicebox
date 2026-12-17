import CZlib
import Foundation

/// A xar archive's one file, as an Xcode .xip has it: `Content` (a pbzx stream of a cpio archive), stored as is.
public struct XarEntry: Equatable, Sendable {
    /// Where its bytes start in the archive file.
    public var offset: UInt64
    /// How many bytes it takes there.
    public var length: UInt64
    /// The xar encoding its bytes are in ("application/octet-stream": as is).
    public var encoding: String
}

public enum XipError: Error, CustomStringConvertible, Equatable {
    case notXar
    case truncated(String)
    case toc(String)
    case notPbzx
    case xz(Int32)
    case cpio(String)
    case unsafePath(String)
    case system(String, Int32)

    public var description: String {
        switch self {
        case .notXar: "not a xar archive (an Xcode .xip starts with \"xar!\")"
        case .truncated(let what): "the archive ends early: \(what)"
        case .toc(let what): "the xar table of contents: \(what)"
        case .notPbzx: "the xip's Content is not a pbzx stream"
        case .xz(let code): "an xz chunk failed to decode (lzma_ret \(code))"
        case .cpio(let what): "the cpio archive: \(what)"
        case .unsafePath(let path): "a path that leaves the output directory: \(path)"
        case .system(let call, let code): "\(call): \(String(cString: strerror(code)))"
        }
    }
}

/// The xar header and table of contents of the archive at `path`, and the entry named `name` in it.
public func xarEntry(named name: String, in file: InputFile) throws -> XarEntry {
    // header, big-endian: magic "xar!", header size (u16), version (u16), toc compressed (u64), toc uncompressed
    // (u64), checksum algorithm (u32)
    let header = try file.read(at: 0, count: 28)
    guard header.count == 28, header.prefix(4) == Data("xar!".utf8) else { throw XipError.notXar }
    let headerSize = UInt64(header.bigEndian(UInt16.self, at: 4))
    let tocCompressed = header.bigEndian(UInt64.self, at: 8)
    let tocSize = header.bigEndian(UInt64.self, at: 16)
    guard tocCompressed < 64 << 20, tocSize < 256 << 20 else { throw XipError.toc("implausibly large") }
    let compressed = try file.read(at: headerSize, count: Int(tocCompressed))
    guard compressed.count == Int(tocCompressed) else { throw XipError.truncated("table of contents") }
    let toc = try inflate(compressed, size: Int(tocSize))
    guard let xml = String(data: toc, encoding: .utf8) else { throw XipError.toc("not UTF-8") }
    var entry = try entryIn(toc: xml, named: name)
    entry.offset += headerSize + tocCompressed  // the heap follows the table of contents
    return entry
}

/// The `<file>` named `name` in a xar table of contents (offset still relative to the heap).
func entryIn(toc xml: String, named name: String) throws -> XarEntry {
    var rest = xml[...]
    while let start = rest.range(of: "<file") {
        guard let end = rest.range(of: "</file>", range: start.upperBound..<rest.endIndex) else { break }
        let file = rest[start.lowerBound..<end.upperBound]
        rest = rest[end.upperBound...]
        guard file.contains("<name>\(name)</name>") else { continue }
        guard let data = element("data", in: file),
              let offset = element("offset", in: data).flatMap({ UInt64($0) }),
              let length = element("length", in: data).flatMap({ UInt64($0) })
        else { throw XipError.toc("\(name) has no data offset and length") }
        let encoding = data.range(of: "<encoding style=\"").flatMap { r in
            data[r.upperBound...].firstIndex(of: "\"").map { String(data[r.upperBound..<$0]) }
        } ?? "application/octet-stream"
        return XarEntry(offset: offset, length: length, encoding: encoding)
    }
    throw XipError.toc("no file named \(name)")
}

private func element(_ name: String, in text: Substring) -> Substring? {
    guard let open = text.range(of: "<\(name)>"),
          let close = text.range(of: "</\(name)>", range: open.upperBound..<text.endIndex)
    else { return nil }
    return text[open.upperBound..<close.lowerBound]
}

/// zlib (with its header, as xar writes it) inflated to `size` bytes.
func inflate(_ data: Data, size: Int) throws -> Data {
    var out = Data(count: size)
    var outLength = uLongf(size)
    let status = data.withUnsafeBytes { input in
        out.withUnsafeMutableBytes { output in
            uncompress(
                output.bindMemory(to: Bytef.self).baseAddress, &outLength,
                input.bindMemory(to: Bytef.self).baseAddress, uLong(data.count))
        }
    }
    guard status == Z_OK, Int(outLength) == size else { throw XipError.toc("zlib status \(status)") }
    return out
}

extension Data {
    func bigEndian<T: FixedWidthInteger>(_: T.Type, at offset: Int) -> T {
        var value: T = 0
        for i in 0..<MemoryLayout<T>.size { value = value << 8 | T(self[startIndex + offset + i]) }
        return value
    }
}
