// Every mipmap level and slice of a texture that the program fills, read by a shader; the levels the GPU makes and draws, read
// by the program; a sampler's levels, comparison and border color; and a level filled again and again after the GPU drew
// into its texture. Each answer is the one a Mac gives. Exit status: the wrong ones.
//
//   xcrun swiftc -O -o texture-levels texture-levels.swift && ./texture-levels
import Metal
import Foundation
let device = MTLCreateSystemDefaultDevice()!, queue = device.makeCommandQueue()!
let lib = try! device.makeLibrary(source: """
#include <metal_stdlib>
using namespace metal;
kernel void r2(texture2d<float> t [[texture(0)]], constant uint2 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.read(uint2(t.get_width(a.x) - 1, t.get_height(a.x) - 1), a.x); }
kernel void ra(texture2d_array<float> t [[texture(0)]], constant uint2 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.read(uint2(t.get_width(a.x) - 1, t.get_height(a.x) - 1), a.y, a.x); }
kernel void rc(texturecube<float> t [[texture(0)]], constant uint2 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.read(uint2(t.get_width(a.x) - 1), a.y, a.x); }
kernel void r3(texture3d<float> t [[texture(0)]], constant uint2 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.read(uint3(t.get_width(a.x) - 1, t.get_height(a.x) - 1, a.y), a.x); }
kernel void sd(depth2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float4 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.sample_compare(s, float2(0.5), a.x, level(0)); }
kernel void sb(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float4 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.sample(s, float2(2), level(0)); }
kernel void s2(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float4 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = t.sample(s, float2(0.5), gradient2d(float2(a.x, 0), float2(0, a.x))); }
kernel void sl(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], constant float4 &a [[buffer(0)]], device float4 &o [[buffer(1)]]) { o = float4(t.sample(s, float2(0.5), level(a.x)).x, t.sample(s, float2(0.5), level(a.y)).x, t.sample(s, float2(0.5), level(a.z)).x, t.sample(s, float2(0.5), level(a.w)).x); }
""", options: nil)
var wrong = 0
func is_(_ what: String, _ got: [Int], _ expected: [Int], _ slack: Int = 0) {
    let ok = got.count == expected.count && zip(got, expected).allSatisfy { abs($0 - $1) <= slack }
    print(ok ? "ok    \(what): \(got)" : "WRONG \(what): \(got), not \(expected)"); if !ok { wrong += 1 }
}
func run(_ name: String, _ t: MTLTexture, _ a: [Float], raw: [UInt32]? = nil, sampler: MTLSamplerState? = nil) -> [Int] {
    let p = try! device.makeComputePipelineState(function: lib.makeFunction(name: name)!), out = device.makeBuffer(length: 16, options: .storageModeShared)!
    let c = queue.makeCommandBuffer()!, e = c.makeComputeCommandEncoder()!; e.setComputePipelineState(p); e.setTexture(t, index: 0)
    if let raw { e.setBytes(raw, length: 8, index: 0) } else { e.setBytes(a, length: 16, index: 0) }
    if let sampler { e.setSamplerState(sampler, index: 0) }
    e.setBuffer(out, offset: 0, index: 1); e.dispatchThreadgroups(MTLSizeMake(1, 1, 1), threadsPerThreadgroup: MTLSizeMake(1, 1, 1)); e.endEncoding(); c.commit(); c.waitUntilCompleted()
    if let e = c.error { print("      error: \(e)"); return [] }
    return UnsafeBufferPointer(start: out.contents().assumingMemoryBound(to: Float.self), count: 4).map { Int(($0 * 255).rounded()) }
}
func value(_ l: Int, _ s: Int) -> Int { 10 + 20 * l + 3 * s }
func make(_ type: MTLTextureType, _ w: Int, _ h: Int, depth: Int = 1, slices: Int = 1, _ f: MTLPixelFormat = .rgba8Unorm, _ usage: MTLTextureUsage = .shaderRead) -> MTLTexture {
    let d = MTLTextureDescriptor(); d.textureType = type; d.pixelFormat = f; d.width = w; d.height = h; d.depth = depth; d.arrayLength = slices; d.storageMode = .shared; d.usage = usage
    var m = max(w, h, depth), n = 1; while m > 1 { m /= 2; n += 1 }; d.mipmapLevelCount = n; return device.makeTexture(descriptor: d)!
}
func fill(_ t: MTLTexture, faces: Int) {
    for l in 0..<t.mipmapLevelCount { for s in 0..<faces {
        let w = max(1, t.width >> l), h = max(1, t.height >> l), d = max(1, t.depth >> l)
        for z in 0..<d { t.replace(region: MTLRegionMake3D(0, 0, z, w, h, 1), mipmapLevel: l, slice: s, withBytes: [UInt8](repeating: UInt8(value(l, t.depth > 1 ? z : s)), count: w * h * 4), bytesPerRow: w * 4, bytesPerImage: w * h * 4) }
    } }
}
for (w, h) in [(256, 256), (50, 38), (5, 3), (300, 20)] {
    let t = make(.type2D, w, h); fill(t, faces: 1)
    is_("2D \(w)x\(h)", (0..<t.mipmapLevelCount).map { run("r2", t, [], raw: [UInt32($0), 0]).first ?? -1 }, (0..<t.mipmapLevelCount).map { value($0, 0) })
}
let a = make(.type2DArray, 33, 20, slices: 3); fill(a, faces: 3)
for s in 0..<3 { is_("array slice \(s)", (0..<a.mipmapLevelCount).map { run("ra", a, [], raw: [UInt32($0), UInt32(s)]).first ?? -1 }, (0..<a.mipmapLevelCount).map { value($0, s) }) }
let q = make(.typeCube, 32, 32); fill(q, faces: 6)
for s in 0..<6 { is_("cube face \(s)", (0..<q.mipmapLevelCount).map { run("rc", q, [], raw: [UInt32($0), UInt32(s)]).first ?? -1 }, (0..<q.mipmapLevelCount).map { value($0, s) }) }
let v = make(.type3D, 17, 12, depth: 6); fill(v, faces: 1)
for l in 0..<v.mipmapLevelCount { let n = max(1, 6 >> l); is_("3D level \(l)", (0..<n).map { run("r3", v, [], raw: [UInt32(l), UInt32($0)]).first ?? -1 }, (0..<n).map { value(l, $0) }) }
// the level a sampler takes
let t = make(.type2D, 256, 256); fill(t, faces: 1)
for (n, m, lo, hi, e) in [("none", MTLSamplerMipFilter.notMipmapped, Float(0), Float(1000), [10, 10, 10, 10, 10]), ("nearest", .nearest, 0, 1000, [10, 30, 50, 70, 90]), ("linear", .linear, 0, 1000, [10, 30, 50, 70, 90]), ("linear, clamped 1...2.5", .linear, 1, 2.5, [30, 30, 50, 60, 60])] {
    let d = MTLSamplerDescriptor(); d.minFilter = .linear; d.magFilter = .linear; d.mipFilter = m; d.lodMinClamp = lo; d.lodMaxClamp = hi; let s = device.makeSamplerState(descriptor: d)!
    is_("sampler, \(n)", [Float(1), 2, 4, 8, 16].map { run("s2", t, [$0 / 256, 0, 0, 0], sampler: s).first ?? -1 }, e, 1)
}
// made by the GPU, read by the program and by a shader; then one level filled again by the program
let g = make(.type2D, 64, 64, .rgba8Unorm, [.shaderRead, .renderTarget])
g.replace(region: MTLRegionMake2D(0, 0, 64, 64), mipmapLevel: 0, withBytes: (0..<(64 * 64 * 4)).map { UInt8(($0 / 4 % 64 ^ $0 / 256) & 1 == 1 ? 200 : 100) }, bytesPerRow: 256)
let c = queue.makeCommandBuffer()!, b = c.makeBlitCommandEncoder()!; b.generateMipmaps(for: g); b.endEncoding(); c.commit(); c.waitUntilCompleted()
func read(_ t: MTLTexture, _ l: Int, _ s: Int = 0) -> Int { var p = [UInt8](repeating: 0, count: 4), w = max(1, t.width >> l), h = max(1, t.height >> l); t.getBytes(&p, bytesPerRow: 4, bytesPerImage: 4, from: MTLRegionMake2D(w - 1, h - 1, 1, 1), mipmapLevel: l, slice: s); w = 0; h = 0; return Int(p[0]) }
is_("generated, to a shader", (0..<7).map { run("r2", g, [], raw: [UInt32($0), 0]).first ?? -1 }, [100, 150, 150, 150, 150, 150, 150], 1)
is_("generated, to the program", (0..<7).map { read(g, $0) }, [100, 150, 150, 150, 150, 150, 150], 1)
g.replace(region: MTLRegionMake2D(0, 0, 16, 16), mipmapLevel: 2, withBytes: [UInt8](repeating: 33, count: 1024), bytesPerRow: 64)
is_("a level the program fills after that", (0..<4).map { run("r2", g, [], raw: [UInt32($0), 0]).first ?? -1 }, [100, 150, 33, 150], 1)
// each level drawn into, as a render target and by a view
let r = make(.type2D, 64, 64, .rgba8Unorm, [.shaderRead, .renderTarget, .pixelFormatView])
for l in 0..<7 { let p = MTLRenderPassDescriptor(), view = r.makeTextureView(pixelFormat: .rgba8Unorm, textureType: .type2D, levels: l..<(l + 1), slices: 0..<1)!; p.colorAttachments[0].texture = l % 2 == 0 ? r : view; p.colorAttachments[0].level = l % 2 == 0 ? l : 0
    p.colorAttachments[0].loadAction = .clear; p.colorAttachments[0].storeAction = .store; p.colorAttachments[0].clearColor = MTLClearColorMake(Double(value(l, 0)) / 255, 0, 0, 1)
    let c = queue.makeCommandBuffer()!; c.makeRenderCommandEncoder(descriptor: p)!.endEncoding(); c.commit(); c.waitUntilCompleted() }
