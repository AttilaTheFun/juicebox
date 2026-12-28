// gpu-precision srgb-and-perspective: what a GPU makes of sRGB and of perspective, written to files to compare a Mac's with
// (FINDINGS.md, "2026-12-28"). Only Metal's public API, on inputs we choose.
//
//   swiftc -O srgb-and-perspective.swift -o srgb-and-perspective && ./srgb-and-perspective <folder>
//
//  decode.bin: the 256 codes of an sRGB texture read in a kernel (float32)
//  encode-<format>.bin: 1024x1024 codes stored from the floats in encode-in.bin (rgba8 plain and sRGB)
//  blend-srgb.bin: source-over blended onto sRGB codes (float4 source in blend-in.bin, the codes in blend-dst.bin)
//  sample-srgb.bin: a linear sample of a random 64x64 sRGB texture at 65536 places (sample-in.bin), float32
//  tri-<n>.bin: 512x512 float4 (u, v, 1/w's position.w, primitive drawn) of a triangle with w != 1; tri-in.bin its vertices (x, y, z, w, u, v, 0, 0)
//  cover.bin: 256x256 counts of 4000 thin and small triangles drawn one onto another, tri by tri id (which one won)
import Metal
import Foundation
let out = CommandLine.arguments[1]; try! FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
let device = MTLCreateSystemDefaultDevice()!, queue = device.makeCommandQueue()!
var seed: UInt64 = 7
func r32() -> UInt32 { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return UInt32(truncatingIfNeeded: seed >> 32) }
func unit() -> Float { Float(r32() >> 8) / 16777216 }
func save<T>(_ v: [T], _ name: String) { v.withUnsafeBytes { try! Data($0).write(to: URL(fileURLWithPath: "\(out)/\(name)")) } }
let lib = try! device.makeLibrary(source: """
#include <metal_stdlib>
using namespace metal;
kernel void dec(texture2d<float> t [[texture(0)]], device float *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { o[i] = t.read(uint2(i, 0)).r; }
kernel void smp(texture2d<float> t [[texture(0)]], device float4 *o [[buffer(0)]], device const float2 *p [[buffer(1)]], sampler s [[sampler(0)]], uint i [[thread_position_in_grid]]) { o[i] = t.sample(s, p[i], level(0)); }
struct V { float4 p [[position]]; float2 uv; };
vertex V full(uint i [[vertex_id]]) { V o; o.p = float4(float2((i << 1) & 2, i & 2) * 2 - 1, 0, 1); o.uv = 0; return o; }
fragment float4 store(V v [[stage_in]], device const float4 *in [[buffer(0)]]) { uint2 p = uint2(v.p.xy); return in[(p.y * 1024 + p.x) / 1]; }
vertex V tri(uint i [[vertex_id]], constant float4 *t [[buffer(0)]]) { V o; o.p = t[i * 2]; o.uv = t[i * 2 + 1].xy; return o; }
fragment float4 uv(V v [[stage_in]]) { return float4(v.uv, v.p.w, 1); }
struct C { float4 p [[position]]; float id [[flat]]; };
vertex C cov(uint i [[vertex_id]], constant float2 *t [[buffer(0)]]) { C o; o.p = float4(t[i], 0, 1); o.id = float(i / 3 + 1); return o; }
fragment float covf(C c [[stage_in]]) { return c.id; }
""", options: nil)
func texture(_ f: MTLPixelFormat, _ w: Int, _ h: Int) -> MTLTexture { let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: w, height: h, mipmapped: false); d.usage = [.renderTarget, .shaderRead]; d.storageMode = .shared; return device.makeTexture(descriptor: d)! }
func pipe(_ v: String, _ f: String, _ format: MTLPixelFormat, blend: Bool = false) -> MTLRenderPipelineState {
    let d = MTLRenderPipelineDescriptor(); d.vertexFunction = lib.makeFunction(name: v); d.fragmentFunction = lib.makeFunction(name: f); let c = d.colorAttachments[0]!; c.pixelFormat = format
    if blend { c.isBlendingEnabled = true; c.sourceRGBBlendFactor = .sourceAlpha; c.destinationRGBBlendFactor = .oneMinusSourceAlpha; c.sourceAlphaBlendFactor = .one; c.destinationAlphaBlendFactor = .oneMinusSourceAlpha }
    return try! device.makeRenderPipelineState(descriptor: d)
}
func draw(_ t: MTLTexture, load: MTLLoadAction = .clear, _ body: (MTLRenderCommandEncoder) -> Void) {
    let p = MTLRenderPassDescriptor(); p.colorAttachments[0].texture = t; p.colorAttachments[0].loadAction = load; p.colorAttachments[0].storeAction = .store; p.colorAttachments[0].clearColor = MTLClearColor()
    let c = queue.makeCommandBuffer()!, e = c.makeRenderCommandEncoder(descriptor: p)!; body(e); e.endEncoding(); c.commit(); c.waitUntilCompleted(); if let error = c.error { print(error) }
}
func compute(_ f: String, _ n: Int, _ body: (MTLComputeCommandEncoder) -> Void) {
    let c = queue.makeCommandBuffer()!, e = c.makeComputeCommandEncoder()!; e.setComputePipelineState(try! device.makeComputePipelineState(function: lib.makeFunction(name: f)!)); body(e)
    e.dispatchThreads(MTLSize(width: n, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1)); e.endEncoding(); c.commit(); c.waitUntilCompleted()
}
func floats(_ b: MTLBuffer, _ n: Int) -> [Float] { Array(UnsafeBufferPointer(start: b.contents().assumingMemoryBound(to: Float.self), count: n)) }

