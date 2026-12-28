// gpu-precision mips: what a GPU makes of mipmap levels, written to files to compare a Mac's with (FINDINGS.md, "2026-12-28").
// Only Metal's public API, on inputs we choose.
//
//   swiftc -O mips.swift -o mips && ./mips <folder>
//
//  gen-<format>-<w>x<h>.bin: the source (level 0) and every level generateMipmaps made, one after another
//  lod.bin: for each step, the level the GPU says it takes (clamped and not) and a trilinear sample between known levels, as float32
import Metal
import Foundation
let out = CommandLine.arguments[1]; try! FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
let device = MTLCreateSystemDefaultDevice()!, queue = device.makeCommandQueue()!
func rng() -> UInt8 { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return UInt8(seed >> 56) }
var seed: UInt64 = 42
for (name, f, bytes) in [("rgba8", MTLPixelFormat.rgba8Unorm, 4), ("srgb", .rgba8Unorm_srgb, 4), ("half", .rgba16Float, 8)] { for (w, h) in [(256, 256), (50, 38), (33, 64), (100, 7)] {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: w, height: h, mipmapped: true); d.usage = [.shaderRead, .renderTarget]; d.storageMode = .shared
    let t = device.makeTexture(descriptor: d)!; var data = [UInt8](repeating: 0, count: w * h * bytes)
    if bytes == 4 { for i in data.indices { data[i] = rng() } } else { data.withUnsafeMutableBytes { let p = $0.bindMemory(to: Float16.self); for i in p.indices { p[i] = Float16(Float(rng()) / 16 + Float(rng()) / 4096) } } }
    t.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: data, bytesPerRow: w * bytes)
    let c = queue.makeCommandBuffer()!, b = c.makeBlitCommandEncoder()!; b.generateMipmaps(for: t); b.endEncoding(); c.commit(); c.waitUntilCompleted()
    var all = Data(data)
    for l in 1..<t.mipmapLevelCount { let a = max(1, w >> l), k = max(1, h >> l); var v = [UInt8](repeating: 0, count: a * k * bytes); t.getBytes(&v, bytesPerRow: a * bytes, from: MTLRegionMake2D(0, 0, a, k), mipmapLevel: l); all.append(contentsOf: v) }
    try! all.write(to: URL(fileURLWithPath: "\(out)/gen-\(name)-\(w)x\(h).bin"))
} }
let lib = try! device.makeLibrary(source: """
#include <metal_stdlib>
using namespace metal;
struct V { float4 p [[position]]; float2 uv; };
vertex V vs(uint i [[vertex_id]], constant float4 &s [[buffer(0)]]) { float2 q = float2((i << 1) & 2, i & 2); V o; o.p = float4(q * 2 - 1, 0, 1); o.uv = float2(dot(q, s.xy), dot(q, s.zw)); return o; }
fragment float4 fs(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]]) { return float4(t.sample(s, v.uv).r, t.calculate_clamped_lod(s, v.uv), t.calculate_unclamped_lod(s, v.uv), length(dfdx(v.uv) * 256)); }
""", options: nil)
let pd = MTLRenderPipelineDescriptor(); pd.vertexFunction = lib.makeFunction(name: "vs"); pd.fragmentFunction = lib.makeFunction(name: "fs"); pd.colorAttachments[0].pixelFormat = .rgba32Float
let pipe = try! device.makeRenderPipelineState(descriptor: pd)
let od = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba32Float, width: 16, height: 16, mipmapped: false); od.usage = [.renderTarget, .shaderRead]; od.storageMode = .shared
let target = device.makeTexture(descriptor: od)!
let sd = MTLSamplerDescriptor(); sd.minFilter = .linear; sd.magFilter = .linear; sd.mipFilter = .linear; sd.sAddressMode = .repeat; sd.tAddressMode = .repeat; let s = device.makeSamplerState(descriptor: sd)!
var lods = Data()
for f in [MTLPixelFormat.r32Float, .rgba8Unorm] {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: 256, height: 256, mipmapped: true); d.usage = .shaderRead; d.storageMode = .shared; let t = device.makeTexture(descriptor: d)!
    for l in 0..<9 { let w = 256 >> l; if f == .r32Float { t.replace(region: MTLRegionMake2D(0, 0, w, w), mipmapLevel: l, withBytes: [Float](repeating: Float(l), count: w * w), bytesPerRow: w * 4) } else { t.replace(region: MTLRegionMake2D(0, 0, w, w), mipmapLevel: l, withBytes: [UInt8](repeating: l % 2 == 0 ? 0 : 255, count: w * w * 4), bytesPerRow: w * 4) } }
    var steps: [SIMD4<Float>] = []
    for i in 0..<400 { let r = exp2(Float(i) / 100 - 0.5); steps.append([r, 0, 0, r]) }        // the same both ways
    for i in 0..<100 { let r = exp2(Float(i) / 40); steps.append([r, 0, 0, 1]); steps.append([r, 0, 0, r / 2]) } // one way longer
    for i in 0..<100 { let a = Float(i) / 100 * Float.pi, r: Float = 3; steps.append([r * cos(a), -r * sin(a), r * sin(a), r * cos(a)]); steps.append([r * cos(a), -sin(a), r * sin(a), cos(a)]) } // turned
    for step in steps {
        var uv = step * 16 / 256; let p = MTLRenderPassDescriptor(); p.colorAttachments[0].texture = target; p.colorAttachments[0].loadAction = .clear; p.colorAttachments[0].storeAction = .store
        let c = queue.makeCommandBuffer()!, e = c.makeRenderCommandEncoder(descriptor: p)!; e.setRenderPipelineState(pipe); e.setVertexBytes(&uv, length: 16, index: 0); e.setFragmentTexture(t, index: 0); e.setFragmentSamplerState(s, index: 0)
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3); e.endEncoding(); c.commit(); c.waitUntilCompleted()
        var v = [Float](repeating: 0, count: 4); target.getBytes(&v, bytesPerRow: 256, from: MTLRegionMake2D(5, 6, 1, 1), mipmapLevel: 0)
        withUnsafeBytes(of: step) { lods.append(contentsOf: $0) }; v.withUnsafeBytes { lods.append(contentsOf: $0) }
    }
}
try! lods.write(to: URL(fileURLWithPath: "\(out)/lod.bin")); print("written to \(out)")
