// sumorder interp: runs a sumorder kernel's AIR (textual, from air-opt -S) on the CPU over in.bin, each half operation
// rounded to half in the order the IR has it, and counts the items whose result differs from the measured
// <kernel>.bin: what that IR's order predicts, against what a GPU did. Covers what the probe kernels compile to: loads
// and stores through the kernel's buffers, half, float and integer arithmetic (scalars and 2-vectors), compares,
// selects, casts, vector inserts and extracts, air.convert and air.all, branches and phis. $INTERP_N: fewer items, for a quick search.
//
//   swiftc -O interp.swift -o interp && ./interp <measured dir> <file.ll> [kernel ...]
import Foundation

let args = CommandLine.arguments
guard args.count >= 3 else { print("usage: interp <measured dir> <file.ll> [kernel ...]"); exit(2) }
let dir = URL(fileURLWithPath: args[1])
let wanted = Set(args.dropFirst(3))
let N = Int(ProcessInfo.processInfo.environment["INTERP_N"] ?? "") ?? 16384
func halves(_ name: String) -> [Double] {
    let d = try! Data(contentsOf: dir.appendingPathComponent(name))
    return d.withUnsafeBytes { Array($0.bindMemory(to: Float16.self)).map(Double.init) }
}
let inputs = halves("in.bin")
func h(_ x: Double) -> Double { Double(Float16(x)) }

enum Value {
    case num(Double)  // half or integer
    case bool(Bool)
    case vec([Double])
    case ptr(String, Int)  // a kernel buffer ("v", "o", "flags") and an element offset
    var num: Double {
        switch self {
        case let .num(x): return x
        case let .bool(b): return b ? 1 : 0
        default: fatalError("not a number: \(self)")
        }
    }
    var int: Int { Int(num) }
    var truth: Bool { if case let .bool(b) = self { return b }; return num != 0 }
}
struct Failure: Error { var message: String }
func lanes(_ v: Value) -> [Double] {
    switch v { case let .vec(x): return x; case let .bool(b): return [b ? 1 : 0, b ? 1 : 0]; default: return [v.num, v.num] }
}
// operands separated by commas, a vector constant (<...>) kept whole
func splitOperands(_ s: String) -> [String] {
    var out: [String] = [], cur = "", depth = 0
    for ch in s {
        if ch == "<" { depth += 1 } else if ch == ">" { depth -= 1 }
        if ch == "," && depth == 0 { out.append(cur.trimmingCharacters(in: .whitespaces)); cur = "" } else { cur.append(ch) }
    }
    out.append(cur.trimmingCharacters(in: .whitespaces))
    return out
}

