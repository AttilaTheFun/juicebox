// gpu-precision replay: draws one pipeline again, alone, from what drawcapture.m recorded (draw-<k>.txt and its files),
// with Metal's public API: the same library (by its path, the same file on a Mac and under juicebox), functions,
// attachments, bound bytes, buffers, textures and draw. Writes colour attachment 0 after the draw.
//
//   swiftc -O replay.swift -o replay && ./replay <capture directory> <k> <out.raw> [library path]
//
// The attachments start cleared to zero (the draw's own pixels don't depend on them: no blending), so compare only the
// pixels it draws.
import Foundation
import Metal

let args = CommandLine.arguments
let dir = URL(fileURLWithPath: args[1])
let k = args[2]
let outPath = args[3]
let device = MTLCreateSystemDefaultDevice()!
let text = try! String(contentsOf: dir.appendingPathComponent("draw-\(k).txt"), encoding: .utf8)
let lines = text.split(separator: "\n").map { $0.split(separator: " ").map(String.init) }
func line(_ head: String) -> [String]? { lines.first { $0.first == head } }
func all(_ head: String) -> [[String]] { lines.filter { $0.first == head } }
func data(_ name: String) -> Data { try! Data(contentsOf: dir.appendingPathComponent(name)) }
func fail(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(1) }

// the library: funcs.txt names it src-<n>; libraries.txt says where src-<n> came from
let libraries = (try? String(contentsOf: dir.appendingPathComponent("libraries.txt"), encoding: .utf8)) ?? ""
func library(_ ref: String) -> MTLLibrary {
    if ref.hasPrefix("src-"), FileManager.default.fileExists(atPath: dir.appendingPathComponent(ref + ".metal").path) {
        let src = try! String(contentsOf: dir.appendingPathComponent(ref + ".metal"), encoding: .utf8)
        return try! device.makeLibrary(source: src, options: nil)
    }
    if args.count > 4 { return try! device.makeLibrary(URL: URL(fileURLWithPath: args[4])) }
    guard let l = libraries.split(separator: "\n").first(where: { $0.hasPrefix(ref + " url ") }) else { fail("no library for \(ref)") }
    let path = String(l.dropFirst((ref + " url ").count).split(separator: " label ")[0])
    return try! device.makeLibrary(URL: URL(fileURLWithPath: path))
}
// funcs.txt: "src-n name" or "src-n name from base options o constants [i]=type:value ..." (a specialization)
let funcs = ((try? String(contentsOf: dir.appendingPathComponent("funcs.txt"), encoding: .utf8)) ?? "").split(separator: "\n").map(String.init)
func constants(_ parts: ArraySlice<String>) -> MTLFunctionConstantValues {
    let cv = MTLFunctionConstantValues()
    for p in parts {  // [i]=type:value or [name]=type:value
        let kv = p.split(separator: "=", maxSplits: 1).map(String.init)
        let key = String(kv[0].dropFirst().dropLast()), tv = kv[1].split(separator: ":").map(String.init)
        func set<T>(_ v: T, _ t: MTLDataType) {
            var v = v
            if let i = Int(key) { cv.setConstantValue(&v, type: t, index: i) } else { cv.setConstantValue(&v, type: t, withName: key) }
        }
        switch tv[0] {
        case "bool": set(tv[1] != "0", .bool)
        case "int": set(Int32(tv[1])!, .int)
        case "uint": set(UInt32(tv[1])!, .uint)
        case "short": set(Int16(tv[1])!, .short)
        case "ushort": set(UInt16(tv[1])!, .ushort)
        case "float": set(Float(tv[1])!, .float)
        case "halfbits": set(UInt16(tv[1])!, .half)
        default: fail("constant \(p)")
        }
    }
    return cv
}
// constants.txt: "<base> <specialized>: <MTLFunctionConstantValues description>", whose index constants read
// "index: i; type: MTLDataTypeT; value: v" or "value: (a, b, c, d)"
func describedConstants(base: String, specialized: String) -> MTLFunctionConstantValues? {
    let all = ((try? String(contentsOf: dir.appendingPathComponent("constants.txt"), encoding: .utf8)) ?? "").split(separator: "\n")
    guard let l = all.first(where: { $0.hasPrefix("\(base) \(specialized): ") }) else { return nil }
    let cv = MTLFunctionConstantValues()
    let re = try! NSRegularExpression(pattern: #"index: (\d+); type: MTLDataType(\w+); value: \(?([^)\"]*)\)?"#)
    let ns = String(l) as NSString
    for m in re.matches(in: String(l), range: NSRange(location: 0, length: ns.length)) {
        let i = Int(ns.substring(with: m.range(at: 1)))!, t = ns.substring(with: m.range(at: 2))
        let v = ns.substring(with: m.range(at: 3)).split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces) }
        switch t {
        case "UInt", "UInt2", "UInt3", "UInt4":
            var x = v.map { UInt32($0)! }; cv.setConstantValue(&x, type: [.uint, .uint2, .uint3, .uint4][x.count - 1], index: i)
        case "Int", "Int2", "Int3", "Int4":
            var x = v.map { Int32($0)! }; cv.setConstantValue(&x, type: [.int, .int2, .int3, .int4][x.count - 1], index: i)
        case "Float", "Float2", "Float3", "Float4":
            var x = v.map { Float($0)! }; cv.setConstantValue(&x, type: [.float, .float2, .float3, .float4][x.count - 1], index: i)
        case "Bool":
            var x = v[0] == "1" || v[0] == "YES" || v[0] == "true"; cv.setConstantValue(&x, type: .bool, index: i)
        default: fail("constant type \(t) in \(l)")
        }
    }
    return cv
}
func function(_ head: String) -> MTLFunction {
    let l = line(head)!  // "vs src-1 plane__vertex"
    // ($REPLAY_FS_LIBRARY: the fragment function by its name from another metallib, e.g. its AIR transformed)
    if head == "fs", let other = ProcessInfo.processInfo.environment["REPLAY_FS_LIBRARY"] {
        guard let f = try! device.makeLibrary(URL: URL(fileURLWithPath: other)).makeFunction(name: l[2]) else { fail("no \(l[2]) in \(other)") }
        return f
    }
    let lib = library(l[1])
    if let spec = funcs.first(where: { $0.hasPrefix("\(l[1]) \(l[2]) from ") }) {
        let w = spec.split(separator: " ").map(String.init)  // src-n name from base options o [constants ...]: w[1] name, w[3] base
        let d = MTLFunctionDescriptor()
        d.name = w[3]
        d.specializedName = w[1]
        d.options = MTLFunctionOptions(rawValue: UInt(w[5])!)
        if w.count > 6, w[6] == "constants" { d.constantValues = constants(w[7...]) }
        else if let cv = describedConstants(base: w[3], specialized: w[1]) { d.constantValues = cv }
        return try! lib.makeFunction(descriptor: d)
    }
    guard let f = lib.makeFunction(name: l[2]) else { fail("no function \(l[2])") }
    return f
}
func bytesPerPixel(_ f: MTLPixelFormat) -> Int {
    switch f {
    case .r8Unorm, .a8Unorm: return 1
    case .rg8Unorm, .r16Float, .r16Unorm: return 2
    case .bgra8Unorm, .rgba8Unorm, .rgba8Unorm_srgb, .bgra8Unorm_srgb, .r32Float, .rg16Float, .rg16Unorm: return 4
    case .rgba16Float, .rg32Float, .rgba16Unorm: return 8
    case .rgba32Float: return 16
    default: fail("format \(f.rawValue)")
    }
}