is_("drawn, to a shader", (0..<7).map { run("r2", r, [], raw: [UInt32($0), 0]).first ?? -1 }, (0..<7).map { value($0, 0) })
is_("drawn, to the program", (0..<7).map { read(r, $0) }, (0..<7).map { value($0, 0) })
// blocks of a compressed format (BC4: 4 by 4 texels of one value in 8 bytes)
let z = make(.type2D, 64, 20, .bc4_rUnorm)
for l in 0..<z.mipmapLevelCount { let w = (max(1, 64 >> l) + 3) / 4, h = (max(1, 20 >> l) + 3) / 4, v = UInt8(value(l, 0))
    z.replace(region: MTLRegionMake2D(0, 0, max(1, 64 >> l), max(1, 20 >> l)), mipmapLevel: l, withBytes: (0..<(w * h)).flatMap { _ in [v, 0, 0, 0, 0, 0, 0, 0] as [UInt8] }, bytesPerRow: w * 8) }
is_("BC4", (0..<z.mipmapLevelCount).map { run("r2", z, [], raw: [UInt32($0), 0]).first ?? -1 }, (0..<z.mipmapLevelCount).map { value($0, 0) })
// a private texture, its levels copied into one at a time
let pd = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: 64, height: 64, mipmapped: true); pd.storageMode = .private; pd.usage = .shaderRead; let pt = device.makeTexture(descriptor: pd)!
for l in 0..<7 { let w = 64 >> l, from = device.makeBuffer(bytes: [UInt8](repeating: UInt8(value(l, 0)), count: w * w * 4), length: w * w * 4)!, c = queue.makeCommandBuffer()!, b = c.makeBlitCommandEncoder()!
    b.copy(from: from, sourceOffset: 0, sourceBytesPerRow: w * 4, sourceBytesPerImage: w * w * 4, sourceSize: MTLSizeMake(w, w, 1), to: pt, destinationSlice: 0, destinationLevel: l, destinationOrigin: MTLOriginMake(0, 0, 0)); b.endEncoding(); c.commit(); c.waitUntilCompleted() }
