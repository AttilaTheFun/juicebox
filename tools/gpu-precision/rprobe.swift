// gpu-precision rprobe: right triangles whose interpolation gradients have exact numerators, so the reciprocal of the
// area the rasterizer uses shows through: vertices (256, 256 + h), (256 + w, 256 + h), (256, 256) in a 1024 × 1024
// target (window positions exact on the 1/256 grid), u = 0, 1, 0 and v = 1, 1, 0 (gradients 1/w and 1/h, numerators
// h and w). Triangle i writes rprobe.<i>.bin: the RG32Float values of window pixels x, y in [256, 768).
// Parameters (w, h) in rprobe.params.txt.
//
//   swiftc -O rprobe.swift -o rprobe && ./rprobe <directory>
//
// Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; float2 uv; };
vertex V tri(uint i [[vertex_id]], constant float4 *t [[buffer(0)]]) { V v; v.position = float4(t[i].xy, 0, 1); v.uv = t[i].zw; return v; }
fragment float4 out_uv(V v [[stage_in]]) { return float4(v.uv, 0, 1); }
"""
let library = try! device.makeLibrary(source: source, options: nil)
let p = MTLRenderPipelineDescriptor()
p.vertexFunction = library.makeFunction(name: "tri")
p.fragmentFunction = library.makeFunction(name: "out_uv")
p.colorAttachments[0].pixelFormat = .rg32Float
let state = try! device.makeRenderPipelineState(descriptor: p)
// widths and heights on the 1/256 grid, from a fixed generator; h = 512 for the first half (numerator a power of two)
var seed: UInt64 = 0x9E3779B97F4A7C15
func next() -> UInt64 { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed }
var params: [(Double, Double)] = []
for i in 0..<96 {
    let w = Double(200 * 256 + Int(next() % UInt64(300 * 256))) / 256
    let h = i < 48 ? 512.0 : Double(200 * 256 + Int(next() % UInt64(300 * 256))) / 256
    params.append((w, h))
}
try! params.map { "\($0.0) \($0.1)" }.joined(separator: "\n").write(toFile: "\(out)/rprobe.params.txt", atomically: true, encoding: .utf8)
func clip(_ x: Double, _ y: Double) -> (Float, Float) { (Float(x / 512 - 1), Float(1 - y / 512)) }
for (i, (w, h)) in params.enumerated() {
    let a = clip(256, 256 + h), b = clip(256 + w, 256 + h), c = clip(256, 256)
    let verts: [Float] = [a.0, a.1, 0, 1, b.0, b.1, 1, 1, c.0, c.1, 0, 0]
    let vb = device.makeBuffer(bytes: verts, length: verts.count * 4, options: .storageModeShared)!
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rg32Float, width: 1024, height: 1024, mipmapped: false)
    d.usage = [.renderTarget]
    d.storageMode = .shared
    let t = device.makeTexture(descriptor: d)!
    let rp = MTLRenderPassDescriptor()
    rp.colorAttachments[0].texture = t
    rp.colorAttachments[0].loadAction = .clear
    rp.colorAttachments[0].storeAction = .store
    let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
    e.setRenderPipelineState(state)
    e.setVertexBuffer(vb, offset: 0, index: 0)
    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    var data = Data(count: 512 * 512 * 8)
    data.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: 512 * 8, from: MTLRegionMake2D(256, 256, 512, 512), mipmapLevel: 0) }
    try! data.write(to: URL(fileURLWithPath: "\(out)/rprobe.\(i).bin"))
}
print("device \(device.name): done")
