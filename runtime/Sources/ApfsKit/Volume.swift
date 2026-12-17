/// A file-system object's inode (j_inode_val_t): what writing it out needs.
public struct Inode: Sendable {
    public var parent: UInt64
    public var privateID: UInt64
    public var modified: UInt64  // ns since 1970
    public var internalFlags: UInt64
    public var links: Int32  // (nchildren for a directory)
    public var owner: UInt32, group: UInt32
    public var mode: UInt16
    public var size: UInt64  // the data stream's (INO_EXT_TYPE_DSTREAM), 0 if none
    public var uncompressedSize: UInt64?
}

/// A directory entry (j_drec_val_t).
public struct DirectoryEntry: Sendable {
    public var name: String
    public var id: UInt64
    public var type: UInt8  // DT_*
}

/// An extended attribute's value: its bytes, or a data stream's id and size.
public enum XattrValue: Sendable {
    case embedded([UInt8])
    case stream(id: UInt64, size: UInt64)
}

/// A file extent: `length` bytes at logical `offset` in the file, from block `block` (0: a hole).
public struct Extent: Sendable {
    public var offset: UInt64, length: UInt64, block: UInt64
}

/// An APFS volume's file-system tree, read whole into memory.
public final class Volume {
    public let name: String
    public let role: UInt16
    public let sealed: Bool
    public private(set) var inodes: [UInt64: Inode] = [:]
    public private(set) var children: [UInt64: [DirectoryEntry]] = [:]
    /// The extended attributes writing needs (decmpfs, resource fork, symbolic link); `otherXattrs` counts the rest.
    public private(set) var xattrs: [UInt64: [String: XattrValue]] = [:]
    public private(set) var otherXattrs: [String: Int] = [:]
    public private(set) var extents: [UInt64: [Extent]] = [:]
    public private(set) var recordCounts: [UInt8: Int] = [:]
    let device: BlockDevice

    static let wanted: Set<String> = ["com.apple.decmpfs", "com.apple.ResourceFork", "com.apple.fs.symlink"]

    init(device: BlockDevice, superblock: [UInt8], containerXid: UInt64) throws {
        self.device = device
        guard superblock.u32(32) == 0x4253_5041 else { throw ApfsError.format("a volume superblock without APSB") }
        let incompatible = superblock.u64(56)
        sealed = incompatible & 0x20 != 0  // APFS_INCOMPAT_SEALED_VOLUME
        guard superblock.u64(264) & 0x1 != 0 else { throw ApfsError.unsupported("an encrypted volume") }  // APFS_FS_UNENCRYPTED
        name = String(decoding: superblock[704..<960].prefix { $0 != 0 }, as: UTF8.self)
        role = superblock.u16(964)
        let xid = superblock.u64(16)
        let rootTreeType = superblock.u32(116)
        let omap = try readObjectMap(device, at: superblock.u64(128), upTo: xid)
        let rootTreeOid = superblock.u64(136)
        let physical = rootTreeType & 0x4000_0000 != 0
        func address(_ oid: UInt64) throws -> UInt64 {
            if physical { return oid }
            guard let a = omap[oid] else { throw ApfsError.format("object \(oid) is in no object map") }
            return a
        }
        try walkTree(device, root: try address(rootTreeOid), hashedBase: rootTreeOid, child: address) { node, key, value in
            try self.record(node.bytes, key, value)
        }
        if sealed {
            // the file extents of a sealed volume are in its fext tree (physical), not the file-system tree
            let fextTree = superblock.u64(1032)
            guard fextTree != 0 else { throw ApfsError.format("a sealed volume without a fext tree") }
            try walkTree(device, root: fextTree, child: { $0 }) { node, key, value in
                let b = node.bytes
                let lengthAndFlags = b.u64(value.lowerBound)
                self.extents[b.u64(key.lowerBound), default: []].append(
                    Extent(
                        offset: b.u64(key.lowerBound + 8), length: lengthAndFlags & 0x00FF_FFFF_FFFF_FFFF,
                        block: b.u64(value.lowerBound + 8)))
            }
        }
    }

