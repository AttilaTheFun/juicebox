// gpu-precision replaypass: a whole render pass again, from what drawcapture.m recorded with $DRAWCAP_PASS (draw-<k>.txt
// for k = <first> … <last> and their files): one draw after another into the same attachments, its depth and stencil
// attachment and every draw's stencil test included, draws without a fragment function too. Colour attachment 0 after
// each draw is written to <out prefix>-<k>.raw ($REPLAY_ATTACHMENT=<a>: attachment a instead), so a Mac's and juicebox's
// runs compare draw by draw.
//
//   swiftc -O replaypass.swift -o replaypass && ./replaypass <capture directory> <first> <last> <out prefix> [library path]
//
// Public Metal API only (replay.swift's way of loading libraries and functions).
import Foundation
import Metal

let args = CommandLine.arguments
let dir = URL(fileURLWithPath: args[1])
let first = Int(args[2])!, last = Int(args[3])!
let outPrefix = args[4]
let device = MTLCreateSystemDefaultDevice()!
func fail(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(1) }
func data(_ name: String) -> Data { try! Data(contentsOf: dir.appendingPathComponent(name)) }
// (replay.swift's library() takes an explicit library path as its 5th argument; here it is the 6th)
// the library: funcs.txt names it src-<n>; libraries.txt says where src-<n> came from
let libraries = (try? String(contentsOf: dir.appendingPathComponent("libraries.txt"), encoding: .utf8)) ?? ""
func library(_ ref: String) -> MTLLibrary {
    if ref.hasPrefix("src-"), FileManager.default.fileExists(atPath: dir.appendingPathComponent(ref + ".metal").path) {
        let src = try! String(contentsOf: dir.appendingPathComponent(ref + ".metal"), encoding: .utf8)
        return try! device.makeLibrary(source: src, options: nil)
    }
    if args.count > 5 { return try! device.makeLibrary(URL: URL(fileURLWithPath: args[5])) }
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

/// One recorded draw: its lines.
struct Draw {
    let k: Int
    let lines: [[String]]
    init(_ k: Int) {
        self.k = k
        lines = try! String(contentsOf: dir.appendingPathComponent("draw-\(k).txt"), encoding: .utf8).split(separator: "\n")
            .map { $0.split(separator: " ").map(String.init) }
    }
    func line(_ head: String) -> [String]? { lines.first { $0.first == head } }
    func all(_ head: String) -> [[String]] { lines.filter { $0.first == head } }
}
func function(_ d: Draw, _ head: String) -> MTLFunction? {
    let l = d.line(head)!  // "vs src-1 plane__vertex …", or "fs (null)"
    if l.count < 3 { return nil }
    let lib = library(l[1])
    if let spec = funcs.first(where: { $0.hasPrefix("\(l[1]) \(l[2]) from ") }) {
        let w = spec.split(separator: " ").map(String.init)
        let fd = MTLFunctionDescriptor()
        fd.name = w[3]
        fd.specializedName = w[1]
        fd.options = MTLFunctionOptions(rawValue: UInt(w[5])!)
        if w.count > 6, w[6] == "constants" { fd.constantValues = constants(w[7...]) }
        else if let cv = describedConstants(base: w[3], specialized: w[1]) { fd.constantValues = cv }
        return try! lib.makeFunction(descriptor: fd)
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
func pipeline(_ d: Draw) -> MTLRenderPipelineState {
    let p = MTLRenderPipelineDescriptor()
    p.vertexFunction = function(d, "vs")
    p.fragmentFunction = function(d, "fs")
    p.rasterSampleCount = Int(d.line("rasterSampleCount")![1])!
    p.inputPrimitiveTopology = MTLPrimitiveTopologyClass(rawValue: UInt(d.line("inputPrimitiveTopology")![1])!)!
    for c in d.all("color") {  // color a format f blend b rgb op s d alpha op s d mask m
        let a = Int(c[1])!, x = p.colorAttachments[a]!
        x.pixelFormat = MTLPixelFormat(rawValue: UInt(c[3])!)!
        x.isBlendingEnabled = c[5] == "1"
        x.rgbBlendOperation = MTLBlendOperation(rawValue: UInt(c[7])!)!
        x.sourceRGBBlendFactor = MTLBlendFactor(rawValue: UInt(c[8])!)!
        x.destinationRGBBlendFactor = MTLBlendFactor(rawValue: UInt(c[9])!)!
        x.alphaBlendOperation = MTLBlendOperation(rawValue: UInt(c[11])!)!
        x.sourceAlphaBlendFactor = MTLBlendFactor(rawValue: UInt(c[12])!)!
        x.destinationAlphaBlendFactor = MTLBlendFactor(rawValue: UInt(c[13])!)!
        x.writeMask = MTLColorWriteMask(rawValue: UInt(c[15])!)
    }
    if let x = d.line("depth") { p.depthAttachmentPixelFormat = MTLPixelFormat(rawValue: UInt(x[1])!)! }
    if let x = d.line("stencil") { p.stencilAttachmentPixelFormat = MTLPixelFormat(rawValue: UInt(x[1])!)! }
    let attributes = d.all("attribute"), layouts = d.all("layout")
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
    return try! device.makeRenderPipelineState(descriptor: p)
}
/// "(compare c fail f depthFail d pass p read r write w)" (read and write in hex)
func stencil(_ w: ArraySlice<String>) -> MTLStencilDescriptor {
    let t = Array(w).map { $0.trimmingCharacters(in: CharacterSet(charactersIn: "()")) }
    func v(_ key: String, _ radix: Int = 10) -> UInt32 { UInt32(t[t.firstIndex(of: key)! + 1], radix: radix)! }
    let s = MTLStencilDescriptor()
    s.stencilCompareFunction = MTLCompareFunction(rawValue: UInt(v("compare")))!
    s.stencilFailureOperation = MTLStencilOperation(rawValue: UInt(v("fail")))!
    s.depthFailureOperation = MTLStencilOperation(rawValue: UInt(v("depthFail")))!
    s.depthStencilPassOperation = MTLStencilOperation(rawValue: UInt(v("pass")))!
    s.readMask = v("read", 16)
    s.writeMask = v("write", 16)
    return s
}
func encode(_ d: Draw, _ e: MTLRenderCommandEncoder) {
    e.setRenderPipelineState(pipeline(d))
    if let s = d.line("depthStencil"), s[1] != "none" {
        // "depthStencil depthCompare c depthWrite w front (…) back (…)": replayed in full, the stencil test included
        let x = MTLDepthStencilDescriptor()
        x.depthCompareFunction = MTLCompareFunction(rawValue: UInt(s[2])!)!
        x.isDepthWriteEnabled = s[4] == "1"
        let front = s.firstIndex(of: "front")!, back = s.firstIndex(of: "back")!
        x.frontFaceStencil = stencil(s[(front + 1)..<back])
        x.backFaceStencil = stencil(s[(back + 1)...])
        e.setDepthStencilState(device.makeDepthStencilState(descriptor: x)!)
    }
    if let r = d.line("stencilReference") { e.setStencilReferenceValue(UInt32(r[1])!) }
    if let s = d.line("scissor") { e.setScissorRect(MTLScissorRect(x: Int(s[1])!, y: Int(s[2])!, width: Int(s[3])!, height: Int(s[4])!)) }
    if let v = d.line("viewport") {
        let x = v.dropFirst().map { Double($0)! }
        e.setViewport(MTLViewport(originX: x[0], originY: x[1], width: x[2], height: x[3], znear: x[4], zfar: x[5]))
    }
    if let c = d.line("cull") { e.setCullMode(MTLCullMode(rawValue: UInt(c[1])!)!) }
    if let w = d.line("winding") { e.setFrontFacing(MTLWinding(rawValue: UInt(w[1])!)!) }
    for b in d.lines where ["vbytes", "fbytes", "vbuffer", "fbuffer"].contains(b.first ?? "") {
        guard b.count > 2, b[2].hasSuffix(".bin") else { fail("unreadable \(b.joined(separator: " "))") }
        let bytes = data(b[2]), i = Int(b[1])!
        let buf = device.makeBuffer(bytes: [UInt8](bytes), length: max(bytes.count, 16), options: .storageModeShared)!
        if b[0].hasPrefix("v") { e.setVertexBuffer(buf, offset: 0, index: i) } else { e.setFragmentBuffer(buf, offset: 0, index: i) }
    }
    for t in d.all("ftexture") {  // ftexture i file format f WxH …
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
    for t in d.all("fsampler") {  // fsampler i min<f> mag<f> mip<f> s<a> t<a> r<a> norm<0|1> aniso<n> compare<f> lod<min>,<max> border<c>
        guard t.count >= 13 else { fail("sampler state not recorded: \(t.joined(separator: " "))") }
        func field(_ k: Int, _ prefix: String) -> String { String(t[k].dropFirst(prefix.count)) }
        let x = MTLSamplerDescriptor()
        x.minFilter = MTLSamplerMinMagFilter(rawValue: UInt(field(2, "min"))!)!
        x.magFilter = MTLSamplerMinMagFilter(rawValue: UInt(field(3, "mag"))!)!
        x.mipFilter = MTLSamplerMipFilter(rawValue: UInt(field(4, "mip"))!)!
        x.sAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(5, "s"))!)!
        x.tAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(6, "t"))!)!
        x.rAddressMode = MTLSamplerAddressMode(rawValue: UInt(field(7, "r"))!)!
        x.normalizedCoordinates = field(8, "norm") == "1"
        x.maxAnisotropy = Int(field(9, "aniso"))!
        x.compareFunction = MTLCompareFunction(rawValue: UInt(field(10, "compare"))!)!
        let lod = field(11, "lod").split(separator: ",").map { Float(String($0))! }
        x.lodMinClamp = lod[0]
        x.lodMaxClamp = lod[1]
        x.borderColor = MTLSamplerBorderColor(rawValue: UInt(field(12, "border"))!)!
        e.setFragmentSamplerState(device.makeSamplerState(descriptor: x)!, index: Int(t[1])!)
    }
    let call = d.lines[0]
    if call[0] == "drawIndexed" {  // drawIndexed primitive p count n indexType t instances i …
        let idx = data("draw-\(d.k)-index.bin")
        let ib = device.makeBuffer(bytes: [UInt8](idx), length: idx.count, options: .storageModeShared)!
        e.drawIndexedPrimitives(type: MTLPrimitiveType(rawValue: UInt(call[2])!)!, indexCount: Int(call[4])!,
                                indexType: MTLIndexType(rawValue: UInt(call[6])!)!, indexBuffer: ib, indexBufferOffset: 0, instanceCount: Int(call[8])!)
    } else {  // draw primitive p start s count n instances i
        e.drawPrimitives(type: MTLPrimitiveType(rawValue: UInt(call[2])!)!, vertexStart: Int(call[4])!, vertexCount: Int(call[6])!, instanceCount: Int(call[8])!)
    }
}

