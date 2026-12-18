// gpu-precision nearest: which texel nearest sampling picks for coordinates swept finely across texel boundaries,
// in pixel and in normalized coordinates (clamp to edge), so a Mac's coordinate quantization can be modelled.
//
//   swiftc -O nearest.swift -o nearest && ./nearest <directory>
//
// The texture is 256 x 1 R32Float, texel k holding k. Sample i is at x = 10 + (i - 32768) * 2^-22 texels (and the
// same around 100.5, 200 and 37.25 for the other quarters of the run), y at the row's centre. Writes
// <directory>/nearest.{pixel,normalized}.bin (float per sample: the texel's value) and nearest.x.bin (the x used).
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 256, S = 4 * 65536
let source = """
#include <metal_stdlib>
using namespace metal;
constexpr sampler pn(coord::pixel, filter::nearest, address::clamp_to_edge);
constexpr sampler nn(coord::normalized, filter::nearest, address::clamp_to_edge);
kernel void pixel(texture2d<float> t [[texture(0)]], device const float *x [[buffer(0)]], device float *o [[buffer(1)]],
                  uint i [[thread_position_in_grid]]) { o[i] = t.sample(pn, float2(x[i], 0.5f)).x; }
kernel void normalized(texture2d<float> t [[texture(0)]], device const float *x [[buffer(0)]], device float *o [[buffer(1)]],
                       uint i [[thread_position_in_grid]]) { o[i] = t.sample(nn, float2(x[i] / \(W).0f, 0.5f)).x; }
"""
let library = try! device.makeLibrary(source: source, options: nil)
let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .r32Float, width: W, height: 1, mipmapped: false)
d.usage = [.shaderRead]
let t = device.makeTexture(descriptor: d)!
let vals = (0..<W).map { Float($0) }
vals.withUnsafeBytes { t.replace(region: MTLRegionMake2D(0, 0, W, 1), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: W * 4) }
let centres: [Float] = [10, 100.5, 200, 37.25]
let xs: [Float] = (0..<S).map { i in centres[i / 65536] + Float(i % 65536 - 32768) * Float(1.0 / 4194304.0) }
let xb = device.makeBuffer(bytes: xs, length: S * 4, options: .storageModeShared)!
try! xs.withUnsafeBytes { Data($0) }.write(to: URL(fileURLWithPath: "\(out)/nearest.x.bin"))
for name in ["pixel", "normalized"] {
    let o = device.makeBuffer(length: S * 4, options: .storageModeShared)!
    let p = try! device.makeComputePipelineState(function: library.makeFunction(name: name)!)
    let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(p); e.setTexture(t, index: 0); e.setBuffer(xb, offset: 0, index: 0); e.setBuffer(o, offset: 0, index: 1)
    e.dispatchThreads(MTLSize(width: S, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    try! Data(bytes: o.contents(), count: S * 4).write(to: URL(fileURLWithPath: "\(out)/nearest.\(name).bin"))
}
print("device \(device.name): done")
