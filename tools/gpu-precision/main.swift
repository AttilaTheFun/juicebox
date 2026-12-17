// gpu-precision: what a GPU computes, measured black-box, for comparing a Mac's GPU with juicebox's (mtlvk) bit for bit.
//
//   swiftc -O main.swift -o gpu-precision && ./gpu-precision [<directory for each test's bytes>] > out.txt
//
// Each test draws or dispatches over a grid of inputs and prints its outputs' bits (half floats as hex), one line a
// test, then a digest of all of it. Run it on a Mac and in juicebox; `diff` the two: a line that differs names the
// operation whose rounding differs. Nothing here is taken from any of Apple's shaders: only Metal's public API, on
// inputs we choose.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!

let source = """
#include <metal_stdlib>
using namespace metal;

struct V { float4 position [[position]]; float2 uv; };

vertex V full_screen(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V v; v.position = float4(p * 2 - 1, 0, 1); v.uv = float2(p.x, 1 - p.y); return v;
}

// a constant color per pixel: the grid's source colors, chosen from the pixel's position
fragment half4 grid_color(V v [[stage_in]], constant float &salt [[buffer(0)]]) {
    float2 p = floor(v.position.xy);
    float r = fract(p.x * 0.0173 + p.y * 0.0311 + salt);
    float g = fract(p.x * 0.0419 + p.y * 0.0067 + salt * 2);
    float b = fract(p.x * 0.0071 + p.y * 0.0523 + salt * 3);
    float a = fract(p.x * 0.0287 + p.y * 0.0139 + salt * 5);
    return half4(half(r), half(g), half(b), half(a));
}

fragment float4 grid_color_f(V v [[stage_in]], constant float &salt [[buffer(0)]]) {
    float2 p = floor(v.position.xy);
    return float4(fract(p.x * 0.0173 + p.y * 0.0311 + salt), fract(p.x * 0.0419 + p.y * 0.0067 + salt * 2),
                  fract(p.x * 0.0071 + p.y * 0.0523 + salt * 3), fract(p.x * 0.0287 + p.y * 0.0139 + salt * 5));
}

// a texture sampled at the pixel's uv, scaled (minification and magnification both)
fragment half4 sample_tex(V v [[stage_in]], texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]],
                          constant float &scale [[buffer(0)]]) {
    return t.sample(s, v.uv * scale + 0.013);
}

fragment float4 sample_tex_f(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],
                             constant float &scale [[buffer(0)]]) {
    return t.sample(s, v.uv * scale + 0.013);
}

// half arithmetic: products, sums, divisions, mixes, square roots, exp and pow of the grid's values
kernel void half_ops(device const half4 *in [[buffer(0)]], device half4 *out [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    half4 a = in[i], b = in[(i * 7 + 3) % 4096];
    out[i * 8 + 0] = a * b;
    out[i * 8 + 1] = a + b * half(0.5h);
    out[i * 8 + 2] = a / (b + half(0.25h));
    out[i * 8 + 3] = mix(a, b, a.w);
    out[i * 8 + 4] = sqrt(a);
    out[i * 8 + 5] = exp(a);
    out[i * 8 + 6] = pow(a, half(2.2h));
    out[i * 8 + 7] = fma(a, b, a);
}
"""

let library = try! device.makeLibrary(source: source, options: nil)
func fn(_ name: String) -> MTLFunction { library.makeFunction(name: name)! }

var report: [String] = []
// each test's bytes too, into this directory, if one is named: for a closer look where a line differs
let dump = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : nil
func emit(_ name: String, _ bytes: Data) {
    if let dump { try! bytes.write(to: URL(fileURLWithPath: dump + "/" + name + ".bin")) }
    // a line per test: its size and the bytes' digest, then (for the first differing search) the first 64 bytes
    var h: UInt64 = 1469598103934665603
    for b in bytes { h = (h ^ UInt64(b)) &* 1099511628211 }
    report.append("\(name) \(bytes.count) \(String(h, radix: 16))")
}

func texture(_ format: MTLPixelFormat, _ w: Int, _ h: Int) -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: w, height: h, mipmapped: false)
    d.usage = [.renderTarget, .shaderRead]
    d.storageMode = .shared
    return device.makeTexture(descriptor: d)!
}

func read(_ t: MTLTexture, bytesPerPixel: Int) -> Data {
    var data = Data(count: t.width * t.height * bytesPerPixel)
    data.withUnsafeMutableBytes { p in
        t.getBytes(p.baseAddress!, bytesPerRow: t.width * bytesPerPixel, from: MTLRegionMake2D(0, 0, t.width, t.height), mipmapLevel: 0)
    }
    return data
}

