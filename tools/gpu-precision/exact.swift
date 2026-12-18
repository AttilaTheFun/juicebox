// gpu-precision exact: one GPU operation at a time, on inputs uploaded bit for bit, so that a Mac's GPU and juicebox's
// (mtlvk) can be compared, and each compared with rounding models on the CPU (analyze.py).
//
//   swiftc -O exact.swift -o exact && ./exact <directory>
//
// Writes <directory>/<test>.bin: each test's outputs, raw. Inputs are made from a fixed integer sequence (no float
// math on the GPU but the operation under test), and every result is read back from a texture or buffer whose format
// holds it exactly (RGBA32Float) unless the store's own rounding is what is measured. Only Metal's public API, on
// inputs we choose: nothing here comes from any of Apple's shaders.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = CommandLine.arguments[1]
let W = 128, H = 128, N = W * H

let source = """
#include <metal_stdlib>
using namespace metal;

struct V { float4 position [[position]]; };

vertex V full_screen(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V v; v.position = float4(p * 2 - 1, 0, 1); return v;
}

// the source texture's texel at this pixel, unchanged
fragment half4 copy_half(V v [[stage_in]], texture2d<half, access::read> t [[texture(0)]]) {
    return t.read(uint2(v.position.xy));
}
fragment float4 copy_float(V v [[stage_in]], texture2d<float, access::read> t [[texture(0)]]) {
    return t.read(uint2(v.position.xy));
}

// a sample of texture 0 at the coordinates buffer 0 holds for this pixel
fragment float4 sample_at(V v [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],
                          device const float2 *uv [[buffer(0)]]) {
    uint2 p = uint2(v.position.xy);
    return t.sample(s, uv[p.y * \(W) + p.x]);
}
fragment half4 sample_at_half(V v [[stage_in]], texture2d<half> t [[texture(0)]], sampler s [[sampler(0)]],
                              device const float2 *uv [[buffer(0)]]) {
    uint2 p = uint2(v.position.xy);
    return t.sample(s, uv[p.y * \(W) + p.x]);
}

// arithmetic on buffer inputs: float a*b+c (contraction), and half mix, fma, exp, a*b+c
kernel void float_ops(device const float4 *a [[buffer(0)]], device const float4 *b [[buffer(1)]], device const float4 *c [[buffer(2)]],
                      device float4 *o [[buffer(3)]], uint i [[thread_position_in_grid]]) {
    o[i * 4 + 0] = a[i] * b[i] + c[i];
    o[i * 4 + 1] = fma(a[i], b[i], c[i]);
    o[i * 4 + 2] = mix(a[i], b[i], c[i]);
    o[i * 4 + 3] = a[i] * (1.0f - c[i]) + b[i] * c[i];
}
kernel void half_ops(device const half4 *a [[buffer(0)]], device const half4 *b [[buffer(1)]], device const half4 *c [[buffer(2)]],
                     device half4 *o [[buffer(3)]], uint i [[thread_position_in_grid]]) {
    o[i * 6 + 0] = a[i] * b[i] + c[i];
    o[i * 6 + 1] = fma(a[i], b[i], c[i]);
    o[i * 6 + 2] = mix(a[i], b[i], c[i]);
    o[i * 6 + 3] = a[i] * (1.0h - c[i]) + b[i] * c[i];
    o[i * 6 + 4] = exp(a[i]);
    o[i * 6 + 5] = half4(float4(a[i]) * float4(b[i]));
}

// more operations, one per output slot, float and half alike (ops2)
#define OPS2(T, T4, ONE) \
    o[i * 24 + 0] = T4(dot(a[i], b[i])); \
    o[i * 24 + 1] = T4(length(a[i])); \
    o[i * 24 + 2] = normalize(a[i] + T4(ONE)); \
    o[i * 24 + 3] = rsqrt(a[i] + T4(ONE)); \
    o[i * 24 + 4] = sqrt(a[i]); \
    o[i * 24 + 5] = exp2(b[i]); \
    o[i * 24 + 6] = log2(a[i] + T4(ONE)); \
    o[i * 24 + 7] = pow(a[i], c[i] * T4(3)); \
    o[i * 24 + 8] = sin(b[i] * T4(3)); \
    o[i * 24 + 9] = cos(b[i] * T4(3)); \
    o[i * 24 + 10] = smoothstep(T4(0.2), T4(0.8), a[i]); \
    o[i * 24 + 11] = saturate(b[i]); \
    o[i * 24 + 12] = fract(b[i] * T4(7)); \
    o[i * 24 + 13] = a[i] + b[i] * c[i]; \
    o[i * 24 + 14] = c[i] + a[i] * b[i]; \
    o[i * 24 + 15] = a[i] * b[i] - c[i]; \
    o[i * 24 + 16] = c[i] - a[i] * b[i]; \
    o[i * 24 + 17] = a[i] * b[i] + c[i] * a[i]; \
    o[i * 24 + 18] = (a[i] + b[i]) * c[i] + a[i]; \
    o[i * 24 + 19] = a[i] / (b[i] + T4(2)); \
    o[i * 24 + 20] = T4(ONE) / (a[i] + T4(ONE)); \
    o[i * 24 + 21] = exp(b[i]); \
    o[i * 24 + 22] = log(a[i] + T4(ONE)); \
    o[i * 24 + 23] = clamp(a[i] * T4(3) - b[i], T4(0), T4(ONE));
kernel void float_ops2(device const float4 *a [[buffer(0)]], device const float4 *b [[buffer(1)]], device const float4 *c [[buffer(2)]],
                       device float4 *o [[buffer(3)]], uint i [[thread_position_in_grid]]) { OPS2(float, float4, 1.0f) }
kernel void half_ops2(device const half4 *a [[buffer(0)]], device const half4 *b [[buffer(1)]], device const half4 *c [[buffer(2)]],
                      device half4 *o [[buffer(3)]], uint i [[thread_position_in_grid]]) { OPS2(half, half4, 1.0h) }
"""

