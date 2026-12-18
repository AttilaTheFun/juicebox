// gpu-precision fuse: which multiply-adds a GPU's compiler fuses, one statement per kernel (no other statement to share
// with), half and float, on bit-exact inputs.
//
//   swiftc -O fuse.swift -o fuse && ./fuse <directory>
//
// Writes <directory>/<kernel>.bin: each kernel's outputs (N of half4 or float4). Only Metal's public API, on inputs we
// choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let N = 16384

let forms: [(String, String)] = [
    ("mad", "a * b + c"), ("amad", "c + a * b"), ("msub", "a * b - c"), ("submad", "c - a * b"),
    ("sumdiff", "(b - a) * c + a"), ("summad", "(a + b) * c + a"), ("mad_ba", "b * a + c"),
    ("negmad", "-(a * b) + c"), ("twomul", "a * b + c * a"), ("madmad", "a * b + c * b + a"),
]
var source = "#include <metal_stdlib>\nusing namespace metal;\n"
for (t, t4) in [("h", "half4"), ("f", "float4")] {
    for (name, expr) in forms {
        source += """
        kernel void \(t)_\(name)(device const \(t4) *A [[buffer(0)]], device const \(t4) *B [[buffer(1)]], device const \(t4) *C [[buffer(2)]],
                                device \(t4) *O [[buffer(3)]], uint i [[thread_position_in_grid]]) { \(t4) a = A[i], b = B[i], c = C[i]; O[i] = \(expr); }

        """
    }
    // the product used twice: stored, and added
    source += """
    kernel void \(t)_shared(device const \(t4) *A [[buffer(0)]], device const \(t4) *B [[buffer(1)]], device const \(t4) *C [[buffer(2)]],
                            device \(t4) *O [[buffer(3)]], uint i [[thread_position_in_grid]]) { \(t4) a = A[i], b = B[i], c = C[i]; \(t4) p = a * b; O[i] = p + c; O[i + \(N)] = p; }

    """
}
let library = try! device.makeLibrary(source: source, options: nil)

func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}

let fa = (0..<N * 4).map { unit($0, 1) }, fb = (0..<N * 4).map { unit($0, 2) * 3 - 1 }, fc = (0..<N * 4).map { unit($0, 3) }
func buffer<T>(_ v: [T]) -> MTLBuffer { device.makeBuffer(bytes: v, length: v.count * MemoryLayout<T>.stride, options: .storageModeShared)! }
let inputs: [String: [MTLBuffer]] = [
    "f": [buffer(fa), buffer(fb), buffer(fc)],
    "h": [buffer(fa.map { Float16($0).bitPattern }), buffer(fb.map { Float16($0).bitPattern }), buffer(fc.map { Float16($0).bitPattern })],
]
for t in ["h", "f"] {
    for name in forms.map(\.0) + ["shared"] {
        let size = (t == "h" ? 8 : 16) * N * 2
        let o = device.makeBuffer(length: size, options: .storageModeShared)!
        let p = try! device.makeComputePipelineState(function: library.makeFunction(name: "\(t)_\(name)")!)
        let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
        e.setComputePipelineState(p)
        for (k, b) in inputs[t]!.enumerated() { e.setBuffer(b, offset: 0, index: k) }
        e.setBuffer(o, offset: 0, index: 3)
        e.dispatchThreads(MTLSize(width: N, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
        e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        try! Data(bytes: o.contents(), count: size / 2).write(to: URL(fileURLWithPath: "\(out)/\(t)_\(name).bin"))
    }
}
print("device \(device.name): done")
