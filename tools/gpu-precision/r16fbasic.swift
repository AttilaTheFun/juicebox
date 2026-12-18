// gpu-precision r16fbasic: an R16Float texture (also RG16Float, R32Float) read, sampled nearest and sampled linear in
// a compute kernel, small and wide, to check what reaches a shader at all (juicebox returned zeros for R16Float).
//
//   swiftc -O r16fbasic.swift -o r16fbasic && ./r16fbasic
//
// Prints the first texels' results per case. Only Metal's public API.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let source = """
#include <metal_stdlib>
using namespace metal;
constexpr sampler sn(coord::normalized, filter::nearest, address::clamp_to_edge);
constexpr sampler sl(coord::normalized, filter::linear, address::clamp_to_edge);
kernel void k(texture2d<float> t [[texture(0)]], device float4 *o [[buffer(0)]], uint i [[thread_position_in_grid]]) {
    uint w = t.get_width();
    float2 uv = (float2(i % w, 0) + 0.5f) / float2(w, t.get_height());
    o[i * 3 + 0] = t.read(uint2(i % w, 0));
    o[i * 3 + 1] = t.sample(sn, uv);
    o[i * 3 + 2] = t.sample(sl, uv + float2(0.25f / w, 0));
}
"""
let library = try! device.makeLibrary(source: source, options: nil)
let p = try! device.makeComputePipelineState(function: library.makeFunction(name: "k")!)
for (name, fmt, bpp, w) in [("r16f", MTLPixelFormat.r16Float, 2, 4), ("r16f-wide", .r16Float, 2, 8192), ("rg16f", .rg16Float, 4, 4), ("r32f", .r32Float, 4, 4)] {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: w, height: 2, mipmapped: false)
    d.usage = [.shaderRead]
    let t = device.makeTexture(descriptor: d)!
    var bytes = [UInt8](repeating: 0, count: w * 2 * bpp)
    for i in 0..<(w * 2) {
        let v = Float(i % 7 + 1) / 8
        switch fmt {
        case .r16Float: let h = Float16(v).bitPattern; bytes[i * 2] = UInt8(h & 0xff); bytes[i * 2 + 1] = UInt8(h >> 8)
        case .rg16Float: let h = Float16(v).bitPattern, g = Float16(v / 2).bitPattern
            bytes[i * 4] = UInt8(h & 0xff); bytes[i * 4 + 1] = UInt8(h >> 8); bytes[i * 4 + 2] = UInt8(g & 0xff); bytes[i * 4 + 3] = UInt8(g >> 8)
        default: withUnsafeBytes(of: v.bitPattern) { for k in 0..<4 { bytes[i * 4 + k] = $0[k] } }
        }
    }
    t.replace(region: MTLRegionMake2D(0, 0, w, 2), mipmapLevel: 0, withBytes: bytes, bytesPerRow: w * bpp)
    let o = device.makeBuffer(length: 4 * 16 * 3, options: .storageModeShared)!
    let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(p); e.setTexture(t, index: 0); e.setBuffer(o, offset: 0, index: 0)
    e.dispatchThreads(MTLSize(width: 4, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 4, height: 1, depth: 1))
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    let f = o.contents().bindMemory(to: SIMD4<Float>.self, capacity: 12)
    print(name, "read", f[0], f[3], "nearest", f[1], f[4], "linear", f[2], f[5])
}
