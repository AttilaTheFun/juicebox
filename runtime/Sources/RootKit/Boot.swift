import CHost
import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#endif

/// macOS booted on a root, as boot.sh boots it, without bash, python3, `ip`, `pgrep` or `taskset`, as an unprivileged
/// user in a container, in one of Darling's two unprivileged modes:
/// - rootless (the default): a user namespace with a PID namespace, so that Apple's launchd is process 1, which it
///   insists on. The root (made by make-root) is the overlay's read-only lower layer and the prefix its upper; the
///   prefix and its work directory (`<prefix>.workdir`, beside it) on one filesystem that isn't overlayfs. In Docker:
///   `--security-opt seccomp=unconfined --security-opt systempaths=unconfined` (user namespaces; a procfs of its own).
/// - nonRoot: no namespaces (what a stock container allows): the root is the prefix itself, taken as it is
///   (`DARLING_LOWER_PATH` set: darlingserver copies nothing over it). Apple's launchd won't run as anything but
///   process 1, so this runs single programs (`initProgram`), not launchd.
/// Left out of boot.sh's steps: those needing root (IPv6 marked unreachable, the ping group range, inotify limits) and
/// those for screenshots only (TCC's and screen capture's approvals).
public struct Boot {
    /// root: Darling's root mode (juicebox's CI's), as root, with the mount and UTS namespaces only CAP_SYS_ADMIN gives:
    /// macOS boots whole. A temporary requirement (Logan, 2026-12-17: the goal is a stock container), never the default:
    /// asked for by name. rootless (the default): a user namespace; boots only part of macOS today (launchd never
    /// answers com.apple.logd's lookup). nonroot: no namespaces, single programs only.
    public enum Mode: String, Sendable { case root, rootless, nonRoot = "nonroot" }

    public var root: String
    public var mode = Mode.rootless
    /// the writable layer (rootless: over the root; nonRoot: the root itself). Its parent holds its work directory.
    public var prefix: String
    /// Darling's `darling` launcher (its installed tree beside it: ../libexec/darling)
    public var launcher: String
    /// tools/harness/disabled-jobs.json
    public var disabledJobs: String?
    /// mtlvk, the GPU's host; nil: none (nothing is drawn, as boot.sh without it)
    public var mtlvk: String?
    /// where the boot's own files go: its pid, its log, its readiness mark
    public var state: String
    /// the first process (launchd, or a script of the root's)
    public var initProgram = "/sbin/launchd"
    /// a script run as root at boot, by the root's own boot job (dev.agent-sim.run), before readiness is marked
    public var atBoot: String?
    /// runtime/launcher/ajd.c: with it, the boot compiles ajd (Xcode's clang, once: kept in the prefix) and starts it
    /// (launchctl submit) on `socket`, and the boot is up once ajd listens there
    public var ajdSource: String?
    /// ajd's socket, as Linux sees it (ajrun connects there; macOS sees it below /Volumes/SystemRoot)
    public var socket: String { state + "/aj.sock" }
    public var log: (String) -> Void = { print($0) }

    public init(root: String, prefix: String? = nil, launcher: String, state: String) {
        self.root = root
        self.prefix = prefix ?? root
        self.launcher = launcher
        self.state = state
    }

    var pidFile: String { state + "/boot.pid" }
    var readyFile: String { state + "/ready" }

