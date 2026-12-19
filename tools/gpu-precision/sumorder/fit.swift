// sumorder fit: for each sum of a spec file, the evaluation orders over its signed terms that give the measured results
// exactly (every addition rounded to half): every full binary tree over the terms. Spec lines: `kernel lane: term ...`,
// a term `[-][2*]v<k>` (input k of the item, negated, doubled); `#` starts a comment. The measured files are
// <dir>/<prefix>in.bin (N items of 9 halves) and <dir>/<prefix><kernel>.bin (N half2).
//
//   swiftc -O fit.swift -o fit && ./fit <dir> <spec> [prefix]
//
// (sumorder/run.swift writes in.bin and <kernel>.bin; reassoc.swift writes reassoc.in.bin and reassoc.<kernel>.bin:
// prefix "reassoc.", spec reassoc.spec.) Prints the matching orders, or the closest three with their miss counts.
import Foundation

let args = CommandLine.arguments
guard args.count >= 3 else { print("usage: fit <dir> <spec> [prefix]"); exit(2) }
let dir = URL(fileURLWithPath: args[1]), prefix = args.count > 3 ? args[3] : ""
let N = 16384
func halves(_ name: String) -> [Double] {
    let d = try! Data(contentsOf: dir.appendingPathComponent(prefix + name))
    return d.withUnsafeBytes { Array($0.bindMemory(to: Float16.self)).map(Double.init) }
}
let inputs = halves("in.bin")
func h(_ x: Double) -> Double { Double(Float16(x)) }

indirect enum Tree { case leaf(Int); case add(Tree, Tree) }
func trees(_ n: Int) -> [Tree] {
    var ts: [Tree] = [.leaf(0)]
    for k in 1..<n { ts = ts.flatMap { insert($0, k) } }
    return ts
}
func insert(_ t: Tree, _ k: Int) -> [Tree] {
    var out: [Tree] = [.add(t, .leaf(k))]
    if case let .add(a, b) = t {
        out += insert(a, k).map { .add($0, b) } + insert(b, k).map { .add(a, $0) }
    }
    return out
}
func ev(_ t: Tree, _ v: [Double]) -> Double {
    switch t {
    case let .leaf(k): return v[k]
    case let .add(a, b): return h(ev(a, v) + ev(b, v))
    }
}
func show(_ t: Tree, _ names: [String]) -> String {
    switch t {
    case let .leaf(k): return names[k]
    case let .add(a, b): return "(\(show(a, names)) + \(show(b, names)))"
    }
}
struct Term { var input: Int; var negated: Bool; var doubled: Bool }
func term(_ s: String) -> Term {
    var t = Substring(s)
    let negated = t.hasPrefix("-"); if negated { t = t.dropFirst() }
    let doubled = t.hasPrefix("2*"); if doubled { t = t.dropFirst(2) }
    guard t.hasPrefix("v"), let k = Int(t.dropFirst()) else { fatalError("term \(s)") }
    return Term(input: k, negated: negated, doubled: doubled)
}
func same(_ a: Double, _ b: Double) -> Bool { a == b || (a.isNaN && b.isNaN) }

let spec = try! String(contentsOf: URL(fileURLWithPath: args[2]), encoding: .utf8)
for raw in spec.split(separator: "\n") {
    let line = raw.split(separator: "#", maxSplits: 1, omittingEmptySubsequences: false)[0].trimmingCharacters(in: .whitespaces)
    if line.isEmpty { continue }
    let parts = line.split(separator: ":", maxSplits: 1)
    let head = parts[0].split(separator: " "), kernel = String(head[0]), lane = Int(head[1])!
    let names = parts[1].split(separator: " ").map(String.init), terms = names.map(term)
    guard FileManager.default.fileExists(atPath: dir.appendingPathComponent(prefix + kernel + ".bin").path) else { continue }
    let measured = halves(kernel + ".bin")
    let got = (0..<N).map { measured[$0 * 2 + lane] }
    let values: [[Double]] = (0..<N).map { i in
        terms.map { t in
            var x = inputs[i * 9 + t.input]
            if t.doubled { x = h(2 * x) }
            return t.negated ? -x : x
        }
    }
    var scored: [(Int, String)] = []
    for t in trees(names.count) {
        var miss = 0
        for i in 0..<N where !same(ev(t, values[i]), got[i]) {
            miss += 1
            if miss > 200 { break }
        }
        scored.append((miss, show(t, names)))
    }
    scored.sort { $0.0 < $1.0 }
    let exact = scored.filter { $0.0 == 0 }.map(\.1)
    let pad = kernel.padding(toLength: 14, withPad: " ", startingAt: 0)
    print("\(pad) \(lane) | " + (exact.isEmpty
        ? "closest: " + scored.prefix(3).map { "\($0.1) (\($0.0))" }.joined(separator: " | ")
        : "= " + exact.joined(separator: " | ")))
}