is_("private", (0..<7).map { run("r2", pt, [], raw: [UInt32($0), 0]).first ?? -1 }, (0..<7).map { value($0, 0) })
// a sampler's comparison (shadows) and border color
let dd = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .depth32Float, width: 8, height: 8, mipmapped: false); dd.usage = [.shaderRead, .renderTarget]; dd.storageMode = .private; let dt = device.makeTexture(descriptor: dd)!
let dp = MTLRenderPassDescriptor(); dp.depthAttachment.texture = dt; dp.depthAttachment.loadAction = .clear; dp.depthAttachment.storeAction = .store; dp.depthAttachment.clearDepth = 0.5
let dc = queue.makeCommandBuffer()!; dc.makeRenderCommandEncoder(descriptor: dp)!.endEncoding(); dc.commit(); dc.waitUntilCompleted()
for (n, f, e) in [("never", MTLCompareFunction.never, [0, 0, 0]), ("less", .less, [255, 0, 0]), ("equal", .equal, [0, 255, 0]), ("lessEqual", .lessEqual, [255, 255, 0]), ("greater", .greater, [0, 0, 255]), ("always", .always, [255, 255, 255])] {
    let d = MTLSamplerDescriptor(); d.compareFunction = f; let s = device.makeSamplerState(descriptor: d)!
    is_("compared, \(n)", [Float(0.25), 0.5, 0.75].map { run("sd", dt, [$0, 0, 0, 0], sampler: s).first ?? -1 }, e)
}
for (n, k, e) in [("transparent black", MTLSamplerBorderColor.transparentBlack, [0, 0, 0, 0]), ("opaque black", .opaqueBlack, [0, 0, 0, 255]), ("opaque white", .opaqueWhite, [255, 255, 255, 255])] {
    let d = MTLSamplerDescriptor(); d.sAddressMode = .clampToBorderColor; d.tAddressMode = .clampToBorderColor; d.borderColor = k
    is_("border, \(n)", run("sb", t, [0, 0, 0, 0], sampler: device.makeSamplerState(descriptor: d)!), e)
}
// a level that the shader names is cut to 1/64 (rounded to 1/256, 0.015 and 0.999 would give 2 and 128)
do {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: 4, height: 4, mipmapped: true); d.mipmapLevelCount = 2; d.storageMode = .shared; d.usage = .shaderRead
    let t = device.makeTexture(descriptor: d)!, m = MTLSamplerDescriptor(); m.minFilter = .linear; m.magFilter = .linear; m.mipFilter = .linear
    for l in 0..<2 { let w = 4 >> l; t.replace(region: MTLRegionMake2D(0, 0, w, w), mipmapLevel: l, withBytes: [UInt8](repeating: UInt8(128 * l), count: w * w * 4), bytesPerRow: w * 4) }
    is_("levels 0.015, 255/512, 1/2 and 0.999, by name", run("sl", t, [0.015, 255.0 / 512, 0.5, 0.999], sampler: device.makeSamplerState(descriptor: m)!), [0, 62, 64, 126])
}
// the list of changed resources goes around: a level of a drawn texture filled 4,000 times, many to a command buffer, each checked
let fd = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm, width: 16, height: 16, mipmapped: true); fd.storageMode = .shared; fd.usage = [.shaderRead, .renderTarget]
let ft = device.makeTexture(descriptor: fd)!, out = device.makeBuffer(length: 4096, options: .storageModeShared)!
ft.replace(region: MTLRegionMake2D(0, 0, 16, 16), mipmapLevel: 0, withBytes: [UInt8](repeating: 50, count: 1024), bytesPerRow: 64)
var fc = queue.makeCommandBuffer()!, fb = fc.makeBlitCommandEncoder()!; fb.generateMipmaps(for: ft); fb.endEncoding(); fc.commit(); fc.waitUntilCompleted()
var lost = 0, n = 0
while n < 4000 { let many = [1, 7, 130, 400][(n / 5) % 4]; var v = UInt8(0); for _ in 0..<many { n += 1; v = UInt8(n % 251); ft.replace(region: MTLRegionMake2D(0, 0, 8, 8), mipmapLevel: 1, withBytes: [UInt8](repeating: v, count: 256), bytesPerRow: 32) }
    fc = queue.makeCommandBuffer()!; fb = fc.makeBlitCommandEncoder()!; fb.copy(from: ft, sourceSlice: 0, sourceLevel: 1, sourceOrigin: MTLOriginMake(0, 0, 0), sourceSize: MTLSizeMake(8, 8, 1), to: out, destinationOffset: 0, destinationBytesPerRow: 32, destinationBytesPerImage: 256); fb.endEncoding(); fc.commit(); fc.waitUntilCompleted()
    if out.contents().load(as: UInt8.self) != v { lost += 1 } }