let library = try! device.makeLibrary(source: source, options: nil)
func fn(_ name: String) -> MTLFunction { library.makeFunction(name: name)! }

func save(_ name: String, _ data: Data) { try! data.write(to: URL(fileURLWithPath: out + "/" + name + ".bin")) }

/// A deterministic value in [0, 1] for index i and stream k (integers only).
func unit(_ i: Int, _ k: Int) -> Float {
    let x = UInt32(truncatingIfNeeded: (i &* 2654435761) ^ (k &* 40503) ^ (i >> 3)) % 65521
    return Float(x) / 65520
}

func texture(_ format: MTLPixelFormat, _ w: Int, _ h: Int, usage: MTLTextureUsage = [.renderTarget, .shaderRead]) -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: w, height: h, mipmapped: false)
    d.usage = usage
    d.storageMode = .shared
    return device.makeTexture(descriptor: d)!
}

func upload<T>(_ t: MTLTexture, _ values: [T], bytesPerPixel: Int) {
    values.withUnsafeBytes { p in
        t.replace(region: MTLRegionMake2D(0, 0, t.width, t.height), mipmapLevel: 0, withBytes: p.baseAddress!, bytesPerRow: t.width * bytesPerPixel)
    }
}

func read(_ t: MTLTexture, bytesPerPixel: Int) -> Data {
    var data = Data(count: t.width * t.height * bytesPerPixel)
    data.withUnsafeMutableBytes { p in
        t.getBytes(p.baseAddress!, bytesPerRow: t.width * bytesPerPixel, from: MTLRegionMake2D(0, 0, t.width, t.height), mipmapLevel: 0)
    }
    return data
}

