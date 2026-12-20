// gpu-precision blend32: how a GPU adds in a blend into 32-bit float attachments. Two full-target draws with blending
// one + one (and one variant with source alpha, one minus source alpha): the first writes table A (onto a cleared zero),
// the second table B; pixel i ends as A[i] ⊕ B[i]. Into RG32Float, RGBA32Float and R32Float. Writes
// <directory>/blend32.<format>.<kind>.bin (the attachment) and blend32.a.bin, blend32.b.bin (the tables, one float per
// pixel, the same in every channel).
//
//   swiftc -O blend32.swift -o blend32 && ./blend32 <directory>
//
// The tables: 65,536 pairs chosen so that rounding to nearest, toward zero, a fused or a wider sum, and flushing
// tell apart: A random in sign and in exponent over [2^-30, 2^30], B = A · r with r from a list of ratios (tiny,
// near ±1, near ±2^k) and random low bits. Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = URL(fileURLWithPath: CommandLine.arguments[1])
let n = 256
var seed: UInt64 = 0x51ED270B27E1A3F5
func next() -> UInt64 { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed }
func randomFloat(_ lo: Int, _ hi: Int) -> Float {
    let e = lo + Int(next() % UInt64(hi - lo + 1)), m = UInt32(next() & 0x7fffff)
    let f = Float(bitPattern: (UInt32(e + 127) << 23) | m)
    return next() & 1 == 0 ? f : -f
}
let ratios: [Float] = [1, -1, 0.5, -0.5, 2, -2, 1e-8, -1e-8, 3e-8, 6e-8, 1.2e-7, -2.4e-7, 0.999, -0.999, 1.001, -1.001, 0.75, -0.75, 1.5, -1.5, 1e-3, -1e-3, 1e3]
var a = [Float](), b = [Float]()
for i in 0..<(n * n) {
    let x = randomFloat(-30, 30)
    let r = ratios[i % ratios.count]
    // the ratio with random low bits, so the sum lands anywhere relative to a rounding boundary
    let y = Float(bitPattern: (x * r).bitPattern ^ UInt32(next() & 0xff))
    a.append(x); b.append(i % 7 == 6 ? randomFloat(-30, 30) : y)
}
try! a.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("blend32.a.bin"))
try! b.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("blend32.b.bin"))

let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 p [[position]]; };
vertex V vs(uint i [[vertex_id]]) { float2 c = float2((i & 1) ? 1.0 : -1.0, (i & 2) ? 1.0 : -1.0); return { float4(c, 0, 1) }; }
fragment float4 fs(V v [[stage_in]], const device float *t [[buffer(0)]], constant float &alpha [[buffer(1)]]) {
    float x = t[uint(v.p.y) * 256 + uint(v.p.x)]; return float4(x, x, x, alpha);
}
"""
let library = try! device.makeLibrary(source: source, options: nil)
let formats: [(String, MTLPixelFormat, Int)] = [("rg32f", .rg32Float, 8), ("rgba32f", .rgba32Float, 16), ("r32f", .r32Float, 4)]
let ta = device.makeBuffer(bytes: a, length: a.count * 4, options: .storageModeShared)!
let tb = device.makeBuffer(bytes: b, length: b.count * 4, options: .storageModeShared)!
for (name, format, bpp) in formats {
    for kind in ["add", "over"] {
        let p = MTLRenderPipelineDescriptor()
        p.vertexFunction = library.makeFunction(name: "vs")
        p.fragmentFunction = library.makeFunction(name: "fs")
        p.colorAttachments[0].pixelFormat = format
        p.colorAttachments[0].isBlendingEnabled = true
        if kind == "add" {
            for f in [\MTLRenderPipelineColorAttachmentDescriptor.sourceRGBBlendFactor, \.sourceAlphaBlendFactor, \.destinationRGBBlendFactor, \.destinationAlphaBlendFactor] {
                p.colorAttachments[0][keyPath: f] = .one
            }
        } else {
            p.colorAttachments[0].sourceRGBBlendFactor = .sourceAlpha
            p.colorAttachments[0].sourceAlphaBlendFactor = .one
            p.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
            p.colorAttachments[0].destinationAlphaBlendFactor = .one
        }
        let pipeline = try! device.makeRenderPipelineState(descriptor: p)
        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: n, height: n, mipmapped: false)
        td.usage = .renderTarget
        td.storageMode = .shared
        let t = device.makeTexture(descriptor: td)!
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = t
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].storeAction = .store
        let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
        e.setRenderPipelineState(pipeline)
        // (over: the first draw's alpha 1 replaces the cleared zero; the second's alpha 0.375 mixes)
        for (table, alpha) in [(ta, Float(1)), (tb, Float(kind == "add" ? 1 : 0.375))] {
            var al = alpha
            e.setFragmentBuffer(table, offset: 0, index: 0)
            e.setFragmentBytes(&al, length: 4, index: 1)
            e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        }
        e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        var bytes = [UInt8](repeating: 0, count: n * n * bpp)
        t.getBytes(&bytes, bytesPerRow: n * bpp, from: MTLRegionMake2D(0, 0, n, n), mipmapLevel: 0)
        try! Data(bytes).write(to: out.appendingPathComponent("blend32.\(name).\(kind).bin"))
    }
}
print("device \(device.name): done")
