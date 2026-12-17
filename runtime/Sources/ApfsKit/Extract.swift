import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A volume written out under a directory: directories, regular files (compressed ones decompressed), symbolic links
/// and hard links, with their modes (setuid and setgid too), owners (when run as root) and modification times.
public final class Extractor {
    public struct Report: Sendable {
        public var directories = 0, files = 0, symlinks = 0, hardLinks = 0, skipped = 0, bytes: UInt64 = 0
        public var compression: [UInt32: Int] = [:]
        public var skippedKinds: [UInt16: Int] = [:]
    }

    let volume: Volume
    let root: String
    let asRoot = geteuid() == 0
    var linked: [UInt64: String] = [:]
    public private(set) var report = Report()
    private var buffer = [UInt8](repeating: 0, count: 1 << 20)

    public init(volume: Volume, root: String) {
        self.volume = volume
        self.root = root
    }

    public func run() throws -> Report {
        if mkdir(root, 0o755) != 0 && errno != EEXIST { throw ApfsError.system("mkdir \(root)", errno) }
        try directory(2, path: root)  // ROOT_DIR_INO_NUM
        if let inode = volume.inodes[2] { try finish(root, inode, symlink: false) }
        return report
    }

    private func directory(_ id: UInt64, path: String) throws {
        for entry in (volume.children[id] ?? []).sorted(by: { $0.name < $1.name }) {
            guard !entry.name.isEmpty, entry.name != ".", entry.name != "..", !entry.name.contains("/") else {
                throw ApfsError.format("an unsafe name in a directory: \(entry.name)")
            }
            guard let inode = volume.inodes[entry.id] else { throw ApfsError.format("no inode \(entry.id) for \(entry.name)") }
            let child = path + "/" + entry.name
            switch inode.mode & 0o170000 {
            case 0o040000:
                if mkdir(child, 0o700) != 0 {
                    // (only a directory of this walk's may be there: never one through a symbolic link already written)
                    var st = stat()
                    guard errno == EEXIST, lstat(child, &st) == 0, st.st_mode & S_IFMT == S_IFDIR else {
                        throw ApfsError.format("a directory where something else was written: \(child)")
                    }
                }
                report.directories += 1
                try directory(entry.id, path: child)
                try finish(child, inode, symlink: false)
            case 0o100000:
                if inode.links > 1, let first = linked[entry.id] {
                    guard link(first, child) == 0 else { throw ApfsError.system("link \(child)", errno) }
                    report.hardLinks += 1
                    continue
                }
                try file(entry.id, inode, path: child)
                try finish(child, inode, symlink: false)
                if inode.links > 1 { linked[entry.id] = child }
                report.files += 1
            case 0o120000:
                guard case .embedded(let target)? = volume.xattrs[entry.id]?["com.apple.fs.symlink"] else {
                    throw ApfsError.format("a symbolic link without its target: \(child)")
                }
                let destination = String(decoding: target.prefix { $0 != 0 }, as: UTF8.self)
                guard symlink(destination, child) == 0 else { throw ApfsError.system("symlink \(child)", errno) }
                try finish(child, inode, symlink: true)
                report.symlinks += 1
            default:
                report.skipped += 1
                report.skippedKinds[inode.mode & 0o170000, default: 0] += 1
            }
        }
    }

    private func file(_ id: UInt64, _ inode: Inode, path: String) throws {
        let fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0o600)
        guard fd >= 0 else { throw ApfsError.system("open \(path)", errno) }
        defer { close(fd) }
        let xattrs = volume.xattrs[id] ?? [:]
        if case .embedded(let header)? = xattrs["com.apple.decmpfs"] {
            var offset: off_t = 0
            do {
            try decompress(
                header: header,
                resourceFork: {
                    switch xattrs["com.apple.ResourceFork"] {
                    case .embedded(let bytes)?: return bytes
                    case .stream(let streamID, let size)?: return try self.read(stream: streamID, size: size)
                    case nil: throw ApfsError.format("a compressed file without its resource fork: \(path)")
                    }
                },
                counts: &report.compression,
                write: { bytes in
                    try self.pwriteAll(fd, bytes, at: offset)
                    offset += off_t(bytes.count)
                })
            } catch {
                throw ApfsError.format("\(path) (decmpfs type \(header.count >= 8 ? header.u32(4) : 0)): \(error)")
            }
            report.bytes += UInt64(offset)
            return
        }
        try copy(stream: inode.privateID, size: inode.size, to: fd)
        report.bytes += inode.size
    }

    /// A data stream's bytes into `fd`: extents read in 1 MiB pieces, holes left as holes, the file cut to `size`.
    private func copy(stream id: UInt64, size: UInt64, to fd: Int32) throws {
        let blockSize = UInt64(volume.device.blockSize)
        for extent in volume.extentsOf(id) where extent.offset < size {
            guard extent.block != 0 else { continue }
            var done: UInt64 = 0
            let length = min(extent.length, size - extent.offset)
            while done < length {
                let n = Int(min(UInt64(buffer.count), length - done))
                try buffer.withUnsafeMutableBytes { b in
                    let piece = UnsafeMutableRawBufferPointer(rebasing: b.prefix(n))
                    try volume.device.read(at: extent.block * blockSize + done, into: piece)
                    try pwriteAll(fd, UnsafeRawBufferPointer(piece), at: off_t(extent.offset + done))
                }
                done += UInt64(n)
            }
        }
        guard ftruncate(fd, off_t(size)) == 0 else { throw ApfsError.system("ftruncate", errno) }
    }

    /// A stream's bytes in memory (a resource fork).
    private func read(stream id: UInt64, size: UInt64) throws -> [UInt8] {
        var bytes = [UInt8](repeating: 0, count: Int(size))
        let blockSize = UInt64(volume.device.blockSize)
        for extent in volume.extentsOf(id) where extent.offset < size && extent.block != 0 {
            let length = Int(min(extent.length, size - extent.offset))
            try bytes.withUnsafeMutableBytes { b in
                try volume.device.read(
                    at: extent.block * blockSize,
                    into: UnsafeMutableRawBufferPointer(rebasing: b[Int(extent.offset)..<Int(extent.offset) + length]))
            }
        }
        return bytes
    }

    private func pwriteAll(_ fd: Int32, _ bytes: UnsafeRawBufferPointer, at offset: off_t) throws {
        var done = 0
        while done < bytes.count {
            let n = pwrite(fd, bytes.baseAddress! + done, bytes.count - done, offset + off_t(done))
            if n < 0 {
                if errno == EINTR { continue }
                throw ApfsError.system("pwrite", errno)
            }
            done += n
        }
    }

    /// Owner (as root), mode (after the owner: chown clears setuid) and modification time.
    private func finish(_ path: String, _ inode: Inode, symlink: Bool) throws {
        if asRoot, lchown(path, inode.owner, inode.group) != 0 { throw ApfsError.system("lchown \(path)", errno) }
        if !symlink, chmod(path, mode_t(inode.mode & 0o7777)) != 0 { throw ApfsError.system("chmod \(path)", errno) }
        let ns = Int(inode.modified % 1_000_000_000), s = Int(inode.modified / 1_000_000_000)
        var times = [timespec(tv_sec: s, tv_nsec: ns), timespec(tv_sec: s, tv_nsec: ns)]
        if utimensat(AT_FDCWD, path, &times, AT_SYMLINK_NOFOLLOW) != 0 { throw ApfsError.system("utimensat \(path)", errno) }
    }
}
