import ApfsKit
import Foundation

// apfs-extract <raw APFS image> [<directory>] [--volume N]
//   with no directory: the container's volumes (index, name, role)
//   with one: volume N (default 0) written out under <directory>, then what was written
// The image is a raw APFS container, such as `ipsw disk dmg` makes of a restore image's (decrypted) system DMG.
var arguments = Array(CommandLine.arguments.dropFirst())
var index = 0
if let flag = arguments.firstIndex(of: "--volume"), flag + 1 < arguments.count, let n = Int(arguments[flag + 1]) {
    index = n
    arguments.removeSubrange(flag...flag + 1)
}
guard arguments.count == 1 || arguments.count == 2 else {
    FileHandle.standardError.write(Data("usage: apfs-extract <raw APFS image> [<directory>] [--volume N]\n".utf8))
    exit(64)
}
do {
    let container = try Container(path: arguments[0])
    guard arguments.count == 2 else {
        for (i, v) in container.volumeNames.enumerated() {
            print("\(i)\t\(v.name)\trole \(v.role)")
            if ProcessInfo.processInfo.environment["APFS_DESCRIBE"] != nil { print(try container.describe(i)) }
        }
        exit(0)
    }
    let start = Date()
    let volume = try container.volume(index)
    let read = Date().timeIntervalSince(start)
    print("volume \(index) \(volume.name): \(volume.inodes.count) inodes\(volume.sealed ? ", sealed" : ""), read in \(Int(read)) s")
    let r = try Extractor(volume: volume, root: arguments[1]).run()
    print("written: \(r.directories) directories, \(r.files) files (\(r.bytes) bytes), \(r.symlinks) symbolic links, \(r.hardLinks) hard links, \(r.skipped) skipped \(r.skippedKinds) in \(Int(Date().timeIntervalSince(start))) s")
    print("compression types: \(r.compression.sorted { $0.key < $1.key })")
    let others = volume.otherXattrs.sorted { $0.value > $1.value }.prefix(12)
    print("extended attributes not written: \(others.map { "\($0.key) \($0.value)" }.joined(separator: ", "))")
} catch {
    FileHandle.standardError.write(Data("apfs-extract: \(error)\n".utf8))
    exit(1)
}
