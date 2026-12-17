import CLzma
import CZlib
import Foundation
import Testing
@testable import XipKit

/// A cpio entry in the portable ASCII format.
private func entry(_ name: String, mode: UInt32, ino: Int, nlink: Int = 1, mtime: Int = 1_700_000_000, data: [UInt8] = []) -> [UInt8] {
    func o(_ v: Int, _ w: Int) -> String { let s = String(v, radix: 8); return String(repeating: "0", count: w - s.count) + s }
    let header = "070707" + o(1, 6) + o(ino, 6) + o(Int(mode), 6) + o(0, 6) + o(0, 6) + o(nlink, 6) + o(0, 6)
        + o(mtime, 11) + o(name.utf8.count + 1, 6) + o(data.count, 11)
    return Array(header.utf8) + Array(name.utf8) + [0] + data
}

private func xz(_ bytes: [UInt8]) -> [UInt8] {
    var out = [UInt8](repeating: 0, count: bytes.count + 4096)
    var position = 0
    let status = lzma_easy_buffer_encode(6, LZMA_CHECK_CRC64, nil, bytes, bytes.count, &out, &position, out.count)
    #expect(status == LZMA_OK)
    return Array(out[..<position])
}

private func be(_ v: UInt64, _ width: Int) -> [UInt8] { (0..<width).reversed().map { UInt8(truncatingIfNeeded: v >> (8 * UInt64($0))) } }

/// A xip: xar header, zlib table of contents naming Content and Metadata, and the heap.
private func xip(cpio: [UInt8], chunk: Int) -> [UInt8] {
    var pbzx = Array("pbzx".utf8) + be(UInt64(chunk), 8)
    var i = 0
    var raw = true
    while i < cpio.count {
        let piece = Array(cpio[i..<min(i + chunk, cpio.count)])
        let body = raw ? piece : xz(piece)  // (alternating: both kinds of chunk)
        pbzx += be(UInt64(piece.count), 8) + be(UInt64(body.count), 8) + body
        raw.toggle()
        i += chunk
    }
    let metadata = Array("<plist/>".utf8)
    let toc = """
        <?xml version="1.0" encoding="UTF-8"?><xar><toc><checksum style="sha1"><offset>0</offset><size>20</size></checksum>\
        <file id="1"><data><length>\(metadata.count)</length><encoding style="application/octet-stream"/>\
        <offset>20</offset><size>\(metadata.count)</size></data><type>file</type><name>Metadata</name></file>\
        <file id="2"><data><length>\(pbzx.count)</length><encoding style="application/octet-stream"/>\
        <offset>\(20 + metadata.count)</offset><size>\(pbzx.count)</size></data><type>file</type><name>Content</name></file>\
        </toc></xar>
        """
    let tocBytes = Array(toc.utf8)
    var compressed = [UInt8](repeating: 0, count: tocBytes.count + 1024)
    var length = uLongf(compressed.count)
    #expect(compress2(&compressed, &length, tocBytes, uLong(tocBytes.count), 9) == Z_OK)
    let header = Array("xar!".utf8) + be(28, 2) + be(1, 2) + be(UInt64(length), 8) + be(UInt64(tocBytes.count), 8) + be(1, 4)
    return header + compressed[..<Int(length)] + [UInt8](repeating: 0, count: 20) + metadata + pbzx
}

