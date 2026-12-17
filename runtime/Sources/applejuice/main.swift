import Foundation
import RootKit

// applejuice: juicebox's runtime commands (rules_applejuice's launcher; docs there: docs/design.md).
//   applejuice make-root <restore image (.ipsw)> <work directory> [--ipsw <tool>] [--dscbake <tool>] [--darling <path>] [--device <id>]
//       <work>/root made from Apple's restore image as make-root.sh makes it, without FUSE. --darling: Darling's
//       installed tree as macOS sees it below /Volumes/SystemRoot (default /usr/local/libexec/darling).
func usage() -> Never {
    FileHandle.standardError.write(Data("""
        usage: applejuice make-root <restore image> <work directory> [--ipsw <tool>] [--dscbake <tool>] [--darling <path>] [--device <id>]

        """.utf8))
    exit(64)
}

var arguments = Array(CommandLine.arguments.dropFirst())
func option(_ name: String, default value: String) -> String {
    guard let i = arguments.firstIndex(of: name), i + 1 < arguments.count else { return value }
    let v = arguments[i + 1]
    arguments.removeSubrange(i...i + 1)
    return v
}
let here = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent().path
guard let command = arguments.first else { usage() }
arguments.removeFirst()
do {
    switch command {
    case "make-root":
        var maker = MakeRoot(
            ipsw: option("--ipsw", default: "ipsw"),
            dscbake: option("--dscbake", default: here + "/dscbake"),
            darling: option("--darling", default: "/usr/local/libexec/darling"))
        maker.device = option("--device", default: maker.device)
        guard arguments.count == 2 else { usage() }
        if !maker.ipsw.contains("/") {
            // (a bare name: from PATH, as make-root.sh finds it)
            let found = (ProcessInfo.processInfo.environment["PATH"] ?? "").split(separator: ":")
                .map { "\($0)/\(maker.ipsw)" }.first { FileManager.default.isExecutableFile(atPath: $0) }
            guard let found else { throw RootError.missing("no \(maker.ipsw) on PATH (blacktop/ipsw)") }
            maker.ipsw = found
        }
        try maker.make(restoreImage: arguments[0], work: arguments[1])
    default:
        usage()
    }
} catch {
    FileHandle.standardError.write(Data("applejuice: \(error)\n".utf8))
    exit(1)
}
