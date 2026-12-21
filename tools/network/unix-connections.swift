// Network.framework's connections to a Unix socket must not fail while their peer is there (applehost's NECP clients,
// docs/burndown.md S17). A BSD Unix-socket server (accept, echo, keep the connection); K NWConnections to it at once,
// each held open past .ready for `hold` seconds while it sends and receives a little, every state counted; with `tcp`,
// TCP connections made, used and cancelled one after another beside them for the whole hold, as a server has (each
// is a client of NECP's: before applehost kept more than 64, the 65th's add failed and Unix connections then failed
// with "Network is down"). Then one connection whose peer closes: its receive must end complete, with no error.
// A Mac: 0 failed, and the peer's end read as complete. Exit status 0 when so.
//   swiftc -O unix-connections.swift -o unix-connections && ./unix-connections [connections] [hold seconds] [tcp]
import Foundation
import Network

setvbuf(stdout, nil, _IOLBF, 0)
let count = CommandLine.arguments.count > 1 ? Int(CommandLine.arguments[1])! : 40
let hold = CommandLine.arguments.count > 2 ? Double(CommandLine.arguments[2])! : 5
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

let queue = DispatchQueue(label: "unixnw")
let lock = NSLock()
var failed = 0, readyCount = 0, states: [String: Int] = [:], cancelling = false
func note(_ s: String) { lock.lock(); states[s, default: 0] += 1; lock.unlock() }

var connections: [NWConnection] = []
for i in 0..<count {
    let c = NWConnection(to: .unix(path: path), using: .tcp)
    c.stateUpdateHandler = { state in
        switch state {
        case .ready: lock.lock(); readyCount += 1; lock.unlock(); note("ready")
        case .failed(let e): lock.lock(); failed += 1; lock.unlock(); note("failed: \(e)"); print("connection \(i) failed: \(e)")
        case .waiting(let e): note("waiting: \(e)"); print("connection \(i) waiting: \(e)")
        case .cancelled: note("cancelled")
        default: break
        }
    }
    c.start(queue: queue)
    // a little traffic while held: one message a second, its echo read back
    func ping(_ n: Int) {
        guard Double(n) < hold else { return }
        c.send(content: Data("ping \(i) \(n)".utf8), completion: .contentProcessed { _ in })
        c.receive(minimumIncompleteLength: 1, maximumLength: 256) { _, _, complete, error in
            if (complete || error != nil) && !cancelling { note("receive ended early: complete \(complete) error \(String(describing: error))"); print("connection \(i) receive ended early: complete \(complete) error \(String(describing: error))") }
        }
        queue.asyncAfter(deadline: .now() + 1) { ping(n + 1) }
    }
    queue.asyncAfter(deadline: .now() + 0.2) { ping(0) }
    connections.append(c)
}
// TCP churn beside them, as a Nimbus server has: an NWListener on loopback, and TCP connections made, used and cancelled
// one after another for the whole hold (each goes through NECP: a client, its result, a flow)
let churn = CommandLine.arguments.count > 3 && CommandLine.arguments[3] == "tcp"
var tcpMade = 0, tcpFailed = 0
if churn {
    let tcpListener = try! NWListener(using: .tcp, on: .any)
    tcpListener.newConnectionHandler = { c in
        c.start(queue: queue)
        c.receive(minimumIncompleteLength: 1, maximumLength: 64) { data, _, _, _ in c.send(content: data, isComplete: true, completion: .contentProcessed { _ in c.cancel() }) }
    }
    let up = DispatchSemaphore(value: 0)
    tcpListener.stateUpdateHandler = { if case .ready = $0 { up.signal() } }
    tcpListener.start(queue: queue)
    up.wait()
    let port = tcpListener.port!
    let end = Date().addingTimeInterval(hold)
    func churnOne() {
        guard Date() < end else { return }
        let t = NWConnection(host: "127.0.0.1", port: port, using: .tcp)
        t.stateUpdateHandler = { state in
            switch state {
            case .ready:
                lock.lock(); tcpMade += 1; lock.unlock()
                t.send(content: Data("hi".utf8), completion: .contentProcessed { _ in })
                t.receive(minimumIncompleteLength: 1, maximumLength: 64) { _, _, _, _ in t.cancel(); queue.async { churnOne() } }
            case .failed(let e): lock.lock(); tcpFailed += 1; lock.unlock(); note("tcp failed: \(e)"); t.cancel(); queue.async { churnOne() }
            default: break
            }
        }
        t.start(queue: queue)
    }
    for _ in 0..<4 { churnOne() }
}
Thread.sleep(forTimeInterval: hold + 2)
lock.lock(); let f = failed, r = readyCount; lock.unlock()
print("held \(count) connections \(hold) s past ready: \(r) ready, \(f) failed\(churn ? "; beside them \(tcpMade) TCP connections made, \(tcpFailed) failed" : "")")
for (s, n) in states.sorted(by: { $0.value > $1.value }) { print("  \(n) × \(s)") }
lock.lock(); cancelling = true; lock.unlock()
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
