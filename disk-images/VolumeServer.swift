// Answers Linux' FUSE requests for one HFS+ volume. All that can be asked of a volume that is only to read; the rest Linux refuses
// before it comes here (the mount is read-only), or gets "not implemented" from here.

import Glibc

final class VolumeServer: Sendable {
    private let volume: HFSVolume
    private let fuse: Int32
    private let owner: UInt32, group: UInt32

    /// `fuse` is the open /dev/fuse of the mount. Everything belongs to `owner`: a disk image's own owners mean nothing here, as on a Mac.
    init(_ volume: HFSVolume, fuse: Int32, owner: UInt32, group: UInt32) {
        self.volume = volume
        self.fuse = fuse
        self.owner = owner
        self.group = group
    }

    /// Until the volume is unmounted
    func run() {
        var request = [UInt8](repeating: 0, count: 65536)
        while true {
            let length = read(fuse, &request, request.count)
            if length < 0 {
                if errno == EINTR || errno == ENOENT || errno == EAGAIN { continue }
                return  // (ENODEV: it is unmounted)
            }
            guard length >= 40 else { return }
            let header = Array(request[0..<40]), body = Array(request[40..<length])
            let unique: UInt64 = header.value(at: 8), node: UInt64 = header.value(at: 16), operation: UInt32 = header.value(at: 4)
            switch answer(operation, node: node, body) {
            case .nothing: break
            case .error(let number): reply(unique, error: number, [])
            case .bytes(let bytes): reply(unique, error: 0, bytes)
            }
        }
    }

    private enum Answer { case nothing, error(Int32), bytes([UInt8]) }

    private func reply(_ unique: UInt64, error: Int32, _ bytes: [UInt8]) {
        var message = [UInt8]()
        message.reserveCapacity(16 + bytes.count)
        message.append(UInt32(16 + bytes.count))
        message.append(UInt32(bitPattern: -error))
        message.append(unique)
        message += bytes
        _ = write(fuse, message, message.count)  // (ENOENT: whoever asked has gone)
    }

    private func answer(_ operation: UInt32, node number: UInt64, _ body: [UInt8]) -> Answer {
        if operation == 26 { return start(body) }
        if operation == 2 || operation == 42 { return .nothing }  // FORGET: all nodes stay
        // (the root is 1 for FUSE and 2 for HFS+, whose 1 is nobody's)
        guard let id = number == 1 ? HFSVolume.root : UInt32(exactly: number), let node = volume.nodes[id] else { return .error(ENOENT) }
        switch operation {
        case 1:  // LOOKUP
            guard node.isFolder else { return .error(ENOTDIR) }
            guard let name = body.name(at: 0), let found = volume.child(of: id, called: name), let child = volume.nodes[found] else { return .error(ENOENT) }
            return .bytes(entry(child))
        case 3:  // GETATTR
            var bytes = [UInt8]()
            bytes.append(UInt64(3600))
            bytes.append(UInt64(0))
            return .bytes(bytes + attributes(node))
        case 5:  // READLINK
            guard node.isLink else { return .error(EINVAL) }
            return bytes(of: node.data, at: 0, 1024)
        case 14, 27:  // OPEN, OPENDIR
            if operation == 14 && !readable(node) { return .error(EIO) }
            var bytes = [UInt8]()
            bytes.append(UInt64(0))
            bytes.append(UInt32(operation == 14 ? 2 : 2 | 8))  // (what Linux has read stays: FOPEN_KEEP_CACHE, FOPEN_CACHE_DIR)
            bytes.append(UInt32(0))
            return .bytes(bytes)
        case 15:  // READ
            guard body.count >= 20 else { return .error(EINVAL) }
            return bytes(of: node.data, at: body.value(at: 8), Int(min(body.value(at: 16) as UInt32, 1 << 20)))
        case 17:  // STATFS
            var bytes = [UInt8]()
            for value in [volume.totalBlocks, volume.freeBlocks, volume.freeBlocks, UInt64(volume.nodes.count), 0] { bytes.append(value) }
            for value in [UInt32(volume.blockSize), 255, UInt32(volume.blockSize), 0, 0, 0, 0, 0, 0, 0] { bytes.append(value) }
            return .bytes(bytes)
        case 22:  // GETXATTR
            guard body.count >= 8, let name = body.name(at: 8) else { return .error(EINVAL) }
            // (what the emulation asks of a FUSE volume's root)
            if id == HFSVolume.root && name == "darling.volume.kind" { return sized(Array("hfs".utf8), room: body.value(at: 0)) }
            if id == HFSVolume.root && name == "darling.volume.name" { return sized(Array(volume.name.utf8), room: body.value(at: 0)) }
            guard name.hasPrefix("user.") else { return .error(ENODATA) }
            guard let value = attribute(node, String(name.dropFirst(5))) else { return .error(ENODATA) }
            return sized(value, room: body.value(at: 0))
        case 23:  // LISTXATTR
            guard body.count >= 8 else { return .error(EINVAL) }
            return sized(attributeNames(node).flatMap { Array("user.\($0)".utf8) + [0] }, room: body.value(at: 0))
        case 28, 44:  // READDIR, READDIRPLUS
            guard body.count >= 20, let folder = volume.folders[id] else { return .error(ENOTDIR) }
            return entries(folder, id, from: body.value(at: 8), room: Int(min(body.value(at: 16) as UInt32, 1 << 20)), plus: operation == 44)
        case 18, 20, 25, 29, 30, 38: return .bytes([])  // RELEASE, FSYNC, FLUSH, RELEASEDIR, FSYNCDIR, DESTROY
        case 36: return .nothing  // INTERRUPT (each request is answered at once)
        default: return .error(ENOSYS)
        }
    }

