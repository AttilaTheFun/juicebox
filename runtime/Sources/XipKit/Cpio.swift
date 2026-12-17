import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A cpio archive in the portable ASCII format ("070707", as an Xcode xip has it) written out under a directory as
/// its bytes are pushed in: directories, regular files, symbolic links and hard links, with their modes and
/// modification times (not their owners).
public final class CpioExtractor {
    public struct Counts: Equatable, Sendable {
        public var directories = 0, files = 0, links = 0, hardLinks = 0, bytes: UInt64 = 0
    }

    private enum State {
        case header
        case name(Header)
        case data(Header, path: String, fd: Int32, remaining: UInt64)
        case link(Header, path: String, target: [UInt8], remaining: UInt64)
        /// A later hard link's placeholder for the data its first link holds: "NULLcanary", then zeros.
        case placeholder(path: String, offset: UInt64, remaining: UInt64)
        case done
    }

    private struct Header {
        var dev: UInt64, ino: UInt64, mode: UInt32, nlink: UInt64, mtime: Int, nameSize: Int, fileSize: UInt64
    }

    private let root: String
    private var state = State.header
    private var pending: [UInt8] = []
    /// The first path written for each (device, inode) with more than one link.
    private var linked: [String: String] = [:]
    /// The symbolic links written (relative paths): no later entry may be written through one.
    private var symlinks: Set<String> = []
    private static let canary = Array("NULLcanary".utf8)
    /// Directory modes and times, set at the end (deepest first): a read-only directory must still take its files.
    private var directories: [(path: String, mode: UInt32, mtime: Int)] = []
    public private(set) var counts = Counts()
    public var finished: Bool { if case .done = state { true } else { false } }

    public init(root: String) throws {
        self.root = root
        try makeDirectories(root)
    }

    public func push(_ bytes: UnsafeRawBufferPointer) throws {
        var input = bytes[...]
        while !input.isEmpty {
            switch state {
            case .done:
                return  // (the padding after the trailer)
            case .header:
                guard let header = take(76, from: &input) else { return }
                state = .name(try parseHeader(header))
            case .name(let h):
                guard let raw = take(h.nameSize, from: &input) else { return }
                let name = String(decoding: raw.prefix { $0 != 0 }, as: UTF8.self)
                try begin(h, name: name)
            case .data(let h, let path, let fd, let remaining):
                let n = Int(min(UInt64(input.count), remaining))
                try writeAll(fd, UnsafeRawBufferPointer(rebasing: input.prefix(n)))
                input = input.dropFirst(n)
                counts.bytes += UInt64(n)
                if remaining - UInt64(n) == 0 {
                    try finishFile(fd, path: path, h)
                } else {
                    state = .data(h, path: path, fd: fd, remaining: remaining - UInt64(n))
                }
            case .link(let h, let path, var target, let remaining):
                let n = Int(min(UInt64(input.count), remaining))
                target += input.prefix(n)
                input = input.dropFirst(n)
                if remaining - UInt64(n) == 0 {
                    let destination = String(decoding: target, as: UTF8.self)
                    unlink(path)
                    guard symlink(destination, path) == 0 else { throw XipError.system("symlink \(path)", errno) }
                    setTime(path, h.mtime, follow: false)
                    counts.links += 1
                    state = .header
                } else {
                    state = .link(h, path: path, target: target, remaining: remaining - UInt64(n))
                }
            case .placeholder(let path, let offset, let remaining):
                let n = Int(min(UInt64(input.count), remaining))
                for (i, byte) in input.prefix(n).enumerated() {
                    let at = Int(offset) + i
                    let expected = at < Self.canary.count ? Self.canary[at] : 0
                    guard byte == expected else { throw XipError.cpio("a later hard link carries data: \(path)") }
                }
                input = input.dropFirst(n)
                state = remaining - UInt64(n) == 0
                    ? .header : .placeholder(path: path, offset: offset + UInt64(n), remaining: remaining - UInt64(n))
            }
        }
    }

    /// Directory modes and times, once everything is out; fails if the archive had no trailer.
    public func finish() throws {
        guard finished else { throw XipError.truncated("no cpio trailer") }
        for d in directories.reversed() {
            chmod(d.path, mode_t(d.mode & 0o7777))
            setTime(d.path, d.mtime, follow: true)
        }
        directories = []
    }

    /// `count` bytes, whole: from what's pending and the input, or nil (all of it kept) until there are enough.
    private func take(_ count: Int, from input: inout Slice<UnsafeRawBufferPointer>) -> [UInt8]? {
        let needed = count - pending.count
        if input.count < needed {
            pending += input
            input = input.dropFirst(input.count)
            return nil
        }
        let whole = pending + input.prefix(needed)
        input = input.dropFirst(needed)
        pending = []
        return whole
    }