/// Draws `fragment` reading `input` into `target`, whose contents are first `initial` (uploaded) or cleared, blended
/// with `blend` (source and destination factors for color and alpha) or not.
func draw(_ fragment: String, input: MTLTexture, into target: MTLTexture, initial: Data?, blend: (MTLBlendFactor, MTLBlendFactor)?,
          sampler: MTLSamplerState? = nil, buffer: MTLBuffer? = nil) {
    let p = MTLRenderPipelineDescriptor()
    p.vertexFunction = fn("full_screen")
    p.fragmentFunction = fn(fragment)
    p.colorAttachments[0].pixelFormat = target.pixelFormat
    if let (s, d) = blend {
        let a = p.colorAttachments[0]!
        a.isBlendingEnabled = true
        a.sourceRGBBlendFactor = s
        a.destinationRGBBlendFactor = d
        a.sourceAlphaBlendFactor = s == .sourceAlpha ? .one : s
        a.destinationAlphaBlendFactor = d
    }
    let state = try! device.makeRenderPipelineState(descriptor: p)
    if let initial {
        initial.withUnsafeBytes { b in
            target.replace(region: MTLRegionMake2D(0, 0, target.width, target.height), mipmapLevel: 0, withBytes: b.baseAddress!,
                           bytesPerRow: initial.count / target.height)
        }
    }
    let pass = MTLRenderPassDescriptor()
    pass.colorAttachments[0].texture = target
    pass.colorAttachments[0].loadAction = initial == nil ? .clear : .load
    pass.colorAttachments[0].storeAction = .store
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeRenderCommandEncoder(descriptor: pass)!
    e.setRenderPipelineState(state)
    e.setFragmentTexture(input, index: 0)
    if let sampler { e.setFragmentSamplerState(sampler, index: 0) }
    if let buffer { e.setFragmentBuffer(buffer, offset: 0, index: 0) }
    e.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
}

// inputs: A (source colors; alpha too) and B (destination), as halves and as floats
let aHalf = (0..<N * 4).map { Float16(unit($0, 1)).bitPattern }
let bHalf = (0..<N * 4).map { Float16(unit($0, 2)).bitPattern }
let aFloat = (0..<N * 4).map { unit($0, 1) }
let srcHalf = texture(.rgba16Float, W, H, usage: [.shaderRead])
upload(srcHalf, aHalf, bytesPerPixel: 8)
let srcFloat = texture(.rgba32Float, W, H, usage: [.shaderRead])
upload(srcFloat, aFloat, bytesPerPixel: 16)
let bHalfData = bHalf.withUnsafeBytes { Data($0) }

