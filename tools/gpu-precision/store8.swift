// gpu-precision store8: how a GPU writes a fragment's color into an 8-bit unorm attachment, for every half (and a
// sweep of floats): a 256 x 256 quad whose pixel i writes the value i of a table to every channel, into R8Unorm,
// RGBA8Unorm, BGRA8Unorm and RGBA16Float, from a half4 output (`half`), from a float4 output (`float`), and from a
// half4 output converted from a float (`narrow`: `return half4(f)`, the float table). The `narrow` case also with
// blending (one, zero: the result is the source) as `narrowblend`, and source over (source alpha, one minus source
// alpha, onto the cleared zero: f · f) as `narrowover`. Writes <directory>/<format>.<kind>.bin (the
// attachment's bytes) and <directory>/inputs.<half|float>.bin.
//
//   swiftc -O store8.swift -o store8 && ./store8 <directory>
//
// Half inputs: every bit pattern (65,536). Float inputs: 65,536 values spread over [-0.1, 1.1], denser near the
// midpoints between codes, (k + 0.5)/255 + (j - 128)/2^22. Only public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = URL(fileURLWithPath: CommandLine.arguments[1])
let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 p [[position]]; };
vertex V vs(uint i [[vertex_id]]) { float2 c = float2((i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0); return { float4(c, 0, 1) }; }
fragment half4 fs_half(V v [[stage_in]], const device half *t [[buffer(0)]]) {
    uint i = uint(v.p.y) * 256 + uint(v.p.x); return half4(t[i]);
}
fragment float4 fs_float(V v [[stage_in]], const device float *t [[buffer(0)]]) {
    uint i = uint(v.p.y) * 256 + uint(v.p.x); return float4(t[i]);
}
fragment half4 fs_narrow(V v [[stage_in]], const device float *t [[buffer(0)]]) {
    uint i = uint(v.p.y) * 256 + uint(v.p.x); return half4(t[i]);
}
"""
let library = try! device.makeLibrary(source: source, options: nil)
let halves = (0..<65536).map { UInt16($0) }
var floats = [Float]()
for k in 0..<256 { for j in 0..<256 { floats.append((Float(k) + 0.5) / 255 + Float(j - 128) / Float(1 << 22)) } }
try! halves.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("inputs.half.bin"))
try! floats.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("inputs.float.bin"))

let formats: [(String, MTLPixelFormat, Int)] = [("r8", .r8Unorm, 1), ("rgba8", .rgba8Unorm, 4), ("bgra8", .bgra8Unorm, 4), ("rgba16f", .rgba16Float, 8)]
let halfData = halves.withUnsafeBytes { Data($0) }, floatData = floats.withUnsafeBytes { Data($0) }
for (kind, data) in [("half", halfData), ("float", floatData), ("narrow", floatData), ("narrowblend", floatData), ("narrowover", floatData)] {
    let table = device.makeBuffer(bytes: [UInt8](data), length: data.count, options: .storageModeShared)!
    for (name, format, bpp) in formats {
        let p = MTLRenderPipelineDescriptor()
        p.vertexFunction = library.makeFunction(name: "vs")
        p.fragmentFunction = library.makeFunction(name: "fs_" + (kind.hasPrefix("narrow") ? "narrow" : kind))
        p.colorAttachments[0].pixelFormat = format
        if kind == "narrowblend" {
            p.colorAttachments[0].isBlendingEnabled = true
            p.colorAttachments[0].sourceRGBBlendFactor = .one
            p.colorAttachments[0].sourceAlphaBlendFactor = .one
            p.colorAttachments[0].destinationRGBBlendFactor = .zero
            p.colorAttachments[0].destinationAlphaBlendFactor = .zero
        }
        if kind == "narrowover" {
            p.colorAttachments[0].isBlendingEnabled = true
            p.colorAttachments[0].sourceRGBBlendFactor = .sourceAlpha
            p.colorAttachments[0].sourceAlphaBlendFactor = .sourceAlpha
            p.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
            p.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
        }
        let pipeline = try! device.makeRenderPipelineState(descriptor: p)
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: 256, height: 256, mipmapped: false)
        td.usage = .renderTarget
        td.storageMode = .shared
        let t = device.makeTexture(descriptor: td)!
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = t
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].storeAction = .store
        let cb = queue.makeCommandBuffer()!
        let e = cb.makeRenderCommandEncoder(descriptor: rp)!
        e.setRenderPipelineState(pipeline)
        e.setFragmentBuffer(table, offset: 0, index: 0)
        e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        e.endEncoding()
        cb.commit()
        cb.waitUntilCompleted()
        var bytes = [UInt8](repeating: 0, count: 256 * 256 * bpp)
        t.getBytes(&bytes, bytesPerRow: 256 * bpp, from: MTLRegionMake2D(0, 0, 256, 256), mipmapLevel: 0)
        try! Data(bytes).write(to: out.appendingPathComponent("\(name).\(kind).bin"))
    }
}
print("device \(device.name): done")
