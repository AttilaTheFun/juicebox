// gpu-precision sampmul: a 16-bit float texture sample multiplied by a half at once (is the sample rounded first?), a 16 x 16 grid of weights in each
// 2 x 2 block of texels, so that a Mac's half filter can be modelled exactly.
//
//   swiftc -O sampmul.swift -o sampmul && ./sampmul <directory>
//
// The texture is W x 2, W = 2K: block j is texels 2j and 2j+1 of both rows. Sample (j, u, v), u, v in 0..<16, is at
// x = (2j + 0.5 + 16u/256) / W, y = (0.5 + 16v/256) / 2 (exact). Writes <directory>/half2d.{float,half}.bin (float4 or
// half4 per sample, j-major, then v, then u) and sampmul.texels.bin (the texture's halves, row-major). Only Metal's
// public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let K = 4096, W = 2 * K, S = K * 256

let source = """
#include <metal_stdlib>
using namespace metal;
kernel void f(texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]], device const float2 *x [[buffer(0)]],
              device half4 *o [[buffer(1)]], uint i [[thread_position_in_grid]]) { o[i] = t.sample(s, x[i]); }
kernel void h(texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]], device const float2 *x [[buffer(0)]],
              device half4 *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    half4 v = t.sample(s, x[i]);
    half g = half(float(i % 977) * 0.0037f - 1.7f);
    o[i] = half4(v.x * g, v.y * g, v.x * -g, v.w * half(0.3333h));
}
"""
let library = try! device.makeLibrary(source: source, options: nil)

func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}
// texels: channels r, g in [0, 1]; b in [0, 1/16) (small values); a in [-2, 2]
let texels: [UInt16] = (0..<W * 2 * 4).map { i in
    let u = unit(i, 7)
    switch i % 4 {
    case 2: return Float16(u / 16).bitPattern
    case 3: return Float16(u * 4 - 2).bitPattern
    default: return Float16(u).bitPattern
    }
}
let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba16Float, width: W, height: 2, mipmapped: false)
td.usage = [.shaderRead]
td.storageMode = .shared
let tex = device.makeTexture(descriptor: td)!
texels.withUnsafeBytes { tex.replace(region: MTLRegionMake2D(0, 0, W, 2), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: W * 8) }
let xs: [Float] = (0..<S).flatMap { i -> [Float] in
    let j = i / 256, v = (i % 256) / 16, u = i % 16
    return [(Float(2 * j) + 0.5 + Float(16 * u) / 256) / Float(W), (0.5 + Float(16 * v) / 256) / 2]
}
let xb = device.makeBuffer(bytes: xs, length: S * 8, options: .storageModeShared)!
let sd = MTLSamplerDescriptor()
sd.minFilter = .linear
sd.magFilter = .linear
sd.sAddressMode = .clampToEdge
sd.tAddressMode = .clampToEdge
let sampler = device.makeSamplerState(descriptor: sd)!
for (name, size) in [("f", 8), ("h", 8)] {
    let o = device.makeBuffer(length: S * size, options: .storageModeShared)!
    let p = try! device.makeComputePipelineState(function: library.makeFunction(name: name)!)
    let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(p)
    e.setTexture(tex, index: 0)
    e.setSamplerState(sampler, index: 0)
    e.setBuffer(xb, offset: 0, index: 0)
    e.setBuffer(o, offset: 0, index: 1)
    e.dispatchThreads(MTLSize(width: S, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    try! Data(bytes: o.contents(), count: S * size).write(to: URL(fileURLWithPath: "\(out)/sampmul.\(name).bin"))
}
try! texels.withUnsafeBytes { Data($0) }.write(to: URL(fileURLWithPath: "\(out)/sampmul.texels.bin"))
print("device \(device.name): done")