@Test func unpacksAXip() throws {
    let big = (0..<300_000).map { UInt8(truncatingIfNeeded: $0 &* 31 &+ $0 >> 7) }
    var cpio = entry(".", mode: 0o040755, ino: 1)
    cpio += entry("./Xcode.app", mode: 0o040755, ino: 2)
    cpio += entry("./Xcode.app/Contents", mode: 0o040555, ino: 3)  // read-only, with files under it
    cpio += entry("./Xcode.app/Contents/Info.plist", mode: 0o100644, ino: 4, data: Array("<plist>hi</plist>".utf8))
    cpio += entry("./Xcode.app/Contents/big", mode: 0o100755, ino: 5, data: big)
    cpio += entry("./Xcode.app/Contents/Current", mode: 0o120755, ino: 6, data: Array("big".utf8))
    cpio += entry("./Xcode.app/Contents/one", mode: 0o100644, ino: 7, nlink: 2, data: Array("same".utf8))
    cpio += entry("./Xcode.app/Contents/two", mode: 0o100644, ino: 7, nlink: 2, data: Array("NULL".utf8))  // (Apple's placeholder, for 4 bytes)
    cpio += entry("./Xcode.app/Contents/empty", mode: 0o100600, ino: 8)
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    cpio += [UInt8](repeating: 0, count: 300)

    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("unxip-\(UUID().uuidString)").path
    defer { chmod(dir + "/out/Xcode.app/Contents", 0o755); try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xip(cpio: cpio, chunk: 65_536)).write(to: URL(fileURLWithPath: dir + "/x.xip"))

    let counts = try unxip(dir + "/x.xip", into: dir + "/out")
    #expect(counts == .init(directories: 2, files: 4, links: 1, hardLinks: 1, bytes: UInt64(17 + big.count + 4)))
    let c = dir + "/out/Xcode.app/Contents"
    #expect(try String(contentsOfFile: c + "/Info.plist", encoding: .utf8) == "<plist>hi</plist>")
    #expect(try Array(Data(contentsOf: URL(fileURLWithPath: c + "/big"))) == big)
    #expect(try FileManager.default.destinationOfSymbolicLink(atPath: c + "/Current") == "big")
    #expect(try String(contentsOfFile: c + "/two", encoding: .utf8) == "same")
    var s = stat(), t = stat()
    stat(c + "/one", &s); stat(c + "/two", &t)
    #expect(s.st_ino == t.st_ino)
    stat(c + "/big", &s)
    #expect(s.st_mode & 0o7777 == 0o755)
    #expect(s.st_mtim.tv_sec == 1_700_000_000)
    stat(c, &s)
    #expect(s.st_mode & 0o7777 == 0o555)
}

