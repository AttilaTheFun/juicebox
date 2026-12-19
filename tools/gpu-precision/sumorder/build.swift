// sumorder build (a Mac with the Metal toolchain: `xcodebuild -downloadComponent MetalToolchain`): compiles
// <set>.metal at -O0, removes -O0's optnone/noinline (so passes, and the back end, treat it as any library), runs
// mem2reg only (the sums stay as written), and writes <set>.metallib and <set>.ll, the AIR the back end receives.
// With a pass list, also <set>.<passes>.ll and .metallib: that AIR through the toolchain's air-opt.
// $SUMORDER_PRE: the passes instead of mem2reg alone (e.g. "mem2reg,simplifycfg", which turns -O0's branches for
// `&&` into selects, as an optimized library has them, and leaves the additions as they are).
//
//   swiftc -O build.swift -o build && ./build <set> [passes ...]
import Foundation

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: build <set> [passes ...]"); exit(2) }
let set = args[1]

@discardableResult
func sh(_ tool: String, _ arguments: [String]) -> String {
    let p = Process(), pipe = Pipe()
    p.executableURL = URL(fileURLWithPath: tool)
    p.arguments = arguments
    p.standardOutput = pipe
    try! p.run()
    let out = String(data: pipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8)!
    p.waitUntilExit()
    if p.terminationStatus != 0 { FileHandle.standardError.write("\(tool) \(arguments.joined(separator: " ")) failed\n".data(using: .utf8)!); exit(1) }
    return out.trimmingCharacters(in: .whitespacesAndNewlines)
}
let xcrun = "/usr/bin/xcrun"
let bin = URL(fileURLWithPath: sh(xcrun, ["-sdk", "macosx", "-f", "metal"])).deletingLastPathComponent().path
sh(xcrun, ["-sdk", "macosx", "metal", "-O0", "-c", "\(set).metal", "-o", "\(set).O0.air"])
sh(bin + "/air-opt", ["-S", "\(set).O0.air", "-o", "\(set).O0.ll"])
let o0 = try! String(contentsOfFile: "\(set).O0.ll", encoding: .utf8)
try! o0.replacingOccurrences(of: " optnone", with: "").replacingOccurrences(of: " noinline", with: "")
    .write(toFile: "\(set).O0s.ll", atomically: true, encoding: .utf8)
let pre = ProcessInfo.processInfo.environment["SUMORDER_PRE"] ?? "mem2reg"
sh(bin + "/air-opt", ["-passes=\(pre)", "-S", "\(set).O0s.ll", "-o", "\(set).ll"])
func library(_ ll: String, _ name: String) {
    sh(bin + "/air-as", [ll, "-o", "\(name).air"])
    sh(xcrun, ["-sdk", "macosx", "metallib", "\(name).air", "-o", "\(name).metallib"])
}
library("\(set).ll", set)
for passes in args.dropFirst(2) {
    let name = "\(set).\(passes.replacingOccurrences(of: ",", with: "_"))"
    sh(bin + "/air-opt", ["-passes=\(passes)", "-S", "\(set).ll", "-o", "\(name).ll"])
    library("\(name).ll", name)
}
print("built \(set).metallib\(args.count > 2 ? " and \(args.count - 2) more" : "")")