    private func start(_ body: [UInt8]) -> Answer {
        guard body.count >= 16, (body.value(at: 0) as UInt32) == 7, (body.value(at: 4) as UInt32) >= 31 else { return .error(EPROTO) }
        let wanted: UInt32 = 1 | 1 << 13 | 1 << 14 | 1 << 18 | 1 << 22 | 1 << 23
        // (parallel reads, folders with their files' attributes, parallel lookups, 1 MB at once, links kept)
        var bytes = [UInt8]()
        for value in [UInt32(7), 31, body.value(at: 8), (body.value(at: 12) as UInt32) & wanted] { bytes.append(value) }
        bytes.append(UInt16(16))  // (as many reads ahead)
        bytes.append(UInt16(12))
        bytes.append(UInt32(4096))
        bytes.append(UInt32(1_000_000_000))
        bytes.append(UInt16(256))
        bytes.append(UInt16(0))
        for _ in 0..<8 { bytes.append(UInt32(0)) }
        return .bytes(bytes)
    }

    /// A compressed file's contents are in an attribute, which isn't read here yet
    private func readable(_ node: HFSVolume.Node) -> Bool { node.flags & 0x20 == 0 || node.data.size > 0 }

    private func bytes(of fork: HFSVolume.Fork, at offset: UInt64, _ count: Int) -> Answer {
        do { return .bytes(try volume.read(fork, at: offset, count)) } catch { return .error(EIO) }
    }

    private func attributes(_ node: HFSVolume.Node) -> [UInt8] {
        // (HFS+ counts from 1904)
        func time(_ date: UInt32) -> UInt64 { date > 2_082_844_800 ? UInt64(date - 2_082_844_800) : 0 }
        var bytes = [UInt8]()
        let size = node.isFolder ? UInt64((volume.folders[node.id]?.entries.count ?? 0) + 2) * 34 : node.data.size
        for value in [UInt64(node.id), size, (node.data.blocks + node.resource.blocks) * volume.blockSize / 512] { bytes.append(value) }
        for date in [node.read, node.changed, node.attributesChanged] { bytes.append(time(date)) }
        for _ in 0..<3 { bytes.append(UInt32(0)) }
        for value in [node.mode, node.isFolder ? UInt32((volume.folders[node.id]?.entries.count ?? 0) + 2) : node.links, owner, group, 0, UInt32(volume.blockSize), 0] {
            bytes.append(value)
        }
        return bytes
    }