    /// The boot started, its readiness awaited (the root's dev.agent-sim.run job writes the mark once launchd runs
    /// jobs) for at most `wait` seconds.
    public func up(wait: TimeInterval = 600) throws {
        try down()
        try FileOps.makeDirectories(state)
        // (the boot's own: ajd's socket is made in it, and only its owner may reach it)
        guard chmod(state, 0o700) == 0 else { throw RootError.system("chmod \(state)", errno) }
        try? FileManager.default.removeItem(atPath: readyFile)
        try prepare()

        // As many processors as the container's share of them (its cgroup's cpu.max), as boot.sh: what Apple's
        // programs are told is then both what they can use and one more than the highest processor's number.
        if let text = try? String(contentsOfFile: "/sys/fs/cgroup/cpu.max", encoding: .utf8) {
            let fields = text.split(separator: " ").map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
            if fields.count == 2, let quota = Int(fields[0]), let period = Int(fields[1]), period > 0 {
                let share = (quota + period - 1) / period
                let pinned = chost_pin_first_cpus(Int32(share))
                if pinned > 0 { log("held to the first \(pinned) processors (the cgroup's share)") }
            }
        }

        // the GPU's host for this boot: mtlvk, at the socket iokitd's job names (make-root)
        let mtlvkSocket = "/tmp/macos-mtlvk.sock"
        if let mtlvk, FileManager.default.isExecutableFile(atPath: mtlvk) {
            unlink(mtlvkSocket)
            var environment = ProcessInfo.processInfo.environment
            // (what rules_applejuice builds must be a Mac's: mtlvk's like-a-mac lowering, which a desktop boot leaves off)
            environment["MTLVK_LIKE_A_MAC"] = "1"
            // a runtime bundle's own lavapipe (share/vulkan/icd.d beside its bin/), and none of the host's layers
            let bundled = ((mtlvk as NSString).deletingLastPathComponent as NSString).deletingLastPathComponent + "/share/vulkan/icd.d/lvp_icd.json"
            if FileManager.default.fileExists(atPath: bundled) {
                environment["VK_DRIVER_FILES"] = bundled
                environment["VK_ICD_FILENAMES"] = bundled
                environment["VK_LOADER_LAYERS_DISABLE"] = "~all~"
            }
            let pid = try spawn(mtlvk, [mtlvk, mtlvkSocket], environment: environment, output: state + "/mtlvk.log")
            try FileOps.writeText("\(pid)\n", to: state + "/mtlvk.pid", mode: 0o644)
            for _ in 0..<50 where !FileManager.default.fileExists(atPath: mtlvkSocket) { usleep(100_000) }
        }

        // (a small environment: the first process inherits it)
        let home = ProcessInfo.processInfo.environment["HOME"] ?? "/"
        var environment = [
            "PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": home, "DPREFIX": prefix,
            "DARLING_LOWER_PATH": root, "DSERVER_INIT_LOG": state + "/init.log", "DSERVER_INIT": initProgram,
        ]
        switch mode {
        case .rootless: environment["DARLING_ROOTLESS"] = "1"
        case .nonRoot: environment["DARLING_NONROOT"] = "1"
        case .root: guard geteuid() == 0 else { throw RootError.failed("--mode root runs as root (the container's)") }
        }
        for name in ["APPLEHOST_VERBOSE", "JUICEBOX_CRASH_REPORTS", "DSERVER_LOG_CATEGORIES", "DTAPE_LOG_SAFE_STUBS"] {
            if let value = ProcessInfo.processInfo.environment[name] { environment[name] = value }
        }
        let pid = try spawn(launcher, [launcher, "shell", "true"], environment: environment, output: state + "/launcher.log")
        try FileOps.writeText("\(pid)\n", to: pidFile, mode: 0o644)
        log("booting \(root) (\(mode.rawValue), prefix \(prefix), launcher \(pid))")
        let start = Date()
        while !FileManager.default.fileExists(atPath: readyFile) {
            guard Date().timeIntervalSince(start) < wait else {
                throw RootError.failed("no readiness after \(Int(wait)) s: \(state)/init.log, \(state)/launcher.log")
            }
            usleep(200_000)
        }
        if ajdSource != nil {
            // (the launcher listening: what rules_applejuice's actions need)
            while !FileManager.default.fileExists(atPath: socket) {
                guard Date().timeIntervalSince(start) < wait else { throw RootError.failed("ajd isn't listening at \(socket) after \(Int(wait)) s") }
                usleep(100_000)
            }
        }
        log("up after \(Int(Date().timeIntervalSince(start))) s\(ajdSource != nil ? ", ajd at \(socket)" : "")")
    }

