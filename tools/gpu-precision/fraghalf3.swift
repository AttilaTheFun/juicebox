// gpu-precision fraghalf3: half arithmetic in a fragment shader written to RGBA16Float and RG16Float render targets
// (not buffers), one operation set per target, so that how a render target's store sees a half result can be compared.
//
//   swiftc -O fraghalf3.swift -o fraghalf3 && ./fraghalf3 <directory>
//
// Writes <directory>/fraghalf.<kernel>.<format>.bin. Only Metal's public API, on inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 256, H = 256, N = W * H
let ops: [(String, String)] = [
    ("sobel", "half4(((a.x > 0.01h ? b.x * 2.0h : 0.0h) + a.y) + c.z, ((a.x > 0.01h ? b.x * 2.0h : 0.0h) + a.y) + c.z - (((c.x > 0.01h ? b.y * 2.0h : 0.0h) + a.z) + c.w), (b.z * 2.0h + a.w) + c.y, (a.y + c.z) + b.x * 2.0h)"),
    ("sum3", "half4((a.x + b.x) + c.x, a.y + (b.y + c.y), (a.z + c.z) + b.z, (b.w * 2.0h + a.w) + c.w)"),
    ("mul", "a * b"), ("mad", "a * b + c"), ("dot2", "half4(dot(a.xy, b.xy), dot(a.zw, b.zw), dot(a.xz, c.xz), dot(b.yw, c.yw))"),
    ("len", "half4(length(a.xy), length(b.xy), length(c.xy), length(a.zw))"),
    ("rsq", "half4(rsqrt(a.x + 1.0h), rsqrt(b.y + 2.0h), rsqrt(c.z + 0.5h), rsqrt(a.w + 0.25h))"),
    ("dist", "half4(dot(a.xy - b.xy, a.xy - b.xy) * rsqrt(dot(a.xy - b.xy, a.xy - b.xy)), min(fabs(a.x), fabs(b.y)), max(a.z, c.w), 0)"),
    ("div", "a / (b + 2.0h)"), ("add", "a + b"),
]
var source = """
#include <metal_stdlib>
using namespace metal;
struct V { float4 position [[position]]; };
vertex V full_screen(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V v; v.position = float4(p * 2 - 1, 0, 1); return v;
}

"""
for (name, expr) in ops {
    source += """
    fragment half4 f_\(name)(V v [[stage_in]], device const half4 *A [[buffer(0)]], device const half4 *B [[buffer(1)]],
                              device const half4 *C [[buffer(2)]]) {
        uint i = uint(v.position.y) * \(W) + uint(v.position.x);
        half4 a = A[i], b = B[i], c = C[i];
        return \(expr);
    }

    """
}
let library = try! device.makeLibrary(source: source, options: nil)
func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}
func halves(_ k: Int, _ scale: Float, _ offset: Float) -> MTLBuffer {
    let v = (0..<N * 4).map { Float16(unit($0, k) * scale + offset).bitPattern }
    return device.makeBuffer(bytes: v, length: N * 8, options: .storageModeShared)!
}
let bufs = [halves(1, 1, 0), halves(2, 3, -1), halves(3, 1, 0)]
for (name, _) in ops {
    for (format, bpp, fname) in [(MTLPixelFormat.rgba16Float, 8, "rgba16f"), (.rg16Float, 4, "rg16f")] {
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: W, height: H, mipmapped: false)
        d.usage = [.renderTarget, .shaderRead]
        d.storageMode = .shared
        let t = device.makeTexture(descriptor: d)!
        let p = MTLRenderPipelineDescriptor()
        p.vertexFunction = library.makeFunction(name: "full_screen")
        p.fragmentFunction = library.makeFunction(name: "f_" + name)
        p.colorAttachments[0].pixelFormat = format
        let state = try! device.makeRenderPipelineState(descriptor: p)
        let rp = MTLRenderPassDescriptor()
        rp.colorAttachments[0].texture = t
        rp.colorAttachments[0].loadAction = .clear
        rp.colorAttachments[0].storeAction = .store
        let cb = queue.makeCommandBuffer()!, e = cb.makeRenderCommandEncoder(descriptor: rp)!
        e.setRenderPipelineState(state)
        for (k, b) in bufs.enumerated() { e.setFragmentBuffer(b, offset: 0, index: k) }
        e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        var data = Data(count: N * bpp)
        data.withUnsafeMutableBytes { t.getBytes($0.baseAddress!, bytesPerRow: W * bpp, from: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0) }
        try! data.write(to: URL(fileURLWithPath: "\(out)/fraghalf.\(name).\(fname).bin"))
    }
}
print("device \(device.name): done")
