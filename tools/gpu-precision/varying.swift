// gpu-precision varying: interpolated vertex outputs (a float2 texture coordinate, perspective and not) and the
// fragment position, written by a fragment shader to RGBA32Float targets, so a Mac's rasterizer can be compared:
// quads drawn as 4-vertex triangle strips (axis-aligned, coordinates that are not powers of two) and single
// triangles that are not axis-aligned. The first quad writes varying.out_uv.bin and varying.out_pos.bin; every case
// writes varying.<case>.out_uv.bin (the cases below, varyfit.swift's too).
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
// a triangle of three vertices, each (x, y) in clip space and (u, v)
vertex V the_triangle(uint i [[vertex_id]], constant float4 *t [[buffer(0)]]) {
    V v;
    v.position = float4(t[i].xy, 0, 1);
    v.uv = t[i].zw;
    v.flat_uv = v.uv;
    return v;
}
fragment float4 out_uv(V v [[stage_in]]) { return float4(v.uv, v.flat_uv); }
fragment float4 out_pos(V v [[stage_in]]) { return v.position; }
"""
let library = try! device.makeLibrary(source: source, options: nil)
// each case: a quad's corners in clip space and its texture coordinates (`quad`), or a triangle's three vertices
// (x, y, u, v) (`triangle`); `quad1024` is a quad drawn through a 1024 x 1024 viewport at the origin, whose window
// positions are exact (clip ±0.5 is pixel 256 and 768), to separate the interpolation from the setup's rounding
let cases: [(String, String, [Float])] = [
    ("quad", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 12.3456, 7.891, 1043.21, 1200.87]),
    ("unit", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 0.0, 0.0, 1.0, 1.0]),
    ("reversed", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 1043.21, 1200.87, 12.3456, 7.891]),
    ("offset", "quad", [-0.98765, -0.97531, 0.96543, 0.95321, 5012.3456, 4007.891, 6043.21, 5200.87]),
    ("small", "quad", [-0.31234, -0.20987, 0.27654, 0.33321, 3.25, 1.5, 515.75, 401.125]),
    ("tri_a", "triangle", [-0.9123, -0.8456, 10.5, 20.25, 0.8765, -0.6123, 900.75, 50.5, -0.1234, 0.9345, 300.125, 1100.0]),
    ("tri_b", "triangle", [0.95, 0.9, 0.0, 0.0, -0.95, 0.31, 1.0, 0.25, 0.12, -0.97, 0.5, 1.0]),
    ("p2", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 512.0, 512.0]),
    ("p2_frac", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.1, 0.3, 512.1, 512.3]),
    ("p2_shift", "quad1024", [-0.5 + 1.0 / 131072, -0.5 + 3.0 / 131072, 0.5 + 1.0 / 131072, 0.5 + 3.0 / 131072, 0.0, 0.0, 512.0, 512.0]),
    ("p2_unit", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("p2_d", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 512.1, 512.1]),
    ("p2_d2", "quad1024", [-0.5, -0.5, 0.5, 0.5, 0.0, 0.0, 500.3, 300.7]),
    // exact window positions, widths that aren't powers of two (gradients like 1/500 not representable)
    ("g500", "quad1024", [-0.5, -0.5, 0.4765625, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("g300", "quad1024", [-0.5, -0.25, 0.0859375, 0.5, 0.0, 0.0, 1.0, 1.0]),
    ("g300o", "quad1024", [-0.5, -0.25, 0.0859375, 0.5, 0.3, 0.7, 1.3, 1.7]),
]
for (name, kind, q) in cases {
    let qb = device.makeBuffer(bytes: q, length: q.count * 4, options: .storageModeShared)!
    let outputs: [(String, String)] = name == "quad"
        ? [("out_uv", "varying.out_uv.bin"), ("out_pos", "varying.out_pos.bin"), ("out_uv", "varying.quad.out_uv.bin")]
        : [("out_uv", "varying.\(name).out_uv.bin")]
    for (fn, file) in outputs {
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba32Float, width: W, height: H, mipmapped: false)
        d.usage = [.renderTarget]
        d.storageMode = .shared
        let t = device.makeTexture(descriptor: d)!
        let p = MTLRenderPipelineDescriptor()
        p.vertexFunction = library.makeFunction(name: kind == "triangle" ? "the_triangle" : "the_quad")
        p.fragmentFunction = library.makeFunction(name: fn)
        p.colorAttachments[0].pixelFormat = .rgba32Float
        let state = try! device.makeRenderPipelineState(descriptor: p)
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = t
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].storeAction = .store
        let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
        e.setRenderPipelineState(state)
        e.setVertexBuffer(qb, offset: 0, index: 0)
        if kind == "quad1024" { e.setViewport(MTLViewport(originX: 0, originY: 0, width: 1024, height: 1024, znear: 0, zfar: 1)) }
        e.drawPrimitives(type: kind == "triangle" ? .triangle : .triangleStrip, vertexStart: 0, vertexCount: kind == "triangle" ? 3 : 4)
        e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        var data = Data(count: W * H * 16)
        data.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: W * 16, from: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0) }
        try! data.write(to: URL(fileURLWithPath: "\(out)/\(file)"))
    }
}
print("device \(device.name): done")
