// gpu-precision devcaps: what a Metal device says it supports (families, features, limits), one "key value" per line,
// so that a Mac's device and juicebox's (mtlvk) can be diffed. Only Metal's public API.
//
//   swiftc -O devcaps.swift -o devcaps && ./devcaps
import Foundation
import Metal

let d = MTLCreateSystemDefaultDevice()!
func p(_ k: String, _ v: Any) { print(k, v) }
p("name", d.name)
let families: [(String, MTLGPUFamily)] = [
    ("apple1", .apple1), ("apple2", .apple2), ("apple3", .apple3), ("apple4", .apple4), ("apple5", .apple5),
    ("apple6", .apple6), ("apple7", .apple7), ("apple8", .apple8), ("apple9", .apple9), ("apple10", .apple10),
    ("mac2", .mac2), ("common1", .common1), ("common2", .common2), ("common3", .common3), ("metal3", .metal3), ("metal4", .metal4),
]
for (n, f) in families { p("family.\(n)", d.supportsFamily(f)) }
p("hasUnifiedMemory", d.hasUnifiedMemory)
p("isLowPower", d.isLowPower)
p("isHeadless", d.isHeadless)
p("isRemovable", d.isRemovable)
p("location", d.location.rawValue)
p("readWriteTextureSupport", d.readWriteTextureSupport.rawValue)
p("argumentBuffersSupport", d.argumentBuffersSupport.rawValue)
p("supports32BitFloatFiltering", d.supports32BitFloatFiltering)
p("supports32BitMSAA", d.supports32BitMSAA)
p("supportsBCTextureCompression", d.supportsBCTextureCompression)
p("supportsQueryTextureLOD", d.supportsQueryTextureLOD)
p("supportsPullModelInterpolation", d.supportsPullModelInterpolation)
p("supportsShaderBarycentricCoordinates", d.supportsShaderBarycentricCoordinates)
p("supportsFunctionPointers", d.supportsFunctionPointers)
p("supportsFunctionPointersFromRender", d.supportsFunctionPointersFromRender)
p("supportsDynamicLibraries", d.supportsDynamicLibraries)
p("supportsRenderDynamicLibraries", d.supportsRenderDynamicLibraries)
p("supportsRaytracing", d.supportsRaytracing)
p("supportsRaytracingFromRender", d.supportsRaytracingFromRender)
p("supportsPrimitiveMotionBlur", d.supportsPrimitiveMotionBlur)
p("areRasterOrderGroupsSupported", d.areRasterOrderGroupsSupported)
p("areProgrammableSamplePositionsSupported", d.areProgrammableSamplePositionsSupported)
p("supportsDepth24Stencil8PixelFormat", d.isDepth24Stencil8PixelFormatSupported)
p("maxThreadsPerThreadgroup", d.maxThreadsPerThreadgroup)
p("maxThreadgroupMemoryLength", d.maxThreadgroupMemoryLength)
p("maxArgumentBufferSamplerCount", d.maxArgumentBufferSamplerCount)
p("maxBufferLength", d.maxBufferLength)
p("sparseTileSizeInBytes", d.sparseTileSizeInBytes)
p("maxTransferRate", d.maxTransferRate)
for n in [1, 2, 4, 8] { p("supportsTextureSampleCount.\(n)", d.supportsTextureSampleCount(n)) }
for (n, v) in [("vertex", MTLCounterSamplingPoint.atStageBoundary), ("draw", .atDrawBoundary), ("dispatch", .atDispatchBoundary), ("blit", .atBlitBoundary), ("tile", .atTileDispatchBoundary)] {
    p("supportsCounterSampling.\(n)", d.supportsCounterSampling(v))
}
// memoryless and other storage: can a render target be made with each mode
for (n, m) in [("shared", MTLStorageMode.shared), ("managed", .managed), ("private", .private), ("memoryless", .memoryless)] {
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rg16Float, width: 64, height: 64, mipmapped: false)
    td.usage = [.renderTarget]
    td.storageMode = m
    p("rendertarget.storage.\(n)", d.makeTexture(descriptor: td) != nil)
}
for f in [MTLPixelFormat.rg16Float, .rg32Float, .rgba16Float, .r8Unorm, .bgra8Unorm, .r16Float, .r32Float, .rgba32Float, .rg11b10Float, .rgb9e5Float] {
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: 64, height: 64, mipmapped: false)
    td.usage = [.renderTarget, .shaderRead]
    p("rendertarget.format.\(f.rawValue)", d.makeTexture(descriptor: td) != nil)
}
p("recommendedMaxWorkingSetSize>0", d.recommendedMaxWorkingSetSize > 0)
p("maximumConcurrentCompilationTaskCount", d.maximumConcurrentCompilationTaskCount)