    /// Everything of the boot ended: the sessions of the launcher and of the prefix's darlingserver (whose children,
    /// without a PID namespace, are every Apple process), and the GPU's host. A session is ended only if its leader is
    /// still that process: the launcher this boot started (its arguments, and DPREFIX the prefix in its environment) or
    /// the prefix's darlingserver, and the leader of its session (POSIX_SPAWN_SETSID made the launcher one, and
    /// darlingserver makes itself one). A stale pid file whose pid now belongs to something else ends nothing; nor is
    /// the caller's own session ever ended.
    public func down() throws {
        var sessions = Set<Int32>()
        if let text = try? String(contentsOfFile: pidFile, encoding: .utf8), let pid = Int32(text.trimmingCharacters(in: .whitespacesAndNewlines)),
           isLauncher(pid), Self.session(of: pid) == pid {
            sessions.insert(pid)
        }
        for (pid, arguments) in Self.processes()
        where arguments.count >= 2 && arguments[0].hasSuffix("darlingserver") && arguments[1] == prefix && Self.session(of: pid) == pid {
            sessions.insert(pid)
        }
        sessions.remove(getsid(0))
        if !sessions.isEmpty {
            for (pid, _) in Self.processes() where pid != getpid() {
                if let sid = Self.session(of: pid), sessions.contains(sid) { kill(pid, SIGKILL) }
            }
        }
        if let text = try? String(contentsOfFile: state + "/mtlvk.pid", encoding: .utf8), let pid = Int32(text.trimmingCharacters(in: .whitespacesAndNewlines)),
           let mtlvk, Self.arguments(of: pid).first == mtlvk {
            kill(pid, SIGTERM)
        }
        for file in [pidFile, readyFile, socket, state + "/mtlvk.pid"] { unlink(file) }
    }

    /// Whether `pid` is this boot's launcher: `<launcher> shell true`, with DPREFIX the prefix in its environment.
    func isLauncher(_ pid: Int32) -> Bool {
        guard Self.arguments(of: pid) == [launcher, "shell", "true"],
              let environ = Self.procFile("/proc/\(pid)/environ") else { return false }
        return environ.split(separator: 0).contains { String(decoding: $0, as: UTF8.self) == "DPREFIX=" + prefix }
    }

    static func arguments(of pid: Int32) -> [String] {
        guard let data = Self.procFile("/proc/\(pid)/cmdline") else { return [] }
        return data.split(separator: 0).map { String(decoding: $0, as: UTF8.self) }
    }

