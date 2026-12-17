import CHost
import Foundation

#if canImport(Glibc)
import Glibc
#elseif canImport(Musl)
import Musl
#endif

/// macOS booted on a root in Darling's NonRoot mode, as boot.sh boots it, without bash, python3, `ip`, `pgrep` or
/// `taskset`, and as an unprivileged user in a stock container: the root is the prefix itself (made by make-root, the
/// user's), taken as it is (`DARLING_LOWER_PATH` set: darlingserver's NonRoot mode then copies nothing over it).
/// Left out of boot.sh's steps: those needing root (IPv6 marked unreachable, the ping group range, inotify limits) and
/// those for screenshots only (TCC's and screen capture's approvals).
public struct Boot {
    public var root: String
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
    public var log: (String) -> Void = { print($0) }

    public init(root: String, launcher: String, state: String) {
        self.root = root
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
        let socket = "/tmp/macos-mtlvk.sock"
        if let mtlvk, FileManager.default.isExecutableFile(atPath: mtlvk) {
            unlink(socket)
            let pid = try spawn(mtlvk, [mtlvk, socket], environment: ProcessInfo.processInfo.environment, output: state + "/mtlvk.log")
            try FileOps.writeText("\(pid)\n", to: state + "/mtlvk.pid", mode: 0o644)
            for _ in 0..<50 where !FileManager.default.fileExists(atPath: socket) { usleep(100_000) }
        }

        // (a small environment: the first process inherits it)
        let home = ProcessInfo.processInfo.environment["HOME"] ?? "/"
        var environment = [
            "PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": home, "DPREFIX": root, "DARLING_NONROOT": "1",
            "DARLING_LOWER_PATH": root, "DSERVER_INIT_LOG": state + "/init.log", "DSERVER_INIT": initProgram,
        ]
        for name in ["APPLEHOST_VERBOSE", "JUICEBOX_CRASH_REPORTS", "DSERVER_LOG_CATEGORIES", "DTAPE_LOG_SAFE_STUBS"] {
            if let value = ProcessInfo.processInfo.environment[name] { environment[name] = value }
        }
        let pid = try spawn(launcher, [launcher, "shell", "true"], environment: environment, output: state + "/launcher.log")
        try FileOps.writeText("\(pid)\n", to: pidFile, mode: 0o644)
        log("booting \(root) (launcher \(pid))")
        let start = Date()
        while !FileManager.default.fileExists(atPath: readyFile) {
            guard Date().timeIntervalSince(start) < wait else {
                throw RootError.failed("no readiness after \(Int(wait)) s: \(state)/init.log, \(state)/launcher.log")
            }
            usleep(200_000)
        }
        log("up after \(Int(Date().timeIntervalSince(start))) s")
    }

    /// Everything of the boot ended: the sessions of the launcher and of the root's darlingserver (whose children,
    /// without a PID namespace, are every Apple process), and the GPU's host.
    public func down() throws {
        var sessions = Set<Int32>()
        if let text = try? String(contentsOfFile: pidFile, encoding: .utf8), let pid = Int32(text.trimmingCharacters(in: .whitespacesAndNewlines)) {
            if let sid = Self.session(of: pid) { sessions.insert(sid) }
        }
        for (pid, arguments) in Self.processes() where arguments.count >= 2 && arguments[0].hasSuffix("darlingserver") && arguments[1] == root {
            if let sid = Self.session(of: pid) { sessions.insert(sid) }
        }
        if !sessions.isEmpty {
            for (pid, _) in Self.processes() where pid != getpid() {
                if let sid = Self.session(of: pid), sessions.contains(sid) { kill(pid, SIGKILL) }
            }
        }
        if let text = try? String(contentsOfFile: state + "/mtlvk.pid", encoding: .utf8), let pid = Int32(text.trimmingCharacters(in: .whitespacesAndNewlines)) {
            kill(pid, SIGTERM)
        }
        for file in [pidFile, readyFile, state + "/mtlvk.pid"] { unlink(file) }
    }

