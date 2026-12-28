// What a sampler gives between two mipmap levels of one color each: sRGB and plain 8-bit, for 24 pairs of codes, at every 1/512
// of a level. Raw floats on standard output's file: xcrun swiftc -O -o between levels-between.swift && ./between out.bin
import Metal
import Foundation
let device = MTLCreateSystemDefaultDevice()!, queue = device.makeCommandQueue()!
let lib = try! device.makeLibrary(source: """
#include <metal_stdlib>
using namespace metal;
kernel void go(texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]], device float4 *o [[buffer(0)]], uint i [[thread_position_in_grid]]) { o[i] = t.sample(s, float2(0.5), level(float(i) / 512)); }
""", options: nil)
let pipe = try! device.makeComputePipelineState(function: lib.makeFunction(name: "go")!)
let sd = MTLSamplerDescriptor(); sd.minFilter = .linear; sd.magFilter = .linear; sd.mipFilter = .linear
let sampler = device.makeSamplerState(descriptor: sd)!
var out = Data()
for format in [MTLPixelFormat.rgba8Unorm_srgb, .rgba8Unorm] {
    for pair in 0..<24 {
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format, width: 4, height: 4, mipmapped: true); d.mipmapLevelCount = 2; d.usage = .shaderRead; d.storageMode = .shared
        let t = device.makeTexture(descriptor: d)!
        for l in 0..<2 {
            let n = 4 >> l, c = (0..<4).map { UInt8(truncatingIfNeeded: (pair * 4 + $0) * 37 &* (l * 90 + 1) &+ l * 101 &+ pair * pair) }
            let b = (0..<n * n).flatMap { _ in c }; t.replace(region: MTLRegionMake2D(0, 0, n, n), mipmapLevel: l, withBytes: b, bytesPerRow: n * 4)
            out.append(contentsOf: c)
        }
        let o = device.makeBuffer(length: 513 * 16, options: .storageModeShared)!, cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
        e.setComputePipelineState(pipe); e.setTexture(t, index: 0); e.setSamplerState(sampler, index: 0); e.setBuffer(o, offset: 0, index: 0)
        e.dispatchThreads(MTLSize(width: 513, height: 1, depth: 1), threadsPerThreadgroup: MTLSize(width: 32, height: 1, depth: 1)); e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
        out.append(Data(bytes: o.contents(), count: 513 * 16))
    }
}
try! out.write(to: URL(fileURLWithPath: CommandLine.arguments[1])); print("\(device.name): \(out.count) bytes")