    /// The root made ready for this boot (boot.sh's steps before the launch).
    func prepare() throws {
        // (into the prefix: in the rootless mode the upper layer, whose files overlay the root's; else the root itself)
        try FileOps.makeDirectories(prefix)
        if mode != .nonRoot {
            try FileOps.makeDirectories(prefix + ".workdir")
            // a /proc link a NonRoot boot left in the root would stand where the PID namespace's procfs is mounted
            var st = stat()
            if lstat(root + "/proc", &st) == 0, st.st_mode & S_IFMT == S_IFLNK, lstat(prefix + "/proc", &st) != 0 {
                try FileOps.makeDirectories(prefix + "/proc")
            }
        }
        if let disabledJobs { try DisabledJobs(json: disabledJobs).apply(to: prefix, over: prefix == root ? nil : root) }

        // juicebox's jobs with Darling's tree where it is (the launcher's ../libexec/darling): make-root wrote them for
        // /usr/local, which a runtime bundle unpacked elsewhere (rules_applejuice's) isn't
        // (a relocated runtime bundle: exactly the prefix Darling has compiled in, which dyld must be given; else the
        // launcher's own ../libexec/darling)
        let launcherDirectory = (launcher as NSString).deletingLastPathComponent
        var darling: String?
        if let relocated = try? String(contentsOfFile: launcherDirectory + "/../relocated-prefix", encoding: .utf8) {
            darling = relocated.trimmingCharacters(in: .whitespacesAndNewlines) + "/libexec/darling"
        } else if let real = realpath(launcherDirectory + "/../libexec/darling", nil) {
            darling = String(cString: real)
            free(real)
        }
        if let darling {
            for (path, contents) in RootJobs.all(darling: darling) where path.hasSuffix("iokitd.plist") {
                try FileOps.writeText(contents, to: prefix + "/" + path, mode: 0o644)
            }
        }

        // the Mac's UUID is made from a machine ID: the system's, or the root's own when it has none (an unprivileged
        // user can't make /etc/machine-id; darlingserver reads <prefix>/.darling-machine-id after the system's)
        let machineID = prefix + "/.darling-machine-id"
        if !FileManager.default.fileExists(atPath: machineID) {
            let id = (0..<16).map { _ in String(format: "%02x", UInt8.random(in: 0...255)) }.joined()
            try FileOps.writeText(id + "\n", to: machineID, mode: 0o644)
        }

        // the readiness mark: the root's script of one's own at boot (dev.agent-sim.run) writes it once launchd runs jobs
        var run = ""
        if let atBoot { run += try String(contentsOfFile: atBoot, encoding: .utf8) + "\n" }
        if let ajdSource {
            // the launcher: compiled once by Xcode's clang (again when its source changes), kept alive by launchd. (Its
            // clang and SDK by path, not through xcrun: xcrun asks xcodebuild for the SDK, which hung at boot in a root
            // with Xcode's first-launch packages, 2026-12-17.)
            let directory = "/private/var/db/applejuice"
            try FileOps.makeDirectories(prefix + directory)
            // ajd.c and the request parser it includes, beside it in the runtime (launcher/ajd_request.h)
            let header = ((ajdSource as NSString).deletingLastPathComponent as NSString).appendingPathComponent("ajd_request.h")
            for (from, name) in [(ajdSource, "ajd.c"), (header, "ajd_request.h")] {
                let source = try String(contentsOfFile: from, encoding: .utf8)
                if (try? String(contentsOfFile: prefix + directory + "/" + name, encoding: .utf8)) != source {
                    try FileOps.writeText(source, to: prefix + directory + "/" + name, mode: 0o644)
                    unlink(prefix + directory + "/ajd")
                }
            }
            unlink(socket)
            run += """
                if [ ! -x \(directory)/ajd ]; then
                  X=/Applications/Xcode.app/Contents/Developer
                  $X/Toolchains/XcodeDefault.xctoolchain/usr/bin/clang -O2 -isysroot $X/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk -o \(directory)/ajd.new \(directory)/ajd.c && /bin/mv \(directory)/ajd.new \(directory)/ajd
                fi
                /bin/launchctl remove dev.applejuice.ajd 2> /dev/null
                /bin/launchctl submit -l dev.applejuice.ajd -- \(directory)/ajd /Volumes/SystemRoot\(socket)

                """
        }
        try FileOps.writeText(run + "echo ready > /Volumes/SystemRoot\(readyFile)\n", to: prefix + "/private/var/db/agent-sim-run.sh", mode: 0o644)

        // the network as Linux has it, for configd (dev.agent-sim.network runs this at boot)
        if let network = Network.current() {
            try FileOps.writeText(network.configdScript(), to: prefix + "/private/var/db/agent-sim-network.sh", mode: 0o644)
        }

        // the container's own names (its /etc/hosts: a Nimbus CI runner's nimbus.internal, the Bazel cache's host) for
        // the Mac's resolver, which otherwise asks name servers that don't know them (boot.sh does the same): the Mac's
        // own file kept as it came (hosts.mac), the container's IPv4 names but localhost's after it, on every boot;
        // loopback names too (a Nimbus runner with no network names nimbus.internal 127.0.0.1, and the Mac shares the
        // container's loopback)
        let hosts = prefix + "/private/etc/hosts", macHosts = prefix + "/private/etc/hosts.mac"
        if let linux = try? String(contentsOfFile: "/etc/hosts", encoding: .utf8),
           let mac = (try? String(contentsOfFile: macHosts, encoding: .utf8))
               ?? (try? String(contentsOfFile: hosts, encoding: .utf8))
               ?? (try? String(contentsOfFile: root + "/private/etc/hosts", encoding: .utf8)) {
            try FileOps.makeDirectories(prefix + "/private/etc")
            if !FileManager.default.fileExists(atPath: macHosts) { try FileOps.writeText(mac, to: macHosts, mode: 0o644) }
            let names: [String] = linux.split(separator: "\n").compactMap { line in
                let f = line.split(separator: "#", maxSplits: 1, omittingEmptySubsequences: false)[0]
                    .split(whereSeparator: { $0 == " " || $0 == "\t" })
                guard let address = f.first else { return nil }
                let octets = address.split(separator: ".", omittingEmptySubsequences: false)
                guard octets.count == 4 && octets.allSatisfy({ !$0.isEmpty && $0.allSatisfy(\.isNumber) }) else { return nil }
                let named = f.dropFirst().filter { !$0.hasPrefix("localhost") }
                return named.isEmpty ? nil : ([address] + named).joined(separator: " ")
            }
            try FileOps.writeText(mac + (mac.hasSuffix("\n") ? "" : "\n") + "# the container's names (juicebox)\n"
                                  + names.map { $0 + "\n" }.joined(), to: hosts, mode: 0o644)
        }

        // the selected Xcode, as `xcode-select -s` leaves it (Swift Testing finds Testing.framework through it)
        let select = prefix + "/private/var/select"
        if FileManager.default.fileExists(atPath: root + "/Applications/Xcode.app/Contents/Developer"),
           !FileManager.default.fileExists(atPath: select + "/developer_dir") {
            try FileOps.makeDirectories(select)
            if !FileManager.default.fileExists(atPath: select + "/sh") { try FileOps.makeSymlink("/bin/bash", at: select + "/sh") }
            try FileOps.makeSymlink("/Applications/Xcode.app/Contents/Developer", at: select + "/developer_dir")
        }

        // what the last boot left to be deleted (launchd moves /private/tmp and the like there; nothing deletes it here)
        let cleaner = prefix + "/private/var/dirs_cleaner"
        for name in (try? FileManager.default.contentsOfDirectory(atPath: cleaner)) ?? [] { try FileOps.remove(cleaner + "/" + name) }

        // no "disk not readable" alert (diskarbitrationd can't probe iokitd's IOMedia)
        try updatePlist("/Library/Preferences/SystemConfiguration/com.apple.DiskArbitration.diskarbitrationd.plist") {
            $0["DADisableUnreadableNotification"] = true
        }

        // no XProtect scan at every start (some six minutes of a core each boot): disabled as `launchctl disable` records it
        if ProcessInfo.processInfo.environment["JUICEBOX_XPROTECT"] == nil {
            let launchd = "/private/var/db/com.apple.xpc.launchd"
            try FileOps.makeDirectories(prefix + launchd)
            var lists = [launchd + "/disabled.plist": ["com.apple.XProtect.daemon.scan", "com.apple.XProtect.daemon.scan.startup"]]
            let names = Set(((try? FileManager.default.contentsOfDirectory(atPath: prefix + launchd)) ?? [])
                + ((try? FileManager.default.contentsOfDirectory(atPath: root + launchd)) ?? []))
            for name in names where name.hasPrefix("disabled.") && name.hasSuffix(".plist") && name.dropFirst(9).first?.isNumber == true {
                lists[launchd + "/" + name] = ["com.apple.XProtect.agent.scan", "com.apple.XProtect.agent.scan.startup"]
            }
            for (path, labels) in lists {
                try updatePlist(path) { plist in for label in labels { plist[label] = true } }
            }
        }
    }

