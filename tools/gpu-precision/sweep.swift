// gpu-precision sweep: a GPU's float functions on every mantissa of a binade (and checks of other binades), so that a
// Mac's can be compared with juicebox's bit for bit and modelled (or tabulated) exactly.
//
//   swiftc -O sweep.swift -o sweep && ./sweep <directory>
//
// Writes <directory>/<function>.<range>.bin: the outputs (float32) for the inputs `inputs(range)` names, in order. Metal
// source compiled as makeLibrary(source:) compiles it (fast math, as Metal's default). Only public API, on inputs we
// choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]

let functions: [(String, String)] = [
    ("rcp", "1.0f / x"), ("rsqrt", "rsqrt(x)"), ("sqrt", "sqrt(x)"), ("log2", "log2(x)"), ("exp2", "exp2(x)"),
    ("log", "log(x)"), ("exp", "exp(x)"), ("sin", "sin(x)"), ("cos", "cos(x)"), ("div3", "3.0f / x"), ("powhalf", "pow(x, 0.4545f)"),
]
var source = "#include <metal_stdlib>\nusing namespace metal;\n"
for (name, expr) in functions {
    source += "kernel void f_\(name)(device const float *in [[buffer(0)]], device float *o [[buffer(1)]], uint i [[thread_position_in_grid]]) { float x = in[i]; o[i] = \(expr); }\n"
}
let library = try! device.makeLibrary(source: source, options: nil)

/// The inputs of a range: every float of a binade [2^e, 2^(e+1)) ("b<e>"), or a span split evenly ("s<lo>_<hi>").
func inputs(_ range: String) -> [Float] {
    if range.hasPrefix("n") {
        let e = Int(range.dropFirst())!
        let base = 0x8000_0000 | (UInt32(e + 127) << 23)
        return (0..<(1 << 23)).map { Float(bitPattern: base | UInt32($0)) }
    }
    if range.hasPrefix("b") {
        let e = Int(range.dropFirst())!
        let base = UInt32(e + 127) << 23
        return (0..<(1 << 23)).map { Float(bitPattern: base | UInt32($0)) }
    }
    let parts = range.dropFirst().split(separator: "_").map { Float($0)! }
    let n = 1 << 22
    return (0..<n).map { parts[0] + (parts[1] - parts[0]) * Float($0) / Float(n) }
}

func run(_ name: String, _ xs: [Float]) -> Data {
    let pipeline = try! device.makeComputePipelineState(function: library.makeFunction(name: "f_" + name)!)
    let i = device.makeBuffer(bytes: xs, length: xs.count * 4, options: .storageModeShared)!
    let o = device.makeBuffer(length: xs.count * 4, options: .storageModeShared)!
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(pipeline)
    e.setBuffer(i, offset: 0, index: 0)
    e.setBuffer(o, offset: 0, index: 1)
    e.dispatchThreads(MTLSize(width: xs.count, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 256, height: 1, depth: 1))
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
    return Data(bytes: o.contents(), count: xs.count * 4)
}

// which ranges each function is swept on: a binade's every mantissa (and its neighbours, to see whether only the mantissa
// matters), or spans
var plan: [(String, [String])] = [
    ("rcp", ["b0", "b1", "b-3", "b20"]), ("rsqrt", ["b0", "b1", "b2", "b-7"]), ("sqrt", ["b0", "b1", "b2"]),
    ("log2", ["b0", "b1", "b-1", "b10"]), ("exp2", ["s0_1", "s-1_0", "s3_4", "s-20_20"]),
    ("log", ["b0", "b1"]), ("exp", ["s-4_4"]), ("sin", ["s-4_4"]), ("cos", ["s-4_4"]), ("div3", ["b0", "b1"]),
    ("powhalf", ["b0", "b-1"]),
]
// or the plan named on the command line: <function>:<range>,<range> ...
if CommandLine.arguments.count > 2 {
    plan = CommandLine.arguments.dropFirst(2).map { a in
        let p = a.split(separator: ":", maxSplits: 1)
        return (String(p[0]), p[1].split(separator: ",").map(String.init))
    }
}
for (name, ranges) in plan {
    for r in ranges {
        try! run(name, inputs(r)).write(to: URL(fileURLWithPath: "\(out)/\(name).\(r).bin"))
    }
}
print("device \(device.name): done")