is_("filled \(n) times after the GPU drew into it: lost", [lost], [0])
// more changes than the list holds (1,365 entries), with no command buffer among them: four levels each of 600 drawn textures
let many = (0..<600).map { _ in device.makeTexture(descriptor: fd)! }
for t in many { t.replace(region: MTLRegionMake2D(0, 0, 16, 16), mipmapLevel: 0, withBytes: [UInt8](repeating: 50, count: 1024), bytesPerRow: 64) }
fc = queue.makeCommandBuffer()!; fb = fc.makeBlitCommandEncoder()!; for t in many { fb.generateMipmaps(for: t) }; fb.endEncoding(); fc.commit(); fc.waitUntilCompleted()
func filled(_ k: Int, _ l: Int) -> UInt8 { UInt8(60 + (k * 4 + l) % 190) }
for (k, t) in many.enumerated() { for l in 1...4 { let w = 16 >> l; t.replace(region: MTLRegionMake2D(0, 0, w, w), mipmapLevel: l, withBytes: [UInt8](repeating: filled(k, l), count: w * w * 4), bytesPerRow: w * 4) } }
let all = device.makeBuffer(length: 2400 * 256, options: .storageModeShared)!
fc = queue.makeCommandBuffer()!; fb = fc.makeBlitCommandEncoder()!
for (k, t) in many.enumerated() { for l in 1...4 { let w = 16 >> l; fb.copy(from: t, sourceSlice: 0, sourceLevel: l, sourceOrigin: MTLOriginMake(0, 0, 0), sourceSize: MTLSizeMake(w, w, 1), to: all, destinationOffset: (k * 4 + l - 1) * 256, destinationBytesPerRow: w * 4, destinationBytesPerImage: w * w * 4) } }
fb.endEncoding(); fc.commit(); fc.waitUntilCompleted()
is_("2,400 levels filled before one command buffer: lost", [(0..<2400).filter { all.contents().load(fromByteOffset: $0 * 256, as: UInt8.self) != filled($0 / 4, $0 % 4 + 1) }.count], [0])
exit(Int32(wrong))
