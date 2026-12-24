// The desktop is still on the screen after a long time without input: no screen saver and no black display over a job's
// pictures (docs/burndown.md, S40; `juicebox-ci up` keeps the display on).
//
//   swiftc -O -o display-stays-on display-stays-on.swift
//   ./display-stays-on             the screen now and after 25 minutes (macOS' own screen saver starts after 20)
//
// Exits with 1 when more than 5% of the screen changed. The desktop must be left alone meanwhile. There's no short form:
// with the screen saver set to 1 minute, a macOS that has just started still kept its screen for over 2.5 minutes, so a
// short test couldn't fail.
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
func changed(_ a: (width: Int, levels: [UInt8]), _ b: (width: Int, levels: [UInt8])) -> Double {
    guard a.levels.count == b.levels.count else { return 1 }
    return Double(zip(a.levels, b.levels).lazy.filter { abs(Int($0) - Int($1)) > 16 }.count) / Double(a.levels.count)
}
// The desktop as it stays: just after `up` the screen is still without its wallpaper (2026-12-24: that picture, beside
// the desktop 25 minutes on, made this test fail with the fix).
var before = screen("display-before.png")
var settled = false
for _ in 0..<12 where !settled {
    Thread.sleep(forTimeInterval: 10)
    let next = screen("display-before.png")
    settled = changed(before, next) <= 0.001 && next.levels.lazy.filter { $0 > 40 }.count > next.levels.count / 4
    before = next
}
guard settled else { print("display-stays-on: the desktop didn't settle in 2 minutes: WRONG"); exit(1) }
let seconds = 1500
Thread.sleep(forTimeInterval: Double(seconds))
let after = screen("display-after.png")
let share = changed(before, after)
let ok = share <= 0.05
print(String(format: "display-stays-on: %.1f%% of the screen changed in %d s: %@", share * 100, seconds, ok ? "right" : "WRONG"))
exit(ok ? 0 : 1)
