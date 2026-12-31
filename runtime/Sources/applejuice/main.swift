import Foundation
import RootKit

// applejuice: juicebox's runtime commands (rules_applejuice's launcher; docs there: docs/design.md).
//   applejuice make-root <restore image (.ipsw)> <work directory> [--ipsw <tool>] [--dscbake <tool>] [--darling <path>] [--device <id>]
//       <work>/root made from Apple's restore image as make-root.sh makes it, without FUSE. --darling: Darling's
//       installed tree as macOS sees it below /Volumes/SystemRoot (default /usr/local/libexec/darling).
//   applejuice make-user <root> <name> <password> [--uid N] [--admin] [--autologin] [--sudo-nopasswd]
//       a local user in a root, as make-user.py makes one
//   applejuice xcode-first-launch <root> [--xcode <path>]
//       what Xcode's first launch does to a Mac (its packages, and their receipts) done to a root
//   applejuice accept-xcode-license <root> [--xcode <path>]
//       Xcode's license accepted in a root, as `xcodebuild -license accept` does: only ever because the user asked
//   applejuice make-root --dmgs <fs.dmg> <sys.dmg> <app.dmg> <work directory>
//       the same from the restore image's three DMGs, already out of it and decrypted
//   applejuice forwarders <Xcode's Contents/Developer> <out> <ajrun>
//       an Xcode-shaped directory of forwarders: each executable a link to ajrun, which runs Xcode's own in macOS
//   applejuice relocate <bundle>
//       juicebox's runtime bundle made to work where it was unpacked: its placeholder prefix rewritten (run by the
//       bundle's own loader: lib/ld-linux-aarch64.so.1 --library-path lib bin/applejuice relocate .)
//   applejuice bundle <Darling's placeholder prefix> --mtlvk <path> --mesa <prefix> --mesa-source <dir> --mldr-glibc <dir>
//       --mtlvk-manifest <Cargo.toml> [--license <name>=<file>]... <tool>...
//       the runtime bundle made there (RuntimeBundle.swift): what a juicebox release's runtime asset holds
//   applejuice tree-digest <directory>
//       the tree's digest (paths, types, modes, contents, link targets; not times or owners) and its entry count
//   applejuice trust-list <root>
//       the hashes of the system's own programs written into a root (TrustList.swift; make-root does it too)
//   applejuice launch-list <root> <restore image's *.trustcache>...
//       the system's list of its programs, and from where each may start, put into a root (LaunchList.swift)
//   applejuice disabled-jobs <prefix> <disabled-jobs.json> [--remove]
//       the jobs a boot keeps from starting, as tools/harness/disabled-jobs.py writes them
//   applejuice up <root> --launcher <darling> --state <dir> [--mode root|rootless|nonroot] [--prefix <dir>] [--jobs <json>] [--mtlvk <path>] [--init <program>] [--at-boot <script>] [--ajd <ajd.c>] [--wait S]
//   applejuice down <root> --launcher <darling> --state <dir> [--prefix <dir>]
//       macOS booted on a root (made by make-root) in one of Darling's unprivileged modes, as boot.sh boots it; or
//       ended. rootless (default): the prefix (default <root>.prefix) over the root, launchd as process 1 of a PID
//       namespace. nonroot: the root is the prefix; single programs only (Apple's launchd needs to be process 1).
func usage() -> Never {
    FileHandle.standardError.write(Data("""
        usage: applejuice make-root <restore image> <work directory> [--ipsw <tool>] [--dscbake <tool>] [--darling <path>] [--device <id>]
               applejuice make-user <root> <name> <password> [--uid N] [--admin] [--autologin] [--sudo-nopasswd]
               applejuice xcode-first-launch|accept-xcode-license <root> [--xcode <path>]
               applejuice make-root --dmgs <fs.dmg> <sys.dmg> <app.dmg> <work directory>
               applejuice forwarders <Xcode's Contents/Developer> <out> <ajrun>
               applejuice relocate <bundle>
               applejuice bundle <prefix> --mtlvk <path> --mesa <prefix> --mesa-source <dir> --mldr-glibc <dir> --mtlvk-manifest <Cargo.toml> [--license <name>=<file>]... <tool>...
               applejuice tree-digest <directory>
               applejuice trust-list <root>
               applejuice launch-list <root> <restore image's *.trustcache>...
               applejuice disabled-jobs <prefix> <disabled-jobs.json> [--remove]
               applejuice up|down <root> --launcher <darling> --state <dir> [--mode root|rootless|nonroot] [--prefix <dir>] [--jobs <json>] [--mtlvk <path>] [--init <program>] [--at-boot <script>] [--ajd <ajd.c>] [--wait S]

        """.utf8))
    exit(64)
}