    /// A property list of the root (`relative`, from /) changed in the prefix: from the prefix's copy, or the root's
    /// when the prefix has none yet (in the rootless mode a file of the prefix hides the root's whole).
    private func updatePlist(_ relative: String, _ change: (inout [String: Any]) -> Void) throws {
        let path = prefix + relative
        var plist: [String: Any] = [:]
        let source = FileManager.default.fileExists(atPath: path) ? path : root + relative
        if let data = FileManager.default.contents(atPath: source),
           let existing = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any] {
            plist = existing
        }
        let before = NSDictionary(dictionary: plist)
        change(&plist)
        guard !before.isEqual(to: plist) else { return }
        let data = try plistData(plist, format: .xml)
        try FileOps.makeDirectories((path as NSString).deletingLastPathComponent)
        guard FileManager.default.createFile(atPath: path, contents: data) else { throw RootError.failed("cannot write \(path)") }
    }

    private func spawn(_ path: String, _ arguments: [String], environment: [String: String], output: String) throws -> pid_t {
        let argv = arguments.map { strdup($0) } + [nil]
        let envp = environment.map { strdup("\($0.key)=\($0.value)") } + [nil]
        defer { for p in argv + envp { free(p) } }
        let pid = chost_spawn_session(path, argv, envp, output)
        guard pid > 0 else { throw RootError.system("spawn \(path)", errno) }
        return pid
    }

    /// Every process's pid and arguments (/proc).
    /// A /proc file's bytes, read to its end with read(2). (Foundation's file reading sizes its buffer from stat, which
    /// says 0 for /proc's files; a process ending while it reads trapped in Foundation's copy, "UnsafeMutablePointer
    /// .initialize overlapping range", RootKitTests' runner on juicebox CI 50702630548.) nil if it can't be opened.
    static func procFile(_ path: String) -> Data? {
        let fd = open(path, O_RDONLY | O_CLOEXEC)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        var data = Data(), buffer = [UInt8](repeating: 0, count: 4096)
        while true {
            let n = buffer.withUnsafeMutableBytes { read(fd, $0.baseAddress, $0.count) }
            if n > 0 { data.append(contentsOf: buffer[0..<n]); continue }
            if n < 0 && errno == EINTR { continue }
            return n == 0 ? data : (data.isEmpty ? nil : data)
        }
    }

    static func processes() -> [(Int32, [String])] {
        ((try? FileManager.default.contentsOfDirectory(atPath: "/proc")) ?? []).compactMap { name in
            guard let pid = Int32(name), let data = Self.procFile("/proc/\(name)/cmdline") else { return nil }
            return (pid, data.split(separator: 0).map { String(decoding: $0, as: UTF8.self) })
        }
    }

    /// A process's session id (/proc/<pid>/stat's sixth field, after the command's parenthesized name).
    static func session(of pid: Int32) -> Int32? {
        guard let text = Self.procFile("/proc/\(pid)/stat").map({ String(decoding: $0, as: UTF8.self) }),
              let close = text.lastIndex(of: ")") else { return nil }
        let fields = text[text.index(after: close)...].split(separator: " ")
        return fields.count > 3 ? Int32(fields[3]) : nil  // state, ppid, pgrp, session
    }
}