// sRGB read
let codeBytes: [UInt8] = (0..<256).flatMap { (i: Int) -> [UInt8] in [UInt8(i), 0, 0, 255] }; let codes = texture(.rgba8Unorm_srgb, 256, 1); codes.replace(region: MTLRegionMake2D(0, 0, 256, 1), mipmapLevel: 0, withBytes: codeBytes, bytesPerRow: 1024)
let db = device.makeBuffer(length: 1024)!; compute("dec", 256) { $0.setTexture(codes, index: 0); $0.setBuffer(db, offset: 0, index: 0) }; save(floats(db, 256), "decode.bin")

// stores: near every code's threshold, plain and sRGB, and evenly over 0...1
func lin(_ x: Double) -> Double { x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4) }
var give: [Float] = []
for c in 0..<255 { let t = Float((Double(c) + 0.5) / 255), l = Float(lin((Double(c) + 0.5) / 255))
    for k in -512..<512 { give.append(t * (1 + Float(k) * 1.2e-7)) }
    for k in -1024..<1024 { give.append(l * (1 + Float(k) / 1024 * 0.004)) } }
while give.count < 1024 * 1024 * 3 { give.append(unit()) }
var give4: [Float] = []; for i in 0..<1024 * 1024 { give4 += [give[i * 3], give[i * 3 + 1], give[i * 3 + 2], 1] }
save(give4, "encode-in.bin"); let gb = device.makeBuffer(bytes: give4, length: give4.count * 4)!
func bytes(_ t: MTLTexture) -> [UInt8] { var v = [UInt8](repeating: 0, count: t.width * t.height * 4); t.getBytes(&v, bytesPerRow: t.width * 4, from: MTLRegionMake2D(0, 0, t.width, t.height), mipmapLevel: 0); return v }
for (n, f) in [("unorm", MTLPixelFormat.rgba8Unorm), ("srgb", .rgba8Unorm_srgb), ("bgra-srgb", .bgra8Unorm_srgb)] {
    let t = texture(f, 1024, 1024); draw(t) { $0.setRenderPipelineState(pipe("full", "store", f)); $0.setFragmentBuffer(gb, offset: 0, index: 0); $0.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3) }; save(bytes(t), "encode-\(n).bin")
}
// source-over onto sRGB
let under = (0..<1024 * 1024 * 4).map { _ in UInt8(r32() >> 24) }, over = (0..<1024 * 1024 * 4).map { _ in unit() }
save(under, "blend-dst.bin"); save(over, "blend-in.bin"); let ob = device.makeBuffer(bytes: over, length: over.count * 4)!
let bt = texture(.rgba8Unorm_srgb, 1024, 1024); bt.replace(region: MTLRegionMake2D(0, 0, 1024, 1024), mipmapLevel: 0, withBytes: under, bytesPerRow: 4096)
draw(bt, load: .load) { $0.setRenderPipelineState(pipe("full", "store", .rgba8Unorm_srgb, blend: true)); $0.setFragmentBuffer(ob, offset: 0, index: 0); $0.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3) }; save(bytes(bt), "blend-srgb.bin")
// linear samples of sRGB
let st = texture(.rgba8Unorm_srgb, 64, 64); let texels = (0..<64 * 64 * 4).map { _ in UInt8(r32() >> 24) }; st.replace(region: MTLRegionMake2D(0, 0, 64, 64), mipmapLevel: 0, withBytes: texels, bytesPerRow: 256)
let places = (0..<65536 * 2).map { _ in unit() }; save(texels, "sample-tex.bin"); save(places, "sample-in.bin")
let pb = device.makeBuffer(bytes: places, length: places.count * 4)!, so = device.makeBuffer(length: 65536 * 16)!; let sd = MTLSamplerDescriptor(); sd.minFilter = .linear; sd.magFilter = .linear; let sampler = device.makeSamplerState(descriptor: sd)!
compute("smp", 65536) { $0.setTexture(st, index: 0); $0.setBuffer(so, offset: 0, index: 0); $0.setBuffer(pb, offset: 0, index: 1); $0.setSamplerState(sampler, index: 0) }; save(floats(so, 65536 * 4), "sample-srgb.bin")
// perspective: random triangles, w from 0.5 to 20; the first eight on a grid of exact positions with w a power of two
var verts: [Float] = []; let ft = texture(.rgba32Float, 512, 512); let tp = pipe("tri", "uv", .rgba32Float)
for n in 0..<48 {
    var t: [Float] = []
    for i in 0..<3 {
        let exact = n < 8, w: Float = exact ? [1, 2, 4][(i + n) % 3] : 0.5 + unit() * (n < 24 ? 3 : 20)
        let x = exact ? [-0.75, 0.75, -0.75][i] : unit() * 2.2 - 1.1, y = exact ? [-0.75, -0.75, 0.75][i] : unit() * 2.2 - 1.1
        t += [x * w, y * w, 0.5 * w, w, exact ? [0, 1, 0][i] : unit() * (n % 2 == 0 ? 1 : 100), exact ? [0, 0, 1][i] : unit() * 4 - 2, 0, 0]
    }
    verts += t
    draw(ft) { $0.setRenderPipelineState(tp); $0.setVertexBytes(t, length: 96, index: 0); $0.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3) }
    var v = [Float](repeating: 0, count: 512 * 512 * 4); ft.getBytes(&v, bytesPerRow: 8192, from: MTLRegionMake2D(0, 0, 512, 512), mipmapLevel: 0); save(v, "tri-\(n).bin")
}
save(verts, "tri-in.bin")
// which pixels: small and thin triangles, one onto another
var ct: [Float] = []; for n in 0..<4000 { let x = unit() * 2 - 1, y = unit() * 2 - 1, s: Float = n % 2 == 0 ? 0.03 : 0.3
    let a = (unit() - 0.5) * s, b = (unit() - 0.5) * s; ct += [x, y, x + a, y + b, x + (n % 2 == 0 ? (unit() - 0.5) * s : a * 0.5 + 0.004), y + (n % 2 == 0 ? (unit() - 0.5) * s : b * 0.5)] }
save(ct, "cover-in.bin"); let cb = device.makeBuffer(bytes: ct, length: ct.count * 4)!, rt = texture(.r32Float, 256, 256)
draw(rt) { $0.setRenderPipelineState(pipe("cov", "covf", .r32Float)); $0.setVertexBuffer(cb, offset: 0, index: 0); $0.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 12000) }
var cv = [Float](repeating: 0, count: 65536); rt.getBytes(&cv, bytesPerRow: 1024, from: MTLRegionMake2D(0, 0, 256, 256), mipmapLevel: 0); save(cv, "cover.bin")
print("written to \(out) by \(device.name)")
