// The reading of a disk image's volume (disk-images/HFSVolume.swift), with volumes made here, block by block: a good one, and damaged ones.
// A stranger may have made the image: a damaged one is refused, or its files are, and never read out of its bounds, for ever, or
// without end. tools/disk-images/test.sh runs this with a limit on its time and memory.
//
//   test                       the good volume and each kind of damage
//   test <rounds> <seed>       that many volumes with a few random bytes changed, some cut short
import Glibc

func big<T: FixedWidthInteger>(_ value: T) -> [UInt8] { withUnsafeBytes(of: value.bigEndian) { Array($0) } }
func padded(_ bytes: [UInt8], _ count: Int) -> [UInt8] {
    precondition(bytes.count <= count)
    return bytes + [UInt8](repeating: 0, count: count - bytes.count)
}

let block = 4096
struct Fork {
    var size: UInt64 = 0, extents: [(UInt32, UInt32)] = []
    var bytes: [UInt8] { padded(big(size) + big(UInt32(0)) + big(extents.reduce(0) { $0 &+ $1.1 }) + extents.flatMap { big($0.0) + big($0.1) }, 80) }
}

/// A catalog's record: a folder, or a file
struct Entry {
    var parent: UInt32, id: UInt32, name: String, folder = false, mode: UInt16 = 0o100644, data = Fork(), resource = Fork(), info: [UInt8] = [], special: UInt32 = 0
    var record: [UInt8] {
        let units = Array(name.utf16), key = big(parent) + big(UInt16(units.count)) + units.flatMap { big($0) }
        var about = big(UInt16(folder ? 1 : 2)) + [0, 0] + big(UInt32(0)) + big(id) + [UInt8](repeating: 0, count: 20)
        about += big(UInt32(501)) + big(UInt32(20)) + [0, 0] + big(folder ? UInt16(0o040755) : mode) + big(special) + padded(info, 40)
        about += folder ? [] : data.bytes + resource.bytes
        return big(UInt16(key.count)) + key + about
    }
}
func attribute(_ id: UInt32, _ name: String, _ value: [UInt8], says: UInt32? = nil) -> [UInt8] {
    let units = Array(name.utf16), key = [0, 0] + big(id) + big(UInt32(0)) + big(UInt16(units.count)) + units.flatMap { big($0) }
    let record = big(UInt16(key.count)) + key + big(UInt32(0x10)) + [UInt8](repeating: 0, count: 8) + big(says ?? UInt32(value.count)) + value
    return record + (record.count % 2 == 0 ? [] : [0])
}

/// A tree of a header and leaves, one block each. `next`: where each leaf points
func tree(_ leaves: [[[UInt8]]], next: [UInt32]? = nil) -> [UInt8] {
    var header = [UInt8](repeating: 0, count: 8) + [1, 0] + big(UInt16(3)) + [0, 0]
    header += big(UInt16(1)) + big(UInt32(1)) + big(UInt32(0)) + big(UInt32(leaves.isEmpty ? 0 : 1)) + big(UInt32(leaves.count)) + big(UInt16(block)) + big(UInt16(516)) + big(UInt32(leaves.count + 1))
    return padded(header, block) + leaves.enumerated().flatMap { i, records in
        var node = big(next?[i] ?? (i + 1 < leaves.count ? UInt32(i + 2) : 0)) + big(UInt32(0)) + [0xFF, 1] + big(UInt16(records.count)) + [0, 0], places: [UInt16] = []
        for record in records {
            places.append(UInt16(node.count))
            node += record
        }
        places.append(UInt16(node.count))
        return padded(node, block - 2 * places.count) + places.reversed().flatMap { big($0) }
    }
}

