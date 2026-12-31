// An HFS+ volume of a disk image, read only. The image may be a stranger's: every length and place in it is checked before use, and a
// volume whose trees don't hold together isn't mounted. The three trees (catalog, extents, attributes) are read whole at the start,
// leaf by leaf along their links, each node at most once, so that no later question follows a pointer of the image's.
//
// The format: Apple's Technical Note TN1150.

import Glibc

struct Damaged: Error { var what: String }

/// A disk's blocks, or a part of them
struct Bytes {
    var values: ArraySlice<UInt8>

    init(_ values: ArraySlice<UInt8>) { self.values = values }
    var count: Int { values.count }

    func part(_ at: Int, _ length: Int) throws -> Bytes {
        guard at >= 0, length >= 0, at <= count, length <= count - at else { throw Damaged(what: "a record is cut short") }
        return Bytes(values[values.startIndex + at..<values.startIndex + at + length])
    }

    func number<T: FixedWidthInteger & UnsignedInteger>(_ at: Int, _: T.Type) throws -> T {
        var value: T = 0
        for byte in try part(at, MemoryLayout<T>.size).values { value = value << 8 | T(byte) }
        return value
    }
    func u16(_ at: Int) throws -> Int { Int(try number(at, UInt16.self)) }
    func u32(_ at: Int) throws -> UInt32 { try number(at, UInt32.self) }
    func u64(_ at: Int) throws -> UInt64 { try number(at, UInt64.self) }
}

final class HFSVolume: Sendable {
    struct Extent { var start: UInt64, count: UInt64 }
    struct Fork {
        var size: UInt64 = 0
        var extents: [Extent] = []
        var blocks: UInt64 { extents.reduce(0) { $0 + $1.count } }
    }
    enum Attribute { case bytes([UInt8]), fork(Fork) }

    struct Node {
        var id: UInt32
        var mode: UInt32
        var flags: UInt8  // (chflags': 0x20 is a compressed file)
        var device: UInt32
        var links: UInt32 = 1
        var created: UInt32, changed: UInt32, attributesChanged: UInt32, read: UInt32
        var finderInfo: [UInt8]
        var data = Fork(), resource = Fork()
        var isFolder: Bool { mode & 0o170000 == 0o040000 }
        var isLink: Bool { mode & 0o170000 == 0o120000 }
    }
    struct Folder {
        var parent: UInt32
        var entries: [(name: String, id: UInt32)] = []
        var byName: [String: UInt32] = [:]
    }

    static let root: UInt32 = 2
    let blockSize: UInt64, totalBlocks: UInt64, freeBlocks: UInt64
    let name: String
    let nodes: [UInt32: Node]
    let folders: [UInt32: Folder]
    let attributes: [UInt32: [String: Attribute]]

    /// A file's Finder info as macOS shows it: without a number of its own, the day it was added and how often it was written
    /// to, which the volume keeps in the same place
    private static func shown(_ info: [UInt8]) -> [UInt8] {
        info.enumerated().map { (16..<24).contains($0) || $0 >= 28 ? 0 : $1 }
    }
    private let file: Int32
    private let keepsCase: Bool

