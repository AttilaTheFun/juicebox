// Many Network.framework connections in one process, one after another: an NWListener answers each, and an
// NWConnection asks it. Every one must be answered whole, and freed. (juicebox: S11. The kernel's side kept a client
// for every connection and gave none back, so a process's 64th and all after it were reset.)
//   swiftc -swift-version 5 many-connections.swift && ./many-connections [connections, default 1000]
import Foundation
import Network

let rounds = CommandLine.arguments.count > 1 ? Int(CommandLine.arguments[1])! : 1000
let queue = DispatchQueue(label: "both sides")
final class Weak { weak var it: NWConnection?; init(_ it: NWConnection) { self.it = it } }
nonisolated(unsafe) var all: [Weak] = [], whole = 0, failures: [String] = []

func drain(_ c: NWConnection) {
    c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { _, _, complete, error in
        if complete || error != nil { c.cancel() } else { drain(c) }
    }
}

let listener = try! NWListener(using: .tcp, on: .any)
let up = DispatchSemaphore(value: 0), done = DispatchSemaphore(value: 0)
listener.newConnectionHandler = { c in
    all.append(Weak(c))
    c.start(queue: queue)
    c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { data, _, _, _ in
        c.send(content: (data ?? Data()) + Data(" answered".utf8), completion: .contentProcessed { _ in })
        c.send(content: nil, contentContext: .finalMessage, isComplete: true, completion: .contentProcessed { _ in drain(c) })
    }
}
listener.stateUpdateHandler = { if case .ready = $0 { up.signal() } }
listener.start(queue: queue)
up.wait()

func ask(_ round: Int) {
    let c = NWConnection(host: "127.0.0.1", port: listener.port!, using: .tcp)
    all.append(Weak(c))
    var got = Data()
    func finish(_ error: NWError?) {
        if got == Data("\(round) answered".utf8), error == nil { whole += 1 } else { failures.append("\(round): \(got.count) bytes, \(error.map(String.init(describing:)) ?? "no error")") }
        c.stateUpdateHandler = nil
        c.cancel()
        done.signal()
    }
    func receive() {
        c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { data, _, complete, error in
            got += data ?? Data()
            if complete || error != nil { finish(error) } else { receive() }
        }
    }
    c.start(queue: queue)
    c.send(content: Data("\(round)".utf8), completion: .contentProcessed { _ in })
    receive()
}
var late = 0
let begun = Date()
for round in 0..<rounds {
    queue.async { ask(round) }
    if done.wait(timeout: .now() + 5) == .timedOut { late += 1; if late == 3 { break } }
}
let seconds = Date().timeIntervalSince(begun)
sleep(1)
queue.sync {
    print("\(whole) of \(rounds) answered whole, \(late) not in 5 s; \(all.filter { $0.it != nil }.count) of \(all.count) connections still there; \(String(format: "%.1f", seconds)) s")
    for failure in failures.prefix(5) { print("  \(failure)") }
}
exit(whole == rounds ? 0 : 1)
