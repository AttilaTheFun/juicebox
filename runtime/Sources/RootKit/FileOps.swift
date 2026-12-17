import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// The file operations the root maker needs, as cp -a, mv, rm -rf and the like do them (modes, owners where it can,
/// times, links kept).
enum FileOps {
    static func makeDirectories(_ path: String) throws {
        try FileManager.default.createDirectory(atPath: path, withIntermediateDirectories: true)
    }

    /// rm -rf: no error if it isn't there
    static func remove(_ path: String) throws {
        var st = stat()
        guard lstat(path, &st) == 0 else { return }
        if st.st_mode & S_IFMT == S_IFDIR {
            chmod(path, 0o700)  // (a read-only directory's entries can't be removed)
            for name in try FileManager.default.contentsOfDirectory(atPath: path) { try remove(path + "/" + name) }
            guard rmdir(path) == 0 else { throw RootError.system("rmdir \(path)", errno) }
        } else {
            guard unlink(path) == 0 else { throw RootError.system("unlink \(path)", errno) }
        }
    }

    static func move(_ from: String, to: String) throws {
        guard rename(from, to) == 0 else { throw RootError.system("rename \(from)", errno) }
    }

    static func makeSymlink(_ target: String, at path: String) throws {
        unlink(path)
        guard symlink(target, path) == 0 else { throw RootError.system("symlink \(path)", errno) }
    }

    static func writeText(_ contents: String, to path: String, mode: mode_t) throws {
        try makeDirectories((path as NSString).deletingLastPathComponent)
        unlink(path)
        guard FileManager.default.createFile(atPath: path, contents: Data(contents.utf8)) else {
            throw RootError.failed("cannot write \(path)")
        }
        chmod(path, mode)
    }

    /// A regular file's bytes, mode and times (cp -p).
    static func copyFile(_ from: String, to: String) throws {
        var st = stat()
        guard stat(from, &st) == 0 else { throw RootError.system("stat \(from)", errno) }
        let input = open(from, O_RDONLY | O_CLOEXEC)
        guard input >= 0 else { throw RootError.system("open \(from)", errno) }
        defer { close(input) }
        unlink(to)
        let output = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0o600)
        guard output >= 0 else { throw RootError.system("open \(to)", errno) }
        defer { close(output) }
        var buffer = [UInt8](repeating: 0, count: 1 << 20)
        while true {
            let n = read(input, &buffer, buffer.count)
            if n < 0 { if errno == EINTR { continue }; throw RootError.system("read \(from)", errno) }
            if n == 0 { break }
            var done = 0
            while done < n {
                let w = buffer.withUnsafeBytes { write(output, $0.baseAddress! + done, n - done) }
                if w < 0 { if errno == EINTR { continue }; throw RootError.system("write \(to)", errno) }
                done += w
            }
        }
        if geteuid() == 0 { fchown(output, st.st_uid, st.st_gid) }
        fchmod(output, st.st_mode & 0o7777)
        var times = [st.st_atim, st.st_mtim]
        futimens(output, &times)
    }

    /// cp -a <from>/. <into>/: every entry of `from` merged into `into` (directories that are there taken as they are).
    static func copyTree(_ from: String, into: String) throws {
        try makeDirectories(into)
        for name in try FileManager.default.contentsOfDirectory(atPath: from) {
            let source = from + "/" + name, destination = into + "/" + name
            var st = stat()
            guard lstat(source, &st) == 0 else { throw RootError.system("lstat \(source)", errno) }
            switch st.st_mode & S_IFMT {
            case S_IFDIR:
                var existing = stat()
                if lstat(destination, &existing) != 0 {
                    guard mkdir(destination, 0o700) == 0 else { throw RootError.system("mkdir \(destination)", errno) }
                }
                try copyTree(source, into: destination)
                if geteuid() == 0 { lchown(destination, st.st_uid, st.st_gid) }
                chmod(destination, st.st_mode & 0o7777)
                var times = [st.st_atim, st.st_mtim]
                utimensat(AT_FDCWD, destination, &times, 0)
            case S_IFLNK:
                let target = try FileManager.default.destinationOfSymbolicLink(atPath: source)
                try makeSymlink(target, at: destination)
                if geteuid() == 0 { lchown(destination, st.st_uid, st.st_gid) }
            case S_IFREG:
                try copyFile(source, to: destination)
            default:
                break  // (no devices, pipes or sockets in a root's template)
            }
        }
    }

    /// The regular files below `directory` whose names end with `suffix`, sorted.
    static func find(_ directory: String, suffix: String) throws -> [String] {
        guard let walker = FileManager.default.enumerator(atPath: directory) else { return [] }
        var found: [String] = []
        while let relative = walker.nextObject() as? String {
            if relative.hasSuffix(suffix) { found.append(directory + "/" + relative) }
        }
        return found.sorted()
    }

    /// A program run to its end, its output passed on; an error if it fails.
    static func run(_ program: String, _ arguments: [String], log: (String) -> Void) throws {
        log("$ \(([program] + arguments).joined(separator: " "))")
        let process = Process()
        process.executableURL = URL(fileURLWithPath: program)
        process.arguments = arguments
        try process.run()
        process.waitUntilExit()
        guard process.terminationReason == .exit, process.terminationStatus == 0 else {
            throw RootError.failed("\(program) \(arguments.first ?? "") failed (\(process.terminationStatus))")
        }
    }
}

/// A property list's bytes. Swift's values are turned into Foundation's own first: on Linux, PropertyListSerialization
/// fails on a Swift array or dictionary nested in `Any` ("objects of type 'Not A Type'"), measured with a release
/// build linked with --static-swift-stdlib.
func plistData(_ plist: Any, format: PropertyListSerialization.PropertyListFormat) throws -> Data {
    try PropertyListSerialization.data(fromPropertyList: foundationValue(plist), format: format, options: 0)
}

func foundationValue(_ value: Any) -> Any {
    switch value {
    // (Foundation's own, as a property list read back has them, pass as they are: an NSNumber of 1 would also match Bool)
    case let v as NSNumber: return v
    case let v as NSString: return v
    case let v as NSData: return v
    case let v as NSDate: return v
    case let v as String: return NSString(string: v)
    case let v as Bool: return NSNumber(value: v)
    case let v as Int: return NSNumber(value: v)
    case let v as Double: return NSNumber(value: v)
    case let v as Data: return NSData(data: v)
    case let v as Date: return NSDate(timeIntervalSinceReferenceDate: v.timeIntervalSinceReferenceDate)
    case let v as [Any]: return NSArray(array: v.map(foundationValue))
    case let v as [String: Any]:
        let d = NSMutableDictionary()
        for (key, element) in v { d[NSString(string: key)] = foundationValue(element) }
        return d
    default: return value
    }
}
