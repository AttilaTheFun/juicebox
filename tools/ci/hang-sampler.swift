// hang-sampler: while a CI step's macOS commands run (juicebox-ci's queue), snapshot what the macOS side waits on when
// one has run longer than --after seconds (a hang: juicebox#179), once per command, before the step's timeout ends it.
// A snapshot is every process of the boot (mldr: Apple's programs; darlingserver; swift's tools): each thread's syscall
// and its arguments (/proc/<pid>/task/<tid>/syscall: the fd or futex it waits on), wchan and kernel stack; its open
// fds and their targets; each epoll fd's watched list (fdinfo's tfd lines); and the Unix sockets' states (ss -xpa).
// Snapshots go to --out (one file per command); the step prints them afterwards.
//   swiftc -O tools/ci/hang-sampler.swift -o /tmp/hang-sampler
//   /tmp/hang-sampler --after 300 --out "$RUNNER_TEMP/hang" &      (runs until killed)
import Foundation

var after = 300.0
var out = "/tmp/hang-samples"
var queue = "/var/tmp/juicebox-ci"
var arguments = CommandLine.arguments.dropFirst()
while let a = arguments.popFirst() {
    switch a {
    case "--after": after = Double(arguments.popFirst() ?? "") ?? after
    case "--out": out = arguments.popFirst() ?? out
    case "--queue": queue = arguments.popFirst() ?? queue
    default: FileHandle.standardError.write("hang-sampler: unknown argument \(a)\n".data(using: .utf8)!); exit(2)
    }
}
setvbuf(stdout, nil, _IOLBF, 0)
let fm = FileManager.default
try? fm.createDirectory(atPath: out, withIntermediateDirectories: true)

func read(_ path: String) -> String? { try? String(contentsOfFile: path, encoding: .utf8) }
func firstLines(_ s: String?, _ n: Int) -> [String] { (s ?? "").split(separator: "\n").prefix(n).map(String.init) }

/// The processes a snapshot covers: Apple's (mldr runs them), darlingserver, and swift's own tools
func processes() -> [(pid: Int, comm: String)] {
    let ids = ((try? fm.contentsOfDirectory(atPath: "/proc")) ?? []).compactMap(Int.init).sorted()
    return ids.compactMap { pid in
        guard let comm = read("/proc/\(pid)/comm")?.trimmingCharacters(in: .whitespacesAndNewlines) else { return nil }
        return (comm == "mldr" || comm == "darlingserver" || comm.hasPrefix("swift")) ? (pid, comm) : nil
    }
}

func snapshot(command: String, age: Int) -> String {
    var s = "command: \(command) (running \(age) s)\n"
    for (pid, comm) in processes() {
        let cmdline = (read("/proc/\(pid)/cmdline") ?? "").replacingOccurrences(of: "\0", with: " ")
        s += "=== pid \(pid) [\(comm)] \(cmdline.prefix(200))\n"
        let tasks = ((try? fm.contentsOfDirectory(atPath: "/proc/\(pid)/task")) ?? []).compactMap(Int.init).sorted()
        for tid in tasks {
            let t = "/proc/\(pid)/task/\(tid)"
            let name = read("\(t)/comm")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? "?"
            let wchan = read("\(t)/wchan") ?? "?"
            let call = read("\(t)/syscall")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? "?"
            s += "  tid \(tid) [\(name)] wchan=\(wchan) syscall=\(call)\n"
            for line in firstLines(read("\(t)/stack"), 6) { s += "      \(line)\n" }
        }
        let fds = ((try? fm.contentsOfDirectory(atPath: "/proc/\(pid)/fd")) ?? []).compactMap(Int.init).sorted()
        for fd in fds {
            let target = (try? fm.destinationOfSymbolicLink(atPath: "/proc/\(pid)/fd/\(fd)")) ?? "?"
            s += "  fd \(fd) -> \(target)\n"
            if target == "anon_inode:[eventpoll]" {
                for line in (read("/proc/\(pid)/fdinfo/\(fd)") ?? "").split(separator: "\n") where line.hasPrefix("tfd") {
                    s += "      \(line)\n"
                }
            }
        }
    }
    let ss = Process()
    ss.executableURL = URL(fileURLWithPath: "/usr/bin/env")
    ss.arguments = ["ss", "-xpa"]
    let pipe = Pipe()
    ss.standardOutput = pipe
    ss.standardError = pipe
    if (try? ss.run()) != nil {
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        ss.waitUntilExit()
        s += "=== ss -xpa\n" + firstLines(String(decoding: data, as: UTF8.self), 400).joined(separator: "\n") + "\n"
    }
    return s
}

var sampled = Set<String>()
while true {
    let names = (try? fm.contentsOfDirectory(atPath: queue)) ?? []
    for name in names where name.hasSuffix(".cmd") {
        let id = String(name.dropLast(4))
        if sampled.contains(id) || fm.fileExists(atPath: "\(queue)/\(id).rc") { continue }
        guard let started = (try? fm.attributesOfItem(atPath: "\(queue)/\(name)"))?[.modificationDate] as? Date else { continue }
        let age = Date().timeIntervalSince(started)
        if age < after { continue }
        sampled.insert(id)
        let command = firstLines(read("\(queue)/\(name)"), 100).last ?? "?"
        let file = "\(out)/sample-\(id).txt"
        _ = fm.createFile(atPath: file, contents: snapshot(command: command, age: Int(age)).data(using: .utf8))
        print("hang-sampler: \(command) has run \(Int(age)) s: snapshot in \(file)")
    }
    Thread.sleep(forTimeInterval: 10)
}
