import ApfsKit
import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#elseif canImport(Darwin)
import Darwin
#endif

/// A container's root made from Apple's restore image, as make-root.sh makes one, without FUSE: the system volume
/// and the cryptexes written out by apfs-extract, the Data volume's template, juicebox's edits and launchd jobs, and
/// the dyld cache baked for applehost.
public struct MakeRoot {
    /// blacktop's `ipsw` (MIT): the restore image's DMGs out of its zip, and their AEA layer decrypted (the key from
    /// Apple's server, by the URL in each file's header)
    public var ipsw: String
    /// juicebox's `dscbake`
    public var dscbake: String
    /// Darling's installed tree as macOS sees it below /Volumes/SystemRoot (make-root.sh's: /usr/local/libexec/darling)
    public var darling: String
    /// the device whose cryptexes are taken (a universal restore image holds several)
    public var device = "Mac14,8"
    public var log: (String) -> Void = { print($0) }

    public init(ipsw: String, dscbake: String, darling: String) {
        self.ipsw = ipsw
        self.dscbake = dscbake
        self.darling = darling
    }

    /// `<work>/root` made from `restoreImage` (left where it is), with `<work>` as scratch space; the scratch removed.
    /// The DMGs' AEA keys come from Apple's key server, fetched by `ipsw` (as make-root.sh).
    public func make(restoreImage: String, work: String) throws {
        let fs = try decryptedDMG(kind: "fs", restoreImage: restoreImage, into: work + "/fs", device: nil)
        let sys = try decryptedDMG(kind: "sys", restoreImage: restoreImage, into: work + "/cx-sys", device: device)
        let app = try decryptedDMG(kind: "app", restoreImage: restoreImage, into: work + "/cx-app", device: device)
        try make(system: fs, systemCryptex: sys, appCryptex: app, work: work)
        // the system's list of its programs, and from where each may start
        try FileOps.run(ipsw, ["extract", "--pattern", "trustcache$", "--flat", restoreImage, "-o", work + "/lists"], log: log)
        let lists = FileManager.default.enumerator(atPath: work + "/lists")?.compactMap { $0 as? String } ?? []
        log("\(try LaunchList.write(from: lists.filter { $0.hasSuffix(".trustcache") }.map { work + "/lists/" + $0 }, into: work + "/root")) programs in the system's list")
        for scratch in ["/fs", "/cx-sys", "/cx-app", "/lists"] { try FileOps.remove(work + scratch) }
    }

