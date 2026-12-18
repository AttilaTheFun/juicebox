// gpu-precision sample8: linear sampling of 8-bit unorm textures (R8Unorm, BGRA8Unorm, RGBA8Unorm) and of RG32Float,
// read as float and as half, at the same coordinates as exact.swift's, so a Mac's filter can be modelled exactly.
//
//   swiftc -O sample8.swift -o sample8 && ./sample8 <directory>
//
// Writes <directory>/sample8.<format>.<float|half>.bin (RGBA32Float or RGBA16Float pixels, W x H). Only Metal's
// public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 128, H = 128, N = W * H

let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; };
vertex V full_screen(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V v; v.position = float4(p * 2 - 1, 0, 1); return v;
}
fragment float4 sample_at(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],
                          device const float2 *uv [[buffer(0)]]) {
    uint2 p = uint2(v.position.xy);
    return t.sample(s, uv[p.y * \(W) + p.x]);
}
fragment half4 sample_at_half(V v [[stage_in]], texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]],
                              device const float2 *uv [[buffer(0)]]) {
    uint2 p = uint2(v.position.xy);
    return t.sample(s, uv[p.y * \(W) + p.x]);
}
"""
let library = try! device.makeLibrary(source: source, options: nil)

/// A deterministic value in [0, 1] for index i and stream k (integers only), as exact.swift's.
func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}

let coords = (0..<N).flatMap { i -> [Float] in [unit(i, 5) * 1.2 - 0.1, unit(i, 6) * 1.2 - 0.1] }
let coordBuffer = device.makeBuffer(bytes: coords, length: coords.count * 4, options: .storageModeShared)!
let sd = MTLSamplerDescriptor()
sd.minFilter = .linear
sd.magFilter = .linear
sd.sAddressMode = .clampToEdge
sd.tAddressMode = .clampToEdge
let sampler = device.makeSamplerState(descriptor: sd)!

func texture(_ format: MTLPixelFormat, usage: MTLTextureUsage) -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: W, height: H, mipmapped: false)
    d.usage = usage
    d.storageMode = .shared
    return device.makeTexture(descriptor: d)!
}

// the inputs: bytes (unit stream 1, times 255, truncated) or floats (unit stream 1)
let bytes = (0..<N * 4).map { UInt8(truncatingIfNeeded: Int(unit($0, 1) * 255)) }
let floats = (0..<N * 4).map { unit($0, 1) }
let inputs: [(String, MTLPixelFormat, Data, Int)] = [
    ("r8", .r8Unorm, Data(bytes[0..<N]), 1),
    ("bgra8", .bgra8Unorm, Data(bytes), 4),
    ("rgba8", .rgba8Unorm, Data(bytes), 4),
    ("rg32f", .rg32Float, floats[0..<N * 2].withUnsafeBytes { Data($0) }, 8),
]
for (name, format, data, bpp) in inputs {
    let t = texture(format, usage: [.shaderRead])
    data.withUnsafeBytes { t.replace(region: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: W * bpp) }
    for (fragment, target, tbpp, kind) in [("sample_at", MTLPixelFormat.rgba32Float, 16, "float"), ("sample_at_half", .rgba16Float, 8, "half")] {
        let rt = texture(target, usage: [.renderTarget, .shaderRead])
        let p = MTLRenderPipelineDescriptor()
        p.vertexFunction = library.makeFunction(name: "full_screen")
        p.fragmentFunction = library.makeFunction(name: fragment)
        p.colorAttachments[0].pixelFormat = target
        let state = try! device.makeRenderPipelineState(descriptor: p)
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = rt
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].storeAction = .store
        let cb = queue.makeCommandBuffer()!
        let e = cb.makeRenderCommandEncoder(descriptor: rp)!
        e.setRenderPipelineState(state)
        e.setFragmentTexture(t, index: 0)
        e.setFragmentSamplerState(sampler, index: 0)
        e.setFragmentBuffer(coordBuffer, offset: 0, index: 0)
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        e.endEncoding()
        cb.commit()
        cb.waitUntilCompleted()
        var result = Data(count: W * H * tbpp)
        result.withUnsafeMutableBytes { rt.getBytes($0.baseAddress!, bytesPerRow: W * tbpp, from: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0) }
        try! result.write(to: URL(fileURLWithPath: "\(out)/sample8.\(name).\(kind).bin"))
    }
}
print("device \(device.name): done")
