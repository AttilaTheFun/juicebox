// Network.framework's connections to a Unix socket must not fail while their peer is there (applehost's NECP clients,
// docs/burndown.md S17). A BSD Unix-socket server (accept, echo, keep the connection); K NWConnections to it at once,
// held open past .ready and pinging once a second, every state counted. Beside them, optionally, TCP connections made,
// used and cancelled one after another, as a server has: each is a client of NECP's. Before applehost kept more than
// 64 clients, the 65th's add failed and the Unix connections then failed with "Network is down". Then one connection
// whose peer closes: its receive must end complete, with no error. A Mac: 0 failed, and the peer's end complete.
// Exit status 0 when so.
//   swiftc -O unix-connections.swift -o unix-connections
//   ./unix-connections [connections] [hold seconds]                 the Unix connections alone
//   ./unix-connections [connections] [hold seconds] tcp             with TCP churn for the hold
//   ./unix-connections [connections] [hold seconds] tcp:30000       with TCP churn until 30,000 have been made (past
//                                                                   applehost's 8,192 clients at once, if they're never
//                                                                   let go), the Unix connections held all that time
//   ... leak                                                        (last) each TCP connection's handler keeps it:
//                                                                   never freed, so Network.framework never removes its
//                                                                   client (what an earlier version of this test did)
import Foundation
import Network

setvbuf(stdout, nil, _IOLBF, 0)
let arguments = CommandLine.arguments
let count = arguments.count > 1 ? Int(arguments[1])! : 40
let hold = arguments.count > 2 ? Double(arguments[2])! : 5
let churnArgument = arguments.count > 3 ? arguments[3] : ""
let churn = churnArgument.hasPrefix("tcp")
let churnTarget = churnArgument.hasPrefix("tcp:") ? Int(churnArgument.dropFirst(4))! : 0
let leak = arguments.contains("leak")
let path = NSTemporaryDirectory() + "unix-connections-\(getpid()).sock"
unlink(path)

// the server: BSD calls, a thread per connection that echoes; "close" closes that connection
let listener = socket(AF_UNIX, SOCK_STREAM, 0)
var address = sockaddr_un(); address.sun_family = sa_family_t(AF_UNIX)
_ = withUnsafeMutableBytes(of: &address.sun_path) { buf in path.withCString { strncpy(buf.baseAddress!.assumingMemoryBound(to: CChar.self), $0, buf.count - 1) } }
let bound = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(listener, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) } }
guard bound == 0, listen(listener, 128) == 0 else { print("server: \(String(cString: strerror(errno)))"); exit(2) }
Thread.detachNewThread {
    while true {
        let c = accept(listener, nil, nil); if c < 0 { return }
        Thread.detachNewThread {
            var buf = [UInt8](repeating: 0, count: 256)
            while true {
                let n = read(c, &buf, buf.count); if n <= 0 { break }
                if String(decoding: buf[0..<n], as: UTF8.self).hasPrefix("close") { break }
                _ = write(c, buf, n)
            }
            close(c)
        }
    }
}

let queue = DispatchQueue(label: "unix-connections")
let lock = NSLock()
var failed = 0, readyCount = 0, states: [String: Int] = [:], stop = false, cancelling = false
var tcpMade = 0, tcpFailed = 0
func note(_ s: String) { lock.lock(); states[s, default: 0] += 1; lock.unlock() }
func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }

// the Unix connections: held, a message a second and its echo, until the hold (and any churn) is over
var connections: [NWConnection] = []
for i in 0..<count {
    let c = NWConnection(to: .unix(path: path), using: .tcp)
    c.stateUpdateHandler = { state in
        switch state {
        case .ready: locked { readyCount += 1 }; note("ready")
        case .failed(let e): locked { failed += 1 }; note("failed: \(e)"); print("connection \(i) failed: \(e)")
        case .waiting(let e): note("waiting: \(e)"); print("connection \(i) waiting: \(e)")
        default: break
        }
    }
    c.start(queue: queue)
    func ping(_ n: Int) {
        guard !locked({ stop }) else { return }
        c.send(content: Data("ping \(i) \(n)".utf8), completion: .contentProcessed { _ in })
        c.receive(minimumIncompleteLength: 1, maximumLength: 256) { _, _, complete, error in
            if (complete || error != nil) && !locked({ cancelling }) {
                note("receive ended early: complete \(complete) error \(String(describing: error))")
                print("connection \(i) receive ended early: complete \(complete) error \(String(describing: error))")
            }
        }
        queue.asyncAfter(deadline: .now() + 1) { ping(n + 1) }
    }
    queue.asyncAfter(deadline: .now() + 0.2) { ping(0) }
    connections.append(c)
}