struct Volume {
    let long = (0..<9000).map { UInt8(truncatingIfNeeded: $0 / 7) }
    var entries: [Entry]
    var attributes = [attribute(20, "dev.juicebox.x", Array("y".utf8))]
    var next: [UInt32]? = nil
    var blocks: UInt32 = 24
    init() {
        entries = [
            Entry(parent: 1, id: 2, name: "Test", folder: true), Entry(parent: 2, id: 16, name: "Folder", folder: true),
            Entry(parent: 2, id: 20, name: "file", data: Fork(size: 6, extents: [(16, 1)])), Entry(parent: 16, id: 21, name: "long", mode: 0o100755, data: Fork(size: 9000, extents: [(18, 1), (17, 1), (19, 1)])),
            Entry(parent: 16, id: 22, name: "link", mode: 0o120755, data: Fork(size: 7, extents: [(20, 1)])),
            // (a hard link: a name, and the file it stands for in a folder of the system's)
            Entry(parent: 2, id: 23, name: "\0\0\0\0HFS+ Private Data", folder: true), Entry(parent: 23, id: 24, name: "iNode5", data: Fork(size: 6, extents: [(16, 1)])),
            Entry(parent: 16, id: 25, name: "again", info: Array("hlnkhfs+".utf8), special: 5),
            // (Finder info: a number, the day it was added and a count, which macOS keeps to itself; and with a type, a creator and a flag)
            Entry(parent: 16, id: 26, name: "added", data: Fork(size: 6, extents: [(16, 1)]), info: [UInt8](repeating: 0, count: 16) + [0, 0, 0, 9, 0x6B, 0x36, 0xBB, 0x4B, 0, 0, 0, 0, 0, 0, 0, 2]),
            Entry(parent: 16, id: 27, name: "typed", data: Fork(size: 6, extents: [(16, 1)]), info: Array("TEXTttxt".utf8) + [4, 0, 0, 0, 0, 0, 0, 0] + [0, 0, 0, 9, 0x6B, 0x36, 0xBB, 0x4B, 0x80, 1, 0, 0, 0, 0, 0, 2]),
        ]
    }
    var bytes: [UInt8] {
        let half = entries.count / 2, catalog = tree([entries[..<half].map(\.record), entries[half...].map(\.record)], next: next), named = tree([attributes])
        var header = padded(big(UInt16(0x482B)) + big(UInt16(4)), 40) + big(UInt32(block)) + big(blocks) + big(UInt32(2))
        header = padded(header, 112) + [UInt8](repeating: 0, count: 160) + Fork(size: UInt64(catalog.count), extents: [(1, 3)]).bytes + Fork(size: UInt64(named.count), extents: [(4, 2)]).bytes
        var all = padded([UInt8](repeating: 0, count: 1024) + header, block) + catalog + named
        all = padded(all, 16 * block) + padded(Array("hello\n".utf8), block) + padded(Array(long[4096..<8192]), block) + padded(Array(long[..<4096]), block) + padded(Array(long[8192...]), block)
        return padded(all + Array("../file".utf8), 24 * block)
    }
}

var path = Array("/dev/shm/volume.XXXXXX".utf8CString)
let memory = mkstemp(&path)
unlink(path)
func open(_ bytes: [UInt8]) throws -> HFSVolume {
    guard ftruncate(memory, 0) == 0, pwrite(memory, bytes, bytes.count, 0) == bytes.count else { fatalError("no memory") }
    return try HFSVolume(file: memory, size: UInt64(bytes.count))
}
/// Every file, as a mount would be read; how many there are. (Fewer than the volume has room for, or something goes round in a circle.)
func walk(_ volume: HFSVolume, _ folder: UInt32 = HFSVolume.root, _ path: String = "", _ each: (String, HFSVolume.Node, [UInt8]?) -> Void) -> Int {
    var count = 0
    for entry in volume.folders[folder]!.entries {
        count += 1
        precondition(count < 10_000 && path.utf8.count < 100_000, "it has no end")
        let node = volume.nodes[entry.id]!
        for resource in [false, true] {
            var bytes: [UInt8]? = []
            // (as FUSE asks, and once far behind the end)
            for at in stride(from: UInt64(0), to: 3 << 17, by: 1 << 17) + [1 << 40, .max] {
                if let part = try? volume.read(resource ? node.resource : node.data, at: at, 1 << 17) { bytes? += part } else { bytes = nil }
            }
            if !resource { each(path + entry.name, node, bytes) }
        }
        for case .fork(let fork) in (volume.attributes[entry.id] ?? [:]).values { _ = try? volume.read(fork, at: 0, 1 << 17) }
        precondition(volume.child(of: folder, called: entry.name) != nil, "a file isn't found by its name")
        if node.isFolder { count += walk(volume, entry.id, "\(path)\(entry.name)/", each) }
    }
    return count
}