/// The network as Linux has it: the default route's interface, its address and mask, the router, the name servers.
struct Network {
    var interface: String, address: String, mask: String, router: String?, nameServers: [String]

    static func current() -> Network? {
        // /proc/net/route: Iface, Destination, Gateway (hex, little-endian), Flags, ...
        guard let routes = Boot.procFile("/proc/net/route").map({ String(decoding: $0, as: UTF8.self) }) else { return nil }
        var interface: String?, router: String?
        for line in routes.split(separator: "\n").dropFirst() {
            let f = line.split(whereSeparator: { $0 == "\t" || $0 == " " })
            guard f.count > 2, f[1] == "00000000" else { continue }
            interface = String(f[0])
            if let g = UInt32(f[2], radix: 16), g != 0 { router = dotted(g) }
            break
        }
        guard let interface else { return nil }
        var address: String?, mask: String?
        var list: UnsafeMutablePointer<ifaddrs>?
        if getifaddrs(&list) == 0 {
            var p = list
            while let entry = p {
                if let a = entry.pointee.ifa_addr, a.pointee.sa_family == sa_family_t(AF_INET),
                   String(cString: entry.pointee.ifa_name) == interface, let m = entry.pointee.ifa_netmask {
                    address = a.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { dotted($0.pointee.sin_addr.s_addr) }
                    mask = m.withMemoryRebound(to: sockaddr_in.self, capacity: 1) { dotted($0.pointee.sin_addr.s_addr) }
                    break
                }
                p = entry.pointee.ifa_next
            }
            freeifaddrs(list)
        }
        guard let address, let mask else { return nil }
        let resolv = (try? String(contentsOfFile: "/etc/resolv.conf", encoding: .utf8)) ?? ""
        let servers = resolv.split(separator: "\n").compactMap { line -> String? in
            let f = line.split(separator: " ")
            return f.count >= 2 && f[0] == "nameserver" && !f[1].contains(":") ? String(f[1]) : nil
        }
        return Network(interface: interface, address: address, mask: mask, router: router, nameServers: servers)
    }

    /// An address as Linux keeps it (network order, read as a little-endian word) in dotted form.
    static func dotted(_ value: UInt32) -> String {
        (0..<4).map { String(value >> (8 * UInt32($0)) & 0xff) }.joined(separator: ".")
    }

    /// boot.sh's script for configd: said again until configd has taken it
    func configdScript() -> String {
        """
        for try in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
        /usr/sbin/scutil <<END
        d.init
        d.add Active TRUE
        set State:/Network/Interface/\(interface)/Link
        d.init
        d.add Addresses * \(address)
        d.add SubnetMasks * \(mask)
        set State:/Network/Interface/\(interface)/IPv4
        d.init
        d.add Addresses * \(address)
        d.add SubnetMasks * \(mask)
        \(router.map { "d.add Router \($0)" } ?? "")
        d.add InterfaceName \(interface)
        set State:/Network/Service/AGENT-SIM-0/IPv4
        d.init
        d.add ServerAddresses * \(nameServers.isEmpty ? "1.1.1.1" : nameServers.joined(separator: " "))
        set State:/Network/Service/AGENT-SIM-0/DNS
        END
        /usr/sbin/scutil --dns 2>/dev/null | /usr/bin/grep -q "nameserver\\[0\\]" && exit 0
        sleep 2
        done

        """
    }
}