@Test func refusesAPathOutOfTheDirectory() throws {
    var cpio = entry("./../escape", mode: 0o100644, ino: 1, data: [1])
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("unxip-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xip(cpio: cpio, chunk: 4096)).write(to: URL(fileURLWithPath: dir + "/x.xip"))
    #expect(throws: XipError.unsafePath("./../escape")) { try unxip(dir + "/x.xip", into: dir + "/out") }
}

@Test func findsContentInTheTableOfContents() throws {
    let toc = "<toc><file id=\"1\"><name>Metadata</name><data><offset>20</offset><length>5</length></data></file>"
        + "<file id=\"2\"><data><length>99</length><offset>25</offset><encoding style=\"application/octet-stream\"/></data><name>Content</name></file></toc>"
    #expect(try entryIn(toc: toc, named: "Content") == XarEntry(offset: 25, length: 99, encoding: "application/octet-stream"))
}

@Test func refusesDataInALaterHardLink() throws {
    var cpio = entry("./one", mode: 0o100644, ino: 7, nlink: 2, data: Array("same".utf8))
    cpio += entry("./two", mode: 0o100644, ino: 7, nlink: 2, data: Array("diff".utf8))
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("unxip-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xip(cpio: cpio, chunk: 4096)).write(to: URL(fileURLWithPath: dir + "/x.xip"))
    #expect(throws: XipError.cpio("a later hard link carries data: ./two")) { try unxip(dir + "/x.xip", into: dir + "/out") }
}

@Test func refusesAPathThroughASymbolicLink() throws {
    var cpio = entry("./out", mode: 0o120755, ino: 1, data: Array("/tmp".utf8))
    cpio += entry("./out/evil", mode: 0o100644, ino: 2, data: [1])
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("unxip-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xip(cpio: cpio, chunk: 4096)).write(to: URL(fileURLWithPath: dir + "/x.xip"))
    #expect(throws: XipError.unsafePath("./out/evil")) { try unxip(dir + "/x.xip", into: dir + "/out") }
}

@Test func refusesADirectoryOverASymbolicLink() throws {
    var cpio = entry("./d", mode: 0o120755, ino: 1, data: Array("/tmp".utf8))
    cpio += entry("./d", mode: 0o040700, ino: 2)
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("unxip-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xip(cpio: cpio, chunk: 4096)).write(to: URL(fileURLWithPath: dir + "/x.xip"))
    #expect(throws: XipError.unsafePath("./d")) { try unxip(dir + "/x.xip", into: dir + "/out") }
}

/// A xar archive of named entries, stored as they are (a flat installer package's shape).
private func xar(_ entries: [(String, [UInt8])]) -> [UInt8] {
    var heap: [UInt8] = []
    var files = ""
    for (i, (name, bytes)) in entries.enumerated() {
        files += "<file id=\"\(i + 1)\"><data><length>\(bytes.count)</length><encoding style=\"application/octet-stream\"/>"
            + "<offset>\(heap.count)</offset><size>\(bytes.count)</size></data><type>file</type><name>\(name)</name></file>"
        heap += bytes
    }
    let toc = Array("<?xml version=\"1.0\" encoding=\"UTF-8\"?><xar><toc>\(files)</toc></xar>".utf8)
    var compressed = [UInt8](repeating: 0, count: toc.count + 1024)
    var length = uLongf(compressed.count)
    _ = compress2(&compressed, &length, toc, uLong(toc.count), 9)
    let header = Array("xar!".utf8) + be(28, 2) + be(1, 2) + be(UInt64(length), 8) + be(UInt64(toc.count), 8) + be(1, 4)
    return header + compressed[..<Int(length)] + heap
}

private func gzip(_ bytes: [UInt8]) -> [UInt8] {
    var stream = z_stream()
    deflateInit2_(&stream, 9, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size))
    var out = [UInt8](repeating: 0, count: bytes.count + 1024)
    var input = bytes
    input.withUnsafeMutableBufferPointer { i in
        out.withUnsafeMutableBufferPointer { o in
            stream.next_in = i.baseAddress; stream.avail_in = uInt(i.count)
            stream.next_out = o.baseAddress; stream.avail_out = uInt(o.count)
            _ = deflate(&stream, Z_FINISH)
        }
    }
    let n = Int(stream.total_out)
    deflateEnd(&stream)
    return Array(out[..<n])
}

@Test func installsAFlatPackagesPayload() throws {
    var cpio = entry(".", mode: 0o040755, ino: 1)
    cpio += entry("./System/Library/PrivateFrameworks/MobileDevice.framework", mode: 0o040755, ino: 2)
    cpio += entry("./System/Library/PrivateFrameworks/MobileDevice.framework/MobileDevice", mode: 0o100755, ino: 3, data: Array("binary".utf8))
    cpio += entry("TRAILER!!!", mode: 0, ino: 0)
    let info = Array("<pkg-info format-version=\"2\" identifier=\"com.apple.pkg.MobileDevice\" version=\"4.0\" system-volume-group-install-location=\"/Library/Apple/\" auth=\"root\"></pkg-info>".utf8)
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("pkg-\(UUID().uuidString)").path
    defer { try? FileManager.default.removeItem(atPath: dir) }
    try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    try Data(xar([("Payload", gzip(cpio)), ("Bom", Array("BOMStore".utf8)), ("PackageInfo", info)])).write(to: URL(fileURLWithPath: dir + "/MobileDevice.pkg"))
    let package = try FlatPackage(path: dir + "/MobileDevice.pkg")
    #expect(package.attribute("identifier") == "com.apple.pkg.MobileDevice")
    #expect(package.attribute("system-volume-group-install-location") == "/Library/Apple/")
    #expect(package.attribute("install-location") == nil)
    #expect(package.bom == Data("BOMStore".utf8))
    let counts = try package.extractPayload(into: dir + "/root/Library/Apple")
    #expect(counts.files == 1)
    #expect(try String(contentsOfFile: dir + "/root/Library/Apple/System/Library/PrivateFrameworks/MobileDevice.framework/MobileDevice", encoding: .utf8) == "binary")
}
