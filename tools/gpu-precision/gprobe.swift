// gpu-precision gprobe: general triangles (vertices and attributes from a fixed generator) drawn one at a time into a
// 1024 × 1024 RG32Float target, to fit how a GPU sets up and evaluates interpolation planes. Triangle i writes
// gprobe.<i>.bin: the window rows y with y mod 32 in {0, 17} (64 rows of 1024 pixels, RG32Float), top to bottom.
// Vertices (clip x, y) and attributes (u, v) in gprobe.params.txt, one triangle a line.
//
//   swiftc -O gprobe.swift -o gprobe && ./gprobe <directory>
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
var seed: UInt64 = 0x243F6A8885A308D3
func next() -> UInt64 { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed }
func unit() -> Float { Float(next() >> 40) / Float(1 << 24) }   // [0, 1)
var lines: [String] = []
for i in 0..<64 {
    // attribute ranges: [0, 1), [0, 1000), offset [500, 501), and signed
    let scale: [(Float, Float)] = [(0, 1), (0, 1000), (500, 1), (-1, 2)]
    var verts: [Float] = []
    for _ in 0..<3 {
        verts.append(unit() * 1.9 - 0.95); verts.append(unit() * 1.9 - 0.95)
        let (o, s) = scale[i % 4]; verts.append(o + unit() * s)
        let (o2, s2) = scale[(i / 4) % 4]; verts.append(o2 + unit() * s2)
    }
    lines.append(verts.map { String($0.bitPattern, radix: 16) }.joined(separator: " "))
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
    var data = Data()
    for y in 0..<1024 where y % 32 == 0 || y % 32 == 17 {
        var row = Data(count: 1024 * 8)
        row.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: 1024 * 8, from: MTLRegionMake2D(0, y, 1024, 1), mipmapLevel: 0) }
        data.append(row)
    }
    try! data.write(to: URL(fileURLWithPath: "\(out)/gprobe.\(i).bin"))
}
try! lines.joined(separator: "\n").write(toFile: "\(out)/gprobe.params.txt", atomically: true, encoding: .utf8)
print("device \(device.name): done")