let p = MTLRenderPipelineDescriptor()
p.vertexFunction = function("vs")
p.fragmentFunction = function("fs")
p.rasterSampleCount = Int(line("rasterSampleCount")![1])!
p.inputPrimitiveTopology = MTLPrimitiveTopologyClass(rawValue: UInt(line("inputPrimitiveTopology")![1])!)!
for c in all("color") {  // color a format f blend b rgb op s d alpha op s d mask m
    let a = Int(c[1])!, d = p.colorAttachments[a]!
    d.pixelFormat = MTLPixelFormat(rawValue: UInt(c[3])!)!
    d.isBlendingEnabled = c[5] == "1"
    d.rgbBlendOperation = MTLBlendOperation(rawValue: UInt(c[7])!)!
    d.sourceRGBBlendFactor = MTLBlendFactor(rawValue: UInt(c[8])!)!
    d.destinationRGBBlendFactor = MTLBlendFactor(rawValue: UInt(c[9])!)!
    d.alphaBlendOperation = MTLBlendOperation(rawValue: UInt(c[11])!)!
    d.sourceAlphaBlendFactor = MTLBlendFactor(rawValue: UInt(c[12])!)!
    d.destinationAlphaBlendFactor = MTLBlendFactor(rawValue: UInt(c[13])!)!
    d.writeMask = MTLColorWriteMask(rawValue: UInt(c[15])!)
}
if let d = line("depth") { p.depthAttachmentPixelFormat = MTLPixelFormat(rawValue: UInt(d[1])!)! }
if let s = line("stencil") { p.stencilAttachmentPixelFormat = MTLPixelFormat(rawValue: UInt(s[1])!)! }
let attributes = all("attribute"), layouts = all("layout")
if !attributes.isEmpty {
    let v = MTLVertexDescriptor()
    for a in attributes {
        let i = Int(a[1])!
        v.attributes[i].format = MTLVertexFormat(rawValue: UInt(a[3])!)!
        v.attributes[i].offset = Int(a[5])!
        v.attributes[i].bufferIndex = Int(a[7])!
    }
    for l in layouts {
        let i = Int(l[1])!
        v.layouts[i].stride = Int(l[3])!
        v.layouts[i].stepFunction = MTLVertexStepFunction(rawValue: UInt(l[5])!)!
        v.layouts[i].stepRate = Int(l[7])!
    }
    p.vertexDescriptor = v
}
let pipeline = try! device.makeRenderPipelineState(descriptor: p)