    /// (Of the blocks as they are in the file `file`, `size` bytes)
    init(file: Int32, size: UInt64) throws {
        self.file = file
        let header = Bytes(try Self.read(file, at: 1024, 512, within: size)[...])
        let signature = try header.u16(0), version = try header.u16(2)
        guard (signature == 0x482B && version == 4) || (signature == 0x4858 && version == 5) else { throw Damaged(what: "it is no HFS+ volume") }
        let blockSize = UInt64(try header.u32(40)), totalBlocks = UInt64(try header.u32(44))
        guard blockSize >= 512, blockSize <= 1 << 26, blockSize & (blockSize - 1) == 0, totalBlocks <= size / blockSize else {
            throw Damaged(what: "the volume is larger than its disk")
        }
        self.blockSize = blockSize
        self.totalBlocks = totalBlocks
        freeBlocks = min(UInt64(try header.u32(48)), totalBlocks)

        func fork(_ record: Bytes) throws -> Fork {
            Fork(size: try record.u64(0), extents: try extents(try record.part(16, 64)))
        }
        func extents(_ record: Bytes) throws -> [Extent] {
            var found: [Extent] = []
            for i in 0..<8 {
                let extent = Extent(start: UInt64(try record.u32(i * 8)), count: UInt64(try record.u32(i * 8 + 4)))
                guard extent.count > 0 else { break }
                guard extent.start + extent.count <= totalBlocks else { throw Damaged(what: "a file lies outside of the volume") }
                found.append(extent)
            }
            return found
        }
        func tree(_ fork: Fork, _ leaf: (_ key: Bytes, _ record: Bytes) throws -> Void) throws {
            guard fork.size > 0 else { return }
            func bytes(at: UInt64, _ count: Int) throws -> Bytes { Bytes(try Self.read(fork, at: at, count, file: file, blockSize: blockSize, within: size)[...]) }
            let header = try bytes(at: 0, 512)
            let nodeSize = try header.u16(14 + 18), nodes = try header.u32(14 + 22)
            guard try header.number(8, UInt8.self) == 1, nodeSize >= 512, nodeSize & (nodeSize - 1) == 0, UInt64(nodes) * UInt64(nodeSize) <= fork.size else {
                throw Damaged(what: "a tree has a wrong header")
            }
            var next = try header.u32(14 + 10), seen = Set<UInt32>()
            while next != 0 {
                guard next < nodes, seen.insert(next).inserted else { throw Damaged(what: "a tree's leaves go round in a circle, or out of it") }
                let node = try bytes(at: UInt64(next) * UInt64(nodeSize), nodeSize)
                guard try node.number(8, UInt8.self) == 0xFF else { throw Damaged(what: "a tree's leaf is none") }
                let records = try node.u16(10)
                guard 14 + 2 * (records + 1) <= nodeSize else { throw Damaged(what: "a tree's leaf has too many records") }
                for i in 0..<records {
                    let from = try node.u16(nodeSize - 2 * (i + 1)), to = try node.u16(nodeSize - 2 * (i + 2))
                    guard from >= 14, from < to, to <= nodeSize - 2 * (records + 1) else { throw Damaged(what: "a tree's leaf has records in the wrong places") }
                    let record = try node.part(from, to - from), length = try record.u16(0)
                    let data = (2 + length + 1) & ~1
                    guard data <= record.count else { throw Damaged(what: "a key is longer than its record") }
                    try leaf(try record.part(2, length), try record.part(data, record.count - data))
                }
                next = try node.u32(0)
            }
        }
        func name(_ record: Bytes) throws -> String {
            let length = try record.u16(0)
            guard length <= 255 else { throw Damaged(what: "a name is too long") }
            var units: [UInt16] = []
            for i in 0..<length {
                let unit = UInt16(try record.u16(2 + 2 * i))
                units.append(unit == 0x2F ? 0x3A : unit == 0 ? 0x2400 : unit)  // (the Finder's "/" is a path's ":")
            }
            return String(decoding: units, as: UTF16.self)
        }

        // The parts of files that have more than eight, in their files' order (the tree's)
        var more: [UInt64: [(at: UInt64, extents: [Extent])]] = [:]
        func whole(_ fork: Fork, _ id: UInt32, resource: Bool = false) throws -> Fork {
            var fork = fork, blocks = fork.blocks
            for part in more[UInt64(id) << 8 | (resource ? 0xFF : 0)] ?? [] {
                guard part.at == blocks else { throw Damaged(what: "a part of a file is missing") }
                fork.extents += part.extents
                blocks = fork.blocks
            }
            guard fork.size <= blocks * blockSize else { throw Damaged(what: "a file is longer than its blocks") }
            return fork
        }
        try tree(try fork(try header.part(192, 80))) { key, record in
            guard record.count >= 64 else { throw Damaged(what: "a record is cut short") }
            more[UInt64(try key.u32(2)) << 8 | UInt64(try key.number(0, UInt8.self)), default: []].append((UInt64(try key.u32(6)), try extents(record)))
        }

        // The files and folders
        var nodes: [UInt32: Node] = [:], folders: [UInt32: Folder] = [:]
        var names: [(parent: UInt32, name: String, id: UInt32)] = [], hardLinks: [Int: UInt32] = [:]
        let catalog = try whole(try fork(try header.part(272, 80)), 4)
        try tree(catalog) { key, record in
            let kind = try record.u16(0)
            guard kind == 1 || kind == 2 else { return }
            let isFolder = kind == 1, id = try record.u32(8), parent = try key.u32(0), called = try name(try key.part(4, key.count - 4))
            guard id >= 16 || (id == Self.root && isFolder) else { throw Damaged(what: "a file has a number of the system's") }
            var mode = UInt32(try record.u16(32 + 10))
            if mode & 0o170000 == 0 { mode = isFolder ? 0o040755 : 0o100755 }
            guard (mode & 0o170000 == 0o040000) == isFolder else { throw Damaged(what: "a folder is a file, or a file a folder") }
            var node = Node(
                id: id, mode: mode, flags: try record.number(32 + 9, UInt8.self), device: try record.u32(32 + 12), created: try record.u32(12),
                changed: try record.u32(16), attributesChanged: try record.u32(20), read: try record.u32(24), finderInfo: Self.shown(Array(try record.part(48, 32).values)))
            if !isFolder {
                node.data = try whole(try fork(try record.part(88, 80)), id)
                node.resource = try whole(try fork(try record.part(168, 80)), id, resource: true)
                if try record.u32(48) == 0x686C_6E6B /* hlnk */, try record.u32(52) == 0x6866_732B /* hfs+ */ {
                    hardLinks[names.count] = node.device  // (the name's file is the one with that number, in a folder of the system's)
                }
            } else {
                folders[id] = Folder(parent: parent)
            }
            guard nodes.updateValue(node, forKey: id) == nil else { throw Damaged(what: "two files have one number") }
            names.append((parent, called, id))
        }
        guard folders[Self.root] != nil else { throw Damaged(what: "it has no root") }
        self.name = names.first { $0.id == Self.root }?.name ?? ""

        // What each folder has in it. (One folder has one parent, so what is reached from the root is a tree.)
        let foldsCase = try signature == 0x482B || Bytes(try Self.read(catalog, at: 0, 512, file: file, blockSize: blockSize, within: size)[...]).number(14 + 37, UInt8.self) != 0xBC
        keepsCase = !foldsCase
        let hidden: Set = ["\u{2400}\u{2400}\u{2400}\u{2400}HFS+ Private Data", ".HFS+ Private Directory Data\r", ".journal", ".journal_info_block"]
        let linked = names.first { $0.parent == Self.root && $0.name == "\u{2400}\u{2400}\u{2400}\u{2400}HFS+ Private Data" }?.id
        var linkedFiles: [String: UInt32] = [:], linkCounts: [UInt32: UInt32] = [:]
        for entry in names where entry.parent == linked { linkedFiles[entry.name] = entry.id }
        for (i, entry) in names.enumerated() where entry.id != Self.root {
            if entry.parent == Self.root && hidden.contains(entry.name) { continue }
            guard !entry.name.isEmpty, entry.name != ".", entry.name != ".." else { throw Damaged(what: "a file has no name") }
            var id = entry.id
            if let number = hardLinks[i] {
                guard let target = linkedFiles["iNode\(number)"], nodes[target]?.isFolder == false else { throw Damaged(what: "a hard link has no file") }
                id = target
                linkCounts[id, default: 0] += 1
            }
            guard folders[entry.parent] != nil else { throw Damaged(what: "a file is in no folder") }
            folders[entry.parent]!.entries.append((entry.name, id))
            folders[entry.parent]!.byName[foldsCase ? entry.name.lowercased() : entry.name] = id
        }
        for (id, count) in linkCounts { nodes[id]!.links = count }
        self.nodes = nodes
        self.folders = folders

        // Extended attributes
        var attributes: [UInt32: [String: Attribute]] = [:]
        try tree(try whole(try fork(try header.part(352, 80)), 8)) { key, record in
            let id = try key.u32(2), called = try name(try key.part(10, key.count - 10))
            switch try record.u32(0) {
            case 0x10: attributes[id, default: [:]][called] = .bytes(Array(try record.part(16, Int(try record.u32(12))).values))
            case 0x20: attributes[id, default: [:]][called] = .fork(try fork(try record.part(8, 80)))
            case 0x30:
                // (the same attribute's further parts)
                guard case .fork(var fork)? = attributes[id]?[called], UInt64(try key.u32(6)) == fork.blocks else { throw Damaged(what: "a part of an attribute is missing") }
                fork.extents += try extents(try record.part(8, 64))
                attributes[id]![called] = .fork(fork)
            default: break
            }
        }
        for named in attributes.values {
            for case .fork(let fork) in named.values where fork.size > fork.blocks * blockSize { throw Damaged(what: "an attribute is longer than its blocks") }
        }
        self.attributes = attributes
    }