func re(_ p: String) -> NSRegularExpression { try! NSRegularExpression(pattern: p) }
func match(_ r: NSRegularExpression, _ s: String) -> [String]? {
    let ns = s as NSString
    guard let m = r.firstMatch(in: s, range: NSRange(location: 0, length: ns.length)) else { return nil }
    return (0..<m.numberOfRanges).map { m.range(at: $0).location == NSNotFound ? "" : ns.substring(with: m.range(at: $0)) }
}
func all(_ r: NSRegularExpression, _ s: String) -> [[String]] {
    let ns = s as NSString
    return r.matches(in: s, range: NSRange(location: 0, length: ns.length)).map { m in
        (0..<m.numberOfRanges).map { m.range(at: $0).location == NSNotFound ? "" : ns.substring(with: m.range(at: $0)) }
    }
}
let flagWords = "(?: (?:fast|nnan|ninf|nsz|arcp|contract|afn|reassoc|nuw|nsw|exact|inbounds|disjoint|samesign|nneg))*"
let rLabel = re(#"^([\w.]+):"#), rAssign = re(#"^(%[\w.]+) = (\w+)(.*)$"#), rFlags = re("^" + flagWords)
let rBrCond = re(#"br i1 ([^,]+), label %([\w.]+), label %([\w.]+)"#), rBr = re(#"br label %([\w.]+)"#)
let rStore = re(#"store (<2 x half>|half) (.+?), [^%]*(%[\w.]+)"#), rSelect = re(#"i1 ([^,]+), \w+ ([^,]+), \w+ (.+)$"#)
let rPhi = re(#"\[ ([^,]+), %([\w.]+) \]"#), rLoad = re(#"^[^,]+, [^%]*(%[\w.]+)"#), rGep = re(#"^(<2 x half>|\w+), [^%]*(%[\w.]+)(.*)$"#)
let rIcmpVec = re(#"^(\w+) <2 x \w+> ([^,]+|<[^>]*>), (.+)$"#), rCastVec = re(#"^<2 x \w+> (\S+) to"#)
let rIcmp = re(#"^(\w+) \w+ ([^,]+), (.+)$"#), rCast = re(#"^\w+ ([^ ]+) to"#)
let rFcmp = re(#"^(\w+) (<2 x float>|<2 x half>|float|half) ([^,]+), (.+)$"#)
let rExtract = re(#"^<2 x (\w+)> ([^,]+|<[^>]*>), i\d+ (\S+)$"#)
let rCall = re(#"@([\w.]+)\((.*)\)"#)
let rInsert = re(#"^<2 x \w+> (<[^>]*>|[^,]+), \w+ ([^,]+), i\d+ (\d+)"#), rDefine = re(#"(?m)^define [^@]*@(\w+)\("#)

func constant(_ tok: String) -> Value {
    if tok == "true" || tok == "false" { return .bool(tok == "true") }
    if tok.hasPrefix("0xH") { return .num(Double(Float16(bitPattern: UInt16(tok.dropFirst(3), radix: 16)!))) }
    if ["poison", "undef", "zeroinitializer"].contains(tok) { return .num(0) }
    if tok.hasPrefix("<") {
        return .vec(tok.trimmingCharacters(in: CharacterSet(charactersIn: "<>")).split(separator: ",").map { constant(String($0.split(separator: " ").last!)).num })
    }
    return .num(Double(tok)!)
}

struct Function {
    var blocks: [String: [String]] = [:], order: [String] = []
    var params: [String] = []
}
func parse(_ name: String, _ params: String, _ body: String) -> Function {
    var f = Function()
    f.params = params.split(separator: ",").map { p in String(p.split(separator: " ").last { $0.hasPrefix("%") }!) }
    var cur = "entry"
    for raw in body.split(separator: "\n") {
        let line = raw.split(separator: ";", maxSplits: 1, omittingEmptySubsequences: false)[0].trimmingCharacters(in: .whitespaces)
        if line.isEmpty { continue }
        if let m = match(rLabel, line) { cur = m[1]; f.order.append(cur); f.blocks[cur] = []; continue }
        if f.blocks[cur] == nil { f.blocks[cur] = []; f.order.append(cur) }
        f.blocks[cur]!.append(line)
    }
    return f
}

func run(_ f: Function, item: Int) throws -> [Double] {
    var env: [String: Value] = [f.params[0]: .ptr("v", 0), f.params[1]: .ptr("o", 0), f.params[2]: .ptr("flags", 0), f.params[3]: .num(Double(item))]
    func val(_ tok: String) throws -> Value {
        let t = tok.trimmingCharacters(in: .whitespaces)
        if t.hasPrefix("%") { guard let v = env[t] else { throw Failure(message: "undefined \(t)") }; return v }
        return constant(t)
    }
    var out: [Double] = [0, 0]
    var bb = f.order[0], prev = ""
    for _ in 0..<10000 {
        var next: String?
        for ins in f.blocks[bb]! {
            if ins.hasPrefix("ret") { return out }
            if ins.hasPrefix("br ") {
                if let m = match(rBrCond, ins) { next = try val(m[1]).truth ? m[2] : m[3] } else { next = match(rBr, ins)![1] }
                break
            }
            if ins.hasPrefix("store") {
                let m = match(rStore, ins)!
                if case let .ptr(buffer, _) = try val(m[3]), buffer == "o" {
                    switch try val(m[2]) { case let .vec(v): out = v; case let x: out = [x.num, 0] }
                }
                continue
            }
            guard let m = match(rAssign, ins) else { continue }
            let name = m[1], op = m[2]
            var rest = m[3].trimmingCharacters(in: .whitespaces)
            if let fl = match(rFlags, " " + rest) { rest = String((" " + rest).dropFirst(fl[0].count)).trimmingCharacters(in: .whitespaces) }
            switch op {
            case "fadd", "fsub", "fmul", "fdiv":
                let isFloat = rest.contains("float"), isVector = rest.hasPrefix("<")
                let body = rest.replacingOccurrences(of: #"^(<2 x (half|float)>|half|float) "#, with: "", options: .regularExpression)
                let operands = try splitOperands(body).map { try val($0) }
                func f(_ a: Double, _ b: Double) -> Double {
                    let r = op == "fadd" ? a + b : op == "fsub" ? a - b : op == "fmul" ? a * b : a / b
                    return isFloat ? Double(Float(r)) : h(r)
                }
                if isVector {
                    let a = lanes(operands[0]), b = lanes(operands[1])
                    env[name] = .vec(zip(a, b).map(f))
                } else {
                    env[name] = .num(f(operands[0].num, operands[1].num))
                }
            case "fcmp":
                let c = match(rFcmp, rest)!
                let a = lanes(try val(c[3])), b = lanes(try val(c[4]))
                let r = zip(a, b).map { x, y -> Double in
                    let t: Bool
                    switch c[1] {
                    case "oge", "uge": t = x >= y
                    case "ole", "ule": t = x <= y
                    case "ogt", "ugt": t = x > y
                    case "olt", "ult": t = x < y
                    case "oeq", "ueq": t = x == y
                    default: t = x != y
                    }
                    return t ? 1 : 0
                }
                env[name] = c[2].hasPrefix("<") ? .vec(r) : .bool(r[0] == 1)
            case "extractelement":
                let e = match(rExtract, rest)!
                let v = lanes(try val(e[2]))[try val(e[3]).int]
                env[name] = e[1].contains("i1") ? .bool(v != 0) : .num(v)
            case "call":
                let c = match(rCall, rest)!
                let a = try val(String(c[2].split(separator: " ").last!))
                switch c[1] {
                case let f where f.hasPrefix("air.all"): env[name] = .bool(lanes(a).allSatisfy { $0 != 0 })
                case let f where f.hasPrefix("air.any"): env[name] = .bool(lanes(a).contains { $0 != 0 })
                case let f where f.hasPrefix("air.convert"): env[name] = .num(c[1].contains(".f.f32") ? Double(Float(a.num)) : a.num)
                default: throw Failure(message: "call \(c[1])")
                }
            case "fneg":
                env[name] = .num(-(try val(String(rest.split(separator: " ").last!)).num))
            case "select":
                let s = match(rSelect, rest)!
                env[name] = try val(s[1]).truth ? val(s[2]) : val(s[3])
            case "phi":
                for p in all(rPhi, rest) where p[2] == prev { env[name] = try val(p[1]) }
            case "load":
                guard case let .ptr(buffer, offset) = try val(match(rLoad, rest)![1]) else { throw Failure(message: "load: \(ins)") }
                env[name] = buffer == "flags" ? .num(15) : .num(inputs[offset])
            case "getelementptr":
                let g = match(rGep, rest)!
                guard case let .ptr(buffer, offset) = try val(g[2]) else { throw Failure(message: "gep: \(ins)") }
                let off = try g[3].split(separator: ",").filter { !$0.trimmingCharacters(in: .whitespaces).isEmpty }.map { try val(String($0.split(separator: " ").last!)).int }.reduce(0, +)
                env[name] = .ptr(buffer, offset + off * (g[1] == "<2 x half>" ? 2 : 1))
            case "and" where rest.hasPrefix("<2 x i1>"), "or" where rest.hasPrefix("<2 x i1>"):
                let operands = try splitOperands(String(rest.dropFirst("<2 x i1> ".count))).map { try val($0) }
                env[name] = .vec(zip(lanes(operands[0]), lanes(operands[1])).map { op == "and" ? ($0 != 0 && $1 != 0 ? 1 : 0) : ($0 != 0 || $1 != 0 ? 1 : 0) })
            case "add", "sub", "mul", "and", "or", "xor", "shl", "lshr":
                let isBool = rest.hasPrefix("i1 ")
                let ops = try rest.replacingOccurrences(of: #"^i\d+ "#, with: "", options: .regularExpression).split(separator: ",").map { try val(String($0)).int }
                let a = ops[0], b = ops[1]
                let r: Int = op == "add" ? a + b : op == "sub" ? a - b : op == "mul" ? a * b : op == "and" ? a & b : op == "or" ? a | b : op == "xor" ? a ^ b : op == "shl" ? a << b : a >> b
                env[name] = isBool ? .bool(r & 1 == 1) : .num(Double(r))
            case "icmp" where rest.contains("<2 x"):
                let c = match(rIcmpVec, rest)!
                let a = lanes(try val(c[2])), b = lanes(try val(c[3]))
                env[name] = .vec(zip(a, b).map { x, y in (c[1] == "ne" ? x != y : c[1] == "eq" ? x == y : c[1].hasSuffix("gt") ? x > y : c[1].hasSuffix("lt") ? x < y : c[1].hasSuffix("ge") ? x >= y : x <= y) ? 1 : 0 })
            case "icmp":
                let c = match(rIcmp, rest)!
                let a = try val(c[2]).int, b = try val(c[3]).int
                let r: Bool
                switch c[1] {
                case "ne": r = a != b
                case "eq": r = a == b
                case "ugt", "sgt": r = a > b
                case "ult", "slt": r = a < b
                case "uge", "sge": r = a >= b
                default: r = a <= b
                }
                env[name] = .bool(r)
            case "zext" where rest.hasPrefix("<2 x"), "sext" where rest.hasPrefix("<2 x"), "trunc" where rest.hasPrefix("<2 x"):
                let v = lanes(try val(match(rCastVec, rest)![1]))
                env[name] = .vec(rest.hasSuffix("x i1>") ? v.map { Double(Int($0) & 1) } : v)
            case "zext", "sext", "trunc":
                let v = try val(match(rCast, rest)![1])
                env[name] = rest.hasSuffix("to i1") ? .bool(v.int & 1 == 1) : .num(Double(v.int))
            case "insertelement":
                let e = match(rInsert, rest)!
                var base: [Double] = [0, 0]
                if case let .vec(b) = try val(e[1]) { base = b }
                base[Int(e[3])!] = try val(e[2]).num
                env[name] = .vec(base)
            default:
                throw Failure(message: "op \(op): \(ins.prefix(80))")
            }
        }
        guard let n = next else { return out }
        prev = bb; bb = n
    }
    throw Failure(message: "no return")
}

let source = try! String(contentsOf: URL(fileURLWithPath: args[2]), encoding: .utf8)
let text = source as NSString
for m in all(rDefine, source) {
    let name = m[1]
    if !wanted.isEmpty && !wanted.contains(name) { continue }
    guard FileManager.default.fileExists(atPath: dir.appendingPathComponent(name + ".bin").path) else { continue }
    // the parameters (balanced parentheses) and the body
    let start = text.range(of: "@\(name)(").location + name.count + 2
    var i = start, depth = 1
    while depth > 0 { let c = text.character(at: i); depth += c == 40 ? 1 : c == 41 ? -1 : 0; i += 1 }
    let params = text.substring(with: NSRange(location: start, length: i - 1 - start))
    let open = text.range(of: "{\n", range: NSRange(location: i, length: text.length - i)).location + 2
    let close = text.range(of: "\n}", range: NSRange(location: open, length: text.length - open)).location
    let f = parse(name, params, text.substring(with: NSRange(location: open, length: close - open)))
    let measured = halves(name + ".bin")
    var bad = 0, failure: String?
    for item in 0..<N {
        do {
            let r = try run(f, item: item)
            if r[0].bitPattern != measured[item * 2].bitPattern || r[1].bitPattern != measured[item * 2 + 1].bitPattern {
                if !(r[0] == measured[item * 2] && r[1] == measured[item * 2 + 1]) { bad += 1 }
            }
        } catch let e as Failure { failure = e.message; break } catch { failure = "\(error)"; break }
    }
    print(name.padding(toLength: 14, withPad: " ", startingAt: 0) + " " + (failure.map { "cannot interpret: \($0)" } ?? "\(bad) of \(N) items differ"))
}