    private func entry(_ node: HFSVolume.Node) -> [UInt8] {
        var bytes = [UInt8]()
        for value in [UInt64(node.id), 0, 3600, 3600, 0] { bytes.append(value) }
        return bytes + attributes(node)
    }

    private func entries(_ folder: HFSVolume.Folder, _ id: UInt32, from: UInt64, room: Int, plus: Bool) -> Answer {
        var bytes = [UInt8](), at = from
        while at < UInt64(folder.entries.count + 2) {
            let name: String, child: HFSVolume.Node?
            switch at {
            case 0: (name, child) = (".", volume.nodes[id])
            case 1: (name, child) = ("..", volume.nodes[id == HFSVolume.root ? id : folder.parent])
            default:
                let entry = folder.entries[Int(at) - 2]
                (name, child) = (entry.name, volume.nodes[entry.id])
            }
            at += 1
            guard let child else { continue }
            let called = Array(name.utf8)
            var one = [UInt8]()
            // (a node of 0: Linux doesn't take these for lookups)
            if plus { one += at <= 2 ? [UInt8](repeating: 0, count: 128) : entry(child) }
            one.append(UInt64(child.id))
            one.append(at)
            one.append(UInt32(called.count))
            one.append(child.mode >> 12)
            one += called
            while one.count % 8 != 0 { one.append(0 as UInt8) }
            guard bytes.count + one.count <= room else { break }
            bytes += one
        }
        return .bytes(bytes)
    }

    private func attributeNames(_ node: HFSVolume.Node) -> [String] {
        // (a link's Finder info is what makes it one, 'slnk' and 'rhap', which macOS doesn't show; and Linux reads none of a link)
        if node.isLink { return [] }
        var names = (volume.attributes[node.id] ?? [:]).keys.filter { !$0.hasPrefix("com.apple.system.") && $0 != "com.apple.decmpfs" }.sorted()
        if node.finderInfo.contains(where: { $0 != 0 }) { names.insert("com.apple.FinderInfo", at: 0) }
        if node.resource.size > 0 && node.flags & 0x20 == 0 { names.append("com.apple.ResourceFork") }
        return names
    }

    private func attribute(_ node: HFSVolume.Node, _ name: String) -> [UInt8]? {
        guard attributeNames(node).contains(name) else { return nil }
        // (Linux has no longer ones than 64 KB)
        func whole(_ fork: HFSVolume.Fork) -> [UInt8]? { fork.size <= 65536 ? try? volume.read(fork, at: 0, 65536) : nil }
        switch name {
        case "com.apple.FinderInfo": return node.finderInfo
        case "com.apple.ResourceFork": return whole(node.resource)
        default:
            switch volume.attributes[node.id]?[name] {
            case .bytes(let bytes)?: return bytes
            case .fork(let fork)?: return whole(fork)
            case nil: return nil
            }
        }
    }

    private func sized(_ value: [UInt8], room: UInt32) -> Answer {
        if room == 0 {
            var bytes = [UInt8]()
            bytes.append(UInt32(value.count))
            bytes.append(UInt32(0))
            return .bytes(bytes)
        }
        return value.count <= room ? .bytes(value) : .error(ERANGE)
    }
}

extension [UInt8] {
    mutating func append<T: FixedWidthInteger>(_ value: T) { Swift.withUnsafeBytes(of: value) { append(contentsOf: $0) } }

    /// The number at a place that is known to be there
    func value<T: FixedWidthInteger>(at place: Int) -> T {
        withUnsafeBytes { $0.loadUnaligned(fromByteOffset: place, as: T.self) }
    }

    /// A name, which ends with a 0
    func name(at place: Int) -> String? {
        guard place < count, let end = self[place...].firstIndex(of: 0) else { return nil }
        return String(validating: self[place..<end], as: UTF8.self)
    }
}
