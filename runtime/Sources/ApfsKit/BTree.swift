/// A B-tree node (btree_node_phys_t): its entries' keys and values as byte ranges of the block.
struct Node {
    static let root: UInt16 = 0x1, leaf: UInt16 = 0x2, fixedSize: UInt16 = 0x4, hashed: UInt16 = 0x8

    let bytes: [UInt8]
    let flags: UInt16
    let level: UInt16
    let count: Int
    private let toc: Int
    private let keys: Int
    private let valuesEnd: Int
    /// The fixed key and value sizes of a tree of fixed-size entries (from its root's btree_info_t).
    private let fixedKey: Int, fixedValue: Int

    init(_ bytes: [UInt8], fixedKey: Int = 0, fixedValue: Int = 0) throws {
        self.bytes = bytes
        flags = bytes.u16(32)
        level = bytes.u16(34)
        count = Int(bytes.u32(36))
        let tableOffset = Int(bytes.u16(40)), tableLength = Int(bytes.u16(42))
        toc = 56 + tableOffset
        keys = toc + tableLength
        valuesEnd = bytes.count - (flags & Node.root != 0 ? 40 : 0)
        if flags & Node.root != 0 && flags & Node.fixedSize != 0 {
            // btree_info_t at the block's end: flags, node size, key size, value size, ...
            self.fixedKey = Int(bytes.u32(bytes.count - 40 + 8))
            self.fixedValue = Int(bytes.u32(bytes.count - 40 + 12))
        } else {
            self.fixedKey = fixedKey
            self.fixedValue = fixedValue
        }
        guard keys <= bytes.count, count < bytes.count else { throw ApfsError.format("a B-tree node's table of contents") }
    }

    var isLeaf: Bool { flags & Node.leaf != 0 }
    var keySize: Int { fixedKey }
    var valueSize: Int { fixedValue }

    /// Entry `i`'s key (offset, length) and value (offset, length) in `bytes`.
    func entry(_ i: Int) -> (key: Range<Int>, value: Range<Int>) {
        if flags & Node.fixedSize != 0 {
            let k = Int(bytes.u16(toc + 4 * i)), v = Int(bytes.u16(toc + 4 * i + 2))
            let valueLength = isLeaf ? fixedValue : 8  // (an index node's value is a child's address)
            return (keys + k..<keys + k + fixedKey, valuesEnd - v..<valuesEnd - v + valueLength)
        }
        let base = toc + 8 * i
        let k = Int(bytes.u16(base)), kl = Int(bytes.u16(base + 2))
        let v = Int(bytes.u16(base + 4)), vl = Int(bytes.u16(base + 6))
        return (keys + k..<keys + k + kl, valuesEnd - v..<valuesEnd - v + vl)
    }
}

/// Every leaf entry of the tree rooted at `root`, in order: `child` turns an index entry's child id into a block
/// address (itself in a physical tree; looked up in the object map in a virtual one). In a hashed node (a sealed
/// volume's file-system tree) the child id is relative to `hashedBase`, the tree's own (virtual) id.
func walkTree(
    _ device: BlockDevice, root: UInt64, hashedBase: UInt64 = 0, child: (UInt64) throws -> UInt64,
    visit: (Node, Range<Int>, Range<Int>) throws -> Void
) throws {
    let top = try Node(device.block(root))
    let fixedKey = top.keySize, fixedValue = top.valueSize
    func descend(_ node: Node) throws {
        for i in 0..<node.count {
            let (key, value) = node.entry(i)
            if node.isLeaf {
                try visit(node, key, value)
            } else {
                let stored = node.bytes.u64(value.lowerBound)
                let id = node.flags & Node.hashed != 0 ? hashedBase + stored : stored
                try descend(try Node(device.block(try child(id)), fixedKey: fixedKey, fixedValue: fixedValue))
            }
        }
    }
    try descend(top)
}

/// An object map (omap_phys_t), read whole: each virtual object's address at the latest transaction up to `xid`.
func readObjectMap(_ device: BlockDevice, at address: UInt64, upTo xid: UInt64) throws -> [UInt64: UInt64] {
    let omap = try device.block(address)
    guard omap.u32(24) & 0xFFFF == 0x0B else { throw ApfsError.format("an object map isn't one (type \(omap.u32(24)))") }
    let tree = omap.u64(48)
    var latest: [UInt64: (xid: UInt64, address: UInt64)] = [:]
    try walkTree(device, root: tree, child: { $0 }) { node, key, value in
        let oid = node.bytes.u64(key.lowerBound), keyXid = node.bytes.u64(key.lowerBound + 8)
        guard keyXid <= xid else { return }
        let flags = node.bytes.u32(value.lowerBound)
        guard flags & 0x1 == 0 else { return }  // OMAP_VAL_DELETED
        let paddr = node.bytes.u64(value.lowerBound + 8)
        if let seen = latest[oid], seen.xid > keyXid { return }
        latest[oid] = (keyXid, paddr)
    }
    return latest.mapValues(\.address)
}