// 1. stores: half and float values into unorm8, sRGB 8 and half targets
for (fragment, input, iname) in [("copy_half", srcHalf, "h"), ("copy_float", srcFloat, "f")] {
    for (format, bpp, name) in [(MTLPixelFormat.bgra8Unorm, 4, "bgra8"), (.rgba8Unorm_srgb, 4, "rgba8srgb"), (.rgba16Float, 8, "rgba16f")] {
        let t = texture(format, W, H)
        draw(fragment, input: input, into: t, initial: nil, blend: nil)
        save("store.\(iname).\(name)", read(t, bytesPerPixel: bpp))
    }
}
// 2. blending onto B (uploaded) in RGBA16Float: source over (straight, premultiplied), additive, multiply by one-minus
for (s, d, name) in [(MTLBlendFactor.sourceAlpha, MTLBlendFactor.oneMinusSourceAlpha, "over"), (.one, .oneMinusSourceAlpha, "over_pre"),
                     (.one, .one, "add"), (.destinationColor, .zero, "multiply")] {
    let t = texture(.rgba16Float, W, H)
    draw("copy_half", input: srcHalf, into: t, initial: bHalfData, blend: (s, d))
    save("blend.\(name).rgba16f", read(t, bytesPerPixel: 8))
}
// the same blends into BGRA8 (B's bytes: its halves' top bytes, as unorm8)
let b8 = Data((0..<N * 4).map { UInt8(truncatingIfNeeded: Int(unit($0, 2) * 255)) })
for (s, d, name) in [(MTLBlendFactor.sourceAlpha, MTLBlendFactor.oneMinusSourceAlpha, "over"), (.one, .oneMinusSourceAlpha, "over_pre")] {
    let t = texture(.bgra8Unorm, W, H)
    draw("copy_half", input: srcHalf, into: t, initial: b8, blend: (s, d))
    save("blend.\(name).bgra8", read(t, bytesPerPixel: 4))
}
// 3. linear and nearest sampling of A (half and float textures) at coordinates from a buffer, read as floats
let coords = (0..<N).flatMap { i -> [Float] in [unit(i, 5) * 1.2 - 0.1, unit(i, 6) * 1.2 - 0.1] }
let coordBuffer = device.makeBuffer(bytes: coords, length: coords.count * 4, options: .storageModeShared)!
for (minMag, mname) in [(MTLSamplerMinMagFilter.linear, "linear"), (.nearest, "nearest")] {
    let sd = MTLSamplerDescriptor()
    sd.minFilter = minMag
    sd.magFilter = minMag
    sd.sAddressMode = .clampToEdge
    sd.tAddressMode = .clampToEdge
    let sampler = device.makeSamplerState(descriptor: sd)!
    for (input, iname) in [(srcHalf, "rgba16f"), (srcFloat, "rgba32f")] {
        let t = texture(.rgba32Float, W, H)
        draw("sample_at", input: input, into: t, initial: nil, blend: nil, sampler: sampler, buffer: coordBuffer)
        save("sample.\(mname).\(iname)", read(t, bytesPerPixel: 16))
    }
    let t = texture(.rgba16Float, W, H)
    draw("sample_at_half", input: srcHalf, into: t, initial: nil, blend: nil, sampler: sampler, buffer: coordBuffer)
    save("sample.\(mname).rgba16f.half", read(t, bytesPerPixel: 8))
}
// 4. arithmetic
func run(_ kernel: String, _ inputs: [MTLBuffer], outputLength: Int) -> Data {
    let o = device.makeBuffer(length: outputLength, options: .storageModeShared)!
    let pipeline = try! device.makeComputePipelineState(function: fn(kernel))
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(pipeline)
    for (k, b) in inputs.enumerated() { e.setBuffer(b, offset: 0, index: k) }
    e.setBuffer(o, offset: 0, index: inputs.count)
    e.dispatchThreads(MTLSize(width: N, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
    return Data(bytes: o.contents(), count: outputLength)
}
let fa = device.makeBuffer(bytes: aFloat, length: N * 16, options: .storageModeShared)!
let fb = device.makeBuffer(bytes: (0..<N * 4).map { unit($0, 2) * 3 - 1 }, length: N * 16, options: .storageModeShared)!
let fc = device.makeBuffer(bytes: (0..<N * 4).map { unit($0, 3) }, length: N * 16, options: .storageModeShared)!
save("ops.float", run("float_ops", [fa, fb, fc], outputLength: N * 16 * 4))
let ha = device.makeBuffer(bytes: aHalf, length: N * 8, options: .storageModeShared)!
let hb = device.makeBuffer(bytes: (0..<N * 4).map { Float16(unit($0, 2) * 3 - 1).bitPattern }, length: N * 8, options: .storageModeShared)!
let hc = device.makeBuffer(bytes: (0..<N * 4).map { Float16(unit($0, 3)).bitPattern }, length: N * 8, options: .storageModeShared)!
save("ops.half", run("half_ops", [ha, hb, hc], outputLength: N * 8 * 6))
save("ops2.float", run("float_ops2", [fa, fb, fc], outputLength: N * 16 * 24))
save("ops2.half", run("half_ops2", [ha, hb, hc], outputLength: N * 8 * 24))
print("device \(device.name): \(try! FileManager.default.contentsOfDirectory(atPath: out).count) tests written")
