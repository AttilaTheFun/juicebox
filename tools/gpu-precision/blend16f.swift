// gpu-precision blend16f: how a GPU blends a float fragment output into an RGBA16Float attachment (exact.swift measured
// half outputs only). The target starts as table D (halves, uploaded); one full-target draw writes source table S
// (floats with arbitrary low bits, alpha from table A) blended by premultiplied source over (one, one minus source
// alpha), straight source over (source alpha, one minus source alpha) and addition (one, one). Writes
// <directory>/blend16f.<kind>.bin (the attachment) and blend16f.d.bin, blend16f.s.bin (RGBA: D as halves, S as floats).
//
//   swiftc -O blend16f.swift -o blend16f && ./blend16f <directory>
//
// Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = URL(fileURLWithPath: CommandLine.arguments[1])
let n = 256, count = n * n
var seed: UInt64 = 0x6A09E667F3BCC908
func next() -> UInt64 { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed }
func unit() -> Float { Float(next() >> 40) / Float(1 << 24) }
// destination: halves in [0, 1] (colours premultiplied: rgb ≤ a); source: floats in [0, 1], alpha in [0, 1]
var d = [UInt16](), s = [Float]()
for _ in 0..<count {
    let da = unit(), sa = unit()
    for c in 0..<4 { d.append(Float16(c == 3 ? da : unit() * da).bitPattern) }
    for c in 0..<4 { s.append(c == 3 ? sa : unit() * sa) }
}
try! d.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("blend16f.d.bin"))
try! s.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("blend16f.s.bin"))

let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 p [[position]]; };
vertex V vs(uint i [[vertex_id]]) { float2 c = float2((i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0); return { float4(c, 0, 1) }; }
fragment float4 fs(V v [[stage_in]], const device float4 *t [[buffer(0)]]) { return t[uint(v.p.y) * 256 + uint(v.p.x)]; }
"""
let library = try! device.makeLibrary(source: source, options: nil)
let sb = device.makeBuffer(bytes: s, length: s.count * 4, options: .storageModeShared)!
for (kind, src, dst) in [("over_pre", MTLBlendFactor.one, MTLBlendFactor.oneMinusSourceAlpha), ("over", .sourceAlpha, .oneMinusSourceAlpha), ("add", .one, .one)] {
    let p = MTLRenderPipelineDescriptor()
    p.vertexFunction = library.makeFunction(name: "vs")
    p.fragmentFunction = library.makeFunction(name: "fs")
    p.colorAttachments[0].pixelFormat = .rgba16Float
    p.colorAttachments[0].isBlendingEnabled = true
    p.colorAttachments[0].sourceRGBBlendFactor = src
    p.colorAttachments[0].sourceAlphaBlendFactor = src
    p.colorAttachments[0].destinationRGBBlendFactor = dst
    p.colorAttachments[0].destinationAlphaBlendFactor = dst
    let pipeline = try! device.makeRenderPipelineState(descriptor: p)
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba16Float, width: n, height: n, mipmapped: false)
    td.usage = .renderTarget
    td.storageMode = .shared
    let t = device.makeTexture(descriptor: td)!
    d.withUnsafeBytes { t.replace(region: MTLRegionMake2D(0, 0, n, n), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: n * 8) }
    let rp = MTLRenderPassDescriptor()
    rp.colorAttachments[0].texture = t
    rp.colorAttachments[0].loadAction = .load
    rp.colorAttachments[0].storeAction = .store
    let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
    e.setRenderPipelineState(pipeline)
    e.setFragmentBuffer(sb, offset: 0, index: 0)
    e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    var bytes = [UInt8](repeating: 0, count: n * n * 8)
    t.getBytes(&bytes, bytesPerRow: n * 8, from: MTLRegionMake2D(0, 0, n, n), mipmapLevel: 0)
    try! Data(bytes).write(to: out.appendingPathComponent("blend16f.\(kind).bin"))
}
print("device \(device.name): done")