// the pass's attachments, as the first draw records them: colour (cleared to the recorded value, or loaded from
// draw-<first>-in<a>.raw, or zero) and depth/stencil (cleared as recorded); then kept from draw to draw
let firstDraw = Draw(first)
var colour: [Int: MTLTexture] = [:], firstLoad: [Int: (MTLLoadAction, MTLClearColor)] = [:]
for a in firstDraw.all("attachment") {  // attachment a out file format f WxH samples s load l store s clear r g b a …
    let i = Int(a[1])!, f = MTLPixelFormat(rawValue: UInt(a[5])!)!
    let wh = a[6].split(separator: "x").map { Int($0)! }
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: wh[0], height: wh[1], mipmapped: false)
    td.usage = [.renderTarget, .shaderRead]
    td.storageMode = .shared
    let t = device.makeTexture(descriptor: td)!
    let c = (14...17).map { Double(a[$0])! }
    var load = MTLLoadAction.clear
    if a[10] == "1", let bytes = try? Data(contentsOf: dir.appendingPathComponent("draw-\(first)-in\(i).raw")) {
        let rb = wh[0] * bytesPerPixel(f)
        bytes.withUnsafeBytes { t.replace(region: MTLRegionMake2D(0, 0, wh[0], wh[1]), mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: rb) }
        load = .load
    }
    colour[i] = t
    firstLoad[i] = (load, MTLClearColor(red: c[0], green: c[1], blue: c[2], alpha: c[3]))
}
var depthStencil: MTLTexture?, clearDepth = 1.0, clearStencil: UInt32 = 0
if let ds = firstDraw.line("dsattachment") {  // dsattachment format f WxH depthLoad l clearDepth d stencilLoad l clearStencil s
    let f = MTLPixelFormat(rawValue: UInt(ds[2])!)!, wh = ds[3].split(separator: "x").map { Int($0)! }
    let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: f, width: wh[0], height: wh[1], mipmapped: false)
    td.usage = .renderTarget
    td.storageMode = .private
    depthStencil = device.makeTexture(descriptor: td)!
    clearDepth = Double(ds[7])!
    clearStencil = UInt32(ds[11])!
}
let queue = device.makeCommandQueue()!
// ($REPLAY_ATTACHMENT: another colour attachment to write after each draw, e.g. an accumulator a later draw reads)
let written = Int(ProcessInfo.processInfo.environment["REPLAY_ATTACHMENT"] ?? "0")!
let o = colour[written]!, rb = o.width * bytesPerPixel(o.pixelFormat)
for k in first...last {
    let d = Draw(k)
    let rp = MTLRenderPassDescriptor()
    for (i, t) in colour {
        rp.colorAttachments[i].texture = t
        rp.colorAttachments[i].storeAction = .store
        if k == first { rp.colorAttachments[i].loadAction = firstLoad[i]!.0; rp.colorAttachments[i].clearColor = firstLoad[i]!.1 }
        else { rp.colorAttachments[i].loadAction = .load }
    }
    if let ds = depthStencil {
        let hasStencil = [MTLPixelFormat.depth32Float_stencil8, .stencil8, .x32_stencil8].contains(ds.pixelFormat)
        let hasDepth = ds.pixelFormat != .stencil8
        if hasDepth {
            rp.depthAttachment.texture = ds
            rp.depthAttachment.loadAction = k == first ? .clear : .load
            rp.depthAttachment.clearDepth = clearDepth
            rp.depthAttachment.storeAction = .store
        }
        if hasStencil {
            rp.stencilAttachment.texture = ds
            rp.stencilAttachment.loadAction = k == first ? .clear : .load
            rp.stencilAttachment.clearStencil = clearStencil
            rp.stencilAttachment.storeAction = .store
        }
    }
    let cb = queue.makeCommandBuffer()!
    let e = cb.makeRenderCommandEncoder(descriptor: rp)!
    encode(d, e)
    e.endEncoding()
    cb.commit()
    cb.waitUntilCompleted()
    if let err = cb.error { fail("draw \(k): \(err)") }
    var bytes = [UInt8](repeating: 0, count: rb * o.height)
    o.getBytes(&bytes, bytesPerRow: rb, from: MTLRegionMake2D(0, 0, o.width, o.height), mipmapLevel: 0)
    try! Data(bytes).write(to: URL(fileURLWithPath: "\(outPrefix)-\(k).raw"))
    print("draw \(k): \(d.line("fs")!.dropFirst().prefix(1).joined())")
}
print("device \(device.name): replayed draws \(first)…\(last) into \(o.width)x\(o.height) format \(o.pixelFormat.rawValue)")