// TCP churn beside them, four at a time: an NWListener on loopback, and connections made, used and cancelled one after
// another, for the hold or until `churnTarget` have been made. Each is let go once cancelled (its handler cleared), so
// Network.framework can remove its NECP client, unless `leak`.
let churnDone = DispatchSemaphore(value: 0)
var kept: [NWConnection] = [] // (with `leak`: every TCP connection, never let go)
if churn {
    let tcpListener = try! NWListener(using: .tcp, on: .any)
    tcpListener.newConnectionHandler = { c in
        c.start(queue: queue)
        c.receive(minimumIncompleteLength: 1, maximumLength: 64) { data, _, _, _ in
            c.send(content: data, isComplete: true, completion: .contentProcessed { _ in c.cancel() })
        }
    }
    let up = DispatchSemaphore(value: 0)
    tcpListener.stateUpdateHandler = { if case .ready = $0 { up.signal() } }
    tcpListener.start(queue: queue)
    up.wait()
    let port = tcpListener.port!
    let end = Date().addingTimeInterval(hold)
    var running = 4
    func churnOne() {
        let more = churnTarget > 0 ? locked({ tcpMade }) < churnTarget : Date() < end
        guard more else {
            if locked({ running -= 1; return running }) == 0 { churnDone.signal() }
            return
        }
        let t = NWConnection(host: "127.0.0.1", port: port, using: .tcp)
        t.stateUpdateHandler = { [weak t] state in
            switch state {
            case .ready:
                locked { tcpMade += 1 }
                t?.send(content: Data("hi".utf8), completion: .contentProcessed { _ in })
                t?.receive(minimumIncompleteLength: 1, maximumLength: 64) { _, _, _, _ in t?.cancel(); queue.async { churnOne() } }
            case .failed(let e): locked { tcpFailed += 1 }; note("tcp failed: \(e)"); t?.cancel(); queue.async { churnOne() }
            case .cancelled: if !leak { t?.stateUpdateHandler = nil }
            default: break
            }
        }
        if leak { kept.append(t) }
        t.start(queue: queue)
    }
    for _ in 0..<4 { churnOne() }
} else {
    churnDone.signal()
}

let started = Date()
_ = churnDone.wait(timeout: .now() + (churnTarget > 0 ? 3600 : hold + 1))
if churnTarget == 0 { Thread.sleep(forTimeInterval: max(0, hold - Date().timeIntervalSince(started))) }
Thread.sleep(forTimeInterval: 2)
locked { stop = true }
let f = locked { failed }, r = locked { readyCount }
print("held \(count) Unix connections \(Int(Date().timeIntervalSince(started))) s past ready: \(r) ready, \(f) failed" +
      (churn ? "; beside them \(locked { tcpMade }) TCP connections made\(leak ? " (never let go)" : ""), \(locked { tcpFailed }) failed" : ""))
for (s, n) in locked({ states }).sorted(by: { $0.value > $1.value }) { print("  \(n) × \(s)") }
locked { cancelling = true }
for c in connections { c.cancel() }

// the peer's end: the server closes; the receive ends with isComplete and no error
let done = DispatchSemaphore(value: 0)
let last = NWConnection(to: .unix(path: path), using: .tcp)
var verdict = "no end in 5 s"
last.stateUpdateHandler = { state in
    if case .ready = state {
        last.send(content: Data("close".utf8), completion: .contentProcessed { _ in })
        last.receive(minimumIncompleteLength: 1, maximumLength: 256) { data, _, complete, error in
            verdict = "data \(data?.count ?? 0) bytes, complete \(complete), error \(String(describing: error))"
            done.signal()
        }
    }
}
last.start(queue: queue)
_ = done.wait(timeout: .now() + 5)
print("peer closed: \(verdict)")
last.cancel()
unlink(path)
exit(f == 0 && verdict.contains("complete true, error nil") ? 0 : 1)
