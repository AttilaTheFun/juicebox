// gpu-precision reassoc: in which order a GPU adds fast-math half sums. Each kernel computes one sum of a known shape
// over N inputs we choose (halves of many magnitudes, so that each order rounds differently) and writes it as half;
// sumorder/fit.swift (with reassoc.spec, prefix "reassoc.") then finds the evaluation orders that give exactly those results.
//
//   swiftc -O reassoc.swift -o reassoc && ./reassoc <directory> [metallib]
//
// Writes <directory>/reassoc.in.bin (N x 9 halves) and reassoc.<kernel>.bin (N x 2 halves). With a metallib (made by
// `xcrun metal -c` + `metallib` from reassoc.metal, which it also writes), the kernels come from it, so their AIR can be
// read; otherwise from source. Metal's default compile options: fast math on. Only Metal's public API.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = URL(fileURLWithPath: CommandLine.arguments[1])
let N = 16384
// inputs: v[0..8] per item. Kernels name them; "2x" terms are written as 2 * v so the shapes match a Sobel's.
let source = """
#include <metal_stdlib>
using namespace metal;
#define IN const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]], uint i [[thread_position_in_grid]]
#define V(k) v[i * 9 + k]
// the distance seed's two Sobel sums, as in its AIR: shared corner terms, sides doubled, all behind bounds selects
kernel void sobel(IN) {
    bool x0 = flags & 1, x1 = flags & 2, y0 = flags & 4, y1 = flags & 8;
    half TL = (x0 && y0) ? V(0) : 0.0h, BL = (x0 && y1) ? V(1) : 0.0h, TR = (x1 && y0) ? V(2) : 0.0h, BR = (x1 && y1) ? V(3) : 0.0h;
    half R2 = x1 ? V(4) * 2.0h : 0.0h, L2 = x0 ? V(5) * 2.0h : 0.0h, D2 = y1 ? V(6) * 2.0h : 0.0h, U2 = y0 ? V(7) * 2.0h : 0.0h;
    half gx = ((R2 + TR) + BR) - (BL + (L2 + TL));
    half gy = ((D2 + BL) + BR) - (TR + (U2 + TL));
    o[i] = half2(gx, gy);
}
// the same sums from six independent inputs, one at a time
kernel void sub_of_sums(IN) { o[i] = half2(((V(0) + V(1)) + V(2)) - (V(5) + (V(3) + V(4))), 0.0h); }
kernel void left_chain(IN) { o[i] = half2((((V(0) + V(1)) + V(2)) + V(3)) + V(4), 0.0h); }
kernel void right_chain(IN) { o[i] = half2(V(0) + (V(1) + (V(2) + (V(3) + V(4)))), 0.0h); }
kernel void pairs(IN) { o[i] = half2((V(0) + V(1)) + (V(2) + V(3)), 0.0h); }
kernel void a_minus_sum(IN) { o[i] = half2(V(0) - (V(1) + V(2)), 0.0h); }
kernel void sum_minus_a(IN) { o[i] = half2((V(0) + V(1)) - V(2), 0.0h); }
kernel void sum_minus_sum(IN) { o[i] = half2((V(0) + V(1)) - (V(2) + V(3)), 0.0h); }
kernel void three(IN) { o[i] = half2((V(0) + V(1)) + V(2), V(0) + (V(1) + V(2))); }
"""
try! source.write(to: out.appendingPathComponent("reassoc.metal"), atomically: true, encoding: .utf8)
let library: MTLLibrary = CommandLine.arguments.count > 2
    ? try! device.makeLibrary(URL: URL(fileURLWithPath: CommandLine.arguments[2]))
    : try! device.makeLibrary(source: source, options: nil)

// halves of many magnitudes and both signs (about a third of them zero or a small integer), the same on every machine
var state: UInt64 = 0x9E3779B97F4A7C15
func next() -> UInt64 { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state }
var inputs = [Float16]()
for _ in 0..<(N * 9) {
    let r = next()
    switch r % 6 {
    case 0: inputs.append(Float16(Int(r >> 8) % 5))
    default:
        let m = Float(1 + Double((r >> 8) & 0x3FF) / 1024), e = Int((r >> 20) % 12) - 8
        inputs.append(Float16((r >> 40) & 1 == 1 ? -m * powf(2, Float(e)) : m * powf(2, Float(e))))
    }
}
try! inputs.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("reassoc.in.bin"))
let vin = device.makeBuffer(bytes: inputs, length: inputs.count * 2, options: .storageModeShared)!
for name in ["sobel", "sub_of_sums", "left_chain", "right_chain", "pairs", "a_minus_sum", "sum_minus_a", "sum_minus_sum", "three"] {
    let pipeline = try! device.makeComputePipelineState(function: library.makeFunction(name: name)!)
    for flags: UInt32 in name == "sobel" ? [15] : [0] {
        let o = device.makeBuffer(length: N * 4, options: .storageModeShared)!
        var f = flags
        let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
        e.setComputePipelineState(pipeline)
        e.setBuffer(vin, offset: 0, index: 0)
        e.setBuffer(o, offset: 0, index: 1)
        e.setBytes(&f, length: 4, index: 2)
        e.dispatchThreads(MTLSizeMake(N, 1, 1), threadsPerThreadgroup: MTLSizeMake(64, 1, 1))
        e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        try! Data(bytes: o.contents(), count: N * 4).write(to: out.appendingPathComponent("reassoc.\(name).bin"))
    }
}
print("device \(device.name): done")
