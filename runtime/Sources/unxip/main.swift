import Foundation
import XipKit

// unxip <xip> <directory>: the Xcode .xip unpacked under <directory> (Xcode.app in it, as Apple's Archive Utility
// leaves it). No signature check: rules_applejuice has Bazel check the file's sha256 before this runs.
let arguments = CommandLine.arguments
guard arguments.count == 3 else {
    FileHandle.standardError.write(Data("usage: unxip <xip> <directory>\n".utf8))
    exit(64)
}
do {
    let start = Date()
    let c = try unxip(arguments[1], into: arguments[2])
    print("unxip: \(c.files) files (\(c.bytes) bytes), \(c.directories) directories, \(c.links) symbolic links, \(c.hardLinks) hard links in \(Int(Date().timeIntervalSince(start))) s")
} catch {
    FileHandle.standardError.write(Data("unxip: \(error)\n".utf8))
    exit(1)
}
