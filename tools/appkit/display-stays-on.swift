// The desktop is still on the screen after a long time without input: no screen saver and no black display over a job's
// pictures (docs/burndown.md, S40; `juicebox-ci up` keeps the display on).
//
//   swiftc -O -o display-stays-on display-stays-on.swift
//   ./display-stays-on             the screen now and after 25 minutes (macOS' own screen saver starts after 20)
//   ./display-stays-on --quick     the screen saver set to 1 minute for the test: 2 minutes and a quarter
//
// Exits with 1 when more than 5% of the screen changed. The desktop must be left alone meanwhile.
import AppKit

func run(_ program: String, _ arguments: [String]) -> Int32 {
    let p = Process(); p.executableURL = URL(fileURLWithPath: program); p.arguments = arguments
    do { try p.run() } catch { return -1 }
    p.waitUntilExit(); return p.terminationStatus
}
/// The screen's gray levels, one byte a pixel.
func screen(_ name: String) -> (width: Int, levels: [UInt8]) {
    let path = NSTemporaryDirectory() + name
    guard run("/usr/sbin/screencapture", ["-x", path]) == 0,
          let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { print("display-stays-on: no picture: WRONG"); exit(1) }
    var levels = [UInt8](repeating: 0, count: image.width * image.height)
    CGContext(data: &levels, width: image.width, height: image.height, bitsPerComponent: 8, bytesPerRow: image.width,
              space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)!
        .draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
    return (image.width, levels)
}
let quick = CommandLine.arguments.contains("--quick")
let saver = ["-currentHost", "write", "com.apple.screensaver", "idleTime", "-int"]
if quick { _ = run("/usr/bin/defaults", saver + ["60"]) }
let before = screen("display-before.png")
guard before.levels.contains(where: { $0 > 40 }) else { print("display-stays-on: black to begin with: WRONG"); exit(1) }
let seconds = quick ? 135 : 1500
Thread.sleep(forTimeInterval: Double(seconds))
let after = screen("display-after.png")
if quick { _ = run("/usr/bin/defaults", ["-currentHost", "delete", "com.apple.screensaver", "idleTime"]) }
let changed = before.levels.count == after.levels.count
    ? Double(zip(before.levels, after.levels).lazy.filter { abs(Int($0) - Int($1)) > 16 }.count) / Double(before.levels.count) : 1
let ok = changed <= 0.05
print(String(format: "display-stays-on: %.1f%% of the screen changed in %d s: %@", changed * 100, seconds, ok ? "right" : "WRONG"))
exit(ok ? 0 : 1)