    /// `<work>/root` made from the restore image's three DMGs, already out of its zip and decrypted (rules_applejuice's
    /// repository rule takes them out and fetches their AEA keys itself, through Bazel's downloader).
    public func make(system fs: String, systemCryptex sys: String, appCryptex app: String, work: String) throws {
        let root = work + "/root"
        try FileOps.makeDirectories(work)
        let started = Date()

        // the system volume
        log("system volume: \(fs)")
        try extractVolume(fs, into: root)

        // the cryptexes (the system's: the dyld cache and the libraries in no cache; the applications': Safari), which
        // a Mac mounts under Preboot; of the system cryptex's caches only the arm64e ones stay
        let cryptexes = root + "/System/Volumes/Preboot/Cryptexes"
        try extractVolume(sys, into: cryptexes + "/OS")
        try extractVolume(app, into: cryptexes + "/App")
        let caches = cryptexes + "/OS/System/Library/dyld"
        for name in try FileManager.default.contentsOfDirectory(atPath: caches) where !name.hasPrefix("dyld_shared_cache_arm64e") {
            try FileOps.remove(caches + "/" + name)
        }

        // /private/etc and /private/var are the Data volume's, from its template
        try FileOps.copyTree(root + "/System/Library/Templates/Data", into: root)
        // what Darling's own tree has at its top, which the emulation counts on
        rmdir(root + "/dev")
        try FileOps.makeSymlink("/Volumes/SystemRoot/dev", at: root + "/dev")
        try FileOps.makeDirectories(root + "/Volumes/SystemRoot")
        try FileOps.makeDirectories(root + "/proc")

        // launchd's boot tasks mount the boot container's volumes (mount -P <n>): they are here already, and Apple's
        // mount stops for want of an APFS container
        try FileOps.move(root + "/sbin/mount", to: root + "/sbin/mount.apple")
        try FileOps.writeText(
            """
            #!/bin/sh
            # In a container the boot volumes are already there: the mount phases launchd runs at boot (mount -P <n>) have
            # nothing to do. Anything else is Apple's mount.
            [ "$1" = "-P" ] && exit 0
            exec /sbin/mount.apple "$@"

            """, to: root + "/sbin/mount", mode: 0o755)

        // the first-boot setup is taken as done: loginwindow shows its window instead of starting Language Chooser
        try FileOps.writeText("", to: root + "/private/var/db/.AppleSetupDone", mode: 0o644)
        // juicebox's jobs: Darling's IOKit server, a script of one's own at boot, the container's network (make-root.sh
        // says what each is for)
        for job in RootJobs.all(darling: darling) {
            try FileOps.writeText(job.contents, to: root + "/" + job.path, mode: 0o644)
        }
        for (script, contents) in [("agent-sim-run.sh", "echo RUN-DONE\n"), ("agent-sim-network.sh", "exit 0\n")] {
            let path = root + "/private/var/db/" + script
            if !FileManager.default.fileExists(atPath: path) { try FileOps.writeText(contents, to: path, mode: 0o644) }
        }
        // without the biometrics daemon (it leaves at once with no sensor, and the login window was never put on screen):
        // make-root.sh
        try FileOps.remove(root + "/System/Library/LaunchDaemons/com.apple.biometrickitd.plist")

        // the cache, baked, where applehost looks for it, with Apple's dyld beside it
        let baked = root + "/System/Library/dyld/baked"
        try FileOps.makeDirectories(baked)
        try FileOps.run(dscbake, [caches + "/", baked], log: log)
        try FileOps.copyFile(root + "/usr/lib/dyld", to: baked + "/dyld")
        // which programs are the system's own, for what a Mac's kernel has its trust cache
        log("\(try TrustList.write(into: root)) hashes of the system's own programs")
        log("\(root) is ready (\(Int(Date().timeIntervalSince(started))) s)")
    }

    /// The restore image's DMG of `kind` (fs, sys, app), out of its zip and decrypted, in `directory`.
    func decryptedDMG(kind: String, restoreImage: String, into directory: String, device: String?) throws -> String {
        try FileOps.makeDirectories(directory)
        var arguments = ["extract", "--dmg", kind]
        if let device { arguments += ["--device", device] }
        try FileOps.run(ipsw, arguments + [restoreImage, "-o", directory], log: log)
        for encrypted in try FileOps.find(directory, suffix: ".aea") {
            try FileOps.run(ipsw, ["fw", "aea", encrypted, "-o", directory], log: log)
            try FileOps.remove(encrypted)
        }
        guard let dmg = try FileOps.find(directory, suffix: ".dmg").first else {
            throw RootError.missing("no \(kind) DMG in \(restoreImage)")
        }
        return dmg
    }

    /// A raw APFS image's first volume written out (apfs-extract), compressed files decompressed.
    func extractVolume(_ image: String, into directory: String) throws {
        let start = Date()
        try FileOps.makeDirectories((directory as NSString).deletingLastPathComponent)
        let volume = try Container(path: image).volume(0)
        let report = try Extractor(volume: volume, root: directory).run()
        log("\(volume.name): \(report.files) files, \(report.directories) directories, \(report.symlinks) symbolic links, \(report.hardLinks) hard links in \(Int(Date().timeIntervalSince(start))) s")
    }
}

public enum RootError: Error, CustomStringConvertible {
    case missing(String)
    case failed(String)
    case system(String, Int32)

    public var description: String {
        switch self {
        case .missing(let what): what
        case .failed(let what): what
        case .system(let call, let code): "\(call): \(String(cString: strerror(code)))"
        }
    }
}