    func child(of folder: UInt32, called name: String) -> UInt32? {
        folders[folder]?.byName[keepsCase ? name : name.lowercased()]
    }

    /// Up to `count` bytes of a fork from `offset` on, fewer at its end
    func read(_ fork: Fork, at offset: UInt64, _ count: Int) throws -> [UInt8] {
        guard offset < fork.size else { return [] }
        return try Self.read(fork, at: offset, Int(min(UInt64(count), fork.size - offset)), file: file, blockSize: blockSize, within: totalBlocks * blockSize)
    }

    private static func read(_ fork: Fork, at offset: UInt64, _ count: Int, file: Int32, blockSize: UInt64, within size: UInt64) throws -> [UInt8] {
        var bytes: [UInt8] = [], from = offset, begins: UInt64 = 0
        bytes.reserveCapacity(count)
        for extent in fork.extents where bytes.count < count {
            let ends = begins + extent.count * blockSize
            if from < ends {
                let most = min(UInt64(count - bytes.count), ends - from)
                bytes += try read(file, at: extent.start * blockSize + (from - begins), Int(most), within: size)
                from += most
            }
            begins = ends
        }
        guard bytes.count == count else { throw Damaged(what: "a file ends before its end") }
        return bytes
    }

    private static func read(_ file: Int32, at: UInt64, _ count: Int, within size: UInt64) throws -> [UInt8] {
        guard at <= size, UInt64(count) <= size - at else { throw Damaged(what: "the disk ends before its volume") }
        return try [UInt8](unsafeUninitializedCapacity: count) { buffer, filled in
            while filled < count {
                let now = pread(file, buffer.baseAddress! + filled, count - filled, off_t(at) + off_t(filled))
                guard now > 0 else { throw Damaged(what: "the disk can't be read") }
                filled += now
            }
        }
    }
}
