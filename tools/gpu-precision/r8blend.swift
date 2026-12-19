// gpu-precision r8blend: blending into an R8Unorm (and RG8Unorm, RGBA8Unorm, BGRA8Unorm) target: source x one + destination x
// (one - source colour), and source over, from half and float fragment outputs.
//
//   swiftc -O r8blend.swift -o r8blend && ./r8blend <directory>
//
// Writes <directory>/r8blend.<case>.bin. Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 256, H = 256, N = W * H
let source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; };
vertex V full_screen(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V v; v.position = float4(p * 2 - 1, 0, 1); return v;
}
fragment half4 src_half(V v [[stage_in]], device const half4 *A [[buffer(0)]]) {
    return A[uint(v.position.y) * \(W) + uint(v.position.x)];
}
fragment float4 src_float(V v [[stage_in]], device const float4 *A [[buffer(1)]]) {
    return A[uint(v.position.y) * \(W) + uint(v.position.x)];
}
"""
let library = try! device.makeLibrary(source: source, options: nil)
func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}
let ah = (0..<N * 4).map { Float16(unit($0, 1)).bitPattern }
let af = (0..<N * 4).map { unit($0, 1) }
let hb = device.makeBuffer(bytes: ah, length: N * 8, options: .storageModeShared)!
let fb = device.makeBuffer(bytes: af, length: N * 16, options: .storageModeShared)!
let dst = (0..<N * 4).map { UInt8(truncatingIfNeeded: Int(unit($0, 2) * 255)) }
for (fmt, bpp, fname) in [(MTLPixelFormat.r8Unorm, 1, "r8"), (.rg8Unorm, 2, "rg8"), (.rgba8Unorm, 4, "rgba8"), (.bgra8Unorm, 4, "bgra8")] {
    for (frag, sname) in [("src_half", "h"), ("src_float", "f")] {
        for (s, d, bname) in [(MTLBlendFactor.one, MTLBlendFactor.oneMinusSourceColor, "screen"), (.sourceAlpha, .oneMinusSourceAlpha, "over"), (.one, .one, "add")] {
            let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: W, height: H, mipmapped: false)
            td.usage = [.renderTarget, .shaderRead]
            td.storageMode = .shared
            let t = device.makeTexture(descriptor: td)!
            dst.withUnsafeBytes { t.replace(region: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: W * bpp) }
            let p = MTLRenderPipelineDescriptor()
            p.vertexFunction = library.makeFunction(name: "full_screen")
            p.fragmentFunction = library.makeFunction(name: frag)
            p.colorAttachments[0].pixelFormat = fmt
            p.colorAttachments[0].isBlendingEnabled = true
            p.colorAttachments[0].sourceRGBBlendFactor = s
            p.colorAttachments[0].destinationRGBBlendFactor = d
            p.colorAttachments[0].sourceAlphaBlendFactor = s
            p.colorAttachments[0].destinationAlphaBlendFactor = d
            let state = try! device.makeRenderPipelineState(descriptor: p)
            let rp = MTLRenderPassDescriptor()
            rp.colorAttachments[0].texture = t
            rp.colorAttachments[0].loadAction = .load
            rp.colorAttachments[0].storeAction = .store
            let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
            e.setRenderPipelineState(state)
            e.setFragmentBuffer(hb, offset: 0, index: 0)
            e.setFragmentBuffer(fb, offset: 0, index: 1)
            e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
            var data = Data(count: N * bpp)
            data.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: W * bpp, from: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0) }
            try! data.write(to: URL(fileURLWithPath: "\(out)/r8blend.\(fname).\(sname).\(bname).bin"))
        }
    }
}
print("device \(device.name): done")