    private func parseHeader(_ b: [UInt8]) throws -> Header {
        guard b.prefix(6).elementsEqual("070707".utf8) else {
            throw XipError.cpio("not the portable ASCII format at entry \(counts.files + counts.directories + counts.links + 1)")
        }
        func octal(_ start: Int, _ length: Int) throws -> UInt64 {
            var v: UInt64 = 0
            for c in b[start..<start + length] {
                guard c >= 0x30 && c <= 0x37 else { throw XipError.cpio("a header field isn't octal") }
                v = v << 3 | UInt64(c - 0x30)
            }
            return v
        }
        // magic 6, dev 6, ino 6, mode 6, uid 6, gid 6, nlink 6, rdev 6, mtime 11, namesize 6, filesize 11
        return Header(
            dev: try octal(6, 6), ino: try octal(12, 6), mode: UInt32(try octal(18, 6)), nlink: try octal(36, 6),
            mtime: Int(try octal(48, 11)), nameSize: Int(try octal(59, 6)), fileSize: try octal(65, 11))
    }

    private func begin(_ h: Header, name: String) throws {
        if name == "TRAILER!!!" {
            state = .done
            return
        }
        let relative = try safeRelative(name)
        if relative.isEmpty {  // "." itself
            directories.append((root, h.mode, h.mtime))
            state = try skipping(h)
            return
        }
        // never through a symbolic link the archive made
        var ancestor = ""
        for part in relative.split(separator: "/").dropLast() {
            ancestor += (ancestor.isEmpty ? "" : "/") + part
            guard !symlinks.contains(ancestor) else { throw XipError.unsafePath(name) }
        }
        let path = root + "/" + relative
        if let slash = path.lastIndex(of: "/") { try makeDirectories(String(path[..<slash])) }
        switch h.mode & 0o170000 {
        case 0o040000:
            if mkdir(path, 0o755) != 0 {
                // (only a directory may be there already: never a symbolic link, whose target the end's chmod would change)
                var st = stat()
                guard errno == EEXIST, lstat(path, &st) == 0, st.st_mode & S_IFMT == S_IFDIR else {
                    throw XipError.unsafePath(name)
                }
            }
            directories.append((path, h.mode, h.mtime))
            counts.directories += 1
            state = try skipping(h)
        case 0o120000:
            symlinks.insert(relative)
            state = .link(h, path: path, target: [], remaining: h.fileSize)
            if h.fileSize == 0 { throw XipError.cpio("an empty symbolic link: \(name)") }
        case 0o100000:
            let key = "\(h.dev):\(h.ino)"
            if h.nlink > 1, let first = linked[key] {
                unlink(path)
                guard link(first, path) == 0 else { throw XipError.system("link \(path)", errno) }
                counts.hardLinks += 1
                state = h.fileSize == 0 ? .header : .placeholder(path: name, offset: 0, remaining: h.fileSize)
                return
            }
            if h.nlink > 1 && linked[key] == nil { linked[key] = path }
            unlink(path)
            let fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0o600)
            guard fd >= 0 else { throw XipError.system("open \(path)", errno) }
            if h.fileSize == 0 {
                try finishFile(fd, path: path, h)
            } else {
                state = .data(h, path: path, fd: fd, remaining: h.fileSize)
            }
        default:
            throw XipError.cpio("an entry that is neither a directory, a file nor a link: \(name)")
        }
    }

    private func finishFile(_ fd: Int32, path: String, _ h: Header) throws {
        fchmod(fd, mode_t(h.mode & 0o7777))
        close(fd)
        setTime(path, h.mtime, follow: true)
        counts.files += 1
        state = .header
    }

    /// A directory's or ".": data it shouldn't have is an error.
    private func skipping(_ h: Header) throws -> State {
        guard h.fileSize == 0 else { throw XipError.cpio("a directory with data") }
        return .header
    }

    /// `name` without a leading "./" or "/", refused if any component is "..".
    private func safeRelative(_ name: String) throws -> String {
        let parts = name.split(separator: "/", omittingEmptySubsequences: true).filter { $0 != "." }
        guard !parts.contains("..") else { throw XipError.unsafePath(name) }
        return parts.joined(separator: "/")
    }

    private func setTime(_ path: String, _ mtime: Int, follow: Bool) {
        var times = [timespec(tv_sec: mtime, tv_nsec: 0), timespec(tv_sec: mtime, tv_nsec: 0)]
        utimensat(AT_FDCWD, path, &times, follow ? 0 : AT_SYMLINK_NOFOLLOW)
    }
}

/// An Xcode .xip unpacked under `directory`.
public func unxip(_ path: String, into directory: String) throws -> CpioExtractor.Counts {
    let file = try InputFile(path: path)
    let content = try xarEntry(named: "Content", in: file)
    guard content.encoding == "application/octet-stream" else {
        throw XipError.toc("Content is encoded \(content.encoding), not stored")
    }
    let cpio = try CpioExtractor(root: directory)
    try decodePbzx(file, from: content.offset, length: content.length) { try cpio.push($0) }
    try cpio.finish()
    return cpio.counts
}