/// Draws `fragment` into `target` (cleared to `clear`), with `blend` (source over, as compositing does) or none.
func draw(_ fragment: String, into target: MTLTexture, clear: MTLClearColor, blend: Bool, premultiplied: Bool = false,
          salt: Float, texture: MTLTexture? = nil, sampler: MTLSamplerState? = nil) {
    let p = MTLRenderPipelineDescriptor()
    p.vertexFunction = fn("full_screen")
    p.fragmentFunction = fn(fragment)
    p.colorAttachments[0].pixelFormat = target.pixelFormat
    if blend {
        let a = p.colorAttachments[0]!
        a.isBlendingEnabled = true
        a.sourceRGBBlendFactor = premultiplied ? .one : .sourceAlpha
        a.destinationRGBBlendFactor = .oneMinusSourceAlpha
        a.sourceAlphaBlendFactor = .one
        a.destinationAlphaBlendFactor = .oneMinusSourceAlpha
    }
    let state = try! device.makeRenderPipelineState(descriptor: p)
    let pass = MTLRenderPassDescriptor()
    pass.colorAttachments[0].texture = target
    pass.colorAttachments[0].loadAction = .clear
    pass.colorAttachments[0].clearColor = clear
    pass.colorAttachments[0].storeAction = .store
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeRenderCommandEncoder(descriptor: pass)!
    e.setRenderPipelineState(state)
    var s = salt
    e.setFragmentBytes(&s, length: 4, index: 0)
    if let texture { e.setFragmentTexture(texture, index: 0) }
    if let sampler { e.setFragmentSamplerState(sampler, index: 0) }
    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
}

let n = 256
// 1. a color written as is: half and float shaders into RGBA16Float, BGRA8Unorm, RGBA8Unorm_sRGB
for (fragment, fname) in [("grid_color", "h"), ("grid_color_f", "f")] {
    for (format, bpp, name) in [(MTLPixelFormat.rgba16Float, 8, "rgba16f"), (.bgra8Unorm, 4, "bgra8"), (.rgba8Unorm_srgb, 4, "rgba8srgb")] {
        let t = texture(format, n, n)
        draw(fragment, into: t, clear: MTLClearColor(), blend: false, salt: 0.1)
        emit("write.\(fname).\(name)", read(t, bytesPerPixel: bpp))
    }
}
// 2. source over onto a background, straight and premultiplied, into the same formats
for premultiplied in [false, true] {
    for (format, bpp, name) in [(MTLPixelFormat.rgba16Float, 8, "rgba16f"), (.bgra8Unorm, 4, "bgra8"), (.rgba8Unorm_srgb, 4, "rgba8srgb")] {
        let t = texture(format, n, n)
        draw("grid_color", into: t, clear: MTLClearColor(red: 0.0706, green: 0.0824, blue: 0.1059, alpha: 1), blend: true,
             premultiplied: premultiplied, salt: 0.3)
        emit("over\(premultiplied ? ".pre" : "").\(name)", read(t, bytesPerPixel: bpp))
    }
}
// 3. sampling an RGBA16Float texture (the grid's colors) with linear filtering, scaled up and down, half and float
let src = texture(.rgba16Float, 1024, 1024)
draw("grid_color_f", into: src, clear: MTLClearColor(), blend: false, salt: 0.7)
for (minMag, mname) in [(MTLSamplerMinMagFilter.linear, "linear"), (.nearest, "nearest")] {
    let sd = MTLSamplerDescriptor()
    sd.minFilter = minMag
    sd.magFilter = minMag
    sd.sAddressMode = .clampToEdge
    sd.tAddressMode = .clampToEdge
    let sampler = device.makeSamplerState(descriptor: sd)!
    for scale: Float in [0.117, 1.0, 3.3] {
        for (fragment, fname) in [("sample_tex", "h"), ("sample_tex_f", "f")] {
            let t = texture(.rgba16Float, 120, 120)
            draw(fragment, into: t, clear: MTLClearColor(), blend: false, salt: scale, texture: src, sampler: sampler)
            emit("sample.\(mname).\(scale).\(fname)", read(t, bytesPerPixel: 8))
        }
    }
}
// 4. half arithmetic in a kernel
do {
    var input = [UInt16](repeating: 0, count: 4096 * 4)
    for i in 0..<input.count {
        let x = Float((i * 2654435761) % 1_000_003) / 1_000_003.0
        input[i] = Float16(x).bitPattern
    }
    let inBuffer = device.makeBuffer(bytes: input, length: input.count * 2, options: .storageModeShared)!
    let outBuffer = device.makeBuffer(length: 4096 * 8 * 8, options: .storageModeShared)!
    let pipeline = try! device.makeComputePipelineState(function: fn("half_ops"))
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(pipeline)
    e.setBuffer(inBuffer, offset: 0, index: 0)
    e.setBuffer(outBuffer, offset: 0, index: 1)
    e.dispatchThreads(MTLSize(width: 4096, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
    let out = Data(bytes: outBuffer.contents(), count: outBuffer.length)
    // per operation (8 of them, interleaved)
    for op in 0..<8 {
        var d = Data()
        for i in 0..<4096 { d.append(out.subdata(in: (i * 8 + op) * 8..<(i * 8 + op) * 8 + 8)) }
        emit("half_op\(op)", d)
    }
}

print("device \(device.name)")
for line in report { print(line) }