    /// The root made ready for this boot (boot.sh's steps before the launch).
    func prepare() throws {
        if let disabledJobs { try DisabledJobs(json: disabledJobs).apply(to: root) }

        // the Mac's UUID is made from a machine ID: the system's, or the root's own when it has none (an unprivileged
        // user can't make /etc/machine-id; darlingserver reads <prefix>/.darling-machine-id after the system's)
        let machineID = root + "/.darling-machine-id"
        if !FileManager.default.fileExists(atPath: machineID) {
            let id = (0..<16).map { _ in String(format: "%02x", UInt8.random(in: 0...255)) }.joined()
            try FileOps.writeText(id + "\n", to: machineID, mode: 0o644)
        }

        // the readiness mark: the root's script of one's own at boot (dev.agent-sim.run) writes it once launchd runs jobs
        try FileOps.writeText("echo ready > /Volumes/SystemRoot\(readyFile)\n", to: root + "/private/var/db/agent-sim-run.sh", mode: 0o644)

        // the network as Linux has it, for configd (dev.agent-sim.network runs this at boot)
        if let network = Network.current() {
            try FileOps.writeText(network.configdScript(), to: root + "/private/var/db/agent-sim-network.sh", mode: 0o644)
        }

        // the selected Xcode, as `xcode-select -s` leaves it (Swift Testing finds Testing.framework through it)
        let select = root + "/private/var/select"
        if FileManager.default.fileExists(atPath: root + "/Applications/Xcode.app/Contents/Developer"),
           !FileManager.default.fileExists(atPath: select + "/developer_dir") {
            try FileOps.makeDirectories(select)
            if !FileManager.default.fileExists(atPath: select + "/sh") { try FileOps.makeSymlink("/bin/bash", at: select + "/sh") }
            try FileOps.makeSymlink("/Applications/Xcode.app/Contents/Developer", at: select + "/developer_dir")
        }

        // what the last boot left to be deleted (launchd moves /private/tmp and the like there; nothing deletes it here)
        let cleaner = root + "/private/var/dirs_cleaner"
        for name in (try? FileManager.default.contentsOfDirectory(atPath: cleaner)) ?? [] { try FileOps.remove(cleaner + "/" + name) }

        // no "disk not readable" alert (diskarbitrationd can't probe iokitd's IOMedia)
        try updatePlist(root + "/Library/Preferences/SystemConfiguration/com.apple.DiskArbitration.diskarbitrationd.plist") {
            $0["DADisableUnreadableNotification"] = true
        }

        // no XProtect scan at every start (some six minutes of a core each boot): disabled as `launchctl disable` records it
        if ProcessInfo.processInfo.environment["JUICEBOX_XPROTECT"] == nil {
            let launchd = root + "/private/var/db/com.apple.xpc.launchd"
            try FileOps.makeDirectories(launchd)
            var lists = [launchd + "/disabled.plist": ["com.apple.XProtect.daemon.scan", "com.apple.XProtect.daemon.scan.startup"]]
            for name in (try? FileManager.default.contentsOfDirectory(atPath: launchd)) ?? []
            where name.hasPrefix("disabled.") && name.hasSuffix(".plist") && name.dropFirst(9).first?.isNumber == true {
                lists[launchd + "/" + name] = ["com.apple.XProtect.agent.scan", "com.apple.XProtect.agent.scan.startup"]
            }
            for (path, labels) in lists {
                try updatePlist(path) { plist in for label in labels { plist[label] = true } }
            }
        }
    }

    private func updatePlist(_ path: String, _ change: (inout [String: Any]) -> Void) throws {
        var plist: [String: Any] = [:]
        if let data = FileManager.default.contents(atPath: path),
           let existing = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any] {
            plist = existing
        }
        let before = NSDictionary(dictionary: plist)
        change(&plist)
        guard !before.isEqual(to: plist) else { return }
        let data = try PropertyListSerialization.data(fromPropertyList: plist, format: .xml, options: 0)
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
    static func processes() -> [(Int32, [String])] {
        ((try? FileManager.default.contentsOfDirectory(atPath: "/proc")) ?? []).compactMap { name in
            guard let pid = Int32(name), let data = FileManager.default.contents(atPath: "/proc/\(name)/cmdline") else { return nil }
            return (pid, data.split(separator: 0).map { String(decoding: $0, as: UTF8.self) })
        }
    }

    /// A process's session id (/proc/<pid>/stat's sixth field, after the command's parenthesized name).
    static func session(of pid: Int32) -> Int32? {
        guard let text = try? String(contentsOfFile: "/proc/\(pid)/stat", encoding: .utf8),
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
        guard let routes = try? String(contentsOfFile: "/proc/net/route", encoding: .utf8) else { return nil }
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