// attachments: "attachment a out file format f WxH samples s load l store s clear ..."
let rp = MTLRenderPassDescriptor()
var size = (0, 0)
var out0: MTLTexture?
for a in all("attachment") {
    let i = Int(a[1])!, f = MTLPixelFormat(rawValue: UInt(a[5])!)!
    let wh = a[6].split(separator: "x").map { Int($0)! }
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: wh[0], height: wh[1], mipmapped: false)
    td.usage = [.renderTarget, .shaderRead]
    td.storageMode = .shared
    let t = device.makeTexture(descriptor: td)!
    rp.colorAttachments[i].texture = t
    rp.colorAttachments[i].loadAction = .clear
    // ($REPLAY_CLEAR: another clear value, to tell the pixels drawn from the rest)
    let c = Double(ProcessInfo.processInfo.environment["REPLAY_CLEAR"] ?? "0")!
    rp.colorAttachments[i].clearColor = MTLClearColor(red: c, green: c, blue: c, alpha: c)
    rp.colorAttachments[i].storeAction = .store
    if i == 0 { out0 = t; size = (wh[0], wh[1]) }
}
if p.depthAttachmentPixelFormat != .invalid || p.stencilAttachmentPixelFormat != .invalid {
    let f = p.depthAttachmentPixelFormat != .invalid ? p.depthAttachmentPixelFormat : p.stencilAttachmentPixelFormat
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: size.0, height: size.1, mipmapped: false)
    td.usage = .renderTarget
    td.storageMode = .private
    let t = device.makeTexture(descriptor: td)!
    if p.depthAttachmentPixelFormat != .invalid { rp.depthAttachment.texture = t; rp.depthAttachment.loadAction = .clear; rp.depthAttachment.clearDepth = 1 }
    if p.stencilAttachmentPixelFormat != .invalid { rp.stencilAttachment.texture = t; rp.stencilAttachment.loadAction = .clear }
}

