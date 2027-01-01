// part: one part of a CI job, with its name and the time it began said at once, and a limit of its own. A part that goes over
// it ends by name, with what was running then, before the job's own limit ends everything without a word.
//   swiftc -O tools/ci/part.swift -o "$RUNNER_TEMP/part/part"
//   part <name> <limit in seconds> <command> [arguments]        (in a workflow: `shell: part boots 600 bash -e {0}`)
// PARTS_UNTIL (seconds since 1970), if it's set, is when the whole job's parts must be over: the earlier of the two holds.
// The exit status is the command's, 128 and its number for a signal, 124 for a limit.
import Foundation
import Glibc

func say(_ line: String) { print(line); fflush(stdout) }
func clock() -> String {
    var now = time(nil), parts = tm()
    gmtime_r(&now, &parts)
    return String(format: "%02d:%02d:%02dZ", parts.tm_hour, parts.tm_min, parts.tm_sec)
}
func seconds() -> Double {
    var t = timespec()
    clock_gettime(CLOCK_MONOTONIC, &t)
    return Double(t.tv_sec) + Double(t.tv_nsec) / 1e9
}

let arguments = CommandLine.arguments
guard arguments.count > 3, let own = Double(arguments[2]), own > 0 else {
    say("usage: part <name> <limit in seconds> <command> [arguments]")
    exit(2)
}
let name = arguments[1], began = seconds()
var limit = own, whose = "its limit"
if let text = ProcessInfo.processInfo.environment["PARTS_UNTIL"], let until = Double(text) {
    let left = max(1, (until - Date().timeIntervalSince1970).rounded())
    if left < limit { limit = left; whose = "what was left of the job's time" }
}
say("== part \(name), began \(clock()), may take \(Int(limit)) s\(whose == "its limit" ? "" : " (\(whose))")")

/// The processes of a group, with how long each has run
func processes(of group: pid_t) -> [String] {
    let ticks = Double(sysconf(Int32(_SC_CLK_TCK)))
    let up = (try? String(contentsOfFile: "/proc/uptime", encoding: .utf8)).flatMap { Double($0.split(separator: " ")[0]) } ?? 0
    let ids = ((try? FileManager.default.contentsOfDirectory(atPath: "/proc")) ?? []).compactMap { Int32($0) }.sorted()
    return ids.compactMap { id in
        guard let stat = FileManager.default.contents(atPath: "/proc/\(id)/stat").map({ String(decoding: $0, as: UTF8.self) }),
              let end = stat.lastIndex(of: ")") else { return nil }
        let fields = stat[stat.index(after: end)...].split(separator: " ")     // (from the state on: proc(5)'s field 3)
        guard fields.count > 19, Int32(fields[2]) == group, let start = Double(fields[19]) else { return nil }
        let words = FileManager.default.contents(atPath: "/proc/\(id)/cmdline") ?? Data()
        let command = String(decoding: words, as: UTF8.self).replacingOccurrences(of: "\0", with: " ").replacingOccurrences(of: "\n", with: " ")
        return "   \(id) \(fields[0]) for \(Int(up - start / ticks)) s: \(command.prefix(200))"
    }
}

// (the signals are waited for, not handled: blocked here, and none of them for the command)
var waited = sigset_t(), none = sigset_t()
sigemptyset(&waited)
sigemptyset(&none)
for s in [SIGCHLD, SIGINT, SIGTERM, SIGHUP] { sigaddset(&waited, s) }
sigprocmask(SIG_BLOCK, &waited, nil)
var attributes = posix_spawnattr_t()
posix_spawnattr_init(&attributes)
posix_spawnattr_setflags(&attributes, Int16(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK))
posix_spawnattr_setpgroup(&attributes, 0)
posix_spawnattr_setsigmask(&attributes, &none)
var words: [UnsafeMutablePointer<CChar>?] = arguments[3...].map { strdup($0) } + [nil]
var child: pid_t = 0
let failed = posix_spawnp(&child, words[0]!, nil, &attributes, &words, environ)
guard failed == 0 else {
    say("== part \(name): \(arguments[3]): \(String(cString: strerror(failed)))")
    exit(127)
}

var end = began + limit, over = false, killed = false
while true {
    var status: Int32 = 0
    if waitpid(child, &status, WNOHANG) == child {
        let code = status & 0x7f == 0 ? (status >> 8) & 0xff : 128 + (status & 0x7f)
        // (what the command left behind in its group goes with it, as a step's leftovers would)
        if over { kill(-child, SIGKILL) }
        say("== part \(name), over \(clock()) after \(Int(seconds() - began)) s: \(over ? "ended, as it went over \(whose)" : "status \(code)")")
        exit(over ? 124 : code)
    }
    let left = end - seconds()
    if left <= 0 {
        if over {
            kill(-child, SIGKILL)
            killed = true
        } else {
            over = true
            say("::error::part \(name) went over \(whose), \(Int(limit)) s; what was running \(clock()):")
            for line in processes(of: child) { say(line) }
            kill(-child, SIGTERM)
        }
        end = seconds() + (killed ? 5 : 15)
        continue
    }
    var wait = timespec(tv_sec: Int(left), tv_nsec: Int((left - left.rounded(.down)) * 1e9))
    let signal = sigtimedwait(&waited, nil, &wait)
    if signal == SIGINT || signal == SIGTERM || signal == SIGHUP { kill(-child, signal) }
}
