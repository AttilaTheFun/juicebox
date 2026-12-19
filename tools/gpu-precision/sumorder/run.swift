// sumorder run: runs every kernel of a metallib over the same N items of 9 halves each (sumorder's inputs: halves of
// many magnitudes, a third of them zero or small integers) and writes <dir>/in.bin and <dir>/<kernel>.bin (N half2).
// Kernels take (const device half *v [[buffer(0)]], device half2 *o [[buffer(1)]], constant uint &flags [[buffer(2)]],
// uint i [[thread_position_in_grid]]); flags is 15.
//
//   swiftc -O run.swift -o run && ./run <dir> <metallib>
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let out = URL(fileURLWithPath: CommandLine.arguments[1])
let library = try! device.makeLibrary(URL: URL(fileURLWithPath: CommandLine.arguments[2]))
let N = 16384
var state: UInt64 = 0x9E3779B97F4A7C15
func next() -> UInt64 { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state }
var inputs = [Float16]()
for _ in 0..<(N * 9) {
    let r = next()
    if r % 6 == 0 { inputs.append(Float16(Int(r >> 8) % 5)); continue }
    let m = Float(1 + Double((r >> 8) & 0x3FF) / 1024), e = Int((r >> 20) % 12) - 8
    inputs.append(Float16((r >> 40) & 1 == 1 ? -m * powf(2, Float(e)) : m * powf(2, Float(e))))
}
try! inputs.withUnsafeBytes { Data($0) }.write(to: out.appendingPathComponent("in.bin"))
let vin = device.makeBuffer(bytes: inputs, length: inputs.count * 2, options: .storageModeShared)!
for name in library.functionNames.sorted() {
    let pipeline = try! device.makeComputePipelineState(function: library.makeFunction(name: name)!)
    let o = device.makeBuffer(length: N * 4, options: .storageModeShared)!
    var flags: UInt32 = 15
    let cb = queue.makeCommandBuffer()!, e = cb.makeComputeCommandEncoder()!
    e.setComputePipelineState(pipeline)
    e.setBuffer(vin, offset: 0, index: 0)
    e.setBuffer(o, offset: 0, index: 1)
    e.setBytes(&flags, length: 4, index: 2)
    e.dispatchThreads(MTLSizeMake(N, 1, 1), threadsPerThreadgroup: MTLSizeMake(64, 1, 1))
    e.endEncoding(); cb.commit(); cb.waitUntilCompleted()
    try! Data(bytes: o.contents(), count: N * 4).write(to: out.appendingPathComponent("\(name).bin"))
}
print("device \(device.name): \(library.functionNames.count) kernels")