    private func record(_ b: [UInt8], _ key: Range<Int>, _ value: Range<Int>) throws {
        let header = b.u64(key.lowerBound)
        let id = header & 0x0FFF_FFFF_FFFF_FFFF
        let type = UInt8(header >> 60)
        recordCounts[type, default: 0] += 1
        let k = key.lowerBound, v = value.lowerBound
        switch type {
        case 3:  // APFS_TYPE_INODE
            let flags = b.u64(v + 48)
            var inode = Inode(
                parent: b.u64(v), privateID: b.u64(v + 8), modified: b.u64(v + 24), internalFlags: flags,
                links: Int32(bitPattern: b.u32(v + 56)), owner: b.u32(v + 72), group: b.u32(v + 76),
                mode: b.u16(v + 80), size: 0,
                uncompressedSize: flags & 0x40000 != 0 ? b.u64(v + 84) : nil)  // INODE_HAS_UNCOMPRESSED_SIZE
            try extendedFields(b, from: v + 92, to: value.upperBound) { fieldType, at in
                if fieldType == 8 { inode.size = b.u64(at) }  // INO_EXT_TYPE_DSTREAM: j_dstream_t.size
            }
            inodes[id] = inode
        case 4:  // APFS_TYPE_XATTR
            let nameLength = Int(b.u16(k + 8))
            let name = String(decoding: b[(k + 10)..<(k + 10 + nameLength)].prefix { $0 != 0 }, as: UTF8.self)
            guard Volume.wanted.contains(name) else {
                otherXattrs[name, default: 0] += 1
                return
            }
            let flags = b.u16(v), length = Int(b.u16(v + 2))
            if flags & 0x1 != 0 {  // XATTR_DATA_STREAM: j_xattr_dstream_t
                xattrs[id, default: [:]][name] = .stream(id: b.u64(v + 4), size: b.u64(v + 12))
            } else {
                xattrs[id, default: [:]][name] = .embedded(Array(b[(v + 4)..<(v + 4 + length)]))
            }
        case 8:  // APFS_TYPE_FILE_EXTENT (an unsealed volume's)
            let lengthAndFlags = b.u64(v)
            extents[id, default: []].append(
                Extent(offset: b.u64(k + 8), length: lengthAndFlags & 0x00FF_FFFF_FFFF_FFFF, block: b.u64(v + 8)))
        case 9:  // APFS_TYPE_DIR_REC, hashed key: name_len_and_hash, name (with its NUL)
            let nameLength = Int(b.u32(k + 8) & 0x3FF)
            let name = String(decoding: b[(k + 12)..<(k + 12 + nameLength)].prefix { $0 != 0 }, as: UTF8.self)
            children[id, default: []].append(DirectoryEntry(name: name, id: b.u64(v), type: UInt8(b.u16(v + 16) & 0xF)))
        default:
            break
        }
    }

    /// An inode's extended fields (xf_blob_t): each field's type and where its data starts.
    private func extendedFields(_ b: [UInt8], from start: Int, to end: Int, _ field: (UInt8, Int) throws -> Void) throws {
        guard start + 4 <= end else { return }
        let count = Int(b.u16(start))
        var data = start + 4 + 4 * count
        for i in 0..<count {
            let at = start + 4 + 4 * i
            let type = b[at], size = Int(b.u16(at + 2))
            guard data + size <= end else { throw ApfsError.format("an inode's extended fields") }
            try field(type, data)
            data += (size + 7) & ~7
        }
    }

    /// A data stream's extents in order (a file's private id, or a stream xattr's id).
    func extentsOf(_ id: UInt64) -> [Extent] {
        (extents[id] ?? []).sorted { $0.offset < $1.offset }
    }
}

/// An APFS container (a raw image, not a DMG): its latest valid superblock and its volumes.
public final class Container {
    public let device: BlockDevice
    public let volumeSuperblocks: [[UInt8]]
    let xid: UInt64