let queue = device.makeCommandQueue()!
let cb = queue.makeCommandBuffer()!
let e = cb.makeRenderCommandEncoder(descriptor: rp)!
e.setRenderPipelineState(pipeline)
if let s = line("depthStencil"), s[1] != "none" {
    // "depthStencil depthCompare c depthWrite w front (...) back (...)"
    let d = MTLDepthStencilDescriptor()
    // (the depth attachment starts cleared, not as the pass found it: every fragment passes, as the recorded test
    // let the draw's own fragments through)
    d.depthCompareFunction = .always
    d.isDepthWriteEnabled = s[4] == "1"
    // (a stencil test isn't replayed: the stencil starts cleared; drawcapture records it to compare by hand)
    e.setDepthStencilState(device.makeDepthStencilState(descriptor: d))
}
if let r = line("stencilReference") { e.setStencilReferenceValue(UInt32(r[1])!) }
if let s = line("scissor") { e.setScissorRect(MTLScissorRect(x: Int(s[1])!, y: Int(s[2])!, width: Int(s[3])!, height: Int(s[4])!)) }
if let v = line("viewport") {
    let d = v.dropFirst().map { Double($0)! }
    e.setViewport(MTLViewport(originX: d[0], originY: d[1], width: d[2], height: d[3], znear: d[4], zfar: d[5]))
}
for b in lines where ["vbytes", "fbytes", "vbuffer", "fbuffer"].contains(b.first ?? "") {
    guard b.count > 2, b[2].hasSuffix(".bin") else { fail("unreadable \(b.joined(separator: " "))") }
    let bytes = data(b[2]), i = Int(b[1])!
    let buf = device.makeBuffer(bytes: [UInt8](bytes), length: max(bytes.count, 16), options: .storageModeShared)!
    if b[0].hasPrefix("v") { e.setVertexBuffer(buf, offset: 0, index: i) } else { e.setFragmentBuffer(buf, offset: 0, index: i) }
}
for t in all("ftexture") {  // ftexture i file format f WxH ...
    let i = Int(t[1])!, f = MTLPixelFormat(rawValue: UInt(t[4])!)!
    let wh = t[5].split(separator: "x").map { Int($0)! }
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: wh[0], height: wh[1], mipmapped: false)
    td.usage = .shaderRead
    td.storageMode = .shared
    let x = device.makeTexture(descriptor: td)!
    let bytes = data(t[2]), rb = wh[0] * bytesPerPixel(f)
    bytes.withUnsafeBytes { x.replace(region: MTLRegionMake2D(0, 0, wh[0], wh[1]), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: rb) }
    e.setFragmentTexture(x, index: i)
}
// fsampler i min<f> mag<f> mip<f> s<a> t<a> r<a> norm<0|1> aniso<n> compare<f> lod<min>,<max> border<c>
// (drawcapture.m's descriptor of a bound sampler state; a constant or unknown one isn't replayed)
for t in all("fsampler") {
    guard t.count >= 13 else { fail("sampler state not recorded: \(t.joined(separator: " "))") }
    func field(_ k: Int, _ prefix: String) -> String {
        guard t[k].hasPrefix(prefix) else { fail("sampler field \(t[k]), not \(prefix)") }
        return String(t[k].dropFirst(prefix.count))
    }
    let d = MTLSamplerDescriptor()
    d.minFilter = MTLSamplerMinMagFilter(rawValue: UInt(field(2, "min"))!)!
    d.magFilter = MTLSamplerMinMagFilter(rawValue: UInt(field(3, "mag"))!)!
    d.mipFilter = MTLSamplerMipFilter(rawValue: UInt(field(4, "mip"))!)!
    d.sAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(5, "s"))!)!
    d.tAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(6, "t"))!)!
    d.rAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(7, "r"))!)!
    d.normalizedCoordinates = field(8, "norm") == "1"
    d.maxAnisotropy = Int(field(9, "aniso"))!
    d.compareFunction = MTLCompareFunction(rawValue: UInt(field(10, "compare"))!)!
    let lod = field(11, "lod").split(separator: ",").map { Float(String($0))! }
    d.lodMinClamp = lod[0]
    d.lodMaxClamp = lod[1]
    d.borderColor = MTLSamplerBorderColor(rawValue: UInt(field(12, "border"))!)!
    guard let state = device.makeSamplerState(descriptor: d) else { fail("sampler state \(t.joined(separator: " "))") }
    e.setFragmentSamplerState(state, index: Int(t[1])!)
}
let call = lines[0]
if call[0] == "drawIndexed" {  // drawIndexed primitive p count n indexType t instances i ...
    let idx = data("draw-\(k)-index.bin")
    let ib = device.makeBuffer(bytes: [UInt8](idx), length: idx.count, options: .storageModeShared)!
    e.drawIndexedPrimitives(type: MTLPrimitiveType(rawValue: UInt(call[2])!)!, indexCount: Int(call[4])!,
                            indexType: MTLIndexType(rawValue: UInt(call[6])!)!, indexBuffer: ib, indexBufferOffset: 0, instanceCount: Int(call[8])!)
} else {  // draw primitive p start s count n instances i
    e.drawPrimitives(type: MTLPrimitiveType(rawValue: UInt(call[2])!)!, vertexStart: Int(call[4])!, vertexCount: Int(call[6])!, instanceCount: Int(call[8])!)
}
e.endEncoding()
cb.commit()
cb.waitUntilCompleted()
if let err = cb.error { fail("\(err)") }
let o = out0!, rb = o.width * bytesPerPixel(o.pixelFormat)
var bytes = [UInt8](repeating: 0, count: rb * o.height)
o.getBytes(&bytes, bytesPerRow: rb, from: MTLRegionMake2D(0, 0, o.width, o.height), mipmapLevel: 0)
try! Data(bytes).write(to: URL(fileURLWithPath: outPath))
print("device \(device.name): drew \(p.fragmentFunction!.name) into \(o.width)x\(o.height) format \(o.pixelFormat.rawValue)")
