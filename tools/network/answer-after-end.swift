// An NWListener's connection answers once its peer has ended its side: 3 MB, then its own end, and it is cancelled when
// that is taken. All of it must arrive, however slowly the peer reads. (juicebox: S11.)
//   swiftc -swift-version 5 answer-after-end.swift && ./answer-after-end [connections, default 200] [the reader's pause, µs]
import Foundation
import Network

let rounds = CommandLine.arguments.count > 1 ? Int(CommandLine.arguments[1])! : 200
let pause = CommandLine.arguments.count > 2 ? useconds_t(CommandLine.arguments[2])! : 0
let answer = Data((0..<3_000_000).map { UInt8(truncatingIfNeeded: ($0 &* 2_654_435_761) >> 13) })
let queue = DispatchQueue(label: "server")
let listener = try! NWListener(using: .tcp, on: .any)
func drain(_ c: NWConnection) {
    c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { _, _, complete, error in
        if complete || error != nil { c.cancel() } else { drain(c) }
    }
}
func ask(_ c: NWConnection) {
    c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { _, _, complete, error in
        if error != nil { c.cancel(); return }
        if !complete { ask(c); return }
        c.send(content: answer, completion: .contentProcessed { _ in })
        c.send(content: nil, contentContext: .finalMessage, isComplete: true, completion: .contentProcessed { _ in drain(c) })
    }
}
listener.newConnectionHandler = { c in c.start(queue: queue); ask(c) }
let up = DispatchSemaphore(value: 0)
listener.stateUpdateHandler = { if case .ready = $0 { up.signal() } }
listener.start(queue: queue)
up.wait()

var address = sockaddr_in()
address.sin_family = sa_family_t(AF_INET)
address.sin_addr.s_addr = inet_addr("127.0.0.1")
address.sin_port = listener.port!.rawValue.bigEndian
var whole = 0, buffer = [UInt8](repeating: 0, count: 65536)
for round in 0..<rounds {
    let s = socket(AF_INET, SOCK_STREAM, 0)
    _ = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(s, $0, 16) } }
    write(s, "question", 8)
    shutdown(s, SHUT_WR)
    var got = Data(), failure: Int32 = 0
    while true {
        let n = read(s, &buffer, buffer.count)
        if n <= 0 { failure = n < 0 ? errno : 0; break }
        got.append(contentsOf: buffer[0..<n])
        if pause > 0 { usleep(pause) }
    }
    if got == answer { whole += 1 } else { print("\(round): \(got.count) of \(answer.count) bytes, errno \(failure)") }
    close(s)
}
print("\(whole) of \(rounds) whole")
exit(whole == rounds ? 0 : 1)