    public init(path: String) throws {
        device = try BlockDevice(path: path)
        let first = try device.read(at: 0, count: 4096)
        guard first.u32(32) == 0x4253_584E else { throw ApfsError.format("no NXSB at its start (a DMG? extract its APFS partition first)") }
        device.setBlockSize(Int(first.u32(36)))
        var best = try device.block(0)
        // the checkpoint descriptor area's superblocks: the valid one with the latest transaction
        let descBlocks = best.u32(104), descBase = best.u64(112)
        if descBlocks & 0x8000_0000 == 0 {
            for i in 0..<UInt64(descBlocks) {
                let block = try device.block(descBase + i)
                if block.u32(24) & 0xFFFF == 0x1, block.u32(32) == 0x4253_584E, checksumValid(block),
                   block.u64(16) > best.u64(16) {
                    best = block
                }
            }
        }
        xid = best.u64(16)
        let omap = try readObjectMap(device, at: best.u64(160), upTo: xid)
        let maxVolumes = Int(best.u32(180))
        var volumes: [[UInt8]] = []
        for i in 0..<min(maxVolumes, 100) {
            let oid = best.u64(184 + 8 * i)
            guard oid != 0 else { continue }
            guard let address = omap[oid] else { throw ApfsError.format("volume \(oid) is in no object map") }
            volumes.append(try device.block(address))
        }
        volumeSuperblocks = volumes
    }

    /// The volumes' names and roles, without reading their trees.
    public var volumeNames: [(name: String, role: UInt16)] {
        volumeSuperblocks.map { (String(decoding: $0[704..<960].prefix { $0 != 0 }, as: UTF8.self), $0.u16(964)) }
    }

    /// What reading volume `index` starts from, for diagnosing an image that doesn't read.
    public func describe(_ index: Int) throws -> String {
        let sb = volumeSuperblocks[index]
        var lines = [
            "container xid \(xid), block size \(device.blockSize)",
            "volume xid \(sb.u64(16)) type \(String(sb.u32(24), radix: 16)) incompat \(String(sb.u64(56), radix: 16)) fs_flags \(String(sb.u64(264), radix: 16))",
            "root tree type \(String(sb.u32(116), radix: 16)) oid \(sb.u64(136)); omap \(sb.u64(128)); fext tree \(sb.u64(1032)) type \(String(sb.u32(1040), radix: 16)); files \(sb.u64(184)) dirs \(sb.u64(192)) symlinks \(sb.u64(200))",
        ]
        let omapBlock = try device.block(sb.u64(128))
        lines.append("omap block type \(String(omapBlock.u32(24), radix: 16)) flags \(String(omapBlock.u32(32), radix: 16)) tree type \(String(omapBlock.u32(40), radix: 16)) tree \(omapBlock.u64(48))")
        var entries: [(UInt64, UInt64, UInt32, UInt64)] = []
        try walkTree(device, root: omapBlock.u64(48), child: { $0 }) { node, key, value in
            entries.append((node.bytes.u64(key.lowerBound), node.bytes.u64(key.lowerBound + 8), node.bytes.u32(value.lowerBound), node.bytes.u64(value.lowerBound + 8)))
        }
        lines.append("omap entries \(entries.count): " + entries.prefix(8).map { "oid \($0.0) xid \($0.1) flags \(String($0.2, radix: 16)) -> \($0.3)" }.joined(separator: "; "))
        let rootOid = sb.u64(136)
        let rootAddress = sb.u32(116) & 0x4000_0000 != 0 ? rootOid : (entries.last { $0.0 == rootOid }?.3 ?? 0)
        if rootAddress != 0 {
            let root = try device.block(rootAddress)
            lines.append("root node at \(rootAddress): oid \(root.u64(8)) type \(String(root.u32(24), radix: 16)) subtype \(String(root.u32(28), radix: 16)) flags \(String(root.u16(32), radix: 16)) level \(root.u16(34)) keys \(root.u32(36))")
        }
        return lines.joined(separator: "\n")
    }

    public func volume(_ index: Int) throws -> Volume {
        try Volume(device: device, superblock: volumeSuperblocks[index], containerXid: xid)
    }
}