setvbuf(stdout, nil, _IOLBF, 0)
if CommandLine.arguments.count == 3 {
    let good = Volume().bytes, places = stride(from: 0, to: good.count, by: 64).filter { p in good[p..<p + 64].contains { $0 != 0 } }
    var state = UInt64(CommandLine.arguments[2])! &* 6_364_136_223_846_793_005 &+ 1, whole = 0, refused = 0
    func random(_ below: Int) -> Int {
        state ^= state << 13
        state ^= state >> 7
        state ^= state << 17
        return Int(state % UInt64(below))
    }
    for _ in 0..<Int(CommandLine.arguments[1])! {
        var bytes = good
        for _ in 0...random(5) {
            let at = places[random(places.count)] + random(60)
            switch random(3) {
            case 0: bytes[at] = UInt8(random(256))
            case 1: bytes[at] = [0, 1, 2, 0x7F, 0xFF][random(5)]
            default: for i in 0..<4 { bytes[at + i] = [0, 0xFF, 0x7F, 1][random(4)] }
            }
        }
        if random(20) == 0 { bytes.removeLast(random(bytes.count)) }
        if let volume = try? open(bytes) {
            whole += 1
            _ = walk(volume) { _, _, _ in }
        } else {
            refused += 1
        }
    }
    print("ok    \(whole + refused) volumes with random damage: \(refused) refused, the files of the others read")
    exit(0)
}

var wrong = false
func check(_ what: String, _ right: Bool, _ found: String = "") {
    print("\(right ? "ok   " : "WRONG") \(what)\(right ? "" : ": \(found)")")
    if !right { wrong = true }
}

do {
    var found: [String: (HFSVolume.Node, [UInt8]?)] = [:]
    let good = Volume(), volume = try open(good.bytes), count = walk(volume) { found[$0] = ($1, $2) }
    check("a good volume: its files", count == 7 && found.keys.sorted() == ["Folder", "Folder/added", "Folder/again", "Folder/link", "Folder/long", "Folder/typed", "file"], "\(found.keys.sorted())")
    check("... its name, sizes and modes", volume.name == "Test" && found["Folder/long"]?.0.data.size == 9000 && found["Folder/long"]?.0.mode == 0o100755 && found["Folder"]?.0.mode == 0o040755)
    check("... a file in three places", found["Folder/long"]?.1 == good.long)
    check("... a link, and a hard link", found["Folder/link"]?.1 == Array("../file".utf8) && found["Folder/again"]?.1 == Array("hello\n".utf8))
    if case .bytes(let value)? = volume.attributes[20]?["dev.juicebox.x"] { check("... an attribute", value == Array("y".utf8)) } else { check("... an attribute", false, "none") }
    check("... Finder info, without what macOS keeps to itself", found["Folder/added"]?.0.finderInfo == [UInt8](repeating: 0, count: 32)
        && found["Folder/typed"]?.0.finderInfo == Array("TEXTttxt".utf8) + [4] + [UInt8](repeating: 0, count: 15) + [0x80, 1] + [UInt8](repeating: 0, count: 6), "\(found["Folder/typed"]?.0.finderInfo ?? [])")
    check("... names in capitals too", volume.child(of: 2, called: "FILE") == 20)
} catch { check("a good volume", false, "\(error)") }

/// The volume is refused, for this reason
func refused(_ what: String, _ reason: String, cut: Int? = nil, _ volume: (inout Volume) -> Void = { _ in }, bytes change: (inout [UInt8]) -> Void = { _ in }) {
    var made = Volume()
    volume(&made)
    var bytes = made.bytes
    change(&bytes)
    if let cut { bytes.removeLast(bytes.count - cut) }
    do {
        _ = walk(try open(bytes)) { _, _, _ in }
        check(what, false, "it isn't refused")
    } catch { check(what, (error as? Damaged)?.what == reason, "\(error)") }
}
func set(_ at: Int, _ value: [UInt8]) -> (inout [UInt8]) -> Void { { $0.replaceSubrange(at..<at + value.count, with: value) } }

