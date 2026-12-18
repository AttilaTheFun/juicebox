// gpu-precision varying: interpolated vertex outputs (a float2 texture coordinate, perspective and not) and the
// fragment position, written by a fragment shader to RG32Float / RGBA32Float targets, for a quad drawn as a
// 4-vertex triangle strip with coordinates that are not powers of two, so a Mac's rasterizer can be compared.
//
//   swiftc -O varying.swift -o varying && ./varying <directory>
//
// Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 1056, H = 1216
let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; float2 uv; float2 flat_uv [[center_no_perspective]]; };
vertex V the_quad(uint i [[vertex_id]], constant float4 *q [[buffer(0)]]) {
    float2 c = float2(i & 1, i >> 1);
    V v;
    v.position = float4(mix(q[0].xy, q[0].zw, c), 0, 1);
    v.uv = mix(q[1].xy, q[1].zw, c);
    v.flat_uv = v.uv;
    return v;
}
fragment float4 out_uv(V v [[stage_in]]) { return float4(v.uv, v.flat_uv); }
fragment float4 out_pos(V v [[stage_in]]) { return v.position; }
"""
let library = try! device.makeLibrary(source: source, options: nil)
// the quad's corners in clip space and its texture coordinates (texels of a W x H texture, offset)
let q: [Float] = [-0.98765, -0.97531, 0.96543, 0.95321, 12.3456, 7.891, 1043.21, 1200.87]
let qb = device.makeBuffer(bytes: q, length: q.count * 4, options: .storageModeShared)!
for (fn, fmt, bpp) in [("out_uv", MTLPixelFormat.rgba32Float, 16), ("out_pos", .rgba32Float, 16)] {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: W, height: H, mipmapped: false)
    d.usage = [.renderTarget]
    d.storageMode = .shared
    let t = device.makeTexture(descriptor: d)!
    let p = MTLRenderPipelineDescriptor()
    p.vertexFunction = library.makeFunction(name: "the_quad")
    p.fragmentFunction = library.makeFunction(name: fn)
    p.colorAttachments[0].pixelFormat = fmt
    let state = try! device.makeRenderPipelineState(descriptor: p)
    let rp = MTLRenderPassDescriptor()
    rp.colorAttachments[0].texture = t
    rp.colorAttachments[0].loadAction = .clear
    rp.colorAttachments[0].storeAction = .store
    let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
    e.setRenderPipelineState(state)
    e.setVertexBuffer(qb, offset: 0, index: 0)
    e.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    var data = Data(count: W * H * bpp)
    data.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: W * bpp, from: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0) }
    try! data.write(to: URL(fileURLWithPath: "\(out)/varying.\(fn).bin"))
}
print("device \(device.name): done")