var arguments = Array(CommandLine.arguments.dropFirst())
@MainActor func option(_ name: String, default value: String) -> String {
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
        // --dmgs <fs> <sys> <app>: the restore image's three DMGs, already out and decrypted (rules_applejuice's rule)
        if let i = arguments.firstIndex(of: "--dmgs"), i + 3 < arguments.count {
            let dmgs = Array(arguments[i + 1...i + 3])
            arguments.removeSubrange(i...i + 3)
            guard arguments.count == 1 else { usage() }
            try maker.make(system: dmgs[0], systemCryptex: dmgs[1], appCryptex: dmgs[2], work: arguments[0])
            exit(0)
        }
        guard arguments.count == 2 else { usage() }
        if !maker.ipsw.contains("/") {
            // (a bare name: from PATH, as make-root.sh finds it)
            let found = (ProcessInfo.processInfo.environment["PATH"] ?? "").split(separator: ":")
                .map { "\($0)/\(maker.ipsw)" }.first { FileManager.default.isExecutableFile(atPath: $0) }
            guard let found else { throw RootError.missing("no \(maker.ipsw) on PATH (blacktop/ipsw)") }
            maker.ipsw = found
        }
        try maker.make(restoreImage: arguments[0], work: arguments[1])
    case "make-user":
        func flag(_ name: String) -> Bool {
            guard let i = arguments.firstIndex(of: name) else { return false }
            arguments.remove(at: i)
            return true
        }
        let uid = Int(option("--uid", default: "501")) ?? 501
        let admin = flag("--admin"), autologin = flag("--autologin"), sudo = flag("--sudo-nopasswd")
        guard arguments.count == 3 else { usage() }
        var user = MakeUser(name: arguments[1], password: arguments[2])
        user.uid = uid
        user.admin = admin
        user.autologin = autologin
        user.sudoWithoutPassword = sudo
        try user.make(in: arguments[0])
        print("user \(user.name) (\(uid)) in \(arguments[0])")
    case "xcode-first-launch", "accept-xcode-license":
        let xcodeOption = option("--xcode", default: "")
        guard arguments.count == 1 else { usage() }
        let xcode = xcodeOption.isEmpty ? arguments[0] + "/Applications/Xcode.app" : xcodeOption
        if command == "xcode-first-launch" {
            try XcodeFirstLaunch(root: arguments[0], xcode: xcode).run()
        } else {
            try XcodeLicense.accept(in: arguments[0], xcode: xcode)
            print("Xcode's license accepted in \(arguments[0]), as you asked")
        }
    case "forwarders":
        // forwarders <Xcode's Contents/Developer> <out> <ajrun>: an Xcode-shaped directory of links to ajrun
        guard arguments.count == 3 else { usage() }
        let made = try Forwarders.make(developer: arguments[0], into: arguments[1], ajrun: arguments[2])
        print("\(made) forwarders in \(arguments[1])/Contents/Developer")
    case "relocate":
        // relocate <bundle>: the runtime bundle made to work where it was unpacked (RuntimeBundle)
        guard arguments.count == 1 else { usage() }
        try RuntimeBundle.relocate(arguments[0])
    case "bundle":
        // bundle <prefix> --mtlvk <path> --mesa <prefix> --mesa-source <dir> --mldr-glibc <dir> --mtlvk-manifest <Cargo.toml>
        //   [--license <name>=<file>]... <tool>...: the runtime bundle made in Darling's placeholder prefix
        let mtlvk = option("--mtlvk", default: ""), mesa = option("--mesa", default: ""), mesaSource = option("--mesa-source", default: "")
        let mldrGlibc = option("--mldr-glibc", default: ""), manifest = option("--mtlvk-manifest", default: "")
        var licenses: [String: String] = [:]
        while let i = arguments.firstIndex(of: "--license"), i + 1 < arguments.count {
            let pair = arguments[i + 1].split(separator: "=", maxSplits: 1).map(String.init)
            guard pair.count == 2 else { usage() }
            licenses[pair[0]] = pair[1]
            arguments.removeSubrange(i...i + 1)
        }
        guard arguments.count >= 2, ![mtlvk, mesa, mesaSource, mldrGlibc, manifest].contains("") else { usage() }
        try RuntimeBundle.make(.init(prefix: arguments[0], tools: Array(arguments.dropFirst()), mtlvk: mtlvk, mesa: mesa,
                                     mesaSource: mesaSource, mldrGlibc: mldrGlibc, licenses: licenses, mtlvkManifest: manifest))
    case "tree-digest":
        guard arguments.count == 1 else { usage() }
        let (digest, entries) = try TreeDigest.of(arguments[0])
        print("\(digest) \(entries)")
    case "trust-list":
        guard arguments.count == 1 else { usage() }
        print("\(try TrustList.write(into: arguments[0])) hashes in \(arguments[0])\(TrustList.path)")
    case "launch-list":
        guard arguments.count >= 2 else { usage() }
        print("\(try LaunchList.write(from: Array(arguments.dropFirst()), into: arguments[0])) programs in \(arguments[0])\(LaunchList.path)")
    case "disabled-jobs":
        let remove = arguments.contains("--remove")
        arguments.removeAll { $0 == "--remove" }
        guard arguments.count == 2 else { usage() }
        try DisabledJobs(json: arguments[1]).apply(to: arguments[0], remove: remove)
    case "up", "down":
        let launcher = option("--launcher", default: "/usr/local/bin/darling")
        // (no shared default: each boot's own directory, made 0700)
        let state = option("--state", default: "")
        guard !state.isEmpty else { usage() }
        let jobs = option("--jobs", default: "")
        let mtlvk = option("--mtlvk", default: "")
        let initProgram = option("--init", default: "/sbin/launchd")
        let atBoot = option("--at-boot", default: "")
        let ajd = option("--ajd", default: "")
        let wait = TimeInterval(option("--wait", default: "600")) ?? 600
        guard let mode = Boot.Mode(rawValue: option("--mode", default: "rootless")) else { usage() }
        let prefixOption = option("--prefix", default: "")
        guard arguments.count == 1 else { usage() }
        let prefix = mode == .nonRoot ? arguments[0] : (prefixOption.isEmpty ? arguments[0] + ".prefix" : prefixOption)
        var boot = Boot(root: arguments[0], prefix: prefix, launcher: launcher, state: state)
        boot.mode = mode
        boot.disabledJobs = jobs.isEmpty ? nil : jobs
        boot.mtlvk = mtlvk.isEmpty ? nil : mtlvk
        boot.initProgram = initProgram
        boot.atBoot = atBoot.isEmpty ? nil : atBoot
        boot.ajdSource = ajd.isEmpty ? nil : ajd
        if command == "up" { try boot.up(wait: wait) } else { try boot.down() }
    default:
        usage()
    }
} catch {
    FileHandle.standardError.write(Data("applejuice: \(error)\n".utf8))
    exit(1)
}