refused("empty", "the disk ends before its volume", cut: 0)
refused("cut short in its header", "the disk ends before its volume", cut: 1200)
refused("cut short in its catalog", "the volume is larger than its disk", cut: 2 * block)
refused("cut short in its last file", "the volume is larger than its disk", cut: 20 * block)
refused("not a volume", "it is no HFS+ volume", bytes: set(1024, [0, 0]))
refused("more blocks than the disk", "the volume is larger than its disk") { $0.blocks = .max }
refused("blocks of no bytes", "the volume is larger than its disk", bytes: set(1024 + 40, big(UInt32(0))))
refused("blocks of 3000 bytes", "the volume is larger than its disk", bytes: set(1024 + 40, big(UInt32(3000))))
refused("a catalog outside of the volume", "a file lies outside of the volume", bytes: set(1024 + 272 + 16, big(UInt32.max)))
refused("a catalog larger than its blocks", "a file is longer than its blocks", bytes: set(1024 + 272, big(UInt64.max)))
refused("nodes of no bytes", "a tree has a wrong header", bytes: set(block + 32, big(UInt16(0))))
refused("more nodes than the catalog", "a tree has a wrong header", bytes: set(block + 36, big(UInt32.max)))
refused("a node that points to itself", "a tree's leaves go round in a circle, or out of it") { $0.next = [1, 0] }
refused("two nodes that point to each other", "a tree's leaves go round in a circle, or out of it") { $0.next = [2, 1] }
refused("a node that points out of the tree", "a tree's leaves go round in a circle, or out of it") { $0.next = [.max, 0] }
refused("a node with too many records", "a tree's leaf has too many records", bytes: set(2 * block + 10, big(UInt16.max)))
refused("a record outside of its node", "a tree's leaf has records in the wrong places", bytes: set(3 * block - 4, big(UInt16.max)))
refused("a record of no bytes", "a tree's leaf has records in the wrong places", bytes: set(3 * block - 4, big(UInt16(14))))
refused("a key longer than its record", "a key is longer than its record", bytes: set(2 * block + 14, big(UInt16.max)))
refused("a name longer than its key", "a record is cut short", bytes: set(2 * block + 14 + 2 + 4, big(UInt16(200))))
refused("a file larger than its blocks", "a file is longer than its blocks") { $0.entries[2].data.size = 1 << 62 }
refused("a file outside of the volume", "a file lies outside of the volume") { $0.entries[2].data.extents = [(.max, .max)] }
refused("no root", "it has no root") { $0.entries[0].id = 99 }
refused("a file in no folder", "a file is in no folder") { $0.entries[2].parent = 77 }
refused("a file in a file", "a file is in no folder") { $0.entries[3].parent = 20 }
refused("two files with one number", "two files have one number") { $0.entries[3].id = 20 }
refused("a file called ..", "a file has no name") { $0.entries[2].name = ".." }
refused("a hard link to nothing", "a hard link has no file") { $0.entries[7].special = 6 }
refused("a hard link to a folder that it is in", "a hard link has no file") {
    $0.entries[6] = Entry(parent: 23, id: 24, name: "iNode5", folder: true)
    $0.entries[7].parent = 24
}
refused("an attribute longer than its record", "a record is cut short") { $0.attributes = [attribute(20, "dev.juicebox.x", [1], says: .max)] }
do {
    // (two folders in each other are reached from nowhere)
    var volume = Volume()
    volume.entries[1].parent = 23
    volume.entries[5].parent = 16
    let count = walk(try open(volume.bytes)) { _, _, _ in }
    check("two folders in each other are not shown", count == 1, "\(count) files")
} catch { check("two folders in each other are not shown", "\(error)" == "Damaged(what: \"a hard link has no file\")", "\(error)") }
exit(wrong ? 1 : 0)
